#include "ui/sp303_renderer.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace mr303::ui {

namespace {
// 7-segment bit layout: bit 0=a(top), 1=b(tr), 2=c(br), 3=d(bot), 4=e(bl), 5=f(tl), 6=g(mid)
constexpr uint8_t SEG_A = 1 << 0;
constexpr uint8_t SEG_B = 1 << 1;
constexpr uint8_t SEG_C = 1 << 2;
constexpr uint8_t SEG_D = 1 << 3;
constexpr uint8_t SEG_E = 1 << 4;
constexpr uint8_t SEG_F = 1 << 5;
constexpr uint8_t SEG_G = 1 << 6;

// Exact BOSS SP-303 7-segment character table (verified against manual pp. 69-70!)
uint8_t charTo7Seg(char ch) {
    switch (ch) {
        case '0': return SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F;
        case '1': return SEG_B | SEG_C;
        case '2': return SEG_A | SEG_B | SEG_G | SEG_E | SEG_D;
        case '3': return SEG_A | SEG_B | SEG_G | SEG_C | SEG_D;
        case '4': return SEG_F | SEG_G | SEG_B | SEG_C;
        case '5': case 'S': return SEG_A | SEG_F | SEG_G | SEG_C | SEG_D;
        case '6': return SEG_A | SEG_F | SEG_E | SEG_D | SEG_C | SEG_G;
        case '7': return SEG_A | SEG_B | SEG_C;
        case '8': return SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F | SEG_G;
        case '9': return SEG_A | SEG_B | SEG_C | SEG_D | SEG_F | SEG_G;
        case 'A': return SEG_A | SEG_B | SEG_C | SEG_E | SEG_F | SEG_G;
        case 'b': return SEG_F | SEG_E | SEG_D | SEG_C | SEG_G;
        case 'C': return SEG_A | SEG_F | SEG_E | SEG_D;
        case 'c': return SEG_G | SEG_E | SEG_D;
        case 'd': return SEG_B | SEG_C | SEG_D | SEG_E | SEG_G;
        case 'E': return SEG_A | SEG_F | SEG_G | SEG_E | SEG_D;
        case 'F': return SEG_A | SEG_F | SEG_G | SEG_E;
        case 'G': return SEG_A | SEG_F | SEG_E | SEG_D | SEG_C;
        case 'H': return SEG_F | SEG_E | SEG_G | SEG_B | SEG_C;
        case 'h': return SEG_F | SEG_E | SEG_G | SEG_C;
        case 'i': case 'I': return SEG_E;
        case 'L': return SEG_F | SEG_E | SEG_D;
        case 'M': return SEG_A | SEG_E | SEG_C | SEG_F | SEG_B; // SP-303 'M' (EMP / FMt)
        case 'n': return SEG_E | SEG_G | SEG_C;
        case 'o': return SEG_G | SEG_C | SEG_D | SEG_E;
        case 'P': return SEG_A | SEG_B | SEG_F | SEG_G | SEG_E;
        case 'q': return SEG_A | SEG_B | SEG_C | SEG_F | SEG_G;
        case 'r': return SEG_E | SEG_G;
        case 't': return SEG_F | SEG_E | SEG_D | SEG_G;
        case 'U': case 'V': return SEG_F | SEG_E | SEG_D | SEG_C | SEG_B;
        case 'u': return SEG_E | SEG_D | SEG_C;
        case 'y': case 'Y': return SEG_F | SEG_G | SEG_B | SEG_C | SEG_D;
        case '-': return SEG_G;
        case ' ': default: return 0;
    }
}

inline uint32_t packBGRA(uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    return uint32_t(b) | (uint32_t(g) << 8) | (uint32_t(r) << 16) | (uint32_t(a) << 24);
}

inline uint32_t lerpBGRA(uint32_t dst, uint32_t src, int alpha256) {
    int inv = 256 - alpha256;
    uint32_t b = ((dst & 0xFF) * inv + (src & 0xFF) * alpha256) >> 8;
    uint32_t g = (((dst >> 8) & 0xFF) * inv + ((src >> 8) & 0xFF) * alpha256) >> 8;
    uint32_t r = (((dst >> 16) & 0xFF) * inv + ((src >> 16) & 0xFF) * alpha256) >> 8;
    return packBGRA(uint8_t(b), uint8_t(g), uint8_t(r), 255);
}

inline uint32_t addGlowBGRA(uint32_t dst, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    int db = dst & 0xFF;
    int dg = (dst >> 8) & 0xFF;
    int dr = (dst >> 16) & 0xFF;
    int nb = std::min(255, db + static_cast<int>(b * alpha));
    int ng = std::min(255, dg + static_cast<int>(g * alpha));
    int nr = std::min(255, dr + static_cast<int>(r * alpha));
    return packBGRA(uint8_t(nb), uint8_t(ng), uint8_t(nr), 255);
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}
} // namespace

