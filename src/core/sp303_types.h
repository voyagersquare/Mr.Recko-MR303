#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mr303 {

constexpr int kSampleRate = 44100;
constexpr int kNumBanks = 4;        // A, B (Internal), C, D (SmartMedia Card)
constexpr int kPadsPerBank = 8;
constexpr int kTotalPads = kNumBanks * kPadsPerBank; // 32
constexpr int kExtSourcePad = 32;
constexpr int kMaxVoicesNormal = 8;
constexpr int kMaxVoicesResample = 4;
constexpr int kBackupSets = 7;      // SmartMedia backup areas 1..7
constexpr int kPPQN = 96;           // Pattern sequencer resolution: 96 ticks/quarter
constexpr int kMaxPatternNotes = 7500;

// Hardware internal memory ~ 31s Standard mono = 31 * 44100 = 1,367,100 standard-mono units
// SmartMedia 64MB ~ 33 min Standard mono = 1980 * 44100 = 87,318,000 standard-mono units
constexpr double kInternalCapacityStdMonoSec = 31.5;
constexpr double kCard64MBCapacityStdMonoSec = 1980.0;

enum class SamplingGrade : uint8_t {
    Standard = 0, // 44.1 kHz
    Long     = 1, // 22.05 kHz (2x time)
    LoFi     = 2  // 11.025 kHz (6x time)
};

inline int gradeSampleRate(SamplingGrade g) {
    switch (g) {
        case SamplingGrade::Standard: return 44100;
        case SamplingGrade::Long:     return 22050;
        case SamplingGrade::LoFi:     return 11025;
    }
    return 44100;
}

inline double gradeCostMultiplier(SamplingGrade g) {
    switch (g) {
        case SamplingGrade::Standard: return 1.0;
        case SamplingGrade::Long:     return 0.492; // 31s vs 63s
        case SamplingGrade::LoFi:     return 0.163; // 31s vs 190s
    }
    return 1.0;
}

enum class EffectType : uint8_t {
    None = 0,
    // 5 Direct Buttons
    FilterDrive = 1,
    Pitch       = 2,
    Delay       = 3,
    VinylSim    = 4,
    Isolator    = 5,
    // 21 MFX
    Mfx1_Reverb        = 6,
    Mfx2_TapeEcho      = 7,
    Mfx3_Chorus        = 8,
    Mfx4_Flanger       = 9,
    Mfx5_Phaser        = 10,
    Mfx6_TremoloPan    = 11,
    Mfx7_Distortion    = 12,
    Mfx8_Overdrive     = 13,
    Mfx9_Fuzz          = 14,
    Mfx10_Wah          = 15,
    Mfx11_Octave       = 16,
    Mfx12_Comp         = 17,
    Mfx13_Equalizer    = 18,
    Mfx14_LoFi         = 19,
    Mfx15_NoiseGen     = 20,
    Mfx16_RadioTuning  = 21,
    Mfx17_Slicer       = 22,
    Mfx18_RingMod      = 23,
    Mfx19_ChromaticPS  = 24,
    Mfx20_VoiceTrans   = 25,
    Mfx21_CenterCancel = 26
};

inline bool isMfx(EffectType e) {
    return static_cast<int>(e) >= static_cast<int>(EffectType::Mfx1_Reverb);
}

inline int mfxNumber(EffectType e) {
    if (!isMfx(e)) return 0;
    return static_cast<int>(e) - static_cast<int>(EffectType::Mfx1_Reverb) + 1;
}

inline EffectType mfxFromNumber(int num) {
    if (num < 1) num = 1;
    if (num > 21) num = 21;
    return static_cast<EffectType>(static_cast<int>(EffectType::Mfx1_Reverb) + (num - 1));
}

enum class QuantizeMode : uint8_t {
    Off = 0,
    Q4  = 1, // Quarter note (96 ticks)
    Q8  = 2, // Eighth note (48 ticks)
    Q8_3 = 3, // Eighth triplet (32 ticks)
    Q16 = 4  // Sixteenth note (24 ticks)
};

enum class MidiSyncMode : uint8_t {
    Auto  = 0, // "Aut": Clock + Start/Stop/Continue
    Tempo = 1, // "tMp": Clock only
    Off   = 2  // "oFF": Ignored
};

enum class LedMode : uint8_t {
    Off = 0,
    On  = 1,
    BlinkSlow  = 2, // ~2 Hz 50% duty
    BlinkFast  = 3, // ~5 Hz 50% duty
    BlinkLong  = 4, // Current pad w/ FX ON (75% duty)
    BlinkShort = 5  // Current pad w/ FX OFF (25% duty)
};

struct SampleSlot {
    bool hasData = false;
    bool isStereo = false;
    SamplingGrade grade = SamplingGrade::Standard;
    int sampleRate = 44100;
    std::vector<float> left;
    std::vector<float> right; // empty if mono

    // Playback settings (per-pad, stored in memory)
    bool gateMode = false;    // false = Trigger, true = Gate
    bool loopMode = false;    // false = One-Shot, true = Loop
    bool reverseMode = false; // false = Normal, true = Reverse
    bool markActive = false;  // true if Start/End markers set
    int level = 127;          // 0..127 (127 = unity)

    int startFrame = 0;       // in sample's native sampleRate frames
    int endFrame = 0;         // exclusive end frame

    float originalBpm = 120.0f;
    // Time Modify: 0 = OFF, -1 = PTN (sync to pattern), 40..200 = target BPM
    int timeModifyMode = 0;

    bool fxAssign = false;    // per-pad effect routing

    int totalFrames() const { return static_cast<int>(left.size()); }
    int playStart() const { return markActive ? startFrame : 0; }
    int playEnd() const { return markActive ? endFrame : totalFrames(); }

    double durationSeconds() const {
        if (!hasData || sampleRate <= 0) return 0.0;
        return static_cast<double>(totalFrames()) / static_cast<double>(sampleRate);
    }

    double stdMonoSecondsUsed() const {
        if (!hasData) return 0.0;
        return durationSeconds() * gradeCostMultiplier(grade) * (isStereo ? 2.0 : 1.0);
    }

    void clear() {
        hasData = false;
        isStereo = false;
        grade = SamplingGrade::Standard;
        sampleRate = 44100;
        left.clear();
        right.clear();
        gateMode = false;
        loopMode = false;
        reverseMode = false;
        markActive = false;
        level = 127;
        startFrame = 0;
        endFrame = 0;
        originalBpm = 120.0f;
        timeModifyMode = 0;
        fxAssign = false;
    }
};

struct PatternEvent {
    int tick = 0;         // [0 .. lengthMeasures * 4 * kPPQN)
    uint8_t padIndex = 0; // 0..31
    bool isNoteOn = true; // true = trigger/press, false = release (Gate)
    uint8_t velocity = 127;
};

struct PatternSlot {
    bool hasData = false;
    int lengthMeasures = 2; // 1..99 (4/4 time => 4 beats * 96 ticks = 384 ticks/measure)
    std::vector<PatternEvent> events;

    int totalTicks() const { return lengthMeasures * 4 * kPPQN; }

    void clear() {
        hasData = false;
        lengthMeasures = 2;
        events.clear();
    }
};

struct Display3Seg {
    char chars[3] = {' ', ' ', ' '};
    bool dots[3]  = {false, false, false};
    bool blinkDots = false;
};

} // namespace mr303
