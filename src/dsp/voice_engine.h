#pragma once
#include "core/sp303_types.h"
#include <array>

namespace mr303::dsp {

struct ActiveVoice {
    bool active = false;
    int padIndex = -1;
    bool isStereo = false;
    int voiceCost = 1;       // 1 for mono, 2 for stereo
    uint64_t ageOrder = 0;   // monotonic counter for last-note priority stealing

    double playPos = 0.0;    // current frame position in sample's native rate
    bool reverse = false;
    bool gateHeld = false;
    bool holdLatched = false;
    float velocityGain = 1.0f;

    // Anti-click fade-out when stopped/stolen
    bool releasing = false;
    float releaseGain = 1.0f;

    // Granular Time Modify state (pitch-preserving WSOLA-style overlap-add)
    double grainPosA = 0.0;
    double grainPosB = 0.0;
    double grainPhase = 0.0;
    bool timeModActive = false;
};

class VoiceEngine {
public:
    VoiceEngine();

    void reset();
    void triggerPad(int padIndex, const SampleSlot& slot, float velocityGain,
                    bool isResampling, bool holdPressed);
    void triggerPadAtFrame(int padIndex, const SampleSlot& slot, int startFrameOverride,
                           float velocityGain = 1.0f);
    void releasePad(int padIndex, const SampleSlot& slot);
    void stopPad(int padIndex);
    void stopAll();
    void stopHeldVoices();
    void latchHeldGateVoices(); // When HOLD is pressed while gate pad is down

    bool isPadPlaying(int padIndex) const;
    int activeVoiceCount() const;
    double currentPadPlayheadSec(int padIndex, const SampleSlot& slot) const;
    bool currentPadPlayheadInfo(int padIndex, double& outFrame, bool& outReverse) const;

    // Renders all active voices into separate dry and fx stereo buses
    void renderFrame(const std::array<SampleSlot, kTotalPads>& samples,
                     bool effectEnabled, bool fxAllPads, float patternBpm,
                     float& dryL, float& dryR, float& fxL, float& fxR,
                     double hostSampleRate = static_cast<double>(kSampleRate));

private:
    static constexpr int kMaxVoiceSlots = 16; // Extra slots allow smooth 1.5ms release tails
    std::array<ActiveVoice, kMaxVoiceSlots> voices_{};
    uint64_t triggerSeq_ = 1;

    void enforcePolyphony(int neededVoices, int maxPoly);
    static void readSampleAt(const SampleSlot& slot, double pos, float& outL, float& outR);
};

} // namespace mr303::dsp