SP303Renderer::SP303Renderer() {
    fb_.assign(width_ * height_, 0xFF18181A);
}

bool SP303Renderer::decodePngBGRA(const uint8_t* data, size_t len, std::vector<uint32_t>& out, int& w, int& h) {
    int comp = 0;
    uint8_t* px = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &comp, 4);
    if (!px) return false;
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (size_t i = 0; i < out.size(); ++i) {
        uint8_t r = px[i * 4 + 0];
        uint8_t g = px[i * 4 + 1];
        uint8_t b = px[i * 4 + 2];
        uint8_t a = px[i * 4 + 3];
        out[i] = packBGRA(b, g, r, a);
    }
    stbi_image_free(px);
    return true;
}

bool SP303Renderer::loadFromFiles(const std::string& assetsDir) {
    std::vector<uint8_t> b1, b2, b3;
    if (!readFileBytes(assetsDir + "/sp303_base.png", b1)) return false;
    if (!readFileBytes(assetsDir + "/sp303_lit.png", b2)) return false;
    if (!readFileBytes(assetsDir + "/knob_strip.png", b3)) return false;
    return loadFromMemory(b1.data(), b1.size(), b2.data(), b2.size(), b3.data(), b3.size());
}

bool SP303Renderer::loadFromMemory(const uint8_t* basePng, size_t baseLen,
                                   const uint8_t* litPng, size_t litLen,
                                   const uint8_t* knobPng, size_t knobLen) {
    int lw = 0, lh = 0;
    if (!decodePngBGRA(basePng, baseLen, baseBGRA_, width_, height_)) return false;
    if (!decodePngBGRA(litPng, litLen, litBGRA_, lw, lh)) return false;
    if (lw != width_ || lh != height_) return false;
    if (!decodePngBGRA(knobPng, knobLen, knobStripBGRA_, knobW_, knobH_)) return false;
    fb_.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0xFF18181A);
    loaded_ = true;
    return true;
}

void SP303Renderer::blendLitRect(float x0n, float y0n, float x1n, float y1n, float alpha, bool pressed) {
    int x0 = std::clamp(static_cast<int>(x0n * width_), 0, width_ - 1);
    int y0 = std::clamp(static_cast<int>(y0n * height_), 0, height_ - 1);
    int x1 = std::clamp(static_cast<int>(x1n * width_), 0, width_);
    int y1 = std::clamp(static_cast<int>(y1n * height_), 0, height_);
    int a256 = std::clamp(static_cast<int>(alpha * 256.f), 0, 256);
    int yShift = pressed ? 1 : 0;

    // 4px feathered border so Cycles LED light blends organically into surrounding bezel!
    constexpr int feather = 4;
    for (int y = y0; y < y1; ++y) {
        int dyEdge = std::min(y - y0, (y1 - 1) - y);
        float fy = (dyEdge < feather) ? static_cast<float>(dyEdge + 1) / static_cast<float>(feather + 1) : 1.0f;
        int srcY = std::clamp(y - yShift, 0, height_ - 1);
        for (int x = x0; x < x1; ++x) {
            int dxEdge = std::min(x - x0, (x1 - 1) - x);
            float fx = (dxEdge < feather) ? static_cast<float>(dxEdge + 1) / static_cast<float>(feather + 1) : 1.0f;
            int effA = static_cast<int>(a256 * std::min(fx, fy));
            uint32_t srcPix = (effA > 0) ? lerpBGRA(baseBGRA_[srcY * width_ + x], litBGRA_[srcY * width_ + x], effA)
                                         : baseBGRA_[srcY * width_ + x];
            if (pressed) {
                // Subtle physical button depression shading
                uint8_t b = static_cast<uint8_t>((srcPix & 0xFF) * 92 / 100);
                uint8_t g = static_cast<uint8_t>(((srcPix >> 8) & 0xFF) * 92 / 100);
                uint8_t r = static_cast<uint8_t>(((srcPix >> 16) & 0xFF) * 92 / 100);
                srcPix = packBGRA(b, g, r, 255);
            }
            fb_[y * width_ + x] = srcPix;
        }
    }
}

