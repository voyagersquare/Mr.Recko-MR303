#include "dsp/voice_engine.h"
#include <algorithm>
#include <cmath>

namespace mr303::dsp {

namespace {
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kReleaseStep = 1.0f / (0.0020f * static_cast<float>(kSampleRate)); // 2ms anti-click
}

VoiceEngine::VoiceEngine() {
    reset();
}

void VoiceEngine::reset() {
    for (auto& v : voices_) v = ActiveVoice{};
    triggerSeq_ = 1;
}

int VoiceEngine::activeVoiceCount() const {
    int count = 0;
    for (const auto& v : voices_) {
        if (v.active && !v.releasing) count += v.voiceCost;
    }
    return count;
}

bool VoiceEngine::isPadPlaying(int padIndex) const {
    for (const auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) return true;
    }
    return false;
}

double VoiceEngine::currentPadPlayheadSec(int padIndex, const SampleSlot& slot) const {
    if (!slot.hasData || slot.sampleRate <= 0) return 0.0;
    for (const auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) {
            return v.playPos / static_cast<double>(slot.sampleRate);
        }
    }
    return 0.0;
}

bool VoiceEngine::currentPadPlayheadInfo(int padIndex, double& outFrame, bool& outReverse) const {
    for (const auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) {
            outFrame = v.playPos;
            outReverse = v.reverse;
            return true;
        }
    }
    return false;
}

void VoiceEngine::enforcePolyphony(int neededVoices, int maxPoly) {
    while (activeVoiceCount() + neededVoices > maxPoly) {
        // Last-note priority: steal oldest active non-releasing voice (manual p. 13)
        int oldestIdx = -1;
        uint64_t oldestOrder = UINT64_MAX;
        for (int i = 0; i < kMaxVoiceSlots; ++i) {
            if (voices_[i].active && !voices_[i].releasing && voices_[i].ageOrder < oldestOrder) {
                oldestOrder = voices_[i].ageOrder;
                oldestIdx = i;
            }
        }
        if (oldestIdx < 0) break;
        voices_[oldestIdx].releasing = true;
    }
}

void VoiceEngine::triggerPad(int padIndex, const SampleSlot& slot, float velocityGain,
                             bool isResampling, bool holdPressed) {
    if (!slot.hasData || slot.totalFrames() <= 0) return;

    // Trigger Playback + Loop Mode: pressing an already-playing pad STOPS it (manual p. 36)
    if (!slot.gateMode && slot.loopMode) {
        bool wasPlaying = false;
        for (auto& v : voices_) {
            if (v.active && !v.releasing && v.padIndex == padIndex) {
                v.releasing = true;
                wasPlaying = true;
            }
        }
        if (wasPlaying) return;
    }

    // Stop any previous instance of the same pad (SP-303 retriggers pad cleanly)
    for (auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) {
            v.releasing = true;
        }
    }

    int cost = slot.isStereo ? 2 : 1;
    int maxPoly = isResampling ? kMaxVoicesResample : kMaxVoicesNormal;
    enforcePolyphony(cost, maxPoly);

    // Find free voice slot (or steal oldest releasing voice)
    int slotIdx = -1;
    for (int i = 0; i < kMaxVoiceSlots; ++i) {
        if (!voices_[i].active) { slotIdx = i; break; }
    }
    if (slotIdx < 0) {
        uint64_t minOrd = UINT64_MAX;
        for (int i = 0; i < kMaxVoiceSlots; ++i) {
            if (voices_[i].ageOrder < minOrd) { minOrd = voices_[i].ageOrder; slotIdx = i; }
        }
    }
    if (slotIdx < 0) return;

    int pStart = std::clamp(slot.playStart(), 0, slot.totalFrames() - 1);
    int pEnd   = std::clamp(slot.playEnd(), pStart + 1, slot.totalFrames());

    ActiveVoice& v = voices_[slotIdx];
    v = ActiveVoice{};
    v.active = true;
    v.padIndex = padIndex;
    v.isStereo = slot.isStereo;
    v.voiceCost = cost;
    v.ageOrder = triggerSeq_++;
    v.reverse = slot.reverseMode;
    v.playPos = v.reverse ? static_cast<double>(pEnd - 1) : static_cast<double>(pStart);
    v.gateHeld = true;
    v.holdLatched = (slot.gateMode && holdPressed);
    v.velocityGain = std::clamp(velocityGain, 0.0f, 1.0f);
    v.releasing = false;
    v.releaseGain = 1.0f;
    v.grainPosA = v.playPos;
    v.grainPosB = v.playPos;
    v.grainPhase = 0.0;
}

