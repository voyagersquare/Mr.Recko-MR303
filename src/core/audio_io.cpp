#include "core/audio_io.h"
#include "miniaudio.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace mr303 {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

#ifdef _WIN32
std::wstring utf8PathToWide(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), sz);
    return out;
}
std::filesystem::path toFsPath(const std::string& utf8Path) {
    return std::filesystem::path(utf8PathToWide(utf8Path));
}
#else
std::filesystem::path toFsPath(const std::string& utf8Path) {
    return std::filesystem::path(utf8Path);
}
#endif

uint32_t readBE32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint16_t readBE16(const uint8_t* p) {
    return (uint16_t(p[0]) << 8) | uint16_t(p[1]);
}
double readBE80Float(const uint8_t* p) {
    int sign = (p[0] & 0x80) ? -1 : 1;
    int exp = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mant = 0;
    for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (exp == 0 && mant == 0) return 0.0;
    return sign * std::ldexp(static_cast<double>(mant), exp - 16383 - 63);
}

bool decodeAiffFile(const std::string& path, std::vector<float>& outL, std::vector<float>& outR,
                    int& outChannels, int& outSr, double maxSeconds = 0.0) {
    std::ifstream f(toFsPath(path), std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.size() < 12) return false;
    if (std::memcmp(data.data(), "FORM", 4) != 0) return false;
    if (std::memcmp(data.data() + 8, "AIFF", 4) != 0 && std::memcmp(data.data() + 8, "AIFC", 4) != 0)
        return false;

    int channels = 0, sampleBits = 0;
    uint32_t numFrames = 0;
    double sr = 44100.0;
    const uint8_t* ssndData = nullptr;
    size_t ssndBytes = 0;

    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        uint32_t csize = readBE32(&data[pos + 4]);
        size_t payload = pos + 8;
        if (payload + csize > data.size()) break;
        if (std::memcmp(&data[pos], "COMM", 4) == 0 && csize >= 18) {
            channels = readBE16(&data[payload]);
            numFrames = readBE32(&data[payload + 2]);
            sampleBits = readBE16(&data[payload + 6]);
            sr = readBE80Float(&data[payload + 8]);
        } else if (std::memcmp(&data[pos], "SSND", 4) == 0 && csize >= 8) {
            uint32_t offset = readBE32(&data[payload]);
            if (8 + offset <= csize) {
                ssndData = &data[payload + 8 + offset];
                ssndBytes = csize - 8 - offset;
            }
        }
        pos = payload + csize + (csize & 1u);
    }
    if (!ssndData || channels < 1 || channels > 2 || numFrames == 0) return false;
    int bytesPerSamp = (sampleBits + 7) / 8;
    if (bytesPerSamp < 1 || bytesPerSamp > 3) return false;

    size_t availFrames = std::min<size_t>(numFrames, ssndBytes / (bytesPerSamp * channels));
    if (maxSeconds > 0.0 && sr > 1000.0) {
        size_t cap = static_cast<size_t>(std::ceil(maxSeconds * sr));
        if (availFrames > cap) availFrames = cap;
    }
    outL.resize(availFrames);
    if (channels == 2) outR.resize(availFrames); else outR.clear();

    const uint8_t* p = ssndData;
    for (size_t i = 0; i < availFrames; ++i) {
        for (int c = 0; c < channels; ++c) {
            float v = 0.f;
            if (bytesPerSamp == 1) {
                v = static_cast<int8_t>(p[0]) / 128.f;
            } else if (bytesPerSamp == 2) {
                int16_t s = static_cast<int16_t>(readBE16(p));
                v = s / 32768.f;
            } else if (bytesPerSamp == 3) {
                int32_t s = (int32_t(p[0]) << 24) | (int32_t(p[1]) << 16) | (int32_t(p[2]) << 8);
                v = static_cast<float>(s) / 2147483648.f;
            }
            p += bytesPerSamp;
            if (c == 0) outL[i] = v; else outR[i] = v;
        }
    }
    outChannels = channels;
    outSr = static_cast<int>(std::round(sr));
    return true;
}