void SP303Renderer::blitKnob(int knobIdx, float norm01) {
    if (knobStripBGRA_.empty() || knobH_ <= 0) return;
    int frameSz = knobH_;
    int numFrames = knobW_ / frameSz;
    if (numFrames <= 0) return;
    int frame = std::clamp(static_cast<int>(std::round(norm01 * static_cast<float>(numFrames - 1))), 0, numFrames - 1);
    int srcX0 = frame * frameSz;

    const auto& kb = kKnobs[knobIdx];
    int dstSz = static_cast<int>(std::round(kb.r * 2.0f * static_cast<float>(width_) * 1.02f));
    int dstX0 = static_cast<int>(std::round(kb.cx * width_ - dstSz * 0.5f));
    int dstY0 = static_cast<int>(std::round(kb.cy * height_ - dstSz * 0.5f));

    for (int dy = 0; dy < dstSz; ++dy) {
        int py = dstY0 + dy;
        if (py < 0 || py >= height_) continue;
        float sy = (static_cast<float>(dy) + 0.5f) * static_cast<float>(frameSz) / static_cast<float>(dstSz) - 0.5f;
        int sy0 = std::clamp(static_cast<int>(std::floor(sy)), 0, frameSz - 1);
        int sy1 = std::clamp(sy0 + 1, 0, frameSz - 1);
        float fy = std::clamp(sy - sy0, 0.f, 1.f);

        for (int dx = 0; dx < dstSz; ++dx) {
            int px = dstX0 + dx;
            if (px < 0 || px >= width_) continue;
            float sx = (static_cast<float>(dx) + 0.5f) * static_cast<float>(frameSz) / static_cast<float>(dstSz) - 0.5f;
            int sx0 = std::clamp(static_cast<int>(std::floor(sx)), 0, frameSz - 1);
            int sx1 = std::clamp(sx0 + 1, 0, frameSz - 1);
            float fx = std::clamp(sx - sx0, 0.f, 1.f);

            auto sample = [&](int x, int y) { return knobStripBGRA_[y * knobW_ + (srcX0 + x)]; };
            uint32_t c00 = sample(sx0, sy0), c10 = sample(sx1, sy0);
            uint32_t c01 = sample(sx0, sy1), c11 = sample(sx1, sy1);

            auto bilerpCh = [&](int shift) -> float {
                float v00 = float((c00 >> shift) & 0xFF);
                float v10 = float((c10 >> shift) & 0xFF);
                float v01 = float((c01 >> shift) & 0xFF);
                float v11 = float((c11 >> shift) & 0xFF);
                float top = v00 + fx * (v10 - v00);
                float bot = v01 + fx * (v11 - v01);
                return top + fy * (bot - top);
            };
            float a = bilerpCh(24);
            if (a < 1.0f) continue;
            int a256 = std::clamp(static_cast<int>(a * 256.f / 255.f), 0, 256);
            uint32_t srcC = packBGRA(uint8_t(bilerpCh(0)), uint8_t(bilerpCh(8)), uint8_t(bilerpCh(16)), 255);
            fb_[py * width_ + px] = lerpBGRA(fb_[py * width_ + px], srcC, a256);
        }
    }
}

