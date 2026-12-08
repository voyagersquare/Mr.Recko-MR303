#include "dsp/sp303_effects.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mr303::dsp {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kFs = static_cast<float>(kSampleRate);

inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

inline float softSat(float x) {
    // Smooth warm analog-style saturation
    return std::tanh(x);
}

// 13 SP-303 Delay note divisions (manual p. 24), expressed in beats (quarter notes = 1.0)
struct DelayDiv { const char* label; float beats; };
constexpr DelayDiv kDelayDivs[13] = {
    {"t32",  0.125f},       // thirty-second
    {"t16",  0.25f},        // sixteenth
    {"t16.", 0.375f},       // dotted sixteenth
    {"t8.3", 1.0f / 3.0f},  // eighth triplet
    {"t8",   0.5f},         // eighth
    {"t8.",  0.75f},        // dotted eighth
    {"t4.3", 2.0f / 3.0f},  // quarter triplet
    {"t4",   1.0f},         // quarter
    {"t4.",  1.5f},         // dotted quarter
    {"t2.3", 4.0f / 3.0f},  // half triplet
    {"t2",   2.0f},         // half
    {"t2.",  3.0f},         // dotted half
    {"t1",   4.0f},         // whole note
};

int delayDivIndex(float val, float bpm) {
    // Max index whose duration <= 1450 ms (manual p. 24)
    int maxIdx = 0;
    float secPerBeat = 60.0f / clampf(bpm, 40.0f, 200.0f);
    for (int i = 0; i < 13; ++i) {
        if (kDelayDivs[i].beats * secPerBeat <= 1.455f) maxIdx = i;
    }
    int idx = static_cast<int>(std::floor(clampf(val, 0.f, 0.9999f) * (maxIdx + 1)));
    return std::clamp(idx, 0, maxIdx);
}

// Slicer 16 timing patterns (manual p. 26). P01..P12 have 16 steps; P13..P16 have 12 triplet steps.
struct SlicerPattern { int steps; uint16_t mask; };
constexpr SlicerPattern kSlicerPatterns[16] = {
    {16, 0b1100110011001100}, // P01
    {16, 0b1110111011101110}, // P02
    {16, 0b1000100010001000}, // P03
    {16, 0b1110101011101010}, // P04
    {16, 0b1010100010101000}, // P05
    {16, 0b1010101010101000}, // P06
    {16, 0b1100101011001010}, // P07
    {16, 0b1100011100011100}, // P08
    {16, 0b1100110011001000}, // P09
    {16, 0b1101100011000101}, // P10
    {16, 0b0100110110100101}, // P11
    {16, 0b0011010110000001}, // P12
    {12, 0b101101101101},     // P13 (triplets)
    {12, 0b110110110110},     // P14 (triplets)
    {12, 0b111110111000},     // P15 (triplets)
    {12, 0b111110111111},     // P16 (triplets)
};

// Chromatic Pitch Shifter semitone labels (-12..+12)
constexpr const char* kChromLabels[25] = {
    "-C ", "-b ", "-A.", "-A ", "-G.", "-G ", "-F.", "-F ", "-E ", "-d.", "-d ", "-C.",
    " 0 ",
    " C.", " d ", " d.", " E ", " F ", " F.", " G ", " G.", " A ", " A.", " b ", "CC "
};

} // namespace