std::vector<float> resampleBuffer(const std::vector<float>& in, int inSr, int outSr) {
    if (in.empty() || inSr <= 0 || outSr <= 0) return {};
    if (inSr == outSr) return in;
    double ratio = static_cast<double>(inSr) / static_cast<double>(outSr);
    size_t outLen = std::max<size_t>(1, static_cast<size_t>(std::round(in.size() / ratio)));
    std::vector<float> out(outLen, 0.f);

    // Simple 1-pole pre-anti-alias when downsampling
    std::vector<float> src = in;
    if (outSr < inSr) {
        float alpha = std::clamp(0.42f * static_cast<float>(outSr) / static_cast<float>(inSr), 0.05f, 0.9f);
        float z = 0.f;
        for (float& s : src) { z += alpha * (s - z); s = z; }
    }
    for (size_t i = 0; i < outLen; ++i) {
        double p = i * ratio;
        size_t i0 = static_cast<size_t>(p);
        size_t i1 = std::min(i0 + 1, src.size() - 1);
        float frac = static_cast<float>(p - i0);
        out[i] = src[i0] + frac * (src[i1] - src[i0]);
    }
    return out;
}

bool decodeAnyAudio(const std::string& path, std::vector<float>& rawL, std::vector<float>& rawR,
                    int& outChannels, int& outSr, double maxSeconds) {
    rawL.clear();
    rawR.clear();
    outChannels = 0;
    outSr = 44100;

    if (decodeAiffFile(path, rawL, rawR, outChannels, outSr, maxSeconds)) {
        return !rawL.empty();
    }

    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder dec{};
#ifdef _WIN32
    std::wstring wpath = utf8PathToWide(path);
    if (ma_decoder_init_file_w(wpath.c_str(), &cfg, &dec) != MA_SUCCESS) {
        return false;
    }
#else
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) {
        return false;
    }
#endif
    int channels = static_cast<int>(dec.outputChannels);
    int srcSr = static_cast<int>(dec.outputSampleRate);
    size_t maxFrames = (maxSeconds > 0.0 && srcSr > 0)
                           ? static_cast<size_t>(std::ceil(maxSeconds * static_cast<double>(srcSr)))
                           : SIZE_MAX;

    std::vector<float> chunk(4096 * std::max(1, channels));
    ma_uint64 framesRead = 0;
    while (rawL.size() < maxFrames &&
           ma_decoder_read_pcm_frames(&dec, chunk.data(), 4096, &framesRead) == MA_SUCCESS &&
           framesRead > 0) {
        size_t take = static_cast<size_t>(framesRead);
        if (rawL.size() + take > maxFrames) take = maxFrames - rawL.size();
        size_t oldSz = rawL.size();
        rawL.resize(oldSz + take);
        if (channels >= 2) rawR.resize(oldSz + take);
        for (size_t i = 0; i < take; ++i) {
            rawL[oldSz + i] = chunk[i * channels];
            if (channels >= 2) rawR[oldSz + i] = chunk[i * channels + 1];
        }
    }
    ma_decoder_uninit(&dec);
    outChannels = channels;
    outSr = srcSr;
    return !rawL.empty();
}

} // namespace

float estimateBpmFromDuration(double seconds) {
    if (seconds <= 0.05) return 120.0f;
    // Assume 1, 2, or 4 measures in 4/4 time, fold BPM into 70..145 sweet spot
    double bpm = 240.0 / seconds; // 1 measure = 4 beats
    while (bpm < 70.0)  bpm *= 2.0;
    while (bpm > 145.0) bpm *= 0.5;
    return std::clamp(static_cast<float>(std::round(bpm)), 40.0f, 200.0f);
}

bool decodeAudioFileForPreview(const std::string& path,
                               std::vector<float>& outL,
                               std::vector<float>& outR,
                               int& outSampleRate,
                               int& outChannels,
                               double maxSeconds) {
    return decodeAnyAudio(path, outL, outR, outChannels, outSampleRate, maxSeconds);
}

bool loadAudioFileToSlot(const std::string& path, SampleSlot& outSlot,
                         SamplingGrade grade, bool forceMono) {
    std::vector<float> rawL, rawR;
    int channels = 0, srcSr = 44100;

    if (!decodeAnyAudio(path, rawL, rawR, channels, srcSr, 0.0)) {
        return false;
    }

    int dstSr = gradeSampleRate(grade);
    bool stereo = (!forceMono && channels >= 2 && rawR.size() == rawL.size());

    outSlot.clear();
    outSlot.grade = grade;
    outSlot.sampleRate = dstSr;
    outSlot.isStereo = stereo;

    if (!stereo && channels >= 2 && rawR.size() == rawL.size()) {
        for (size_t i = 0; i < rawL.size(); ++i) rawL[i] = 0.5f * (rawL[i] + rawR[i]);
    }
    outSlot.left = resampleBuffer(rawL, srcSr, dstSr);
    if (stereo) outSlot.right = resampleBuffer(rawR, srcSr, dstSr);

    outSlot.hasData = !outSlot.left.empty();
    outSlot.startFrame = 0;
    outSlot.endFrame = outSlot.totalFrames();
    outSlot.markActive = false;
    outSlot.level = 127;
    outSlot.gateMode = false; // Manual p. 36: Trigger playback selected automatically after sampling
    outSlot.loopMode = false;
    outSlot.reverseMode = false;
    outSlot.originalBpm = estimateBpmFromDuration(outSlot.durationSeconds());
    return outSlot.hasData;
}