void SP303Renderer::fillPolygonBlend(const std::vector<std::pair<float, float>>& pts,
                                     uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (pts.size() < 3) return;
    float minY = pts[0].second, maxY = pts[0].second;
    for (const auto& p : pts) {
        minY = std::min(minY, p.second);
        maxY = std::max(maxY, p.second);
    }
    int y0 = std::clamp(static_cast<int>(std::floor(minY)), 0, height_ - 1);
    int y1 = std::clamp(static_cast<int>(std::ceil(maxY)), 0, height_ - 1);
    int a256 = (static_cast<int>(a) * 256) / 255;
    uint32_t col = packBGRA(b, g, r, 255);

    std::vector<float> nodes;
    nodes.reserve(16);
    for (int y = y0; y <= y1; ++y) {
        float fy = static_cast<float>(y) + 0.5f;
        nodes.clear();
        size_t j = pts.size() - 1;
        for (size_t i = 0; i < pts.size(); ++i) {
            float yi = pts[i].second, yj = pts[j].second;
            if ((yi < fy && yj >= fy) || (yj < fy && yi >= fy)) {
                nodes.push_back(pts[i].first + (fy - yi) / (yj - yi) * (pts[j].first - pts[i].first));
            }
            j = i;
        }
        std::sort(nodes.begin(), nodes.end());
        for (size_t i = 0; i + 1 < nodes.size(); i += 2) {
            int x0 = std::clamp(static_cast<int>(std::floor(nodes[i])), 0, width_ - 1);
            int x1 = std::clamp(static_cast<int>(std::ceil(nodes[i + 1])), 0, width_ - 1);
            for (int x = x0; x <= x1; ++x) {
                fb_[y * width_ + x] = lerpBGRA(fb_[y * width_ + x], col, a256);
            }
        }
    }
}

void SP303Renderer::drawGlowCircle(float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    int x0 = std::clamp(static_cast<int>(std::floor(cx - rad)), 0, width_ - 1);
    int x1 = std::clamp(static_cast<int>(std::ceil(cx + rad)), 0, width_ - 1);
    int y0 = std::clamp(static_cast<int>(std::floor(cy - rad)), 0, height_ - 1);
    int y1 = std::clamp(static_cast<int>(std::ceil(cy + rad)), 0, height_ - 1);
    float invR = 1.0f / std::max(1.0f, rad);
    for (int y = y0; y <= y1; ++y) {
        float dy = (y + 0.5f - cy) * invR;
        for (int x = x0; x <= x1; ++x) {
            float dx = (x + 0.5f - cx) * invR;
            float d2 = dx * dx + dy * dy;
            if (d2 >= 1.0f) continue;
            float falloff = (1.0f - d2);
            falloff *= falloff;
            fb_[y * width_ + x] = addGlowBGRA(fb_[y * width_ + x], r, g, b, alpha * falloff);
        }
    }
}

void SP303Renderer::draw7SegDigit(float dx, float dy, float dw, float dh, uint8_t segMask, bool dpOn, bool poweredOn) {
    constexpr float skew = 0.14f;
    auto pt = [&](float u, float v) -> std::pair<float, float> {
        return { dx + u * dw + (1.0f - v) * dh * skew, dy + v * dh };
    };

    const std::vector<std::pair<float, float>> segPolys[7] = {
        {pt(0.16f, 0.08f), pt(0.84f, 0.08f), pt(0.74f, 0.19f), pt(0.26f, 0.19f)}, // a
        {pt(0.86f, 0.10f), pt(0.92f, 0.16f), pt(0.88f, 0.47f), pt(0.80f, 0.49f), pt(0.76f, 0.44f), pt(0.80f, 0.18f)}, // b
        {pt(0.80f, 0.52f), pt(0.88f, 0.54f), pt(0.84f, 0.85f), pt(0.76f, 0.90f), pt(0.72f, 0.82f), pt(0.75f, 0.57f)}, // c
        {pt(0.22f, 0.81f), pt(0.72f, 0.81f), pt(0.76f, 0.92f), pt(0.14f, 0.92f)}, // d
        {pt(0.16f, 0.52f), pt(0.24f, 0.56f), pt(0.20f, 0.82f), pt(0.12f, 0.88f), pt(0.08f, 0.83f), pt(0.12f, 0.55f)}, // e
        {pt(0.18f, 0.11f), pt(0.26f, 0.19f), pt(0.23f, 0.45f), pt(0.15f, 0.49f), pt(0.10f, 0.46f), pt(0.14f, 0.16f)}, // f
        {pt(0.18f, 0.50f), pt(0.26f, 0.45f), pt(0.75f, 0.45f), pt(0.82f, 0.50f), pt(0.74f, 0.56f), pt(0.25f, 0.56f)}, // g
    };

    for (int s = 0; s < 7; ++s) {
        bool on = poweredOn && ((segMask >> s) & 1u);
        if (on) {
            // Soft red LED bloom behind lit segment
            float cx = 0.f, cy = 0.f;
            for (const auto& p : segPolys[s]) { cx += p.first; cy += p.second; }
            cx /= segPolys[s].size(); cy /= segPolys[s].size();
            drawGlowCircle(cx, cy, dw * 0.42f, 220, 20, 12, 0.22f);
            fillPolygonBlend(segPolys[s], 246, 36, 26, 255);
        } else {
            fillPolygonBlend(segPolys[s], 52, 16, 18, 220);
        }
    }

    // Decimal point bottom-right of digit
    auto dp = pt(0.98f, 0.88f);
    if (poweredOn && dpOn) {
        drawGlowCircle(dp.first, dp.second, 9.0f, 240, 28, 18, 0.45f);
        drawGlowCircle(dp.first, dp.second, 3.8f, 255, 70, 50, 0.95f);
    } else {
        drawGlowCircle(dp.first, dp.second, 3.4f, 45, 14, 16, 0.65f);
    }
}

