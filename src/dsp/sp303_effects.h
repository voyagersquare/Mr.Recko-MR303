#pragma once
#include "core/sp303_types.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mr303::dsp {

struct Biquad {
    float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f;
    float z1 = 0.f, z2 = 0.f;

    void reset() { z1 = z2 = 0.f; }
    float process(float x) {
        float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void setLowpass(float fs, float fc, float q);
    void setHighpass(float fs, float fc, float q);
    void setBandpass(float fs, float fc, float q);
    void setPeaking(float fs, float fc, float q, float gainDb);
    void setLowShelf(float fs, float fc, float gainDb);
    void setHighShelf(float fs, float fc, float gainDb);
};

struct DelayLine {
    std::vector<float> buf;
    int writePos = 0;

    void init(int maxSamples) {
        buf.assign(maxSamples + 4, 0.f);
        writePos = 0;
    }
    void clear() {
        std::fill(buf.begin(), buf.end(), 0.f);
        writePos = 0;
    }
    void push(float x) {
        buf[writePos] = x;
        if (++writePos >= static_cast<int>(buf.size())) writePos = 0;
    }
    float readCubic(float delaySamples) const;
    float readLinear(float delaySamples) const;
};

struct PitchShifterGrain {
    DelayLine dl;
    float phase = 0.f;
    void init(int maxSamples) { dl.init(maxSamples); phase = 0.f; }
    void clear() { dl.clear(); phase = 0.f; }
    float process(float x, float ratio, float windowSamples = 1764.f);
};

// Accurate 26-effect BOSS SP-303 DSP Processor
class SP303EffectsProcessor {
public:
    SP303EffectsProcessor();

    void reset();
    void setSampleRate(float sr);
    float sampleRate() const { return fs_; }
    void setEffect(EffectType type);
    EffectType currentEffect() const { return effect_; }

    // Normalized [0..1] knob positions for CTRL 1, CTRL 2, CTRL 3
    void setKnobs(float c1, float c2, float c3);
    void setSyncBpm(float bpm); // Sync BPM (longest affected sample or pattern BPM)

    // Process stereo frame in-place
    void process(float& l, float& r);

    // Returns authentic 3-char SP-303 7-seg label + value display when adjusting CTRL 1/2/3
    static std::string paramLabel3(EffectType type, int knobIndex, float val);
    static std::string paramValue3(EffectType type, int knobIndex, float val, float syncBpm);

private:
    float fs_ = static_cast<float>(kSampleRate);
    EffectType effect_ = EffectType::None;
    float targetC1_ = 0.5f, targetC2_ = 0.5f, targetC3_ = 0.5f;
    float c1_ = 0.5f, c2_ = 0.5f, c3_ = 0.5f;
    float syncBpm_ = 120.0f;

    // RNG for noise/vinyl/radio
    uint32_t rngState_ = 0x30301234u;
    float nextWhite();

    // 1. Filter + Drive (4-pole ZDF ladder state L/R)
    float ladderL_[4]{}, ladderR_[4]{};

    // 2. Pitch Shifter & 19. Chromatic PS
    PitchShifterGrain pitchL_, pitchR_;
    PitchShifterGrain chromL1_, chromR1_, chromL2_, chromR2_;
    float pitchFbL_ = 0.f, pitchFbR_ = 0.f;

    // 3. Delay & 2. Tape Echo
    DelayLine delayL_, delayR_;
    float tapeDelaySmooth_ = 8820.f;
    float tapeWowPhase_ = 0.f;
    Biquad tapeLpL_, tapeLpR_, tapeHpL_, tapeHpR_;

    // 4. Vinyl Sim (iconic SP-303 compressor + wow/flutter + vinyl crackle/hiss + warmth)
    float vinylEnv_ = 0.f;
    float vinylGainSmooth_ = 1.f;
    float vinylWowPhase_ = 0.f;
    float vinylFlutPhase1_ = 0.f;
    float vinylFlutPhase2_ = 0.f;
    float pinkB0_ = 0.f, pinkB1_ = 0.f, pinkB2_ = 0.f;
    float crackleDecay_ = 0.f;
    float popDecay_ = 0.f;
    DelayLine vinylDlL_, vinylDlR_;
    Biquad vinylWarmLpL_, vinylWarmLpR_, vinylSubHpL_, vinylSubHpR_;
    Biquad vinylNoiseBp_;