bool exportSlotToWav(const std::string& path, const SampleSlot& slot, bool trimmedOnly) {
    if (!slot.hasData || slot.left.empty()) return false;
    int s0 = trimmedOnly ? std::clamp(slot.playStart(), 0, slot.totalFrames()) : 0;
    int s1 = trimmedOnly ? std::clamp(slot.playEnd(), s0, slot.totalFrames()) : slot.totalFrames();
    if (s1 <= s0) return false;

    std::vector<float> subL(slot.left.begin() + s0, slot.left.begin() + s1);
    std::vector<float> subR;
    if (slot.isStereo && slot.right.size() == slot.left.size()) {
        subR.assign(slot.right.begin() + s0, slot.right.begin() + s1);
    }
    auto outL = resampleBuffer(subL, slot.sampleRate, 44100);
    auto outR = slot.isStereo ? resampleBuffer(subR, slot.sampleRate, 44100) : std::vector<float>{};

    uint16_t ch = slot.isStereo ? 2 : 1;
    uint32_t frames = static_cast<uint32_t>(outL.size());
    uint32_t dataBytes = frames * ch * 2;
    uint32_t riffSize = 36 + dataBytes;

    std::ofstream f(toFsPath(path), std::ios::binary);
    if (!f) return false;
    auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };

    f.write("RIFF", 4); w32(riffSize); f.write("WAVE", 4);
    f.write("fmt ", 4); w32(16); w16(1); w16(ch); w32(44100);
    w32(44100 * ch * 2); w16(ch * 2); w16(16);
    f.write("data", 4); w32(dataBytes);

    for (uint32_t i = 0; i < frames; ++i) {
        int16_t l16 = static_cast<int16_t>(std::clamp(outL[i], -1.f, 1.f) * 32767.f);
        w16(static_cast<uint16_t>(l16));
        if (ch == 2) {
            int16_t r16 = static_cast<int16_t>(std::clamp(outR[i], -1.f, 1.f) * 32767.f);
            w16(static_cast<uint16_t>(r16));
        }
    }
    return f.good();
}