void SP303Renderer::draw7SegmentDisplay(const Display3Seg& disp, bool poweredOn) {
    float rx0 = kDisplayRect.x0 * width_;
    float ry0 = kDisplayRect.y0 * height_;
    float rw  = (kDisplayRect.x1 - kDisplayRect.x0) * width_;
    float rh  = (kDisplayRect.y1 - kDisplayRect.y0) * height_;

    float dw = rw * 0.28f;
    float dh = rh * 0.82f;
    float dy = ry0 + rh * 0.09f;
    const float xs[3] = { rx0 + rw * 0.04f, rx0 + rw * 0.35f, rx0 + rw * 0.66f };

    for (int i = 0; i < 3; ++i) {
        uint8_t mask = charTo7Seg(disp.chars[i]);
        bool dot = disp.dots[i] || disp.blinkDots;
        draw7SegDigit(xs[i], dy, dw, dh, mask, dot, poweredOn);
    }
}

void SP303Renderer::renderFrame(const SP303Machine::UiSnapshot& snap,
                                const std::array<bool, kControlCount>& pressedOrLatched,
                                int hoveredControl, int hoveredKnob) {
    if (!loaded_) return;

    // 1. Copy base chassis
    std::memcpy(fb_.data(), baseBGRA_.data(), fb_.size() * sizeof(uint32_t));

    // 2. Composite backlit Cycles LED pass for all 37 controls (pads + buttons)
    for (int i = 0; i < kControlCount; ++i) {
        float bri = snap.poweredOn ? snap.ledBrightness[i] : 0.0f;
        bool pressed = pressedOrLatched[i];
        if (bri > 0.01f || pressed) {
            const auto& c = kControls[i];
            float m = 0.006f;
            blendLitRect(c.cx - c.w * 0.5f - m, c.cy - c.h * 0.5f - m,
                         c.cx + c.w * 0.5f + m, c.cy + c.h * 0.5f + m,
                         bri, pressed);
        }
    }

    // 3. PEAK LED
    if (snap.poweredOn && snap.peakLed > 0.02f) {
        float m = kPeakR * 2.4f;
        blendLitRect(kPeakCx - m, kPeakCy - m, kPeakCx + m, kPeakCy + m, snap.peakLed, false);
        drawGlowCircle(kPeakCx * width_, kPeakCy * height_, kPeakR * width_ * 2.5f, 255, 32, 18, snap.peakLed * 0.45f);
    }

    // 4. Composite all 4 rotated 3D fluted BOSS knobs
    for (int k = 0; k < kKnobCount; ++k) {
        blitKnob(k, snap.knobValues[k]);
        if (k == hoveredKnob) {
            drawGlowCircle(kKnobs[k].cx * width_, kKnobs[k].cy * height_, kKnobs[k].r * width_ * 1.15f, 255, 255, 255, 0.07f);
        }
    }

    // 5. Render 3-digit 7-segment display
    draw7SegmentDisplay(snap.display, snap.poweredOn);

    // 6. Subtle hover ring on hovered control for crisp desktop responsiveness
    if (hoveredControl >= 0 && hoveredControl < kControlCount) {
        const auto& c = kControls[hoveredControl];
        int x0 = std::clamp(static_cast<int>((c.cx - c.w * 0.5f) * width_), 0, width_ - 1);
        int x1 = std::clamp(static_cast<int>((c.cx + c.w * 0.5f) * width_), 0, width_ - 1);
        int y0 = std::clamp(static_cast<int>((c.cy - c.h * 0.5f) * height_), 0, height_ - 1);
        int y1 = std::clamp(static_cast<int>((c.cy + c.h * 0.5f) * height_), 0, height_ - 1);
        for (int x = x0; x <= x1; ++x) {
            fb_[y0 * width_ + x] = addGlowBGRA(fb_[y0 * width_ + x], 255, 255, 255, 0.16f);
            fb_[y1 * width_ + x] = addGlowBGRA(fb_[y1 * width_ + x], 255, 255, 255, 0.16f);
        }
        for (int y = y0; y <= y1; ++y) {
            fb_[y * width_ + x0] = addGlowBGRA(fb_[y * width_ + x0], 255, 255, 255, 0.16f);
            fb_[y * width_ + x1] = addGlowBGRA(fb_[y * width_ + x1], 255, 255, 255, 0.16f);
        }
    }

    // 7. Slight dim tint when hardware POWER switch is OFF
    if (!snap.poweredOn) {
        for (uint32_t& p : fb_) {
            uint8_t b = static_cast<uint8_t>((p & 0xFF) * 72 / 100);
            uint8_t g = static_cast<uint8_t>(((p >> 8) & 0xFF) * 72 / 100);
            uint8_t r = static_cast<uint8_t>(((p >> 16) & 0xFF) * 72 / 100);
            p = packBGRA(b, g, r, 255);
        }
    }
}

