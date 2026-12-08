#pragma once
#include "core/sp303_machine.h"
#include "ui/sp303_layout.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mr303::ui {

class SP303Renderer {
public:
    SP303Renderer();

    bool loadFromFiles(const std::string& assetsDir);
    bool loadFromMemory(const uint8_t* basePng, size_t baseLen,
                        const uint8_t* litPng, size_t litLen,
                        const uint8_t* knobPng, size_t knobLen);

    bool isLoaded() const { return loaded_; }
    int width() const { return width_; }
    int height() const { return height_; }

    // Renders full 32-bit BGRA frame (Windows DIB-ready, top-down) into framebuffer()
    void renderFrame(const SP303Machine::UiSnapshot& snap,
                     const std::array<bool, kControlCount>& pressedOrLatched,
                     int hoveredControl = -1,
                     int hoveredKnob = -1);

    const uint32_t* framebufferBGRA() const { return fb_.data(); }
    bool saveFramePng(const std::string& path) const;

    // Exact normalized [0..1] hit testing
    static int hitTestControl(float nx, float ny);
    static int hitTestKnob(float nx, float ny);
    static bool hitTestPowerSwitch(float nx, float ny);
    static bool hitTestMicWheel(float nx, float ny);

private:
    bool loaded_ = false;
    int width_ = kBaseWidth;
    int height_ = kBaseHeight;
    int knobW_ = 0, knobH_ = 0;

    std::vector<uint32_t> baseBGRA_;
    std::vector<uint32_t> litBGRA_;
    std::vector<uint32_t> knobStripBGRA_; // RGBA stored as BGRA premult/straight
    std::vector<uint32_t> fb_;

    bool decodePngBGRA(const uint8_t* data, size_t len, std::vector<uint32_t>& out, int& w, int& h);
    void blendLitRect(float x0n, float y0n, float x1n, float y1n, float alpha, bool pressed);
    void blitKnob(int knobIdx, float norm01);
    void draw7SegmentDisplay(const Display3Seg& disp, bool poweredOn);
    void draw7SegDigit(float dx, float dy, float dw, float dh, uint8_t segMask, bool dpOn, bool poweredOn);
    void fillPolygonBlend(const std::vector<std::pair<float, float>>& pts, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void drawGlowCircle(float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, float alpha);
};

} // namespace mr303::ui