// ----------------- Biquad -----------------
void Biquad::setLowpass(float fs, float fc, float q) {
    fc = clampf(fc, 20.f, fs * 0.47f);
    q = clampf(q, 0.3f, 20.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / (2.f * q);
    float a0 = 1.f + alpha;
    b0 = ((1.f - cw) * 0.5f) / a0;
    b1 = (1.f - cw) / a0;
    b2 = b0;
    a1 = (-2.f * cw) / a0;
    a2 = (1.f - alpha) / a0;
}

void Biquad::setHighpass(float fs, float fc, float q) {
    fc = clampf(fc, 20.f, fs * 0.47f);
    q = clampf(q, 0.3f, 20.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / (2.f * q);
    float a0 = 1.f + alpha;
    b0 = ((1.f + cw) * 0.5f) / a0;
    b1 = -(1.f + cw) / a0;
    b2 = b0;
    a1 = (-2.f * cw) / a0;
    a2 = (1.f - alpha) / a0;
}

void Biquad::setBandpass(float fs, float fc, float q) {
    fc = clampf(fc, 30.f, fs * 0.46f);
    q = clampf(q, 0.3f, 25.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / (2.f * q);
    float a0 = 1.f + alpha;
    b0 = alpha / a0;
    b1 = 0.f;
    b2 = -alpha / a0;
    a1 = (-2.f * cw) / a0;
    a2 = (1.f - alpha) / a0;
}

void Biquad::setPeaking(float fs, float fc, float q, float gainDb) {
    fc = clampf(fc, 30.f, fs * 0.46f);
    q = clampf(q, 0.3f, 15.f);
    float A = std::pow(10.f, gainDb / 40.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / (2.f * q);
    float a0 = 1.f + alpha / A;
    b0 = (1.f + alpha * A) / a0;
    b1 = (-2.f * cw) / a0;
    b2 = (1.f - alpha * A) / a0;
    a1 = (-2.f * cw) / a0;
    a2 = (1.f - alpha / A) / a0;
}

void Biquad::setLowShelf(float fs, float fc, float gainDb) {
    fc = clampf(fc, 30.f, fs * 0.45f);
    float A = std::pow(10.f, gainDb / 40.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float sqA = std::sqrt(A);
    float alpha = sw * 0.5f * std::sqrt(2.f);
    float a0 = (A + 1.f) + (A - 1.f) * cw + 2.f * sqA * alpha;
    b0 = (A * ((A + 1.f) - (A - 1.f) * cw + 2.f * sqA * alpha)) / a0;
    b1 = (2.f * A * ((A - 1.f) - (A + 1.f) * cw)) / a0;
    b2 = (A * ((A + 1.f) - (A - 1.f) * cw - 2.f * sqA * alpha)) / a0;
    a1 = (-2.f * ((A - 1.f) + (A + 1.f) * cw)) / a0;
    a2 = ((A + 1.f) + (A - 1.f) * cw - 2.f * sqA * alpha) / a0;
}

void Biquad::setHighShelf(float fs, float fc, float gainDb) {
    fc = clampf(fc, 30.f, fs * 0.45f);
    float A = std::pow(10.f, gainDb / 40.f);
    float w0 = kTwoPi * fc / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float sqA = std::sqrt(A);
    float alpha = sw * 0.5f * std::sqrt(2.f);
    float a0 = (A + 1.f) - (A - 1.f) * cw + 2.f * sqA * alpha;
    b0 = (A * ((A + 1.f) + (A - 1.f) * cw + 2.f * sqA * alpha)) / a0;
    b1 = (-2.f * A * ((A - 1.f) + (A + 1.f) * cw)) / a0;
    b2 = (A * ((A + 1.f) + (A - 1.f) * cw - 2.f * sqA * alpha)) / a0;
    a1 = (2.f * ((A - 1.f) - (A + 1.f) * cw)) / a0;
    a2 = ((A + 1.f) - (A - 1.f) * cw - 2.f * sqA * alpha) / a0;
}

// ----------------- DelayLine -----------------
float DelayLine::readLinear(float delaySamples) const {
    int sz = static_cast<int>(buf.size());
    delaySamples = clampf(delaySamples, 1.f, static_cast<float>(sz - 2));
    float readPos = static_cast<float>(writePos) - delaySamples;
    while (readPos < 0.f) readPos += sz;
    int i0 = static_cast<int>(readPos) % sz;
    int i1 = (i0 + 1) % sz;
    float frac = readPos - std::floor(readPos);
    return buf[i0] + frac * (buf[i1] - buf[i0]);
}

float DelayLine::readCubic(float delaySamples) const {
    int sz = static_cast<int>(buf.size());
    delaySamples = clampf(delaySamples, 2.f, static_cast<float>(sz - 3));
    float readPos = static_cast<float>(writePos) - delaySamples;
    while (readPos < 0.f) readPos += sz;
    int i1 = static_cast<int>(readPos) % sz;
    int i0 = (i1 - 1 + sz) % sz;
    int i2 = (i1 + 1) % sz;
    int i3 = (i1 + 2) % sz;
    float f = readPos - std::floor(readPos);
    float y0 = buf[i0], y1 = buf[i1], y2 = buf[i2], y3 = buf[i3];
    float c0 = y1;
    float c1 = 0.5f * (y2 - y0);
    float c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
    float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + c0;
}

// ----------------- PitchShifterGrain -----------------
float PitchShifterGrain::process(float x, float ratio, float windowSamples) {
    dl.push(x);
    float step = (1.0f - ratio) / windowSamples;
    phase += step;
    while (phase >= 1.f) phase -= 1.f;
    while (phase < 0.f)  phase += 1.f;

    float p1 = phase;
    float p2 = phase + 0.5f;
    if (p2 >= 1.f) p2 -= 1.f;

    float d1 = 4.f + p1 * windowSamples;
    float d2 = 4.f + p2 * windowSamples;

    float w1 = 0.5f - 0.5f * std::cos(kTwoPi * p1);
    float w2 = 0.5f - 0.5f * std::cos(kTwoPi * p2);

    return dl.readLinear(d1) * w1 + dl.readLinear(d2) * w2;
}

// ----------------- SP303EffectsProcessor -----------------
SP303EffectsProcessor::SP303EffectsProcessor() {
    setSampleRate(static_cast<float>(kSampleRate));
}

void SP303EffectsProcessor::setSampleRate(float sr) {
    sr = clampf(sr, 8000.f, 192000.f);
    fs_ = sr;
    const float srScale = fs_ / 44100.f;

    // Allocate delay buffers sized for current host sample rate
    delayL_.init(std::max(1024, static_cast<int>(std::ceil(fs_ * 1.65f)))); // > 1450 ms
    delayR_.init(std::max(1024, static_cast<int>(std::ceil(fs_ * 1.65f))));
    const int modSz = std::max(2048, static_cast<int>(std::ceil(2048.f * srScale)));
    vinylDlL_.init(modSz);
    vinylDlR_.init(modSz);
    modDlL_.init(modSz);
    modDlR_.init(modSz);
    slicerFlangeL_.init(std::max(1024, static_cast<int>(std::ceil(1024.f * srScale))));
    slicerFlangeR_.init(std::max(1024, static_cast<int>(std::ceil(1024.f * srScale))));

    const int pitchSz = std::max(4096, static_cast<int>(std::ceil(4096.f * srScale)));
    pitchL_.init(pitchSz); pitchR_.init(pitchSz);
    chromL1_.init(pitchSz); chromR1_.init(pitchSz);
    chromL2_.init(pitchSz); chromR2_.init(pitchSz);
    vtPitchL_.init(pitchSz); vtPitchR_.init(pitchSz);

    // Classic Freeverb stereo comb/allpass lengths scaled to host sample rate
    static constexpr int combLens[kNumCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int apLens[kNumAllpass] = {556, 441, 341, 225};
    const int stereoSpread = std::max(8, static_cast<int>(std::round(23.f * srScale)));
    for (int i = 0; i < kNumCombs; ++i) {
        int len = std::max(64, static_cast<int>(std::round(combLens[i] * srScale)));
        combBufL_[i].assign(len, 0.f);
        combBufR_[i].assign(len + stereoSpread, 0.f);
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        int len = std::max(32, static_cast<int>(std::round(apLens[i] * srScale)));
        apBufL_[i].assign(len, 0.f);
        apBufR_[i].assign(len + stereoSpread, 0.f);
    }

    // Initialize fixed crossover filters for Isolator (Linkwitz-Riley 4th-order at 300 Hz & 3200 Hz)
    auto setupLR = [this](Biquad& a, Biquad& b, float fc, bool hp) {
        if (hp) { a.setHighpass(fs_, fc, 0.7071f); b.setHighpass(fs_, fc, 0.7071f); }
        else    { a.setLowpass(fs_, fc, 0.7071f);  b.setLowpass(fs_, fc, 0.7071f); }
    };
    setupLR(isoLow1L_,   isoLow2L_,   300.f,  false);
    setupLR(isoLow1R_,   isoLow2R_,   300.f,  false);
    setupLR(isoMidHp1L_, isoMidHp2L_, 300.f,  true);
    setupLR(isoMidHp1R_, isoMidHp2R_, 300.f,  true);
    setupLR(isoMidLp1L_, isoMidLp2L_, 3200.f, false);
    setupLR(isoMidLp1R_, isoMidLp2R_, 3200.f, false);
    setupLR(isoHigh1L_,  isoHigh2L_,  3200.f, true);
    setupLR(isoHigh1R_,  isoHigh2R_,  3200.f, true);

    // Vinyl warm filters
    vinylWarmLpL_.setLowpass(fs_, 12800.f, 0.68f);
    vinylWarmLpR_.setLowpass(fs_, 12800.f, 0.68f);
    vinylSubHpL_.setHighpass(fs_, 38.f, 0.707f);
    vinylSubHpR_.setHighpass(fs_, 38.f, 0.707f);
    vinylNoiseBp_.setBandpass(fs_, 3200.f, 0.65f);

    // Tape echo warmth
    tapeLpL_.setLowpass(fs_, 3600.f, 0.707f);
    tapeLpR_.setLowpass(fs_, 3600.f, 0.707f);
    tapeHpL_.setHighpass(fs_, 140.f, 0.707f);
    tapeHpR_.setHighpass(fs_, 140.f, 0.707f);

    // Octave lowpass smoothers
    octSubLp1_.setLowpass(fs_, 240.f, 0.8f);
    octSubLp2_.setLowpass(fs_, 140.f, 0.8f);

    // Dist pre-HP
    distPreHpL_.setHighpass(fs_, 90.f, 0.707f);
    distPreHpR_.setHighpass(fs_, 90.f, 0.707f);

    tapeDelaySmooth_ = fs_ * 0.20f;
    reset();
}

void SP303EffectsProcessor::reset() {
    for (int i = 0; i < 4; ++i) ladderL_[i] = ladderR_[i] = 0.f;
    pitchL_.clear(); pitchR_.clear();
    chromL1_.clear(); chromR1_.clear(); chromL2_.clear(); chromR2_.clear();
    vtPitchL_.clear(); vtPitchR_.clear();
    pitchFbL_ = pitchFbR_ = 0.f;
    delayL_.clear(); delayR_.clear();
    vinylDlL_.clear(); vinylDlR_.clear();
    modDlL_.clear(); modDlR_.clear();
    slicerFlangeL_.clear(); slicerFlangeR_.clear();
    vinylEnv_ = 0.f; vinylGainSmooth_ = 1.f;
    compEnv_ = 0.f; compGain_ = 1.f;
    wahEnv_ = 0.f; octEnv_ = 0.f; octLpTrack_ = 0.f;
    for (int i = 0; i < kNumCombs; ++i) {
        std::fill(combBufL_[i].begin(), combBufL_[i].end(), 0.f);
        std::fill(combBufR_[i].begin(), combBufR_[i].end(), 0.f);
        combIdxL_[i] = combIdxR_[i] = 0;
        combLpL_[i] = combLpR_[i] = 0.f;
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        std::fill(apBufL_[i].begin(), apBufL_[i].end(), 0.f);
        std::fill(apBufR_[i].begin(), apBufR_[i].end(), 0.f);
        apIdxL_[i] = apIdxR_[i] = 0;
    }
    for (int i = 0; i < 6; ++i) phaserApL_[i] = phaserApR_[i] = 0.f;
    phaserFbL_ = phaserFbR_ = 0.f;
    slicerPhase_ = 0.f; slicerEnvSmooth_ = 1.f;
    lofiHoldL_ = lofiHoldR_ = 0.f; lofiCounter_ = 0.f;
}

void SP303EffectsProcessor::setEffect(EffectType type) {
    if (effect_ != type) {
        effect_ = type;
        reset();
    }
}

void SP303EffectsProcessor::setKnobs(float c1, float c2, float c3) {
    targetC1_ = clampf(c1, 0.f, 1.f);
    targetC2_ = clampf(c2, 0.f, 1.f);
    targetC3_ = clampf(c3, 0.f, 1.f);
}

void SP303EffectsProcessor::setSyncBpm(float bpm) {
    syncBpm_ = clampf(bpm, 40.f, 200.f);
}

float SP303EffectsProcessor::nextWhite() {
    uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x;
    return (static_cast<float>(x & 0x00FFFFFFu) / 8388608.0f) - 1.0f;
}

void SP303EffectsProcessor::process(float& l, float& r) {
    // Smooth knob zipper prevention
    constexpr float kSmooth = 0.0025f;
    c1_ += (targetC1_ - c1_) * kSmooth;
    c2_ += (targetC2_ - c2_) * kSmooth;
    c3_ += (targetC3_ - c3_) * kSmooth;

    switch (effect_) {
        case EffectType::None: return;
        case EffectType::FilterDrive:      procFilterDrive(l, r); break;
        case EffectType::Pitch:            procPitch(l, r); break;
        case EffectType::Delay:            procDelay(l, r); break;
        case EffectType::VinylSim:         procVinylSim(l, r); break;
        case EffectType::Isolator:         procIsolator(l, r); break;
        case EffectType::Mfx1_Reverb:      procReverb(l, r); break;
        case EffectType::Mfx2_TapeEcho:    procTapeEcho(l, r); break;
        case EffectType::Mfx3_Chorus:      procChorus(l, r); break;
        case EffectType::Mfx4_Flanger:     procFlanger(l, r); break;
        case EffectType::Mfx5_Phaser:      procPhaser(l, r); break;
        case EffectType::Mfx6_TremoloPan:  procTremoloPan(l, r); break;
        case EffectType::Mfx7_Distortion:  procDirt(l, r, 0); break;
        case EffectType::Mfx8_Overdrive:   procDirt(l, r, 1); break;
        case EffectType::Mfx9_Fuzz:        procDirt(l, r, 2); break;
        case EffectType::Mfx10_Wah:        procWah(l, r); break;
        case EffectType::Mfx11_Octave:     procOctave(l, r); break;
        case EffectType::Mfx12_Comp:       procComp(l, r); break;
        case EffectType::Mfx13_Equalizer:  procEqualizer(l, r); break;
        case EffectType::Mfx14_LoFi:       procLoFi(l, r); break;
        case EffectType::Mfx15_NoiseGen:   procNoiseGen(l, r); break;
        case EffectType::Mfx16_RadioTuning:procRadioTuning(l, r); break;
        case EffectType::Mfx17_Slicer:     procSlicer(l, r); break;
        case EffectType::Mfx18_RingMod:    procRingMod(l, r); break;
        case EffectType::Mfx19_ChromaticPS:procChromaticPS(l, r); break;
        case EffectType::Mfx20_VoiceTrans: procVoiceTrans(l, r); break;
        case EffectType::Mfx21_CenterCancel:procCenterCancel(l, r); break;
    }
}

// 1. FILTER + DRIVE (4-pole ZDF resonant LPF + warm asymmetric drive)
void SP303EffectsProcessor::procFilterDrive(float& l, float& r) {
    float fc = 65.f * std::pow(260.f, c1_); // 65 Hz .. 16.9 kHz
    float g = std::tan(kPi * clampf(fc, 40.f, 17500.f) / fs_);
    float G = g / (1.f + g);
    float res = c2_ * 3.75f; // up to self-oscillation edge
    float driveGain = 1.0f + c3_ * c3_ * 14.0f;
    float outComp = 1.0f / (1.0f + c3_ * 0.55f);

    auto runLadder = [&](float x, float s[4]) {
        float driven = softSat(x * driveGain + 0.08f * c3_ * x * x);
        float G4 = G * G * G * G;
        float S = G*G*G * s[0] + G*G * s[1] + G * s[2] + s[3];
        float u = (driven - res * S) / (1.f + res * G4);
        u = clampf(u, -2.5f, 2.5f);
        for (int i = 0; i < 4; ++i) {
            float v = (u - s[i]) * G;
            float y = v + s[i];
            s[i] = y + v;
            u = y;
        }
        return softSat(u * (1.f + c3_ * 0.8f)) * outComp;
    };
    l = runLadder(l, ladderL_);
    r = runLadder(r, ladderR_);
}

// 2. PITCH (±2 octaves, feedback, dry/wet balance)
void SP303EffectsProcessor::procPitch(float& l, float& r) {
    float semis = (c1_ - 0.5f) * 48.0f; // -24 .. +24 semitones
    float ratio = std::pow(2.0f, semis / 12.0f);
    float fb = c2_ * 0.72f;
    float wet = c3_;
    float dry = 1.0f - wet;

    float wl = pitchL_.process(l + pitchFbL_ * fb, ratio, 1764.f);
    float wr = pitchR_.process(r + pitchFbR_ * fb, ratio, 1764.f);
    pitchFbL_ = clampf(wl, -1.5f, 1.5f);
    pitchFbR_ = clampf(wr, -1.5f, 1.5f);

    l = l * dry + wl * wet;
    r = r * dry + wr * wet;
}

// 3. DELAY (tempo-synced 13 note divisions, max 1450 ms, feedback, E.LEVEL)
void SP303EffectsProcessor::procDelay(float& l, float& r) {
    int idx = delayDivIndex(c1_, syncBpm_);
    float secPerBeat = 60.0f / syncBpm_;
    float delaySec = clampf(kDelayDivs[idx].beats * secPerBeat, 0.01f, 1.450f);
    float delaySamples = delaySec * fs_;

    float dl = delayL_.readLinear(delaySamples);
    float dr = delayR_.readLinear(delaySamples);

    float fb = c2_ * 0.88f;
    delayL_.push(clampf(l + dl * fb, -2.0f, 2.0f));
    delayR_.push(clampf(r + dr * fb, -2.0f, 2.0f));

    float wet = c3_ * 1.15f;
    l += dl * wet;
    r += dr * wet;
}

// 4. VINYL SIM — THE LEGENDARY BOSS SP-303 VINYL SIMULATOR!
// CTRL 1 = COMPRESSOR (CMP), CTRL 2 = NOISE LEVEL (noS), CTRL 3 = WOW FLUTTER (FLu)
void SP303EffectsProcessor::procVinylSim(float& l, float& r) {
    // Stage 1: Iconic SP-303 Vinyl Sim bus compressor!
    // Fast-ish 6 ms attack lets initial kick snap slightly, long ~420 ms release creates
    // the famous breathing/pumping "glue" that pulls up tails & quiet groove parts!
    float compAmt = c1_;
    if (compAmt > 0.005f) {
        float peak = std::max(std::fabs(l), std::fabs(r));
        float att = std::exp(-1.0f / (0.006f * fs_));
        float rel = std::exp(-1.0f / (0.420f * fs_));
        if (peak > vinylEnv_) vinylEnv_ = att * vinylEnv_ + (1.f - att) * peak;
        else                  vinylEnv_ = rel * vinylEnv_ + (1.f - rel) * peak;

        // Threshold drops steeply as CMP increases (0 dB down to -28 dB), ratio up to 10:1
        float threshDb = -2.0f - compAmt * 26.0f;
        float ratio = 1.5f + compAmt * 8.5f;
        float envDb = 20.0f * std::log10(vinylEnv_ + 1e-5f);

        float grDb = 0.f;
        if (envDb > threshDb) {
            // Soft 4dB knee
            float over = envDb - threshDb;
            grDb = -(over * (1.0f - 1.0f / ratio));
        }
        // Signature SP-303 generous makeup gain + warm saturation push
        float makeupDb = compAmt * 14.5f;
        float targetGain = std::pow(10.0f, (grDb + makeupDb) / 20.0f);
        vinylGainSmooth_ += (targetGain - vinylGainSmooth_) * 0.015f;

        l = softSat(l * vinylGainSmooth_ * 0.85f) * 1.10f;
        r = softSat(r * vinylGainSmooth_ * 0.85f) * 1.10f;
    }

    // Stage 2: Subtle analog record tonal coloration (gentle top rolloff & sub cleanup)
    l = vinylWarmLpL_.process(vinylSubHpL_.process(l));
    r = vinylWarmLpR_.process(vinylSubHpR_.process(r));

    // Stage 3: Dual-LFO Turntable Wow (33.3 RPM = 0.555 Hz) + Flutter (6.8 & 11.2 Hz)
    vinylDlL_.push(l);
    vinylDlR_.push(r);
    if (c3_ > 0.005f) {
        vinylWowPhase_   += kTwoPi * 0.555f / fs_;
        vinylFlutPhase1_ += kTwoPi * 6.80f  / fs_;
        vinylFlutPhase2_ += kTwoPi * 11.25f / fs_;
        if (vinylWowPhase_   >= kTwoPi) vinylWowPhase_   -= kTwoPi;
        if (vinylFlutPhase1_ >= kTwoPi) vinylFlutPhase1_ -= kTwoPi;
        if (vinylFlutPhase2_ >= kTwoPi) vinylFlutPhase2_ -= kTwoPi;

        float mod = 0.72f * std::sin(vinylWowPhase_)
                  + 0.20f * std::sin(vinylFlutPhase1_)
                  + 0.08f * std::sin(vinylFlutPhase2_);
        float depthSamples = (c3_ * c3_) * 185.0f; // up to ~4.2 ms excursion
        float dly = 210.0f + mod * depthSamples;
        l = vinylDlL_.readCubic(dly);
        r = vinylDlR_.readCubic(dly + 1.5f * c3_); // tiny vinyl stereo cartridge drift
    }

    // Stage 4: Analog vinyl surface hiss + dust crackle + occasional pops (CTRL 2 = noS)
    if (c2_ > 0.005f) {
        float w = nextWhite();
        // Paul Kellet fast pink noise filter
        pinkB0_ = 0.99765f * pinkB0_ + w * 0.0990460f;
        pinkB1_ = 0.96300f * pinkB1_ + w * 0.2965164f;
        pinkB2_ = 0.57000f * pinkB2_ + w * 1.0526913f;
        float pink = (pinkB0_ + pinkB1_ + pinkB2_ + w * 0.1848f) * 0.08f;
        float hiss = vinylNoiseBp_.process(pink);

        // Stochastic micro-crackles & occasional vinyl pops
        float rProb = (nextWhite() + 1.f) * 0.5f;
        if (rProb > 0.9988f - c2_ * 0.0012f) {
            crackleDecay_ = (nextWhite() > 0.f ? 1.f : -1.f) * (0.25f + 0.75f * std::fabs(nextWhite()));
        }
        if (rProb < 0.00018f * c2_) {
            popDecay_ = (nextWhite() > 0.f ? 1.f : -1.f) * 0.95f;
        }
        crackleDecay_ *= 0.84f;
        popDecay_ *= 0.965f;

        float noiseLvl = c2_ * c2_ * 0.34f;
        float crackle = (crackleDecay_ * 0.38f + popDecay_ * 0.22f) * c2_ * 0.28f;
        l += hiss * noiseLvl + crackle;
        r += hiss * noiseLvl * 0.94f + crackle * 0.90f;
    }
}

// 5. ISOLATOR (DJ 3-band full-kill to +12 dB boost)
void SP303EffectsProcessor::procIsolator(float& l, float& r) {
    auto bandGain = [](float v) {
        if (v <= 0.01f) return 0.0f; // Full kill!
        if (v < 0.5f) {
            float t = v * 2.0f;
            return t * t; // smooth kill curve to unity at 12 o'clock
        }
        // Unity to +12 dB boost (4.0x)
        float t = (v - 0.5f) * 2.0f;
        return 1.0f + t * 3.0f;
    };
    float gLo  = bandGain(c1_);
    float gMid = bandGain(c2_);
    float gHi  = bandGain(c3_);

    float loL  = isoLow2L_.process(isoLow1L_.process(l));
    float midL = isoMidLp2L_.process(isoMidLp1L_.process(isoMidHp2L_.process(isoMidHp1L_.process(l))));
    float hiL  = isoHigh2L_.process(isoHigh1L_.process(l));

    float loR  = isoLow2R_.process(isoLow1R_.process(r));
    float midR = isoMidLp2R_.process(isoMidLp1R_.process(isoMidHp2R_.process(isoMidHp1R_.process(r))));
    float hiR  = isoHigh2R_.process(isoHigh1R_.process(r));

    // Note LR4 mid inversion preserves flat phase sum
    l = softSat(loL * gLo - midL * gMid + hiL * gHi);
    r = softSat(loR * gLo - midR * gMid + hiR * gHi);
}

// MFX 1: REVERB
void SP303EffectsProcessor::procReverb(float& l, float& r) {
    float fb = 0.65f + c1_ * 0.32f;   // Reverb time
    float damp = 0.68f - c2_ * 0.58f; // Tone (darker left, brighter right)
    float wet = c3_ * 0.9f;
    float inMono = (l + r) * 0.14f;

    float outL = 0.f, outR = 0.f;
    for (int i = 0; i < kNumCombs; ++i) {
        float yL = combBufL_[i][combIdxL_[i]];
        combLpL_[i] = yL * (1.f - damp) + combLpL_[i] * damp;
        combBufL_[i][combIdxL_[i]] = inMono + combLpL_[i] * fb;
        if (++combIdxL_[i] >= static_cast<int>(combBufL_[i].size())) combIdxL_[i] = 0;
        outL += yL;

        float yR = combBufR_[i][combIdxR_[i]];
        combLpR_[i] = yR * (1.f - damp) + combLpR_[i] * damp;
        combBufR_[i][combIdxR_[i]] = inMono + combLpR_[i] * fb;
        if (++combIdxR_[i] >= static_cast<int>(combBufR_[i].size())) combIdxR_[i] = 0;
        outR += yR;
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        float bL = apBufL_[i][apIdxL_[i]];
        apBufL_[i][apIdxL_[i]] = outL + bL * 0.5f;
        outL = bL - outL;
        if (++apIdxL_[i] >= static_cast<int>(apBufL_[i].size())) apIdxL_[i] = 0;

        float bR = apBufR_[i][apIdxR_[i]];
        apBufR_[i][apIdxR_[i]] = outR + bR * 0.5f;
        outR = bR - outR;
        if (++apIdxR_[i] >= static_cast<int>(apBufR_[i].size())) apIdxR_[i] = 0;
    }
    l += outL * wet;
    r += outR * wet;
}

// MFX 2: TAPE ECHO (RE-201 inspired slewed tape speed + saturation + wow)
void SP303EffectsProcessor::procTapeEcho(float& l, float& r) {
    // Faster tape speed (higher CTRL 1) = shorter delay time!
    float targetDly = (0.065f + (1.0f - c1_) * 0.72f) * fs_;
    tapeDelaySmooth_ += (targetDly - tapeDelaySmooth_) * 0.0008f; // Authentic tape pitch-slew!

    tapeWowPhase_ += kTwoPi * 0.75f / fs_;
    if (tapeWowPhase_ >= kTwoPi) tapeWowPhase_ -= kTwoPi;
    float wow = std::sin(tapeWowPhase_) * 26.f;

    float dl = delayL_.readCubic(tapeDelaySmooth_ + wow);
    float dr = delayR_.readCubic(tapeDelaySmooth_ + wow + 18.f);

    float fb = c2_ * 1.06f; // Can gently self-oscillate at max INTENSITY!
    float fbl = softSat(tapeHpL_.process(tapeLpL_.process(l + dl * fb)));
    float fbr = softSat(tapeHpR_.process(tapeLpR_.process(r + dr * fb)));
    delayL_.push(fbl);
    delayR_.push(fbr);

    l += dl * c3_ * 1.1f;
    r += dr * c3_ * 1.1f;
}

// MFX 3: CHORUS
void SP303EffectsProcessor::procChorus(float& l, float& r) {
    float rateHz = 0.15f + c2_ * c2_ * 6.5f;
    lfoPhase_ += kTwoPi * rateHz / fs_;
    if (lfoPhase_ >= kTwoPi) lfoPhase_ -= kTwoPi;

    float depth = 10.f + c1_ * 180.f; // up to ~4.3 ms
    float dL = 320.f + std::sin(lfoPhase_) * depth;
    float dR = 320.f + std::cos(lfoPhase_) * depth; // quadrature stereo spread

    modDlL_.push(l);
    modDlR_.push(r);
    float wl = modDlL_.readCubic(dL);
    float wr = modDlR_.readCubic(dR);
    l += wl * c3_ * 0.85f;
    r += wr * c3_ * 0.85f;
}

// MFX 4: FLANGER (Manual mode when RATE == 0, exact manual p. 25!)
void SP303EffectsProcessor::procFlanger(float& l, float& r) {
    float dL, dR;
    if (c2_ <= 0.01f) {
        // Manual pitch mode via CTRL 1
        dL = dR = 14.f + c1_ * 380.f;
    } else {
        float rateHz = 0.08f + c2_ * c2_ * 5.0f;
        lfoPhase_ += kTwoPi * rateHz / fs_;
        if (lfoPhase_ >= kTwoPi) lfoPhase_ -= kTwoPi;
        float sL = 0.5f + 0.5f * std::sin(lfoPhase_);
        float sR = 0.5f + 0.5f * std::sin(lfoPhase_ + 0.9f);
        float maxD = 22.f + c1_ * 320.f;
        dL = 14.f + sL * maxD;
        dR = 14.f + sR * maxD;
    }
    float res = c3_ * 0.88f;
    float wl = modDlL_.readCubic(dL);
    float wr = modDlR_.readCubic(dR);
    modDlL_.push(softSat(l + wl * res));
    modDlR_.push(softSat(r + wr * res));
    l = l * 0.65f + wl * 0.65f;
    r = r * 0.65f + wr * 0.65f;
}

// MFX 5: PHASER (6-stage allpass, Manual mode when RATE == 0, exact manual p. 25!)
void SP303EffectsProcessor::procPhaser(float& l, float& r) {
    float sweepL, sweepR;
    if (c2_ <= 0.01f) {
        sweepL = sweepR = c1_;
    } else {
        float rateHz = 0.1f + c2_ * c2_ * 5.5f;
        lfoPhase_ += kTwoPi * rateHz / fs_;
        if (lfoPhase_ >= kTwoPi) lfoPhase_ -= kTwoPi;
        sweepL = 0.5f + 0.5f * c1_ * std::sin(lfoPhase_);
        sweepR = 0.5f + 0.5f * c1_ * std::sin(lfoPhase_ + 1.1f);
    }
    float fcL = 180.f * std::pow(22.f, sweepL);
    float fcR = 180.f * std::pow(22.f, sweepR);
    float aL = (1.f - std::tan(kPi * fcL / fs_)) / (1.f + std::tan(kPi * fcL / fs_));
    float aR = (1.f - std::tan(kPi * fcR / fs_)) / (1.f + std::tan(kPi * fcR / fs_));
    float res = c3_ * 0.82f;

    float yl = l + phaserFbL_ * res;
    float yr = r + phaserFbR_ * res;
    for (int i = 0; i < 6; ++i) {
        float tmpL = yl * (-aL) + phaserApL_[i];
        phaserApL_[i] = tmpL * aL + yl;
        yl = tmpL;

        float tmpR = yr * (-aR) + phaserApR_[i];
        phaserApR_[i] = tmpR * aR + yr;
        yr = tmpR;
    }
    phaserFbL_ = clampf(yl, -1.5f, 1.5f);
    phaserFbR_ = clampf(yr, -1.5f, 1.5f);
    l = l * 0.62f + yl * 0.62f;
    r = r * 0.62f + yr * 0.62f;
}

// MFX 6: TREMOLO / PAN (CTRL 3 left = tremolo, right = pan, exact manual p. 25!)
void SP303EffectsProcessor::procTremoloPan(float& l, float& r) {
    float rateHz = 0.4f + c2_ * c2_ * 14.0f;
    lfoPhase_ += kTwoPi * rateHz / fs_;
    if (lfoPhase_ >= kTwoPi) lfoPhase_ -= kTwoPi;

    bool isPan = (c3_ >= 0.5f);
    float shape = isPan ? (c3_ - 0.5f) * 2.f : c3_ * 2.f; // 0 = sine, 1 = square-ish
    float s = std::sin(lfoPhase_);
    float sq = (s >= 0.f ? 1.f : -1.f);
    float wave = s * (1.f - shape) + sq * shape; // [-1..1]

    if (!isPan) {
        float gain = 1.0f - c1_ * 0.5f * (1.0f - wave);
        l *= gain;
        r *= gain;
    } else {
        float pan = 0.5f + 0.5f * c1_ * wave; // [0..1]
        l *= std::cos(pan * kPi * 0.5f) * 1.35f;
        r *= std::sin(pan * kPi * 0.5f) * 1.35f;
    }
}

// MFX 7/8/9: DISTORTION (0), OVERDRIVE (1), FUZZ (2)
void SP303EffectsProcessor::procDirt(float& l, float& r, int mode) {
    float toneFc = 650.f * std::pow(18.f, c2_);
    distToneL_.setLowpass(fs_, toneFc, 0.72f);
    distToneR_.setLowpass(fs_, toneFc, 0.72f);

    float lvl = 0.15f + c3_ * 1.25f;
    auto shapeSample = [&](float x) {
        if (mode == 0) { // Distortion: hard aggressive clip
            float g = 2.0f + c1_ * 45.0f;
            float y = x * g;
            return clampf(y, -0.85f, 0.85f) * 0.85f + softSat(y * 0.4f) * 0.25f;
        } else if (mode == 1) { // Overdrive: asymmetric warm tube/diode
            float g = 1.5f + c1_ * 18.0f;
            float y = x * g;
            return (y > 0.f) ? std::tanh(y) : std::tanh(y * 0.78f) * 1.1f;
        } else { // Fuzz: octave-rich asymmetric gate/fold
            float g = 3.0f + c1_ * 60.0f;
            float y = x * g;
            float fz = std::tanh(y + 0.45f * std::fabs(y));
            return fz * 0.9f;
        }
    };
    l = distToneL_.process(shapeSample(distPreHpL_.process(l))) * lvl;
    r = distToneR_.process(shapeSample(distPreHpR_.process(r))) * lvl;
}

// MFX 10: WAH (SENS, FREQUENCY, RESONANCE)
void SP303EffectsProcessor::procWah(float& l, float& r) {
    float peak = std::max(std::fabs(l), std::fabs(r));
    float att = std::exp(-1.0f / (0.004f * fs_));
    float rel = std::exp(-1.0f / (0.120f * fs_));
    if (peak > wahEnv_) wahEnv_ = att * wahEnv_ + (1.f - att) * peak;
    else                wahEnv_ = rel * wahEnv_ + (1.f - rel) * peak;

    float baseFc = 220.f * std::pow(12.f, c2_);
    float envFc = baseFc * std::pow(1.0f + clampf(wahEnv_ * c1_ * 12.f, 0.f, 8.f), 1.15f);
    float q = 1.2f + c3_ * 8.5f;
    wahBpL_.setBandpass(fs_, clampf(envFc, 120.f, 6500.f), q);
    wahBpR_.setBandpass(fs_, clampf(envFc, 120.f, 6500.f), q);

    float wl = wahBpL_.process(l) * (1.8f + c3_ * 1.5f);
    float wr = wahBpR_.process(r) * (1.8f + c3_ * 1.5f);
    l = l * 0.25f + wl;
    r = r * 0.25f + wr;
}

// MFX 11: OCTAVE (-2OCT, -1OCT, DIRECT)
void SP303EffectsProcessor::procOctave(float& l, float& r) {
    float mono = 0.5f * (l + r);
    // Lowpass pitch tracker
    octLpTrack_ += (mono - octLpTrack_) * 0.045f;
    float env = std::fabs(mono);
    octEnv_ = (env > octEnv_) ? (octEnv_ * 0.96f + env * 0.04f) : (octEnv_ * 0.9985f + env * 0.0015f);

    if (octPrevSign_ <= 0.f && octLpTrack_ > 0.f) {
        octDiv1_ = -octDiv1_;
        if (++octCount_ >= 2) {
            octCount_ = 0;
            octDiv2_ = -octDiv2_;
        }
    }
    octPrevSign_ = octLpTrack_;

    float sub1 = octSubLp1_.process(static_cast<float>(octDiv1_) * octEnv_ * 1.6f);
    float sub2 = octSubLp2_.process(static_cast<float>(octDiv2_) * octEnv_ * 1.8f);

    float subMix = sub2 * c1_ + sub1 * c2_;
    l = l * c3_ + subMix;
    r = r * c3_ + subMix;
}

// MFX 12: COMP (SUSTAIN, ATTACK, LEVEL)
void SP303EffectsProcessor::procComp(float& l, float& r) {
    float peak = std::max(std::fabs(l), std::fabs(r));
    float attSec = 0.001f + (1.0f - c2_) * 0.045f;
    float relSec = 0.080f + c1_ * 0.350f;
    float att = std::exp(-1.0f / (attSec * fs_));
    float rel = std::exp(-1.0f / (relSec * fs_));
    if (peak > compEnv_) compEnv_ = att * compEnv_ + (1.f - att) * peak;
    else                 compEnv_ = rel * compEnv_ + (1.f - rel) * peak;

    float threshDb = -4.0f - c1_ * 26.0f;
    float ratio = 2.0f + c1_ * 8.0f;
    float envDb = 20.0f * std::log10(compEnv_ + 1e-5f);
    float grDb = (envDb > threshDb) ? -(envDb - threshDb) * (1.f - 1.f / ratio) : 0.f;
    float makeupDb = c1_ * 12.0f;
    float g = std::pow(10.0f, (grDb + makeupDb) / 20.0f);
    compGain_ += (g - compGain_) * 0.02f;

    float outLvl = 0.2f + c3_ * 1.3f;
    l = softSat(l * compGain_ * outLvl);
    r = softSat(r * compGain_ * outLvl);
}

// MFX 13: EQUALIZER (LOW, MID, HIGH ±15 dB)
void SP303EffectsProcessor::procEqualizer(float& l, float& r) {
    float loDb  = (c1_ - 0.5f) * 30.0f;
    float midDb = (c2_ - 0.5f) * 30.0f;
    float hiDb  = (c3_ - 0.5f) * 30.0f;

    eqLowL_.setLowShelf(fs_, 180.f, loDb);
    eqLowR_.setLowShelf(fs_, 180.f, loDb);
    eqMidL_.setPeaking(fs_, 1100.f, 0.9f, midDb);
    eqMidR_.setPeaking(fs_, 1100.f, 0.9f, midDb);
    eqHighL_.setHighShelf(fs_, 4800.f, hiDb);
    eqHighR_.setHighShelf(fs_, 4800.f, hiDb);

    l = eqHighL_.process(eqMidL_.process(eqLowL_.process(l)));
    r = eqHighR_.process(eqMidR_.process(eqLowR_.process(r)));
}

// MFX 14: LO-FI (SAMPLE RATE, BIT, FILTER)
void SP303EffectsProcessor::procLoFi(float& l, float& r) {
    // CTRL 1: higher value = lower sample rate / more decimation
    float holdLen = 1.0f + c1_ * c1_ * 28.0f;
    lofiCounter_ += 1.0f;
    if (lofiCounter_ >= holdLen) {
        lofiCounter_ -= holdLen;
        lofiHoldL_ = l;
        lofiHoldR_ = r;
    }
    // CTRL 2: bit depth reduction (16-bit down to 2-bit)
    float bits = 16.0f - c2_ * 13.5f;
    float levels = std::pow(2.0f, bits - 1.0f);
    float ql = std::round(lofiHoldL_ * levels) / levels;
    float qr = std::round(lofiHoldR_ * levels) / levels;

    // CTRL 3: Lo-Fi bandpass/lowpass tone character
    float fc = 14000.f * std::pow(0.06f, c3_);
    lofiFilterL_.setLowpass(fs_, clampf(fc, 500.f, 16000.f), 0.7f + c3_ * 2.2f);
    lofiFilterR_.setLowpass(fs_, clampf(fc, 500.f, 16000.f), 0.7f + c3_ * 2.2f);
    l = lofiFilterL_.process(ql);
    r = lofiFilterR_.process(qr);
}

// MFX 15: NOISE GEN (COLOR, QUALITY/scratch, LEVEL)
void SP303EffectsProcessor::procNoiseGen(float& l, float& r) {
    float wL = nextWhite();
    float wR = nextWhite();
    float fc = 300.f * std::pow(45.f, c1_);
    noiseColorL_.setBandpass(fs_, clampf(fc, 200.f, 14000.f), 0.7f);
    noiseColorR_.setBandpass(fs_, clampf(fc, 200.f, 14000.f), 0.7f);

    float hissL = noiseColorL_.process(wL);
    float hissR = noiseColorR_.process(wR);

    float scratch = 0.f;
    if (c2_ > 0.02f) {
        float p = (nextWhite() + 1.f) * 0.5f;
        if (p > 0.9992f - c2_ * 0.008f) {
            crackleDecay_ = nextWhite() * 1.4f;
        }
        crackleDecay_ *= 0.88f;
        scratch = crackleDecay_ * 0.65f;
    }
    float lvl = c3_ * 0.65f;
    l += (hissL * 1.6f + scratch) * lvl;
    r += (hissR * 1.6f + scratch * 0.9f) * lvl;
}

// MFX 16: RADIO TUNING (TUNING, NOISE LEVEL, FREQUENCY RANGE)
void SP303EffectsProcessor::procRadioTuning(float& l, float& r) {
    float bwFc = 550.f + c3_ * 2800.f;
    radioBpL_.setBandpass(fs_, bwFc, 1.35f);
    radioBpR_.setBandpass(fs_, bwFc, 1.35f);

    // Off-tuning detune whistle + radio static burst
    float detune = std::fabs(c1_ - 0.5f) * 2.f; // 0 = tuned center, 1 = way off-station
    radioCarrierPhase_ += kTwoPi * (450.f + c1_ * 4200.f) / fs_;
    if (radioCarrierPhase_ >= kTwoPi) radioCarrierPhase_ -= kTwoPi;
    radioDriftPhase_ += kTwoPi * 3.2f / fs_;
    if (radioDriftPhase_ >= kTwoPi) radioDriftPhase_ -= kTwoPi;

    float whistle = std::sin(radioCarrierPhase_) * detune * (0.14f + 0.12f * std::sin(radioDriftPhase_));
    float staticN = nextWhite() * (0.04f + c2_ * 0.42f) * (0.35f + detune * 0.85f);
    float signalAtten = 1.0f - detune * 0.45f;

    float ml = radioBpL_.process(l * signalAtten + staticN + whistle) * 1.85f;
    float mr = radioBpR_.process(r * signalAtten + staticN + whistle) * 1.85f;
    l = softSat(ml);
    r = softSat(mr);
}

// MFX 17: SLICER (Exact 16 timing patterns P01-P16 + Tempo Sync + Built-in Flanger!)
void SP303EffectsProcessor::procSlicer(float& l, float& r) {
    int ptnIdx = std::clamp(static_cast<int>(c1_ * 16.0f), 0, 15);
    // CTRL 2 selects 1, 1/2, 1/4, or 1/8 measure (manual p. 26-27!)
    int rateStep = std::clamp(static_cast<int>(c2_ * 4.0f), 0, 3);
    static constexpr float kMeasureDiv[4] = {1.0f, 0.5f, 0.25f, 0.125f};
    float measureSec = (240.0f / syncBpm_) * kMeasureDiv[rateStep];

    slicerPhase_ += 1.0f / (measureSec * fs_);
    if (slicerPhase_ >= 1.0f) slicerPhase_ -= 1.0f;

    const auto& ptn = kSlicerPatterns[ptnIdx];
    int step = std::clamp(static_cast<int>(slicerPhase_ * ptn.steps), 0, ptn.steps - 1);
    int bitPos = (ptn.steps - 1) - step;
    float gate = ((ptn.mask >> bitPos) & 1u) ? 1.0f : 0.0f;

    // 2.5 ms anti-click slew
    slicerEnvSmooth_ += (gate - slicerEnvSmooth_) * 0.015f;
    l *= slicerEnvSmooth_;
    r *= slicerEnvSmooth_;

    // Built-in stereo flanger via CTRL 3 (FEEDBACK)
    if (c3_ > 0.01f) {
        slicerFlangeLfo_ += kTwoPi * 0.45f / fs_;
        if (slicerFlangeLfo_ >= kTwoPi) slicerFlangeLfo_ -= kTwoPi;
        float dL = 24.f + (0.5f + 0.5f * std::sin(slicerFlangeLfo_)) * 180.f;
        float dR = 24.f + (0.5f + 0.5f * std::cos(slicerFlangeLfo_)) * 180.f;
        float wl = slicerFlangeL_.readCubic(dL);
        float wr = slicerFlangeR_.readCubic(dR);
        float fb = c3_ * 0.85f;
        slicerFlangeL_.push(softSat(l + wl * fb));
        slicerFlangeR_.push(softSat(r + wr * fb));
        l = l * 0.7f + wl * (0.55f * c3_);
        r = r * 0.7f + wr * (0.55f * c3_);
    }
}

// MFX 18: RING MOD (FREQUENCY, EFFECT LEVEL, DIRECT LEVEL)
void SP303EffectsProcessor::procRingMod(float& l, float& r) {
    float freqHz = 35.f * std::pow(120.f, c1_); // 35 Hz .. 4200 Hz
    ringPhase_ += kTwoPi * freqHz / fs_;
    if (ringPhase_ >= kTwoPi) ringPhase_ -= kTwoPi;
    float mod = std::sin(ringPhase_);
    l = l * c3_ + (l * mod) * c2_ * 1.25f;
    r = r * c3_ + (r * mod) * c2_ * 1.25f;
}

// MFX 19: CHROMATIC PS (2-voice ±12 semitone pitch shifter)
void SP303EffectsProcessor::procChromaticPS(float& l, float& r) {
    int s1 = std::clamp(static_cast<int>(std::round(c1_ * 24.f)) - 12, -12, 12);
    int s2 = std::clamp(static_cast<int>(std::round(c2_ * 24.f)) - 12, -12, 12);
    float r1 = std::pow(2.0f, static_cast<float>(s1) / 12.0f);
    float r2 = std::pow(2.0f, static_cast<float>(s2) / 12.0f);

    float wL = 0.55f * (chromL1_.process(l, r1, 1764.f) + chromL2_.process(l, r2, 1764.f));
    float wR = 0.55f * (chromR1_.process(r, r1, 1764.f) + chromR2_.process(r, r2, 1764.f));

    l = l * (1.f - c3_) + wL * c3_;
    r = r * (1.f - c3_) + wR * c3_;
}

// MFX 20: VOICE TRANS. (FORMANT shift + vocal character)
void SP303EffectsProcessor::procVoiceTrans(float& l, float& r) {
    // Shift vocal formant center frequencies down (baritone/monster) or up (chipmunk/female)
    float scale = std::pow(2.0f, (c1_ - 0.5f) * 2.1f); // 0.48x .. 2.07x
    float f1 = clampf(520.f  * scale, 180.f, 1800.f);
    float f2 = clampf(1450.f * scale, 500.f, 4600.f);
    float f3 = clampf(2650.f * scale, 1100.f, 7500.f);

    vtFormant1L_.setBandpass(fs_, f1, 3.2f); vtFormant1R_.setBandpass(fs_, f1, 3.2f);
    vtFormant2L_.setBandpass(fs_, f2, 3.8f); vtFormant2R_.setBandpass(fs_, f2, 3.8f);
    vtFormant3L_.setBandpass(fs_, f3, 4.2f); vtFormant3R_.setBandpass(fs_, f3, 4.2f);

    // Subtle pitch-coupled formant track
    float pRatio = std::pow(2.0f, (c1_ - 0.5f) * 0.65f);
    float pL = vtPitchL_.process(l, pRatio, 1323.f);
    float pR = vtPitchR_.process(r, pRatio, 1323.f);

    float vL = (vtFormant1L_.process(pL) * 1.4f + vtFormant2L_.process(pL) * 1.2f + vtFormant3L_.process(pL) * 0.9f);
    float vR = (vtFormant1R_.process(pR) * 1.4f + vtFormant2R_.process(pR) * 1.2f + vtFormant3R_.process(pR) * 0.9f);

    l = l * c3_ + vL * c2_ * 1.2f;
    r = r * c3_ + vR * c2_ * 1.2f;
}

// MFX 21: C.CANCELER (L-R BALANCE, LOW BOOST, HIGH BOOST)
void SP303EffectsProcessor::procCenterCancel(float& l, float& r) {
    // Balance trim finds best null for center vocals
    float bal = 0.5f + c1_; // 0.5 .. 1.5
    float side = (l * bal - r * (2.0f - bal)) * 0.72f;
    float center = 0.5f * (l + r);

    // Preserve/boost low-end center bass & high-end shimmer
    ccLowL_.setLowpass(fs_, 190.f, 0.707f);
    ccHighL_.setHighpass(fs_, 6500.f, 0.707f);
    float lowCenter = ccLowL_.process(center) * (c2_ * 1.65f);
    float hiSide    = ccHighL_.process(side)  * (c3_ * 1.45f);

    l = side + lowCenter + hiSide;
    r = -side + lowCenter - hiSide;
}

// ----------------- Authentic 3-char Display Labels & Values (Manual p. 24-26) -----------------
std::string SP303EffectsProcessor::paramLabel3(EffectType type, int knobIndex, float val) {
    switch (type) {
        case EffectType::FilterDrive:   return knobIndex==0 ? "CoF" : (knobIndex==1 ? "rES" : "drV");
        case EffectType::Pitch:         return knobIndex==0 ? "Pit" : (knobIndex==1 ? "Fdb" : "dAL");
        case EffectType::Delay:         return knobIndex==0 ? "t16" : (knobIndex==1 ? "Fdb" : "LEV");
        case EffectType::VinylSim:      return knobIndex==0 ? "CMP" : (knobIndex==1 ? "noS" : "FLu");
        case EffectType::Isolator:      return knobIndex==0 ? "Lo " : (knobIndex==1 ? "Mid" : "Hi ");
        case EffectType::Mfx1_Reverb:   return knobIndex==0 ? "tiM" : (knobIndex==1 ? "ton" : "LEV");
        case EffectType::Mfx2_TapeEcho: return knobIndex==0 ? "rAt" : (knobIndex==1 ? "int" : "LEV");
        case EffectType::Mfx3_Chorus:   return knobIndex==0 ? "dPt" : (knobIndex==1 ? "rAt" : "LEV");
        case EffectType::Mfx4_Flanger:  return knobIndex==0 ? "dPt" : (knobIndex==1 ? "rAt" : "rES");
        case EffectType::Mfx5_Phaser:   return knobIndex==0 ? "dPt" : (knobIndex==1 ? "rAt" : "rES");
        case EffectType::Mfx6_TremoloPan:
            return knobIndex==0 ? "dPt" : (knobIndex==1 ? "rAt" : (val < 0.5f ? "trM" : "PAn"));
        case EffectType::Mfx7_Distortion:
        case EffectType::Mfx8_Overdrive:
        case EffectType::Mfx9_Fuzz:     return knobIndex==0 ? "drV" : (knobIndex==1 ? "ton" : "LEV");
        case EffectType::Mfx10_Wah:     return knobIndex==0 ? "SnS" : (knobIndex==1 ? "Frq" : "rES");
        case EffectType::Mfx11_Octave:  return knobIndex==0 ? "oC2" : (knobIndex==1 ? "oC1" : "dir");
        case EffectType::Mfx12_Comp:    return knobIndex==0 ? "SuS" : (knobIndex==1 ? "Att" : "LEV");
        case EffectType::Mfx13_Equalizer:return knobIndex==0 ? "Lo " : (knobIndex==1 ? "Mid" : "Hi ");
        case EffectType::Mfx14_LoFi:    return knobIndex==0 ? "rAt" : (knobIndex==1 ? "bit" : "FLt");
        case EffectType::Mfx15_NoiseGen:return knobIndex==0 ? "CoL" : (knobIndex==1 ? "qLt" : "LEV");
        case EffectType::Mfx16_RadioTuning:return knobIndex==0 ? "tun" : (knobIndex==1 ? "noS" : "Frq");
        case EffectType::Mfx17_Slicer:  return knobIndex==0 ? "Ptn" : (knobIndex==1 ? "rAt" : "Fdb");
        case EffectType::Mfx18_RingMod: return knobIndex==0 ? "Frq" : (knobIndex==1 ? "EFF" : "dir");
        case EffectType::Mfx19_ChromaticPS:return knobIndex==0 ? "Pt1" : (knobIndex==1 ? "Pt2" : "bAL");
        case EffectType::Mfx20_VoiceTrans:return knobIndex==0 ? "For" : (knobIndex==1 ? "EFF" : "dir");
        case EffectType::Mfx21_CenterCancel:return knobIndex==0 ? "bAL" : (knobIndex==1 ? "Lo " : "Hi ");
        default: return "---";
    }
}

std::string SP303EffectsProcessor::paramValue3(EffectType type, int knobIndex, float val, float syncBpm) {
    char buf[16];
    val = clampf(val, 0.f, 1.f);
    if (type == EffectType::Delay && knobIndex == 0) {
        return kDelayDivs[delayDivIndex(val, syncBpm)].label;
    }
    if (type == EffectType::Mfx17_Slicer && knobIndex == 0) {
        int p = std::clamp(static_cast<int>(val * 16.0f), 0, 15) + 1;
        std::snprintf(buf, sizeof(buf), "P%02d", p);
        return buf;
    }
    if (type == EffectType::Mfx19_ChromaticPS && (knobIndex == 0 || knobIndex == 1)) {
        int idx = std::clamp(static_cast<int>(std::round(val * 24.f)), 0, 24);
        return kChromLabels[idx];
    }
    if (type == EffectType::Mfx6_TremoloPan && knobIndex == 2) {
        return val < 0.5f ? "trM" : "PAn";
    }
    int v127 = static_cast<int>(std::round(val * 127.f));
    std::snprintf(buf, sizeof(buf), "%3d", v127);
    return buf;
}

} // namespace mr303::dsp