// ----------------- Authentic Synthesized Factory Bank A + Demo Pattern A1 -----------------
void populateFactoryBankA(std::array<SampleSlot, kTotalPads>& samples,
                          std::array<PatternSlot, kTotalPads>& patterns) {
    uint32_t rng = 0x303B0551u;
    auto randf = [&]() -> float {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (static_cast<float>(rng & 0x00FFFFFFu) / 8388608.f) - 1.f;
    };

    auto makeMonoSlot = [&](int padIdx, float sec, auto genFn, bool loop = false, float bpm = 92.0f) {
        SampleSlot& s = samples[padIdx];
        s.clear();
        int n = static_cast<int>(sec * kSampleRate);
        s.left.resize(n);
        for (int i = 0; i < n; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
            s.left[i] = std::clamp(genFn(i, t), -0.98f, 0.98f);
        }
        s.hasData = true;
        s.isStereo = false;
        s.grade = SamplingGrade::Standard;
        s.sampleRate = kSampleRate;
        s.startFrame = 0;
        s.endFrame = n;
        s.level = 127;
        s.loopMode = loop;
        s.gateMode = false;
        s.originalBpm = bpm;
    };

    // Pad A1: Punchy SP-303 Boom-Bap Kick
    float kickPhase = 0.f;
    makeMonoSlot(0, 0.38f, [&](int, float t) {
        float f = 48.f + 165.f * std::exp(-t * 36.f);
        kickPhase += kTwoPi * f / kSampleRate;
        float body = std::sin(kickPhase) * std::exp(-t * 7.8f);
        float click = std::sin(kTwoPi * 1800.f * t) * std::exp(-t * 220.f) * 0.45f;
        return std::tanh((body * 1.45f + click) * 1.3f) * 0.92f;
    });

    // Pad A2: Crisp Rimshot / Side-Stick (matching manual p. 57 rhythm map!)
    makeMonoSlot(1, 0.14f, [&](int, float t) {
        float tone = (std::sin(kTwoPi * 440.f * t) * 0.6f + std::sin(kTwoPi * 1680.f * t) * 0.5f) * std::exp(-t * 65.f);
        float snap = randf() * std::exp(-t * 140.f) * 0.55f;
        return std::tanh((tone + snap) * 1.8f) * 0.85f;
    });

    // Pad A3: Dusty Vinyl Snare (layered woody body + crispy snare wire noise)
    float snLp = 0.f, snHp = 0.f;
    makeMonoSlot(2, 0.30f, [&](int, float t) {
        float body = std::sin(kTwoPi * (195.f + 60.f * std::exp(-t * 45.f)) * t) * std::exp(-t * 16.f);
        float w = randf();
        snLp += 0.35f * (w - snLp);
        float wire = (w - snLp * 0.6f) * std::exp(-t * 13.5f);
        snHp += 0.12f * (wire - snHp);
        return std::tanh((body * 0.85f + (wire - snHp * 0.4f) * 1.05f) * 1.4f) * 0.90f;
    });

    // Pad A4: Analog Hand Clap (3 staggered micro-bursts + reverb tail)
    makeMonoSlot(3, 0.28f, [&](int, float t) {
        float env = 0.f;
        if (t < 0.032f) {
            float burst = std::fmod(t, 0.011f);
            env = std::exp(-burst * 280.f);
        } else {
            env = std::exp(-(t - 0.032f) * 16.f) * 0.9f;
        }
        return std::tanh(randf() * env * 1.5f) * 0.78f;
    });

    // Pad A5: Warm Dusty Rhodes Minor-9th Chord Chop (1 bar @ 92 BPM stereo!)
    {
        SampleSlot& s = samples[4];
        s.clear();
        float barSec = 240.0f / 92.0f; // 2.6087 s
        int n = static_cast<int>(barSec * kSampleRate);
        s.left.resize(n);
        s.right.resize(n);
        // Fmin9: F3(174.61), Ab3(207.65), C4(261.63), Eb4(311.13), G4(392.00)
        const float freqs[5] = {174.61f, 207.65f, 261.63f, 311.13f, 392.00f};
        for (int i = 0; i < n; ++i) {
            float t = static_cast<float>(i) / kSampleRate;
            float env = (1.f - std::exp(-t * 110.f)) * std::exp(-t * 1.05f);
            // Smooth fade-out on last 20ms for seamless loop
            if (i > n - 882) env *= static_cast<float>(n - i) / 882.f;
            float tremL = 0.85f + 0.15f * std::sin(kTwoPi * 3.1f * t);
            float tremR = 0.85f + 0.15f * std::cos(kTwoPi * 3.1f * t);
            float sum = 0.f;
            for (int k = 0; k < 5; ++k) {
                float f = freqs[k] * (1.f + 0.0012f * std::sin(kTwoPi * 0.55f * t + k));
                float tine = std::sin(kTwoPi * f * 3.0f * t) * std::exp(-t * 14.f) * 0.18f;
                sum += (std::sin(kTwoPi * f * t) + 0.25f * std::sin(kTwoPi * f * 2.f * t) + tine);
            }
            float dusty = randf() * 0.006f;
            s.left[i]  = std::tanh(sum * 0.20f * env * tremL + dusty);
            s.right[i] = std::tanh(sum * 0.20f * env * tremR + dusty);
        }
        s.hasData = true; s.isStereo = true; s.grade = SamplingGrade::Standard;
        s.sampleRate = kSampleRate; s.startFrame = 0; s.endFrame = n;
        s.level = 112; s.loopMode = true; s.gateMode = false; s.originalBpm = 92.0f;
    }

    // Pad A6: Deep Warm Sub / Funk Bass Hit (F1 = 43.65 Hz + octave warmth)
    makeMonoSlot(5, 0.55f, [&](int, float t) {
        float env = (1.f - std::exp(-t * 180.f)) * std::exp(-t * 4.2f);
        float f = 43.65f;
        float s = std::sin(kTwoPi * f * t) * 0.85f + std::sin(kTwoPi * f * 2.f * t) * 0.42f * std::exp(-t * 7.f)
                + std::sin(kTwoPi * f * 3.f * t) * 0.18f * std::exp(-t * 12.f);
        return std::tanh(s * env * 1.4f) * 0.90f;
    });

    // Pad A7: Crisp Sizzling Closed Hi-Hat
    float hhPrev = 0.f;
    makeMonoSlot(6, 0.12f, [&](int, float t) {
        float w = randf();
        // Metallic 6-osc FM shimmer + high-passed noise
        float metal = std::sin(kTwoPi * 3420.f * t) * std::sin(kTwoPi * 5180.f * t)
                    + std::sin(kTwoPi * 7620.f * t) * 0.6f;
        float hp = w - hhPrev; hhPrev = w;
        float env = std::exp(-t * 48.f);
        return std::tanh((hp * 0.7f + metal * 0.35f) * env * 1.5f) * 0.68f;
    });

    // Pad A8: Vintage Rhodes Bb13 Turnaround Chord Stab
    {
        SampleSlot& s = samples[7];
        s.clear();
        float dur = 0.85f;
        int n = static_cast<int>(dur * kSampleRate);
        s.left.resize(n);
        s.right.resize(n);
        const float freqs[4] = {116.54f, 174.61f, 207.65f, 293.66f}; // Bb2, F3, Ab3, D4
        for (int i = 0; i < n; ++i) {
            float t = static_cast<float>(i) / kSampleRate;
            float env = (1.f - std::exp(-t * 140.f)) * std::exp(-t * 3.1f);
            float sum = 0.f;
            for (int k = 0; k < 4; ++k) {
                sum += std::sin(kTwoPi * freqs[k] * t) + 0.30f * std::sin(kTwoPi * freqs[k] * 2.f * t) * std::exp(-t * 6.f);
            }
            s.left[i]  = std::tanh(sum * 0.28f * env);
            s.right[i] = std::tanh(sum * 0.28f * env * 0.94f);
        }
        s.hasData = true; s.isStereo = true; s.grade = SamplingGrade::Standard;
        s.sampleRate = kSampleRate; s.startFrame = 0; s.endFrame = n;
        s.level = 115; s.loopMode = false; s.gateMode = false; s.originalBpm = 92.0f;
    }

    // Factory Demo Pattern on Pattern Bank A, Pad 1 (2-bar classic SP-303 boom-bap groove!)
    PatternSlot& p = patterns[0];
    p.clear();
    p.hasData = true;
    p.lengthMeasures = 2; // 768 ticks (96 PPQN * 8 beats)
    auto addHit = [&](int tick, uint8_t pad, uint8_t vel = 127) {
        p.events.push_back(PatternEvent{tick, pad, true, vel});
    };
    // Rhodes chord chop on bar 1 beat 1 (loop off in pattern? no, trigger A5 at 0, turnaround A8 on bar 2 beat 4)
    addHit(0, 4, 110);   // Rhodes Fmin9 on bar 1 beat 1 (also stops on next trigger if looped)
    addHit(384, 4, 110); // Stop/retrigger cleanly or let's make A5 one-shot for clean demo pattern!
    samples[4].loopMode = false; // One-shot 1-bar chord fits pattern cleanly!
    addHit(672, 7, 115); // Bb13 turnaround stab at bar 2 beat 4

    // Kick (Pad 0), Snare (Pad 2), Rim (Pad 1), Bass (Pad 5), Hi-Hat (Pad 6)
    for (int bar = 0; bar < 2; ++bar) {
        int b = bar * 384;
        // Boom-bap swung hi-hats on every 8th note
        for (int s = 0; s < 8; ++s) {
            int swing = (s % 2 == 1) ? 8 : 0; // classic SP-303 dusty swing
            addHit(b + s * 48 + swing, 6, (s % 2 == 0) ? 115 : 82);
        }
        // Kick pattern
        addHit(b + 0,   0, 127);
        addHit(b + 0,   5, 118); // Bass on 1
        addHit(b + 168, 0, 115);
        addHit(b + 240, 0, 127);
        addHit(b + 240, 5, 110); // Bass on 3.5
        if (bar == 1) addHit(b + 336, 0, 110);
        // Snare on 2 & 4
        addHit(b + 96,  2, 125);
        addHit(b + 288, 2, 127);
        // Ghost rimshot
        addHit(b + 216, 1, 88);
    }
    std::sort(p.events.begin(), p.events.end(), [](const PatternEvent& a, const PatternEvent& b) {
        return a.tick < b.tick;
    });
}

} // namespace mr303