    // 5. Isolator (Linkwitz-Riley 4th-order 3-band crossover L/R)
    Biquad isoLow1L_, isoLow2L_, isoLow1R_, isoLow2R_;
    Biquad isoHigh1L_, isoHigh2L_, isoHigh1R_, isoHigh2R_;
    Biquad isoMidHp1L_, isoMidHp2L_, isoMidHp1R_, isoMidHp2R_;
    Biquad isoMidLp1L_, isoMidLp2L_, isoMidLp1R_, isoMidLp2R_;

    // MFX 1. Reverb (8-comb + 4-allpass stereo Freeverb)
    static constexpr int kNumCombs = 8;
    static constexpr int kNumAllpass = 4;
    std::vector<float> combBufL_[kNumCombs], combBufR_[kNumCombs];
    int combIdxL_[kNumCombs]{}, combIdxR_[kNumCombs]{};
    float combLpL_[kNumCombs]{}, combLpR_[kNumCombs]{};
    std::vector<float> apBufL_[kNumAllpass], apBufR_[kNumAllpass];
    int apIdxL_[kNumAllpass]{}, apIdxR_[kNumAllpass]{};
    Biquad revToneL_, revToneR_;

    // MFX 3/4/5/6/17. Modulators (Chorus, Flanger, Phaser, Tremolo/Pan, Slicer)
    DelayLine modDlL_, modDlR_;
    float lfoPhase_ = 0.f;
    float phaserApL_[6]{}, phaserApR_[6]{};
    float phaserFbL_ = 0.f, phaserFbR_ = 0.f;
    float slicerPhase_ = 0.f;
    float slicerEnvSmooth_ = 1.f;
    DelayLine slicerFlangeL_, slicerFlangeR_;
    float slicerFlangeLfo_ = 0.f;

    // MFX 7/8/9. Dist / Overdrive / Fuzz tone filters
    Biquad distToneL_, distToneR_, distPreHpL_, distPreHpR_;

    // MFX 10. Wah
    float wahEnv_ = 0.f;
    Biquad wahBpL_, wahBpR_;

    // MFX 11. Octave (BOSS OC-2 style sub-octave divider)
    float octEnv_ = 0.f;
    float octLpTrack_ = 0.f;
    float octPrevSign_ = 0.f;
    int octDiv1_ = 1, octDiv2_ = 1;
    int octCount_ = 0;
    Biquad octSubLp1_, octSubLp2_;

    // MFX 12. Comp
    float compEnv_ = 0.f;
    float compGain_ = 1.f;

    // MFX 13. Equalizer
    Biquad eqLowL_, eqMidL_, eqHighL_;
    Biquad eqLowR_, eqMidR_, eqHighR_;

    // MFX 14. Lo-Fi
    float lofiHoldL_ = 0.f, lofiHoldR_ = 0.f;
    float lofiCounter_ = 0.f;
    Biquad lofiFilterL_, lofiFilterR_;

    // MFX 15. Noise Gen & 16. Radio Tuning
    Biquad noiseColorL_, noiseColorR_;
    Biquad radioBpL_, radioBpR_;
    float radioCarrierPhase_ = 0.f;
    float radioDriftPhase_ = 0.f;

    // MFX 18. Ring Mod
    float ringPhase_ = 0.f;

    // MFX 20. Voice Transformer (formant bank + pitch)
    PitchShifterGrain vtPitchL_, vtPitchR_;
    Biquad vtFormant1L_, vtFormant2L_, vtFormant3L_;
    Biquad vtFormant1R_, vtFormant2R_, vtFormant3R_;

    // MFX 21. Center Canceler
    Biquad ccLowL_, ccLowR_, ccHighL_, ccHighR_;

    // Helper methods for each effect
    void procFilterDrive(float& l, float& r);
    void procPitch(float& l, float& r);
    void procDelay(float& l, float& r);
    void procVinylSim(float& l, float& r);
    void procIsolator(float& l, float& r);
    void procReverb(float& l, float& r);
    void procTapeEcho(float& l, float& r);
    void procChorus(float& l, float& r);
    void procFlanger(float& l, float& r);
    void procPhaser(float& l, float& r);
    void procTremoloPan(float& l, float& r);
    void procDirt(float& l, float& r, int mode);
    void procWah(float& l, float& r);
    void procOctave(float& l, float& r);
    void procComp(float& l, float& r);
    void procEqualizer(float& l, float& r);
    void procLoFi(float& l, float& r);
    void procNoiseGen(float& l, float& r);
    void procRadioTuning(float& l, float& r);
    void procSlicer(float& l, float& r);
    void procRingMod(float& l, float& r);
    void procChromaticPS(float& l, float& r);
    void procVoiceTrans(float& l, float& r);
    void procCenterCancel(float& l, float& r);
};

} // namespace mr303::dsp