void VoiceEngine::triggerPadAtFrame(int padIndex, const SampleSlot& slot, int startFrameOverride,
                                    float velocityGain) {
    if (!slot.hasData || slot.totalFrames() <= 0) return;
    // Always cleanly retrigger from the requested frame (never toggles off loop pads)
    for (auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) {
            v.releasing = true;
        }
    }
    int cost = slot.isStereo ? 2 : 1;
    enforcePolyphony(cost, kMaxVoicesNormal);
    int slotIdx = -1;
    for (int i = 0; i < kMaxVoiceSlots; ++i) {
        if (!voices_[i].active) { slotIdx = i; break; }
    }
    if (slotIdx < 0) {
        uint64_t minOrd = UINT64_MAX;
        for (int i = 0; i < kMaxVoiceSlots; ++i) {
            if (voices_[i].ageOrder < minOrd) { minOrd = voices_[i].ageOrder; slotIdx = i; }
        }
    }
    if (slotIdx < 0) return;

    int pStart = std::clamp(slot.playStart(), 0, slot.totalFrames() - 1);
    int pEnd   = std::clamp(slot.playEnd(), pStart + 1, slot.totalFrames());
    int clampedStart = std::clamp(startFrameOverride, pStart, std::max(pStart, pEnd - 1));

    ActiveVoice& v = voices_[slotIdx];
    v = ActiveVoice{};
    v.active = true;
    v.padIndex = padIndex;
    v.isStereo = slot.isStereo;
    v.voiceCost = cost;
    v.ageOrder = triggerSeq_++;
    v.reverse = slot.reverseMode;
    v.playPos = static_cast<double>(clampedStart);
    v.gateHeld = false;
    v.holdLatched = false;
    v.velocityGain = std::clamp(velocityGain, 0.0f, 1.0f);
    v.releasing = false;
    v.releaseGain = 1.0f;
    v.grainPosA = v.playPos;
    v.grainPosB = v.playPos;
    v.grainPhase = 0.0;
}

void VoiceEngine::releasePad(int padIndex, const SampleSlot& slot) {
    if (!slot.gateMode) return; // Trigger playback ignores pad release
    for (auto& v : voices_) {
        if (v.active && !v.releasing && v.padIndex == padIndex) {
            v.gateHeld = false;
            if (!v.holdLatched) {
                v.releasing = true;
            }
        }
    }
}

void VoiceEngine::latchHeldGateVoices() {
    for (auto& v : voices_) {
        if (v.active && !v.releasing && v.gateHeld) {
            v.holdLatched = true;
        }
    }
}

void VoiceEngine::stopHeldVoices() {
    for (auto& v : voices_) {
        if (v.active && !v.releasing && v.holdLatched) {
            v.holdLatched = false;
            v.releasing = true;
        }
    }
}

void VoiceEngine::stopPad(int padIndex) {
    for (auto& v : voices_) {
        if (v.active && v.padIndex == padIndex) {
            v.releasing = true;
        }
    }
}

void VoiceEngine::stopAll() {
    for (auto& v : voices_) {
        if (v.active) v.releasing = true;
    }
}

void VoiceEngine::readSampleAt(const SampleSlot& slot, double pos, float& outL, float& outR) {
    int n = slot.totalFrames();
    if (n <= 0) { outL = outR = 0.f; return; }
    if (pos < 0.0) pos = 0.0;
    if (pos >= static_cast<double>(n - 1)) pos = static_cast<double>(n - 1);

    int i0 = static_cast<int>(pos);
    int i1 = std::min(i0 + 1, n - 1);
    float frac = static_cast<float>(pos - i0);

    // Authentic SP-303 Lo-Fi 11.025 kHz grade has slightly stepped dusty DAC character
    if (slot.grade == SamplingGrade::LoFi) {
        // Blend 45% sample-and-hold + 55% linear for unmistakable 303 Lo-Fi crunch!
        float fBlend = frac * 0.55f;
        outL = slot.left[i0] + fBlend * (slot.left[i1] - slot.left[i0]);
        if (slot.isStereo && static_cast<int>(slot.right.size()) == n)
            outR = slot.right[i0] + fBlend * (slot.right[i1] - slot.right[i0]);
        else
            outR = outL;
    } else {
        outL = slot.left[i0] + frac * (slot.left[i1] - slot.left[i0]);
        if (slot.isStereo && static_cast<int>(slot.right.size()) == n)
            outR = slot.right[i0] + frac * (slot.right[i1] - slot.right[i0]);
        else
            outR = outL;
    }
}