bool SP303Renderer::saveFramePng(const std::string& path) const {
    if (!loaded_) return false;
    std::vector<uint8_t> rgb(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 3);
    for (size_t i = 0; i < fb_.size(); ++i) {
        uint32_t p = fb_[i];
        rgb[i * 3 + 0] = uint8_t((p >> 16) & 0xFF);
        rgb[i * 3 + 1] = uint8_t((p >> 8) & 0xFF);
        rgb[i * 3 + 2] = uint8_t(p & 0xFF);
    }
    return stbi_write_png(path.c_str(), width_, height_, 3, rgb.data(), width_ * 3) != 0;
}

int SP303Renderer::hitTestControl(float nx, float ny) {
    for (int i = 0; i < kControlCount; ++i) {
        const auto& c = kControls[i];
        if (nx >= c.cx - c.w * 0.52f && nx <= c.cx + c.w * 0.52f &&
            ny >= c.cy - c.h * 0.54f && ny <= c.cy + c.h * 0.54f) {
            return i;
        }
    }
    return -1;
}

int SP303Renderer::hitTestKnob(float nx, float ny) {
    float aspect = static_cast<float>(kBaseHeight) / static_cast<float>(kBaseWidth);
    for (int k = 0; k < kKnobCount; ++k) {
        float dx = nx - kKnobs[k].cx;
        float dy = (ny - kKnobs[k].cy) * aspect;
        if (dx * dx + dy * dy <= kKnobs[k].r * kKnobs[k].r * 1.15f) {
            return k;
        }
    }
    return -1;
}

bool SP303Renderer::hitTestPowerSwitch(float nx, float ny) {
    return nx >= 0.675f && nx <= 0.795f && ny >= 0.005f && ny <= 0.042f;
}

bool SP303Renderer::hitTestMicWheel(float nx, float ny) {
    return nx >= 0.680f && nx <= 0.775f && ny >= 0.915f && ny <= 0.978f;
}

} // namespace mr303::ui