void VoiceEngine::renderFrame(const std::array<SampleSlot, kTotalPads>& samples,
                              bool effectEnabled, bool fxAllPads, float patternBpm,
                              float& dryL, float& dryR, float& fxL, float& fxR,
                              double hostSampleRate) {
    dryL = dryR = fxL = fxR = 0.f;
    const double safeHostSr = (hostSampleRate >= 8000.0 && hostSampleRate <= 192000.0)
                                  ? hostSampleRate
                                  : static_cast<double>(kSampleRate);
    const float releaseStep = static_cast<float>(1.0 / (0.0020 * safeHostSr)); // 2ms anti-click

    for (auto& v : voices_) {
        if (!v.active) continue;
        if (v.padIndex < 0 || v.padIndex >= kTotalPads) { v.active = false; continue; }
        const SampleSlot& slot = samples[v.padIndex];
        if (!slot.hasData || slot.totalFrames() <= 0) { v.active = false; continue; }

        int pStart = std::clamp(slot.playStart(), 0, slot.totalFrames() - 1);
        int pEnd   = std::clamp(slot.playEnd(), pStart + 1, slot.totalFrames());
        double nativeStep = static_cast<double>(slot.sampleRate) / safeHostSr;

        // Compute Time Modify stretch factor (manual p. 42: 0.5x..1.3x, 40..200 BPM, disabled in Reverse)
        double timeRatio = 1.0;
        bool useTimeMod = false;
        if (!v.reverse && slot.timeModifyMode != 0) {
            float targetBpm = (slot.timeModifyMode == -1)
                ? patternBpm
                : static_cast<float>(slot.timeModifyMode);
            targetBpm = std::clamp(targetBpm, 40.0f, 200.0f);
            float origBpm = std::clamp(slot.originalBpm, 40.0f, 200.0f);
            timeRatio = std::clamp(static_cast<double>(targetBpm / origBpm), 0.5, 1.3);
            if (std::fabs(timeRatio - 1.0) > 0.005) useTimeMod = true;
        }

        float sL = 0.f, sR = 0.f;
        if (useTimeMod) {
            // Vintage SP-303 granular overlap-add time-stretch (grain ~32 ms)
            double grainLenNative = 0.032 * static_cast<double>(slot.sampleRate);
            double prevPhase = v.grainPhase;
            v.grainPhase += nativeStep / grainLenNative;
            if (v.grainPhase >= 1.0) {
                v.grainPhase -= 1.0;
                v.grainPosA = v.playPos;
            }
            if (prevPhase < 0.5 && v.grainPhase >= 0.5) {
                v.grainPosB = v.playPos;
            }
            double pA = v.grainPosA + v.grainPhase * grainLenNative;
            double phB = v.grainPhase + 0.5;
            if (phB >= 1.0) phB -= 1.0;
            double pB = v.grainPosB + phB * grainLenNative;

            float aL, aR, bL, bR;
            readSampleAt(slot, pA, aL, aR);
            readSampleAt(slot, pB, bL, bR);
            float wA = 0.5f - 0.5f * std::cos(kTwoPi * static_cast<float>(v.grainPhase));
            float wB = 0.5f - 0.5f * std::cos(kTwoPi * static_cast<float>(phB));
            sL = aL * wA + bL * wB;
            sR = aR * wA + bR * wB;

            v.playPos += nativeStep * timeRatio;
        } else {
            readSampleAt(slot, v.playPos, sL, sR);
            v.playPos += v.reverse ? -nativeStep : nativeStep;
        }

        // Loop / End check
        if (!v.reverse) {
            if (v.playPos >= static_cast<double>(pEnd)) {
                if (slot.loopMode) {
                    v.playPos = static_cast<double>(pStart) + std::fmod(v.playPos - pStart, static_cast<double>(pEnd - pStart));
                    v.grainPosA = v.grainPosB = v.playPos;
                } else {
                    v.active = false;
                }
            }
        } else {
            if (v.playPos < static_cast<double>(pStart)) {
                if (slot.loopMode) {
                    v.playPos = static_cast<double>(pEnd - 1);
                } else {
                    v.active = false;
                }
            }
        }

        // Apply per-sample level (0..127), MIDI velocity, and anti-click release envelope
        float padGain = (static_cast<float>(slot.level) / 127.0f) * v.velocityGain;
        if (v.releasing) {
            padGain *= v.releaseGain;
            v.releaseGain -= releaseStep;
            if (v.releaseGain <= 0.f) {
                v.active = false;
                continue;
            }
        }

        sL *= padGain;
        sR *= padGain;

        bool routeFx = effectEnabled && (fxAllPads || slot.fxAssign);
        if (routeFx) {
            fxL += sL;
            fxR += sR;
        } else {
            dryL += sL;
            dryR += sR;
        }
    }
}

} // namespace mr303::dsp
