#include "core/sp303_machine.h"
#include "core/audio_io.h"
#include "core/wav_recorder.h"
extern "C" {
#include "shine_mp3.h"
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace mr303 {

namespace {
#ifdef _WIN32
fs::path utf8ToFsPath(const std::string& utf8) {
    if (utf8.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring ws(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, ws.data(), sz);
    return fs::path(ws);
}
std::string fsPathToUtf8(const fs::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
#else
fs::path utf8ToFsPath(const std::string& utf8) {
    return fs::path(utf8);
}
std::string fsPathToUtf8(const fs::path& p) {
    return p.string();
}
#endif

void copyFileToUserSamplesDir(const std::string& srcUtf8, const std::string& userSamplesDirUtf8) {
    if (srcUtf8.empty() || userSamplesDirUtf8.empty()) return;
    std::error_code ec;
    fs::path src = utf8ToFsPath(srcUtf8);
    if (!fs::is_regular_file(src, ec)) return;

    fs::path dstDir = utf8ToFsPath(userSamplesDirUtf8);
    fs::create_directories(dstDir, ec);
    if (ec) return;

    fs::path canonSrc = fs::weakly_canonical(src, ec);
    fs::path canonDir = fs::weakly_canonical(dstDir, ec);
    if (!ec) {
        // If source file is already located inside the user's Samples folder, don't duplicate it!
        fs::path srcParent = canonSrc.parent_path();
#ifdef _WIN32
        std::wstring a = srcParent.wstring();
        std::wstring b = canonDir.wstring();
        std::transform(a.begin(), a.end(), a.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        std::transform(b.begin(), b.end(), b.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        if (a == b) return;
#else
        if (srcParent == canonDir) return;
#endif
    }

    fs::path fname = src.filename();
    if (fname.empty()) return;
    fs::path dst = dstDir / fname;

    auto srcSize = fs::file_size(src, ec);
    if (ec) srcSize = 0;

    if (fs::exists(dst, ec)) {
        auto dstSize = fs::file_size(dst, ec);
        if (!ec && dstSize == srcSize && srcSize > 0) {
            return; // Identical filename & size already archived in Samples\ -> skip redundant copy
        }
        // Different sample with the same filename -> append _2, _3, ... so nothing is overwritten
        fs::path stem = src.stem();
        fs::path ext  = src.extension();
        for (int n = 2; n <= 999; ++n) {
            fs::path cand = dstDir / (stem.native() + fs::path("_" + std::to_string(n)).native() + ext.native());
            if (!fs::exists(cand, ec)) {
                dst = cand;
                break;
            }
            auto candSize = fs::file_size(cand, ec);
            if (!ec && candSize == srcSize && srcSize > 0) {
                return;
            }
        }
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
}
constexpr float kTwoPi = 6.28318530717958647692f;

// Exact SP-303 Pattern BPM knob discretization (manual p. 43 & 45):
// 40..60 even, 61..159 every 1, 160..180 even, 180..200 = {180,183,186,190,193,196,200}
int knobToPatternBpm(float norm01) {
    static const std::vector<int> kBpms = []() {
        std::vector<int> v;
        for (int b = 40; b <= 60; b += 2) v.push_back(b);
        for (int b = 61; b <= 159; ++b) v.push_back(b);
        for (int b = 160; b <= 180; b += 2) v.push_back(b);
        for (int b : {183, 186, 190, 193, 196, 200}) v.push_back(b);
        return v;
    }();
    int idx = std::clamp(static_cast<int>(std::round(norm01 * static_cast<float>(kBpms.size() - 1))),
                         0, static_cast<int>(kBpms.size() - 1));
    return kBpms[idx];
}

// Exact SP-303 Pattern Length knob discretization (manual p. 45):
// 1..20 by 1 measure; 24..99 by 4 measures (plus 99 max)
int knobToPatternLength(float norm01) {
    static const std::vector<int> kLens = []() {
        std::vector<int> v;
        for (int m = 1; m <= 20; ++m) v.push_back(m);
        for (int m = 24; m <= 96; m += 4) v.push_back(m);
        v.push_back(99);
        return v;
    }();
    int idx = std::clamp(static_cast<int>(std::round(norm01 * static_cast<float>(kLens.size() - 1))),
                         0, static_cast<int>(kLens.size() - 1));
    return kLens[idx];
}

QuantizeMode knobToQuantize(float norm01) {
    int i = std::clamp(static_cast<int>(norm01 * 5.0f), 0, 4);
    return static_cast<QuantizeMode>(i);
}

std::string quantizeLabel(QuantizeMode q) {
    switch (q) {
        case QuantizeMode::Off:  return "oFF";
        case QuantizeMode::Q4:   return "  4";
        case QuantizeMode::Q8:   return "  8";
        case QuantizeMode::Q8_3: return "8-3";
        case QuantizeMode::Q16:  return " 16";
    }
    return "oFF";
}

int padControlToLocal(int ctrlId) {
    if (ctrlId >= ui::PAD_1 && ctrlId <= ui::PAD_4) return ctrlId - ui::PAD_1;
    if (ctrlId >= ui::PAD_5 && ctrlId <= ui::PAD_8) return 4 + (ctrlId - ui::PAD_5);
    return -1;
}

int localPadToControl(int localPad) {
    if (localPad >= 0 && localPad <= 3) return ui::PAD_1 + localPad;
    if (localPad >= 4 && localPad <= 7) return ui::PAD_5 + (localPad - 4);
    return -1;
}

int bankControlToIdx(int ctrlId) {
    if (ctrlId >= ui::BTN_BANK_A && ctrlId <= ui::BTN_BANK_D) return ctrlId - ui::BTN_BANK_A;
    return -1;
}

} // namespace

SP303Machine::SP303Machine() {
    songSteps_.fill(-1);
    initDefaultFxKnobs();
    // Open completely empty — zero preloaded samples and zero preloaded patterns!
    for (auto& s : samples_) s.clear();
    for (auto& p : patterns_) p.clear();
    currentPad_ = 0;
    powerOn(false);
    savedProjectHash_ = computeProjectStateHashLocked();
}

void SP303Machine::initDefaultFxKnobs() {
    for (auto& k : fxKnobStore_) k = {0.5f, 0.5f, 0.5f};
    // Musical factory defaults for key effects
    fxKnobStore_[static_cast<int>(EffectType::FilterDrive)] = {0.72f, 0.25f, 0.20f};
    fxKnobStore_[static_cast<int>(EffectType::Pitch)]       = {0.50f, 0.15f, 0.65f};
    fxKnobStore_[static_cast<int>(EffectType::Delay)]       = {0.35f, 0.45f, 0.55f};
    fxKnobStore_[static_cast<int>(EffectType::VinylSim)]    = {0.62f, 0.28f, 0.35f}; // Signature 303 Vinyl Sim!
    fxKnobStore_[static_cast<int>(EffectType::Isolator)]    = {0.50f, 0.50f, 0.50f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx1_Reverb)] = {0.55f, 0.60f, 0.45f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx2_TapeEcho)]={0.45f, 0.52f, 0.50f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx13_Equalizer)]={0.5f, 0.5f, 0.5f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx14_LoFi)]  = {0.45f, 0.40f, 0.35f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx17_Slicer)]= {0.00f, 0.35f, 0.25f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx19_ChromaticPS)]={0.50f, 0.79f, 0.50f};
    fxKnobStore_[static_cast<int>(EffectType::Mfx21_CenterCancel)]={0.50f, 0.55f, 0.35f};
}

void SP303Machine::powerOn(bool skipBootDelay) {
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.reset();
    fx_.reset();
    poweredOn_ = true;
    patternPlaying_ = false;
    playingPatternIdx_ = -1;
    songPlaying_ = false;
    songCurrentStep_ = -1;
    patternSelectMode_ = false;
    activeSampleBank_ = 0;
    activePatternBank_ = 0;
    activeEffect_ = EffectType::None;
    fxAllPads_ = false;
    effectGrabActive_ = false;
    extSourceActive_ = false;
    markWaitingEnd_ = false;
    tempDisplayTimer_ = 0.0;
    peakMeter_ = 0.0f;
    peakHoldTimer_ = 0.0f;

    // Check authentic BOSS SP-303 Power-On Boot Key Combos (manual p. 65)!
    if (btnHeld_[ui::BTN_CANCEL] && btnHeld_[ui::BTN_REMAIN] && btnHeld_[ui::BTN_DEL]) {
        if (internalProtect_) {
            mode_ = MachineMode::Normal;
            showTempDisplay("Prt", 1.8);
            return;
        }
        mode_ = MachineMode::BootInitConfirm;
        return;
    }
    if (btnHeld_[ui::BTN_CANCEL]) {
        internalProtect_ = false;
        showTempDisplay("oFF", 1.2);
    } else if (btnHeld_[ui::BTN_REMAIN]) {
        internalProtect_ = true;
        showTempDisplay("Prt", 1.2);
    } else if (btnHeld_[ui::BTN_TIME_BPM]) {
        mode_ = MachineMode::BootMidiSyncEdit;
        return;
    } else if (btnHeld_[ui::PAD_EXT_SOURCE] && btnHeld_[ui::PAD_HOLD]) {
        midiChannel_ = 10;
        rhythmModuleMap_ = true;
        showTempDisplay("r10", 1.4);
    } else if (btnHeld_[ui::PAD_EXT_SOURCE]) {
        midiChannel_ = 1;
        midiSyncMode_ = MidiSyncMode::Auto;
        rhythmModuleMap_ = false;
        showTempDisplay("Ch1", 1.4);
    } else {
        // Check Pad 1..8 (+ optional HOLD) for MIDI channel 1..16 (manual p. 53)
        for (int p = 0; p < 8; ++p) {
            if (btnHeld_[localPadToControl(p)]) {
                midiChannel_ = (btnHeld_[ui::PAD_HOLD] ? 9 : 1) + p;
                char buf[8];
                std::snprintf(buf, sizeof(buf), "C%2d", midiChannel_);
                showTempDisplay(buf, 1.4);
                break;
            }
        }
    }

    if (skipBootDelay) {
        mode_ = MachineMode::Normal;
        bootTimerSec_ = 0.0;
    } else {
        mode_ = MachineMode::Booting;
        bootTimerSec_ = 1.15; // Displays "303" with blinking dots (manual p. 12)
    }

    // Check if SmartMedia card directory has SMPL0001.WAV..SMPL0008.WAV or .AIF ready to import (manual p. 52)
    if (cardInserted_ && !smartMediaDir_.empty()) {
        bool hasWav = false, hasAif = false;
        for (int i = 1; i <= 8; ++i) {
            char fnW[32], fnA[32];
            std::snprintf(fnW, sizeof(fnW), "SMPL%04d.WAV", i);
            std::snprintf(fnA, sizeof(fnA), "SMPL%04d.AIF", i);
            if (fs::exists(fs::path(smartMediaDir_) / fnW)) hasWav = true;
            if (fs::exists(fs::path(smartMediaDir_) / fnA)) hasAif = true;
        }
        if (hasWav || hasAif) {
            pendingOpIsPattern_ = !hasWav; // false = WAV ("UAU"), true = AIF ("AiF")
            mode_ = MachineMode::CardImportSelectBank;
            bootTimerSec_ = 0.0;
        }
    }
}

void SP303Machine::powerOff() {
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.stopAll();
    fx_.reset();
    poweredOn_ = false;
    patternPlaying_ = false;
    mode_ = MachineMode::PowerOff;
}

void SP303Machine::clearAllData() {
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.stopAll();
    fx_.reset();
    for (auto& s : samples_) s.clear();
    for (auto& p : patterns_) p.clear();
    padArchivedInSamplesDir_.fill(false);
    songSteps_.fill(-1);
    songPlaying_ = false;
    songCurrentStep_ = -1;
    currentPad_ = 0;
    activeSampleBank_ = 0;
    activePatternBank_ = 0;
    patternBpm_ = 92.0f;
    patternPlaying_ = false;
    playingPatternIdx_ = -1;
    patternSelectMode_ = false;
    mode_ = MachineMode::Normal;
    savedProjectHash_ = computeProjectStateHashLocked();
    showTempDisplay("CLr", 1.0);
}

void SP303Machine::resetFactoryData() {
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.stopAll();
    for (auto& s : samples_) s.clear();
    for (auto& p : patterns_) p.clear();
    padArchivedInSamplesDir_.fill(false);
    populateFactoryBankA(samples_, patterns_);
    currentPad_ = 0;
    samples_[0].fxAssign = true;
    activeSampleBank_ = 0;
    activePatternBank_ = 0;
    patternBpm_ = 92.0f;
    patternPlaying_ = false;
    patternSelectMode_ = false;
    mode_ = MachineMode::Normal;
    showTempDisplay("303", 1.0);
}

void SP303Machine::showTempDisplay(const std::string& text, double seconds, bool blinkDots) {
    tempDisplayText_ = text;
    tempDisplayTimer_ = seconds;
    tempDisplayBlinkDots_ = blinkDots;
}

void SP303Machine::setDisplayText(Display3Seg& disp, const std::string& s) const {
    disp.chars[0] = disp.chars[1] = disp.chars[2] = ' ';
    disp.dots[0] = disp.dots[1] = disp.dots[2] = false;
    int pos = 0;
    for (size_t i = 0; i < s.size() && pos < 3; ++i) {
        if (s[i] == '.' && pos > 0) {
            disp.dots[pos - 1] = true;
        } else {
            disp.chars[pos++] = s[i];
        }
    }
}

double SP303Machine::usedStdMonoSeconds(bool card) const {
    double sum = 0.0;
    int start = card ? 16 : 0;
    for (int i = start; i < start + 16; ++i) {
        sum += samples_[i].stdMonoSecondsUsed();
    }
    if (card) {
        for (const auto& b : sampleBackups_) {
            if (!b.used) continue;
            for (const auto& s : b.banksAB) sum += s.stdMonoSecondsUsed();
        }
    }
    return sum;
}

double SP303Machine::remainingStdMonoSeconds(bool card) const {
    if (unlimitedMemory_) return card ? 1980.0 : 300.0;
    double cap = card ? kCard64MBCapacityStdMonoSec : kInternalCapacityStdMonoSec;
    return std::max(0.0, cap - usedStdMonoSeconds(card));
}

bool SP303Machine::checkWriteProtected(bool isCardOp) {
    if (isCardOp && cardWriteProtect_) {
        showTempDisplay("Prt", 1.5);
        return true;
    }
    if (!isCardOp && internalProtect_) {
        showTempDisplay("Prt", 1.5);
        return true;
    }
    return false;
}

void SP303Machine::startBusyAnimation(double sec, MachineMode nextMode) {
    mode_ = MachineMode::BusyProgress;
    busyTotalSec_ = std::max(0.15, sec);
    busyTimerSec_ = busyTotalSec_;
    busyNextMode_ = nextMode;
}

float SP303Machine::computeSyncBpm() const {
    if (patternPlaying_ || mode_ == MachineMode::PatternRecActive) return patternBpm_;
    // Manual p. 24 (*1) & p. 26 (*3): sync to longest sample to which effect is applied
    double longestDur = 0.0;
    float bestBpm = patternBpm_;
    for (int i = 0; i < kTotalPads; ++i) {
        if (samples_[i].hasData && (fxAllPads_ || samples_[i].fxAssign)) {
            double d = samples_[i].durationSeconds();
            if (d > longestDur) {
                longestDur = d;
                bestBpm = samples_[i].originalBpm;
            }
        }
    }
    return std::clamp(bestBpm, 40.0f, 200.0f);
}

int SP303Machine::quantizeTick(int rawTick, int totalTicks) const {
    if (totalTicks <= 0) return 0;
    int grid = 1;
    switch (quantizeMode_) {
        case QuantizeMode::Off:  return ((rawTick % totalTicks) + totalTicks) % totalTicks;
        case QuantizeMode::Q4:   grid = 96; break;
        case QuantizeMode::Q8:   grid = 48; break;
        case QuantizeMode::Q8_3: grid = 32; break;
        case QuantizeMode::Q16:  grid = 24; break;
    }
    int q = ((rawTick + grid / 2) / grid) * grid;
    return ((q % totalTicks) + totalTicks) % totalTicks;
}

void SP303Machine::setHostSampleRate(double sr) {
    std::lock_guard<std::mutex> lock(mutex_);
    double clamped = std::clamp(sr, 8000.0, 192000.0);
    if (std::fabs(clamped - hostSampleRate_) > 0.5) {
        hostSampleRate_ = clamped;
        fx_.setSampleRate(static_cast<float>(hostSampleRate_));
    }
}

int SP303Machine::snapFrameToZeroCrossing(const SampleSlot& slot, int targetFrame, int radiusFrames) {
    const int total = slot.totalFrames();
    if (!slot.hasData || total <= 2) return std::clamp(targetFrame, 0, total);
    targetFrame = std::clamp(targetFrame, 0, total);
    if (targetFrame == 0 || targetFrame == total) return targetFrame;

    auto sampleAt = [&](int idx) -> float {
        idx = std::clamp(idx, 0, total - 1);
        float l = slot.left[idx];
        if (slot.isStereo && static_cast<int>(slot.right.size()) == total) {
            return 0.5f * (l + slot.right[idx]);
        }
        return l;
    };

    const int lo = std::max(1, targetFrame - radiusFrames);
    const int hi = std::min(total - 1, targetFrame + radiusFrames);
    int bestFrame = targetFrame;
    int bestDist = radiusFrames + 1;
    float bestMag = 1e9f;

    for (int i = lo; i <= hi; ++i) {
        float prev = sampleAt(i - 1);
        float curr = sampleAt(i);
        // True zero crossing or silence floor
        if ((prev <= 0.0f && curr >= 0.0f) || (prev >= 0.0f && curr <= 0.0f)) {
            int cand = (std::fabs(prev) < std::fabs(curr)) ? (i - 1) : i;
            int dist = std::abs(cand - targetFrame);
            float mag = std::fabs(sampleAt(cand));
            if (dist < bestDist || (dist == bestDist && mag < bestMag)) {
                bestDist = dist;
                bestMag = mag;
                bestFrame = cand;
            }
        }
    }
    return bestFrame;
}

int SP303Machine::computePreciseMarkFrame(int padIdx, const SampleSlot& s) const {
    double playFrame = 0.0;
    bool isRev = false;
    if (!voices_.currentPadPlayheadInfo(padIdx, playFrame, isRev)) {
        return isRev ? 0 : s.totalFrames();
    }
    // Sub-block real-time latency interpolation:
    // If pressed during a live audio callback window (0.5ms .. blockDuration), interpolate exact
    // audible frame inside the current hardware buffer instead of quantizing to block end!
    if (hasBlockSteadyTime_ && lastBlockFrames_ > 0 && lastBlockFrames_ <= 2048 && hostSampleRate_ > 0.0) {
        double blockDur = static_cast<double>(lastBlockFrames_) / hostSampleRate_;
        double sinceBlock = std::chrono::duration<double>(std::chrono::steady_clock::now() - lastBlockSteadyTime_).count();
        if (sinceBlock >= 0.0004 && sinceBlock <= blockDur) {
            double remainingSec = blockDur - sinceBlock;
            double offsetFrames = remainingSec * static_cast<double>(s.sampleRate);
            playFrame += isRev ? offsetFrames : -offsetFrames;
        }
    }
    int raw = std::clamp(static_cast<int>(std::round(playFrame)), 0, s.totalFrames());
    int snapRadius = std::max(16, s.sampleRate / 700); // ~1.4 ms anti-click zero-crossing snap
    return snapFrameToZeroCrossing(s, raw, snapRadius);
}

void SP303Machine::fireMetronomeClick(bool downbeat) {
    metroClickFreq_ = downbeat ? 1560.0f : 1040.0f;
    metroClickSamplesLeft_ = std::max(1, static_cast<int>(0.022 * hostSampleRate_));
    metroClickPhase_ = 0.f;
}

void SP303Machine::startSamplingNow() {
    recBufL_.clear();
    recBufR_.clear();
    recDecimAccum_ = 0.0;
    recLpStateL_ = recLpStateR_ = 0.f;
    mode_ = (mode_ == MachineMode::ResampleArmed) ? MachineMode::ResamplingActive : MachineMode::SamplingActive;
    showTempDisplay("rEC", 0.8);
}

void SP303Machine::finishSampling(bool autoPlay) {
    if (recTargetPad_ < 0 || recTargetPad_ >= kTotalPads) {
        mode_ = MachineMode::Normal;
        return;
    }
    int targetPad = recTargetPad_;
    SampleSlot& dst = samples_[targetPad];
    dst.clear();
    padArchivedInSamplesDir_[targetPad] = false;
    if (!recBufL_.empty()) {
        dst.hasData = true;
        dst.grade = recGrade_;
        dst.sampleRate = gradeSampleRate(recGrade_);
        dst.isStereo = recStereo_;
        dst.left = std::move(recBufL_);
        if (recStereo_) dst.right = std::move(recBufR_);
        dst.startFrame = 0;
        dst.endFrame = dst.totalFrames();
        dst.level = 127;
        dst.gateMode = false;
        dst.loopMode = false;
        dst.reverseMode = false;

        // If BPM was specified beforehand, auto-snap End Point to closest beat & light MARK (manual p. 30-31)!
        if (recPreBpm_ >= 40.0f) {
            double secPerBeat = 60.0 / static_cast<double>(recPreBpm_);
            double dur = dst.durationSeconds();
            int beats = std::max(1, static_cast<int>(std::floor(dur / secPerBeat)));
            int endF = std::clamp(static_cast<int>(std::round(beats * secPerBeat * dst.sampleRate)),
                                  std::min(dst.totalFrames(), dst.sampleRate / 10), dst.totalFrames());
            dst.endFrame = snapFrameToZeroCrossing(dst, endF, std::max(16, dst.sampleRate / 700));
            dst.markActive = (dst.endFrame < dst.totalFrames());
            dst.originalBpm = recPreBpm_;
        } else {
            dst.markActive = false;
            dst.originalBpm = estimateBpmFromDuration(dst.durationSeconds());
        }
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(dst.originalBpm)));
        showTempDisplay(buf, 1.5);
    }

    // Manual p. 28/33: effects turn off when sampling/resampling finishes, bank switches to dest bank
    activeEffect_ = EffectType::None;
    fx_.setEffect(EffectType::None);
    activeSampleBank_ = targetPad / 8;
    currentPad_ = targetPad;
    recTargetPad_ = -1;
    recPreBpm_ = 0.0f;
    mode_ = MachineMode::Normal;

    if (autoPlay && dst.hasData) {
        voices_.triggerPad(targetPad, dst, 1.0f, false, btnHeld_[ui::PAD_HOLD]);
    }
}

void SP303Machine::handleTapTempo() {
    auto now = std::chrono::steady_clock::now();
    if (tapCount_ > 0) {
        double gap = std::chrono::duration<double>(now - tapTimesSteady_[tapCount_ - 1]).count();
        if (gap > 2.2) tapCount_ = 0;
    }
    if (tapCount_ < 4) {
        tapTimesSteady_[tapCount_++] = now;
    } else {
        tapTimesSteady_[0] = tapTimesSteady_[1];
        tapTimesSteady_[1] = tapTimesSteady_[2];
        tapTimesSteady_[2] = tapTimesSteady_[3];
        tapTimesSteady_[3] = now;
    }
    // Start estimating immediately from 2+ taps, averaging up to the last 4 taps for rock-solid precision!
    if (tapCount_ >= 2) {
        double totalSpan = std::chrono::duration<double>(tapTimesSteady_[tapCount_ - 1] - tapTimesSteady_[0]).count();
        double avgInterval = totalSpan / static_cast<double>(tapCount_ - 1);
        if (avgInterval > 0.25 && avgInterval < 1.6) {
            float bpm = std::clamp(static_cast<float>(std::round(60.0 / avgInterval)), 40.0f, 200.0f);
            if (mode_ == MachineMode::SampleStandbyArmed) {
                recPreBpm_ = bpm;
            } else {
                patternBpm_ = bpm;
            }
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(bpm));
            showTempDisplay(buf, 1.4);
        }
    }
}

void SP303Machine::handleEffectButtonDown(EffectType fxType, int /*ctrlId*/) {
    // Hold REMAIN + press Effect button => toggle ALL 32 PADS FX mode (manual p. 23)!
    if (btnHeld_[ui::BTN_REMAIN]) {
        if (activeEffect_ == fxType && fxAllPads_) {
            fxAllPads_ = false;
        } else {
            activeEffect_ = fxType;
            fxAllPads_ = true;
            fx_.setEffect(fxType);
            auto& k = fxKnobStore_[static_cast<int>(fxType)];
            fx_.setKnobs(k[0], k[1], k[2]);
            knobs_[ui::KNOB_CTRL1] = k[0];
            knobs_[ui::KNOB_CTRL2] = k[1];
            knobs_[ui::KNOB_CTRL3] = k[2];
        }
        return;
    }

    // Hold TAP TEMPO + press Effect button => EFFECT GRAB momentary mode (manual p. 22)!
    if (btnHeld_[ui::BTN_TAP_TEMPO]) {
        if (!effectGrabActive_) {
            grabPrevEffect_ = activeEffect_;
            effectGrabActive_ = true;
        }
        activeEffect_ = fxType;
        fx_.setEffect(fxType);
        auto& k = fxKnobStore_[static_cast<int>(fxType)];
        fx_.setKnobs(k[0], k[1], k[2]);
        return;
    }

    // Normal toggle on/off
    if (activeEffect_ == fxType) {
        activeEffect_ = EffectType::None;
        fxAllPads_ = false;
        fx_.setEffect(EffectType::None);
    } else {
        activeEffect_ = fxType;
        fx_.setEffect(fxType);
        auto& k = fxKnobStore_[static_cast<int>(fxType)];
        fx_.setKnobs(k[0], k[1], k[2]);
        knobs_[ui::KNOB_CTRL1] = k[0];
        knobs_[ui::KNOB_CTRL2] = k[1];
        knobs_[ui::KNOB_CTRL3] = k[2];
        if (isMfx(fxType)) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%3d", selectedMfx_);
            showTempDisplay(buf, 1.0);
        }
        // Ensure at least current pad has FX assigned if none do
        bool anyAssigned = fxAllPads_ || extSourceFxAssign_;
        for (const auto& s : samples_) if (s.fxAssign) { anyAssigned = true; break; }
        if (!anyAssigned && currentPad_ >= 0 && currentPad_ < kTotalPads) {
            samples_[currentPad_].fxAssign = true;
        }
    }
}

void SP303Machine::handleEffectButtonUp(EffectType fxType, int /*ctrlId*/) {
    if (effectGrabActive_ && activeEffect_ == fxType) {
        effectGrabActive_ = false;
        activeEffect_ = grabPrevEffect_;
        fx_.setEffect(activeEffect_);
    }
}

void SP303Machine::handlePadPressNormal(int localPad, float velocity) {
    int globalPad = activeSampleBank_ * 8 + localPad;

    // Hold REMAIN + press pad => toggle per-pad FX routing & set current pad (manual p. 22)!
    if (btnHeld_[ui::BTN_REMAIN]) {
        if (!fxAllPads_) {
            samples_[globalPad].fxAssign = !samples_[globalPad].fxAssign;
        }
        currentPad_ = globalPad;
        return;
    }

    // Hold MARK + press pad => Adjusting ONLY End Point (manual p. 39)!
    if (btnHeld_[ui::BTN_MARK] && samples_[globalPad].hasData) {
        currentPad_ = globalPad;
        markTempStartFrame_ = 0;
        markWaitingEnd_ = true;
        samples_[globalPad].markActive = false;
        voices_.triggerPad(globalPad, samples_[globalPad], velocity, false, btnHeld_[ui::PAD_HOLD]);
        showTempDisplay("---", 1.2);
        return;
    }

    // If we were waiting for End Point in MARK mode and press the same pad again => Start Point only (manual p. 39-40)!
    if (markWaitingEnd_ && globalPad == currentPad_ && samples_[globalPad].hasData) {
        SampleSlot& s = samples_[globalPad];
        s.startFrame = markTempStartFrame_;
        s.endFrame = s.totalFrames();
        s.markActive = (s.startFrame > 0);
        s.originalBpm = estimateBpmFromDuration(static_cast<double>(s.endFrame - s.startFrame) / s.sampleRate);
        markWaitingEnd_ = false;
        voices_.stopPad(globalPad);
        return;
    }

    currentPad_ = globalPad;
    // Update active FX default pad if no multi-pad selection active
    if (activeEffect_ != EffectType::None && !fxAllPads_) {
        int assignedCount = 0;
        for (const auto& s : samples_) if (s.fxAssign) ++assignedCount;
        if (assignedCount <= 1) {
            for (auto& s : samples_) s.fxAssign = false;
            samples_[globalPad].fxAssign = true;
        }
    }

    if (samples_[globalPad].hasData) {
        bool resamp = (mode_ == MachineMode::ResamplingActive);
        voices_.triggerPad(globalPad, samples_[globalPad], velocity, resamp, btnHeld_[ui::PAD_HOLD]);
    }
}

void SP303Machine::handlePadReleaseNormal(int localPad) {
    int globalPad = activeSampleBank_ * 8 + localPad;
    if (markWaitingEnd_ && globalPad == currentPad_ && samples_[globalPad].gateMode) {
        SampleSlot& s = samples_[globalPad];
        s.startFrame = markTempStartFrame_;
        s.endFrame = s.totalFrames();
        s.markActive = (s.startFrame > 0);
        markWaitingEnd_ = false;
    }
    if (globalPad >= 0 && globalPad < kTotalPads) {
        voices_.releasePad(globalPad, samples_[globalPad]);
    }
}

void SP303Machine::onButtonDown(int controlId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (controlId < 0 || controlId >= ui::kControlCount) return;
    btnHeld_[controlId] = true;
    if (!poweredOn_ || mode_ == MachineMode::Booting || mode_ == MachineMode::BusyProgress) return;

    int localPad = padControlToLocal(controlId);
    int bankIdx  = bankControlToIdx(controlId);

    // Boot-time special utility modes
    if (mode_ == MachineMode::BootMidiSyncEdit) {
        if (controlId == ui::BTN_TIME_BPM || controlId == ui::BTN_CANCEL) {
            mode_ = MachineMode::Normal;
        }
        return;
    }
    if (mode_ == MachineMode::BootInitConfirm) {
        if (controlId == ui::BTN_REC) {
            for (int i = 0; i < 16; ++i) { samples_[i].clear(); patterns_[i].clear(); }
            internalProtect_ = false;
            startBusyAnimation(0.7, MachineMode::Normal);
        } else if (controlId == ui::BTN_CANCEL) {
            mode_ = MachineMode::Normal;
        }
        return;
    }

    // SmartMedia WAV/AIFF Boot Import flow (manual p. 52)
    if (mode_ == MachineMode::CardImportSelectBank) {
        if (bankIdx >= 0) {
            if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
            activeSampleBank_ = bankIdx;
            mode_ = MachineMode::CardImportConfirm;
        } else if (controlId == ui::BTN_CANCEL) {
            mode_ = MachineMode::Normal;
        }
        return;
    }
    if (mode_ == MachineMode::CardImportConfirm) {
        if (controlId == ui::BTN_REC) {
            // Execute import from smartMediaDir_
            bool anyLoaded = false;
            bool tryWav = !pendingOpIsPattern_;
            for (int p = 0; p < 8; ++p) {
                char fn[32];
                std::snprintf(fn, sizeof(fn), tryWav ? "SMPL%04d.WAV" : "SMPL%04d.AIF", p + 1);
                fs::path fp = fs::path(smartMediaDir_) / fn;
                if (fs::exists(fp)) {
                    SampleSlot tmp;
                    if (loadAudioFileToSlot(fp.string(), tmp, SamplingGrade::Standard, false)) {
                        if (tmp.durationSeconds() >= 0.095) { // Manual p. 52: >=100ms
                            samples_[activeSampleBank_ * 8 + p] = std::move(tmp);
                            anyLoaded = true;
                        }
                    }
                }
            }
            if (anyLoaded) startBusyAnimation(0.55, MachineMode::Normal);
            else mode_ = MachineMode::Normal;
        } else if (controlId == ui::BTN_CANCEL) {
            mode_ = MachineMode::Normal;
        }
        return;
    }

    // Global CANCEL combinations (checked first!)
    if (controlId == ui::BTN_CANCEL) {
        if (mode_ == MachineMode::Normal) {
            if (patternPlaying_ || songPlaying_) {
                patternPlaying_ = false;
                playingPatternIdx_ = -1;
                songPlaying_ = false;
                songCurrentStep_ = -1;
            }
            markWaitingEnd_ = false;
            return;
        }
        // Cancel any active workflow cleanly
        if (mode_ == MachineMode::EditStartEndLevel &&
            currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
            SampleSlot& s = samples_[currentPad_];
            s.startFrame = editOrigStartFrame_;
            s.endFrame = editOrigEndFrame_;
            s.markActive = editOrigMarkActive_;
            s.originalBpm = estimateBpmFromDuration(static_cast<double>(s.playEnd() - s.playStart()) / s.sampleRate);
        }
        if (mode_ == MachineMode::SamplingActive || mode_ == MachineMode::ResamplingActive) {
            recBufL_.clear(); recBufR_.clear();
        }
        patternEraseMode_ = false;
        recLengthEdit_ = recQuantizeEdit_ = recMetronomeLevelEdit_ = recTimeBpmEdit_ = false;
        mode_ = MachineMode::Normal;
        return;
    }

    // Hold CANCEL combos (manual p. 64-65 Chart of Operations!)
    if (btnHeld_[ui::BTN_CANCEL] && mode_ == MachineMode::Normal) {
        // [CANCEL] + [REC] => Auto Sampling threshold setting (-0-..-8-)
        if (controlId == ui::BTN_REC && !patternSelectMode_) {
            mode_ = MachineMode::AutoSampleThresholdEdit;
            char buf[8]; std::snprintf(buf, sizeof(buf), "-%d-", autoSampleThreshold_);
            showTempDisplay(buf, 2.0);
            return;
        }
        // [CANCEL] + [DEL] => Delete ALL samples or patterns ("dAL")
        if (controlId == ui::BTN_DEL) {
            pendingOpIsPattern_ = patternSelectMode_;
            mode_ = MachineMode::DeleteAllSelectMem;
            return;
        }
        // [CANCEL] + [REMAIN] => Format Memory Card ("FMt")
        if (controlId == ui::BTN_REMAIN) {
            if (!cardInserted_) { showTempDisplay("Err", 1.2); return; }
            mode_ = MachineMode::CardFormatSelectBank;
            return;
        }
        // [CANCEL] + BANK C/D => Sample Save / Pattern Save to Card Backup Area 1..7
        if (bankIdx == 2 || bankIdx == 3) {
            if (!cardInserted_ || !cardFormatted_) { showTempDisplay("Err", 1.2); return; }
            if (checkWriteProtected(true)) return;
            pendingOpIsPattern_ = patternSelectMode_;
            mode_ = MachineMode::CardSaveSelectArea;
            return;
        }
        // [CANCEL] + BANK A/B => Sample Load / Pattern Load from Card Backup Area 1..7
        if (bankIdx == 0 || bankIdx == 1) {
            if (!cardInserted_ || !cardFormatted_) { showTempDisplay("Err", 1.2); return; }
            if (checkWriteProtected(false)) return;
            pendingOpIsPattern_ = patternSelectMode_;
            bool anyUsed = false;
            for (int i = 0; i < kBackupSets; ++i) {
                if (pendingOpIsPattern_ ? patternBackups_[i].used : sampleBackups_[i].used) anyUsed = true;
            }
            if (!anyUsed) { showTempDisplay("EMP", 1.4); return; }
            mode_ = MachineMode::CardLoadSelectArea;
            return;
        }
    }

    // Hold DEL + press REC => Exchange pads ("CHG", manual p. 34 & 47)!
    if (btnHeld_[ui::BTN_DEL] && controlId == ui::BTN_REC && mode_ == MachineMode::Normal) {
        pendingOpIsPattern_ = patternSelectMode_;
        pendingPadA_ = pendingPadB_ = -1;
        mode_ = MachineMode::ExchangeSelectFirst;
        return;
    }

    // ---- Mode-specific state machines ----
    switch (mode_) {
        case MachineMode::AutoSampleThresholdEdit:
            if (controlId == ui::BTN_REC) mode_ = MachineMode::Normal;
            return;

        case MachineMode::CardFormatSelectBank:
            if (bankIdx == 2 || bankIdx == 3) {
                if (checkWriteProtected(true)) { mode_ = MachineMode::Normal; return; }
                mode_ = MachineMode::CardFormatConfirm;
            }
            return;

        case MachineMode::CardFormatConfirm:
            if (controlId == ui::BTN_DEL) {
                for (int i = 16; i < 32; ++i) { samples_[i].clear(); patterns_[i].clear(); }
                for (auto& b : sampleBackups_) b.used = false;
                for (auto& b : patternBackups_) b.used = false;
                cardFormatted_ = true;
                startBusyAnimation(0.55, MachineMode::Normal);
            }
            return;

        case MachineMode::CardSaveSelectArea:
            if (localPad >= 0 && localPad < kBackupSets) {
                pendingArea_ = localPad;
                mode_ = MachineMode::CardSaveConfirm;
            }
            return;

        case MachineMode::CardSaveConfirm:
            if (controlId == ui::BTN_REC && pendingArea_ >= 0 && pendingArea_ < kBackupSets) {
                if (pendingOpIsPattern_) {
                    patternBackups_[pendingArea_].used = true;
                    for (int i = 0; i < 16; ++i) patternBackups_[pendingArea_].banksAB[i] = patterns_[i];
                    showTempDisplay("P.SV", 0.6, true);
                } else {
                    sampleBackups_[pendingArea_].used = true;
                    for (int i = 0; i < 16; ++i) sampleBackups_[pendingArea_].banksAB[i] = samples_[i];
                    showTempDisplay("S.SV", 0.6, true);
                }
                startBusyAnimation(0.55, MachineMode::Normal);
            }
            return;

        case MachineMode::CardLoadSelectArea:
            if (localPad >= 0 && localPad < kBackupSets) {
                bool ok = pendingOpIsPattern_ ? patternBackups_[localPad].used : sampleBackups_[localPad].used;
                if (ok) {
                    pendingArea_ = localPad;
                    mode_ = MachineMode::CardLoadConfirm;
                }
            }
            return;

        case MachineMode::CardLoadConfirm:
            if (controlId == ui::BTN_REC && pendingArea_ >= 0 && pendingArea_ < kBackupSets) {
                voices_.stopAll();
                if (pendingOpIsPattern_) {
                    for (int i = 0; i < 16; ++i) patterns_[i] = patternBackups_[pendingArea_].banksAB[i];
                    showTempDisplay("P.Ld", 0.6, true);
                } else {
                    for (int i = 0; i < 16; ++i) samples_[i] = sampleBackups_[pendingArea_].banksAB[i];
                    showTempDisplay("S.Ld", 0.6, true);
                }
                startBusyAnimation(0.55, MachineMode::Normal);
            }
            return;

        case MachineMode::DeleteSelectPad:
            // DEL -> MARK => TRUNCATE ("trC", manual p. 41)!
            if (controlId == ui::BTN_MARK && !pendingOpIsPattern_ &&
                currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData &&
                samples_[currentPad_].markActive) {
                if (checkWriteProtected(currentPad_ >= 16)) { mode_ = MachineMode::Normal; return; }
                mode_ = MachineMode::TruncateConfirm;
                return;
            }
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                if (pendingOpIsPattern_) activePatternBank_ = bankIdx;
                else activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int idx = (pendingOpIsPattern_ ? activePatternBank_ : activeSampleBank_) * 8 + localPad;
                bool has = pendingOpIsPattern_ ? patterns_[idx].hasData : samples_[idx].hasData;
                if (has) {
                    if (checkWriteProtected(idx >= 16)) { mode_ = MachineMode::Normal; return; }
                    pendingPadA_ = idx;
                    mode_ = MachineMode::DeleteConfirm;
                }
            }
            return;

        case MachineMode::DeleteConfirm:
            if (controlId == ui::BTN_DEL && pendingPadA_ >= 0) {
                if (pendingOpIsPattern_) {
                    if (playingPatternIdx_ == pendingPadA_) { patternPlaying_ = false; playingPatternIdx_ = -1; }
                    patterns_[pendingPadA_].clear();
                } else {
                    voices_.stopPad(pendingPadA_);
                    samples_[pendingPadA_].clear();
                }
                pendingPadA_ = -1;
                startBusyAnimation(0.45, MachineMode::Normal);
            }
            return;

        case MachineMode::TruncateConfirm:
            if (controlId == ui::BTN_DEL && currentPad_ >= 0 && currentPad_ < kTotalPads) {
                voices_.stopPad(currentPad_);
                SampleSlot& s = samples_[currentPad_];
                int s0 = std::clamp(s.startFrame, 0, s.totalFrames());
                int s1 = std::clamp(s.endFrame, s0, s.totalFrames());
                if (s1 > s0) {
                    s.left = std::vector<float>(s.left.begin() + s0, s.left.begin() + s1);
                    if (s.isStereo && s.right.size() >= static_cast<size_t>(s1)) {
                        s.right = std::vector<float>(s.right.begin() + s0, s.right.begin() + s1);
                    }
                    s.startFrame = 0;
                    s.endFrame = s.totalFrames();
                    s.markActive = false;
                }
                startBusyAnimation(0.50, MachineMode::Normal);
            }
            return;

        case MachineMode::DeleteAllSelectMem:
            if (bankIdx >= 0) {
                bool isCard = (bankIdx >= 2);
                if (isCard && (!cardInserted_ || !cardFormatted_)) return;
                if (checkWriteProtected(isCard)) { mode_ = MachineMode::Normal; return; }
                pendingMemIsCard_ = isCard;
                mode_ = MachineMode::DeleteAllConfirm;
            }
            return;

        case MachineMode::DeleteAllConfirm:
            if (controlId == ui::BTN_DEL) {
                int start = pendingMemIsCard_ ? 16 : 0;
                if (pendingOpIsPattern_) {
                    patternPlaying_ = false; playingPatternIdx_ = -1;
                    for (int i = start; i < start + 16; ++i) patterns_[i].clear();
                    if (pendingMemIsCard_) for (auto& b : patternBackups_) b.used = false;
                } else {
                    voices_.stopAll();
                    for (int i = start; i < start + 16; ++i) samples_[i].clear();
                    if (pendingMemIsCard_) for (auto& b : sampleBackups_) b.used = false;
                }
                startBusyAnimation(0.55, MachineMode::Normal);
            }
            return;

        case MachineMode::ExchangeSelectFirst:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                if (pendingOpIsPattern_) activePatternBank_ = bankIdx; else activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                pendingPadA_ = (pendingOpIsPattern_ ? activePatternBank_ : activeSampleBank_) * 8 + localPad;
                mode_ = MachineMode::ExchangeSelectSecond;
            }
            return;

        case MachineMode::ExchangeSelectSecond:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                if (pendingOpIsPattern_) activePatternBank_ = bankIdx; else activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                pendingPadB_ = (pendingOpIsPattern_ ? activePatternBank_ : activeSampleBank_) * 8 + localPad;
                if (pendingPadB_ != pendingPadA_) mode_ = MachineMode::ExchangeConfirm;
            }
            return;

        case MachineMode::ExchangeConfirm:
            if (controlId == ui::BTN_REC && pendingPadA_ >= 0 && pendingPadB_ >= 0) {
                if (checkWriteProtected(pendingPadA_ >= 16) || checkWriteProtected(pendingPadB_ >= 16)) {
                    mode_ = MachineMode::Normal; return;
                }
                voices_.stopAll();
                if (pendingOpIsPattern_) std::swap(patterns_[pendingPadA_], patterns_[pendingPadB_]);
                else std::swap(samples_[pendingPadA_], samples_[pendingPadB_]);
                startBusyAnimation(0.50, MachineMode::Normal);
            }
            return;

        // ---- Sampling & Resampling Modes ----
        case MachineMode::SampleStandbySelectPad:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) {
                    if (cardInserted_ && !cardFormatted_) mode_ = MachineMode::CardFormatSelectBank;
                    return;
                }
                activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int idx = activeSampleBank_ * 8 + localPad;
                if (samples_[idx].hasData) return; // Can only sample into empty pad (manual p. 16)
                if (checkWriteProtected(idx >= 16)) { mode_ = MachineMode::Normal; return; }
                recTargetPad_ = idx;
                recPreBpm_ = 0.0f;
                mode_ = MachineMode::SampleStandbyArmed;
            }
            return;

        case MachineMode::SampleStandbyArmed:
            if (controlId == ui::BTN_LONG_LOFI) {
                recGrade_ = static_cast<SamplingGrade>((static_cast<int>(recGrade_) + 1) % 3);
                return;
            }
            if (controlId == ui::BTN_STEREO) { recStereo_ = !recStereo_; return; }
            if (controlId == ui::BTN_TIME_BPM) { recTimeBpmEdit_ = !recTimeBpmEdit_; return; }
            if (controlId == ui::BTN_TAP_TEMPO && recTimeBpmEdit_) { handleTapTempo(); return; }
            if (controlId == ui::BTN_FILTER_DRIVE) { handleEffectButtonDown(EffectType::FilterDrive, controlId); return; }
            if (controlId == ui::BTN_PITCH)        { handleEffectButtonDown(EffectType::Pitch, controlId); return; }
            if (controlId == ui::BTN_DELAY)        { handleEffectButtonDown(EffectType::Delay, controlId); return; }
            if (controlId == ui::BTN_VINYL_SIM)    { handleEffectButtonDown(EffectType::VinylSim, controlId); return; }
            if (controlId == ui::BTN_ISOLATOR)     { handleEffectButtonDown(EffectType::Isolator, controlId); return; }
            if (controlId == ui::BTN_MFX)          { handleEffectButtonDown(mfxFromNumber(selectedMfx_), controlId); return; }
            if (controlId == ui::BTN_REC) {
                recTimeBpmEdit_ = false;
                if (autoSampleThreshold_ > 0) {
                    mode_ = MachineMode::SampleWaitingAutoTrigger;
                } else {
                    startSamplingNow();
                }
            }
            return;

        case MachineMode::SampleWaitingAutoTrigger:
            if (controlId == ui::BTN_REC) startSamplingNow();
            return;

        case MachineMode::SamplingActive:
            if (controlId == ui::BTN_REC) {
                finishSampling(false);
            } else if (localPad >= 0 && (activeSampleBank_ * 8 + localPad) == recTargetPad_) {
                finishSampling(true); // Pressing sampling pad stops & auto-plays (manual p. 29)!
            }
            return;

        case MachineMode::ResampleSelectSource:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) { handlePadPressNormal(localPad); return; }
            if (controlId == ui::BTN_FILTER_DRIVE) { handleEffectButtonDown(EffectType::FilterDrive, controlId); return; }
            if (controlId == ui::BTN_PITCH)        { handleEffectButtonDown(EffectType::Pitch, controlId); return; }
            if (controlId == ui::BTN_DELAY)        { handleEffectButtonDown(EffectType::Delay, controlId); return; }
            if (controlId == ui::BTN_VINYL_SIM)    { handleEffectButtonDown(EffectType::VinylSim, controlId); return; }
            if (controlId == ui::BTN_ISOLATOR)     { handleEffectButtonDown(EffectType::Isolator, controlId); return; }
            if (controlId == ui::BTN_MFX)          { handleEffectButtonDown(mfxFromNumber(selectedMfx_), controlId); return; }
            if (controlId == ui::BTN_REC) {
                voices_.stopAll();
                mode_ = MachineMode::ResampleSelectDestPad;
            }
            return;

        case MachineMode::ResampleSelectDestPad:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int idx = activeSampleBank_ * 8 + localPad;
                if (samples_[idx].hasData) return;
                if (checkWriteProtected(idx >= 16)) { mode_ = MachineMode::Normal; return; }
                recTargetPad_ = idx;
                mode_ = MachineMode::ResampleArmed;
            }
            return;

        case MachineMode::ResampleArmed:
            if (controlId == ui::BTN_LONG_LOFI) {
                recGrade_ = static_cast<SamplingGrade>((static_cast<int>(recGrade_) + 1) % 3);
                return;
            }
            if (controlId == ui::BTN_STEREO) { recStereo_ = !recStereo_; return; }
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            // Press REC to arm triggers, or press any source pad to start resampling immediately (manual p. 33)!
            if (controlId == ui::BTN_REC) {
                showTempDisplay("rdY", 1.2);
                return;
            }
            if (localPad >= 0) {
                int srcIdx = activeSampleBank_ * 8 + localPad;
                if (srcIdx != recTargetPad_ && samples_[srcIdx].hasData) {
                    startSamplingNow();
                    voices_.triggerPad(srcIdx, samples_[srcIdx], 1.0f, true, btnHeld_[ui::PAD_HOLD]);
                }
            }
            return;

        case MachineMode::ResamplingActive:
            if (controlId == ui::BTN_REC) {
                voices_.stopAll();
                finishSampling(false);
                return;
            }
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int srcIdx = activeSampleBank_ * 8 + localPad;
                if (srcIdx != recTargetPad_ && samples_[srcIdx].hasData) {
                    voices_.triggerPad(srcIdx, samples_[srcIdx], 1.0f, true, btnHeld_[ui::PAD_HOLD]);
                }
            }
            return;

        // ---- Edit Start/End/Level & Edit Time/BPM ----
        case MachineMode::EditStartEndLevel:
            if (controlId == ui::BTN_START_END) {
                // Live Start/End edits are already applied; finalize BPM & return to Normal
                if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                    SampleSlot& s = samples_[currentPad_];
                    s.markActive = (s.startFrame > 0 || s.endFrame < s.totalFrames());
                    s.originalBpm = estimateBpmFromDuration(static_cast<double>(s.playEnd() - s.playStart()) / s.sampleRate);
                    char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(s.originalBpm)));
                    showTempDisplay(buf, 1.2);
                }
                mode_ = MachineMode::Normal;
                return;
            }
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            if (controlId == ui::BTN_LOOP && currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                samples_[currentPad_].loopMode = !samples_[currentPad_].loopMode;
                return;
            }
            if (controlId == ui::BTN_GATE && currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                samples_[currentPad_].gateMode = !samples_[currentPad_].gateMode;
                return;
            }
            if (controlId == ui::BTN_REVERSE && currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                samples_[currentPad_].reverseMode = !samples_[currentPad_].reverseMode;
                return;
            }
            if (controlId == ui::BTN_MARK && currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                SampleSlot& s = samples_[currentPad_];
                s.markActive = false;
                s.startFrame = 0;
                s.endFrame = s.totalFrames();
                editOrigStartFrame_ = 0;
                editOrigEndFrame_ = s.totalFrames();
                editOrigMarkActive_ = false;
                editWasMarked_ = false;
                editTouchedStart_ = editTouchedEnd_ = false;
                return;
            }
            if (localPad >= 0) {
                int prevPad = currentPad_;
                handlePadPressNormal(localPad);
                if (currentPad_ != prevPad && currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
                    SampleSlot& ns = samples_[currentPad_];
                    editOrigStartFrame_ = ns.playStart();
                    editOrigEndFrame_   = ns.playEnd();
                    editOrigMarkActive_ = ns.markActive;
                    editWasMarked_      = ns.markActive;
                    editTouchedStart_ = editTouchedEnd_ = false;
                    editFineOffsetStart_ = editFineOffsetEnd_ = 0;
                }
            }
            return;

        case MachineMode::EditTimeBpm:
            if (controlId == ui::BTN_TIME_BPM) {
                mode_ = MachineMode::Normal;
                return;
            }
            if (controlId == ui::BTN_TAP_TEMPO) {
                handleTapTempo();
                return;
            }
            if (localPad >= 0 && !patternSelectMode_) handlePadPressNormal(localPad);
            return;

        // ---- Pattern Recording Modes (manual p. 44-46) ----
        case MachineMode::PatternRecSelectPad:
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activePatternBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int pIdx = activePatternBank_ * 8 + localPad;
                if (checkWriteProtected(pIdx >= 16)) { mode_ = MachineMode::Normal; return; }
                recPatternIdx_ = pIdx;
                if (patterns_[pIdx].hasData) {
                    recPatternLen_ = patterns_[pIdx].lengthMeasures;
                } else {
                    recPatternLen_ = 2;
                    patterns_[pIdx].lengthMeasures = recPatternLen_;
                }
                recLengthEdit_ = recQuantizeEdit_ = recMetronomeLevelEdit_ = recTimeBpmEdit_ = false;
                mode_ = MachineMode::PatternRecStandby;
            }
            return;

        case MachineMode::PatternRecStandby:
            if (controlId == ui::BTN_START_END) {
                recMetronomeLevelEdit_ = !recMetronomeLevelEdit_;
                recLengthEdit_ = recQuantizeEdit_ = recTimeBpmEdit_ = false;
                return;
            }
            if (controlId == ui::BTN_TIME_BPM) {
                recTimeBpmEdit_ = !recTimeBpmEdit_;
                recLengthEdit_ = recQuantizeEdit_ = recMetronomeLevelEdit_ = false;
                return;
            }
            if (controlId == ui::BTN_LENGTH) {
                recLengthEdit_ = !recLengthEdit_;
                recQuantizeEdit_ = recMetronomeLevelEdit_ = recTimeBpmEdit_ = false;
                return;
            }
            if (controlId == ui::BTN_QUANTIZE) {
                recQuantizeEdit_ = !recQuantizeEdit_;
                recLengthEdit_ = recMetronomeLevelEdit_ = recTimeBpmEdit_ = false;
                return;
            }
            if (controlId == ui::BTN_TAP_TEMPO) { handleTapTempo(); return; }
            if (controlId == ui::BTN_REC) {
                recLengthEdit_ = recQuantizeEdit_ = recMetronomeLevelEdit_ = recTimeBpmEdit_ = false;
                patterns_[recPatternIdx_].lengthMeasures = recPatternLen_;
                countInBeatsLeft_ = 4;
                countInPhase_ = 0.0;
                fireMetronomeClick(true);
                mode_ = MachineMode::PatternRecCountIn;
            }
            return;

        case MachineMode::PatternRecCountIn:
            if (controlId == ui::BTN_REC) {
                mode_ = MachineMode::Normal;
            }
            return;

        case MachineMode::PatternRecActive:
            if (controlId == ui::BTN_REC) {
                // Save & exit pattern recording
                patterns_[recPatternIdx_].hasData = !patterns_[recPatternIdx_].events.empty();
                std::sort(patterns_[recPatternIdx_].events.begin(), patterns_[recPatternIdx_].events.end(),
                          [](const PatternEvent& a, const PatternEvent& b) { return a.tick < b.tick; });
                patternEraseMode_ = false;
                recQuantizeEdit_ = false;
                startBusyAnimation(0.35, MachineMode::Normal);
                return;
            }
            if (controlId == ui::BTN_DEL) {
                patternEraseMode_ = !patternEraseMode_;
                return;
            }
            if (controlId == ui::BTN_QUANTIZE) {
                recQuantizeEdit_ = !recQuantizeEdit_;
                return;
            }
            if (bankIdx >= 0) {
                if (bankIdx >= 2 && (!cardInserted_ || !cardFormatted_)) return;
                activeSampleBank_ = bankIdx;
                return;
            }
            if (localPad >= 0) {
                int gPad = activeSampleBank_ * 8 + localPad;
                if (patternEraseMode_) {
                    // Holding pad erases events around playhead (handled in advanceSequencer too)
                    return;
                }
                if (samples_[gPad].hasData) {
                    voices_.triggerPad(gPad, samples_[gPad], 1.0f, false, false);
                    PatternSlot& ptn = patterns_[recPatternIdx_];
                    if (static_cast<int>(ptn.events.size()) < kMaxPatternNotes) {
                        int totalT = std::max(1, ptn.totalTicks());
                        int curTick = static_cast<int>(std::floor(seqTickPos_)) % totalT;
                        int qTick = quantizeTick(static_cast<int>(std::round(seqTickPos_)), totalT);
                        ptn.events.push_back(PatternEvent{qTick, static_cast<uint8_t>(gPad), true, 127});
                        ptn.hasData = true;
                        // Prevent immediate double-trigger if quantized forward onto an upcoming tick in this pass
                        int forwardDist = (qTick - curTick + totalT) % totalT;
                        if (forwardDist > 0 && forwardDist <= kPPQN) {
                            recPassSkipEvents_.push_back(RecordedSkipEvent{qTick, static_cast<uint8_t>(gPad)});
                        }
                    }
                }
            }
            return;

        default: break;
    }

    // ---- NORMAL MODE ----
    // PATTERN SELECT toggle
    if (controlId == ui::BTN_PATTERN_SEL) {
        patternSelectMode_ = !patternSelectMode_;
        tempDisplayTimer_ = 0.0;
        return;
    }

    // BANK A-D buttons
    if (bankIdx >= 0) {
        if (bankIdx >= 2) {
            if (!cardInserted_) return;
            if (!cardFormatted_) { mode_ = MachineMode::CardFormatSelectBank; return; }
        }
        if (patternSelectMode_) activePatternBank_ = bankIdx;
        else activeSampleBank_ = bankIdx;
        return;
    }

    // Pads 1-8
    if (localPad >= 0) {
        if (patternSelectMode_) {
            int pIdx = activePatternBank_ * 8 + localPad;
            // Hold REMAIN + Pad => arm pattern for MIDI Sync start without starting immediately (manual p. 54)!
            if (btnHeld_[ui::BTN_REMAIN]) {
                if (patterns_[pIdx].hasData) {
                    armedSyncPatternIdx_ = pIdx;
                    showTempDisplay("Ptn", 0.8);
                }
                return;
            }
            if (patternPlaying_ && playingPatternIdx_ == pIdx) {
                patternPlaying_ = false;
                playingPatternIdx_ = -1;
                return;
            }
            if (patterns_[pIdx].hasData) {
                playingPatternIdx_ = pIdx;
                armedSyncPatternIdx_ = pIdx;
                patternPlaying_ = true;
                seqTickPos_ = 0.0;
                seqLastTickInt_ = -1;
                patternSelectMode_ = false; // Manual p. 15: automatically switches back to sample pads!
            }
        } else {
            handlePadPressNormal(localPad, 1.0f);
        }
        return;
    }

    // HOLD pad (manual p. 19)
    if (controlId == ui::PAD_HOLD) {
        // Check if any gate pad is currently pressed down -> latch it; else stop already-held voices!
        bool anyPadDown = false;
        for (int p = 0; p < 8; ++p) {
            if (btnHeld_[localPadToControl(p)]) { anyPadDown = true; break; }
        }
        if (anyPadDown) voices_.latchHeldGateVoices();
        else voices_.stopHeldVoices();
        return;
    }

    // EXT SOURCE pad (manual p. 19-20)
    if (controlId == ui::PAD_EXT_SOURCE) {
        if (btnHeld_[ui::BTN_REMAIN]) {
            currentPad_ = kExtSourcePad;
            extSourceFxAssign_ = !extSourceFxAssign_;
            return;
        }
        currentPad_ = kExtSourcePad;
        if (extSourceGate_) extSourceActive_ = true;
        else extSourceActive_ = !extSourceActive_;
        return;
    }

    // SAMPLE MODE buttons (GATE, LOOP, REVERSE, STEREO, LONG/LO-FI)
    if (controlId == ui::BTN_GATE) {
        if (currentPad_ == kExtSourcePad) extSourceGate_ = !extSourceGate_;
        else if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData)
            samples_[currentPad_].gateMode = !samples_[currentPad_].gateMode;
        return;
    }
    if (controlId == ui::BTN_LOOP) {
        if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData)
            samples_[currentPad_].loopMode = !samples_[currentPad_].loopMode;
        return;
    }
    if (controlId == ui::BTN_REVERSE) {
        if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData)
            samples_[currentPad_].reverseMode = !samples_[currentPad_].reverseMode;
        return;
    }
    if (controlId == ui::BTN_STEREO) {
        if (currentPad_ == kExtSourcePad) extSourceStereo_ = !extSourceStereo_;
        else recStereo_ = !recStereo_;
        return;
    }
    if (controlId == ui::BTN_LONG_LOFI) {
        recGrade_ = static_cast<SamplingGrade>((static_cast<int>(recGrade_) + 1) % 3);
        return;
    }

    // REMAIN button (manual p. 35: show remaining sampling time for active bank's memory)
    if (controlId == ui::BTN_REMAIN) {
        bool isCard = (activeSampleBank_ >= 2);
        double remSec = remainingStdMonoSeconds(isCard);
        int mins = static_cast<int>(remSec) / 60;
        int secs = static_cast<int>(remSec) % 60;
        char buf[16];
        if (mins >= 100) {
            std::snprintf(buf, sizeof(buf), "%3d", std::min(999, mins));
        } else if (mins >= 10) {
            std::snprintf(buf, sizeof(buf), "%2d.%d", mins, secs / 10);
        } else {
            std::snprintf(buf, sizeof(buf), "%d.%02d", mins, secs);
        }
        showTempDisplay(buf, 1.8);
        return;
    }

    // MARK button (precision sub-block + zero-crossing live Start & End Point marking!)
    if (controlId == ui::BTN_MARK && !patternSelectMode_) {
        if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
            SampleSlot& s = samples_[currentPad_];
            const int total = s.totalFrames();
            const int minGap = std::min(total, std::max(1, s.sampleRate / 50)); // 20 ms tight drum chop precision
            if (!markWaitingEnd_) {
                if (s.markActive) {
                    // Clear existing mark to re-do (manual p. 39)
                    s.markActive = false;
                    s.startFrame = 0;
                    s.endFrame = total;
                    s.originalBpm = estimateBpmFromDuration(s.durationSeconds());
                    showTempDisplay("CLr", 0.7);
                    return;
                }
                if (voices_.isPadPlaying(currentPad_)) {
                    int exactFrame = computePreciseMarkFrame(currentPad_, s);
                    markTempStartFrame_ = std::clamp(exactFrame, 0, std::max(0, total - minGap));
                    markWaitingEnd_ = true;
                    showTempDisplay("St.", 0.45);
                } else {
                    // Pad is stopped and unmarked: start playing from 0 so user can click MARK for Start & End!
                    voices_.triggerPad(currentPad_, s, 1.0f, false, true);
                    showTempDisplay("---", 0.9);
                }
            } else {
                int endF = total;
                int startF = markTempStartFrame_;
                if (voices_.isPadPlaying(currentPad_)) {
                    int exactFrame = computePreciseMarkFrame(currentPad_, s);
                    if (s.reverseMode && exactFrame < startF) {
                        // In Reverse mode, playhead moves backwards -> swap cleanly
                        endF = startF;
                        startF = exactFrame;
                    } else if (s.loopMode && exactFrame < startF) {
                        // Wrapped around loop boundary -> keep full tail from Start Point
                        endF = total;
                    } else {
                        endF = exactFrame;
                    }
                }
                startF = std::clamp(startF, 0, std::max(0, total - minGap));
                endF = std::clamp(endF, std::min(total, startF + minGap), total);
                s.startFrame = startF;
                s.endFrame = endF;
                s.markActive = (s.startFrame > 0 || s.endFrame < total);
                s.originalBpm = estimateBpmFromDuration(static_cast<double>(std::max(1, s.playEnd() - s.playStart())) / s.sampleRate);
                markWaitingEnd_ = false;
                // Stop playback immediately at End Point so user hears the exact cut!
                voices_.stopPad(currentPad_);
                char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(s.originalBpm)));
                showTempDisplay(buf, 1.4);
            }
        }
        return;
    }

    // START/END/LEVEL button (manual p. 38 & 40: live Start Point, End Point & Level editing)
    if (controlId == ui::BTN_START_END) {
        if (currentPad_ == kExtSourcePad || (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData)) {
            if (currentPad_ >= 0 && currentPad_ < kTotalPads) {
                SampleSlot& s = samples_[currentPad_];
                editOrigStartFrame_ = s.playStart();
                editOrigEndFrame_   = s.playEnd();
                editOrigMarkActive_ = s.markActive;
                editWasMarked_      = s.markActive;
                editTouchedStart_   = false;
                editTouchedEnd_     = false;
                editFineOffsetStart_ = 0;
                editFineOffsetEnd_   = 0;
            }
            mode_ = MachineMode::EditStartEndLevel;
            showTempDisplay("Edt", 0.9);
        }
        return;
    }

    // TIME/BPM button (always accessible for pattern/song BPM or current pad Time Modify!)
    if (controlId == ui::BTN_TIME_BPM) {
        mode_ = MachineMode::EditTimeBpm;
        return;
    }

    // TAP TEMPO button (works in Normal, Pattern, and Song modes!)
    if (controlId == ui::BTN_TAP_TEMPO) {
        handleTapTempo();
        return;
    }

    // REC button (Sampling or Pattern Recording!)
    if (controlId == ui::BTN_REC) {
        if (patternSelectMode_) {
            if (checkWriteProtected(activePatternBank_ >= 2)) return;
            patternPlaying_ = false;
            playingPatternIdx_ = -1;
            mode_ = MachineMode::PatternRecSelectPad;
            countInPhase_ = 0.0;
            fireMetronomeClick(true);
        } else {
            if (checkWriteProtected(activeSampleBank_ >= 2)) return;
            mode_ = MachineMode::SampleStandbySelectPad;
        }
        return;
    }

    // RESAMPLE button (manual p. 32)
    if (controlId == ui::BTN_RESAMPLE && !patternSelectMode_) {
        mode_ = MachineMode::ResampleSelectSource;
        showTempDisplay("LEV", 1.5);
        return;
    }

    // DEL button
    if (controlId == ui::BTN_DEL) {
        pendingOpIsPattern_ = patternSelectMode_;
        bool any = false;
        for (int i = 0; i < kTotalPads; ++i) {
            if (pendingOpIsPattern_ ? patterns_[i].hasData : samples_[i].hasData) { any = true; break; }
        }
        if (!any) { showTempDisplay("EMP", 1.4); return; }
        mode_ = MachineMode::DeleteSelectPad;
        return;
    }

    // DSP EFFECTS buttons
    if (controlId == ui::BTN_FILTER_DRIVE) { handleEffectButtonDown(EffectType::FilterDrive, controlId); return; }
    if (controlId == ui::BTN_PITCH)        { handleEffectButtonDown(EffectType::Pitch, controlId); return; }
    if (controlId == ui::BTN_DELAY)        { handleEffectButtonDown(EffectType::Delay, controlId); return; }
    if (controlId == ui::BTN_VINYL_SIM)    { handleEffectButtonDown(EffectType::VinylSim, controlId); return; }
    if (controlId == ui::BTN_ISOLATOR)     { handleEffectButtonDown(EffectType::Isolator, controlId); return; }
    if (controlId == ui::BTN_MFX)          { handleEffectButtonDown(mfxFromNumber(selectedMfx_), controlId); return; }
}

void SP303Machine::onButtonUp(int controlId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (controlId < 0 || controlId >= ui::kControlCount) return;
    btnHeld_[controlId] = false;
    if (!poweredOn_) return;

    int localPad = padControlToLocal(controlId);
    if (localPad >= 0) {
        if (mode_ == MachineMode::PatternRecActive && !patternEraseMode_) {
            int gPad = activeSampleBank_ * 8 + localPad;
            if (samples_[gPad].hasData && samples_[gPad].gateMode) {
                voices_.releasePad(gPad, samples_[gPad]);
                PatternSlot& ptn = patterns_[recPatternIdx_];
                if (static_cast<int>(ptn.events.size()) < kMaxPatternNotes) {
                    int qTick = quantizeTick(static_cast<int>(std::round(seqTickPos_)), ptn.totalTicks());
                    ptn.events.push_back(PatternEvent{qTick, static_cast<uint8_t>(gPad), false, 0});
                }
            }
        } else if (!patternSelectMode_) {
            handlePadReleaseNormal(localPad);
        }
        return;
    }

    if (controlId == ui::PAD_EXT_SOURCE && extSourceGate_) {
        extSourceActive_ = false;
        return;
    }

    // Release Effect Grab
    if (controlId == ui::BTN_FILTER_DRIVE) handleEffectButtonUp(EffectType::FilterDrive, controlId);
    else if (controlId == ui::BTN_PITCH)   handleEffectButtonUp(EffectType::Pitch, controlId);
    else if (controlId == ui::BTN_DELAY)   handleEffectButtonUp(EffectType::Delay, controlId);
    else if (controlId == ui::BTN_VINYL_SIM) handleEffectButtonUp(EffectType::VinylSim, controlId);
    else if (controlId == ui::BTN_ISOLATOR)  handleEffectButtonUp(EffectType::Isolator, controlId);
    else if (controlId == ui::BTN_MFX)       handleEffectButtonUp(mfxFromNumber(selectedMfx_), controlId);
}

void SP303Machine::onKnobChanged(int knobId, float norm01) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (knobId < 0 || knobId >= ui::kKnobCount) return;
    norm01 = std::clamp(norm01, 0.0f, 1.0f);
    knobs_[knobId] = norm01;
    if (!poweredOn_) return;
    if (knobId == ui::KNOB_VOLUME) return;

    int ctrlIdx = knobId - ui::KNOB_CTRL1; // 0, 1, 2

    // Hold MFX + turn CTRL 3/MFX => select MFX 1..21 (manual p. 22)!
    if (ctrlIdx == 2 && btnHeld_[ui::BTN_MFX]) {
        int newMfx = std::clamp(static_cast<int>(std::floor(norm01 * 21.0f)) + 1, 1, 21);
        if (newMfx != selectedMfx_ || !isMfx(activeEffect_)) {
            selectedMfx_ = newMfx;
            activeEffect_ = mfxFromNumber(selectedMfx_);
            fx_.setEffect(activeEffect_);
            auto& k = fxKnobStore_[static_cast<int>(activeEffect_)];
            fx_.setKnobs(k[0], k[1], k[2]);
        }
        char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", selectedMfx_);
        showTempDisplay(buf, 1.2);
        return;
    }

    // Boot MIDI Sync edit (CTRL 1 -> Aut / tMp / oFF)
    if (mode_ == MachineMode::BootMidiSyncEdit && ctrlIdx == 0) {
        int m = std::clamp(static_cast<int>(norm01 * 3.0f), 0, 2);
        midiSyncMode_ = static_cast<MidiSyncMode>(m);
        return;
    }

    // Auto Sampling threshold edit (CTRL 3 -> -0-..-8-)
    if (mode_ == MachineMode::AutoSampleThresholdEdit && ctrlIdx == 2) {
        autoSampleThreshold_ = std::clamp(static_cast<int>(std::round(norm01 * 8.0f)), 0, 8);
        char buf[8]; std::snprintf(buf, sizeof(buf), "-%d-", autoSampleThreshold_);
        showTempDisplay(buf, 1.5);
        return;
    }

    // Sampling / Resampling input level (CTRL 3) & pre-BPM (CTRL 2)
    if (mode_ == MachineMode::SampleStandbyArmed || mode_ == MachineMode::SamplingActive ||
        mode_ == MachineMode::ResampleSelectSource || mode_ == MachineMode::ResampleArmed ||
        mode_ == MachineMode::ResamplingActive) {
        if (ctrlIdx == 2) {
            recInputGain_ = 0.05f + norm01 * 2.4f;
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(norm01 * 127.f)));
            showTempDisplay(buf, 0.9);
            return;
        }
        if (ctrlIdx == 1 && recTimeBpmEdit_) {
            if (norm01 <= 0.02f) {
                recPreBpm_ = 0.0f;
                showTempDisplay("---", 1.2);
            } else {
                recPreBpm_ = static_cast<float>(knobToPatternBpm(norm01));
                char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(recPreBpm_));
                showTempDisplay(buf, 1.2);
            }
            return;
        }
        // CTRL 1 & CTRL 2 still adjust active FX during sampling/resampling (manual p. 30/32)!
    }

    // Pattern Recording Standby/Active edits
    if (mode_ == MachineMode::PatternRecStandby || mode_ == MachineMode::PatternRecActive) {
        if (recLengthEdit_ && ctrlIdx == 2) {
            recPatternLen_ = knobToPatternLength(norm01);
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", recPatternLen_);
            showTempDisplay(buf, 1.2);
            return;
        }
        if (recQuantizeEdit_ && ctrlIdx == 2) {
            quantizeMode_ = knobToQuantize(norm01);
            showTempDisplay(quantizeLabel(quantizeMode_), 1.2);
            return;
        }
        if (recMetronomeLevelEdit_ && ctrlIdx == 2) {
            metronomeLevel_ = norm01;
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(norm01 * 127.f)));
            showTempDisplay(buf, 1.0);
            return;
        }
        if (recTimeBpmEdit_ && ctrlIdx == 1) {
            patternBpm_ = static_cast<float>(knobToPatternBpm(norm01));
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(patternBpm_));
            showTempDisplay(buf, 1.2);
            return;
        }
    }

    // Edit START / END / LEVEL (LIVE real-time Start & End Point updates + zero-crossing snap + auto-audition!)
    if (mode_ == MachineMode::EditStartEndLevel) {
        if (ctrlIdx == 2) {
            if (currentPad_ == kExtSourcePad) {
                extSourceLevel_ = norm01 * 1.5f;
            } else if (currentPad_ >= 0 && currentPad_ < kTotalPads) {
                samples_[currentPad_].level = static_cast<int>(std::round(norm01 * 127.f));
            }
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(norm01 * 127.f)));
            showTempDisplay(buf, 1.0);
            return;
        }
        if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
            SampleSlot& s = samples_[currentPad_];
            const int total = s.totalFrames();
            const int minGap = std::min(total, std::max(1, s.sampleRate / 50)); // 20 ms tight drum chop precision
            const int snapRad = std::max(16, s.sampleRate / 700); // ~1.4 ms zero-crossing snap

            if (!editWasMarked_) {
                // Full-sample interactive Start/End trimming when no MARK was set beforehand!
                int curStart = editTouchedStart_ ? s.startFrame : editOrigStartFrame_;
                int curEnd   = editTouchedEnd_   ? s.endFrame   : editOrigEndFrame_;
                if (ctrlIdx == 0) {
                    editTouchedStart_ = true;
                    int maxStart = std::max(0, curEnd - minGap);
                    int raw = std::clamp(static_cast<int>(std::round(norm01 * static_cast<double>(maxStart))), 0, maxStart);
                    curStart = std::clamp(snapFrameToZeroCrossing(s, raw, snapRad), 0, maxStart);
                    char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(norm01 * 99.f)));
                    showTempDisplay(buf, 1.0);
                } else if (ctrlIdx == 1) {
                    editTouchedEnd_ = true;
                    int minEnd = std::min(total, curStart + minGap);
                    int raw = std::clamp(minEnd + static_cast<int>(std::round(norm01 * static_cast<double>(total - minEnd))), minEnd, total);
                    curEnd = std::clamp(snapFrameToZeroCrossing(s, raw, snapRad), minEnd, total);
                    char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", std::clamp(static_cast<int>(std::round(norm01 * 100.f)), 1, 100));
                    showTempDisplay(buf, 1.0);
                }
                s.startFrame = curStart;
                s.endFrame   = curEnd;
                s.markActive = (s.startFrame > 0 || s.endFrame < total);
                s.originalBpm = estimateBpmFromDuration(static_cast<double>(std::max(1, s.playEnd() - s.playStart())) / s.sampleRate);
            } else {
                // Fine-tuning around marked Start / End Points (center = 0 restores original point, ±130ms..±750ms)
                const double rangeSec = std::clamp(s.durationSeconds() * 0.12, 0.130, 0.750);
                const float centered = (norm01 - 0.5f) * 2.0f; // [-1..1]
                const int offsetFrames = static_cast<int>(std::round((centered * rangeSec) * s.sampleRate));
                if (ctrlIdx == 0) {
                    editTouchedStart_ = true;
                    editFineOffsetStart_ = offsetFrames;
                } else if (ctrlIdx == 1) {
                    editTouchedEnd_ = true;
                    editFineOffsetEnd_ = offsetFrames;
                }
                int newStart = editOrigStartFrame_ + (editTouchedStart_ ? editFineOffsetStart_ : 0);
                int newEnd   = editOrigEndFrame_   + (editTouchedEnd_   ? editFineOffsetEnd_   : 0);
                newStart = std::clamp(newStart, 0, std::max(0, total - minGap));
                newEnd   = std::clamp(newEnd, std::min(total, newStart + minGap), total);
                if (ctrlIdx == 0) newStart = std::clamp(snapFrameToZeroCrossing(s, newStart, snapRad), 0, std::max(0, newEnd - minGap));
                if (ctrlIdx == 1) newEnd   = std::clamp(snapFrameToZeroCrossing(s, newEnd, snapRad), std::min(total, newStart + minGap), total);
                s.startFrame = newStart;
                s.endFrame   = newEnd;
                s.markActive = (s.startFrame > 0 || s.endFrame < total);
                s.originalBpm = estimateBpmFromDuration(static_cast<double>(std::max(1, s.playEnd() - s.playStart())) / s.sampleRate);

                int dispVal = static_cast<int>(std::round(centered * 64.0f));
                char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", std::clamp(dispVal, -64, 64));
                showTempDisplay(buf, 1.0);
            }
            return;
        }
    }

    // Edit TIME / BPM (manual p. 41-43; also adjusts Pattern/Song BPM cleanly!)
    if (mode_ == MachineMode::EditTimeBpm) {
        const bool editPatternTempo = patternSelectMode_ || patternPlaying_ || songPlaying_ ||
            (currentPad_ < 0 || currentPad_ >= kTotalPads || !samples_[currentPad_].hasData);
        if (editPatternTempo && ctrlIdx == 1) {
            if (midiClockActive_ && midiSyncMode_ != MidiSyncMode::Off) {
                showTempDisplay("---", 1.0);
                return;
            }
            patternBpm_ = static_cast<float>(knobToPatternBpm(norm01));
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(patternBpm_));
            showTempDisplay(buf, 1.2);
            return;
        }
        if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
            SampleSlot& s = samples_[currentPad_];
            if (ctrlIdx == 0) {
                // CTRL 1 = TIME MODIFY: far left = "oFF", middle = 40..200 BPM (0.5x..1.3x), far right = "Ptn"
                if (norm01 <= 0.04f) {
                    s.timeModifyMode = 0;
                    showTempDisplay("oFF", 1.2);
                } else if (norm01 >= 0.96f) {
                    s.timeModifyMode = -1;
                    showTempDisplay("Ptn", 1.2);
                } else {
                    float t = (norm01 - 0.04f) / 0.92f;
                    float lo = std::max(40.0f, s.originalBpm * 0.5f);
                    float hi = std::min(200.0f, s.originalBpm * 1.3f);
                    int target = static_cast<int>(std::round(lo + t * (hi - lo)));
                    s.timeModifyMode = std::clamp(target, 40, 200);
                    char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", s.timeModifyMode);
                    showTempDisplay(buf, 1.2);
                }
            } else if (ctrlIdx == 1) {
                // CTRL 2 = Sample BPM adjust (40..200)
                s.originalBpm = static_cast<float>(knobToPatternBpm(norm01));
                char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(s.originalBpm));
                showTempDisplay(buf, 1.2);
            }
            return;
        }
    }

    // Otherwise: adjust active DSP Effect CTRL 1 / 2 / 3!
    if (activeEffect_ != EffectType::None) {
        auto& k = fxKnobStore_[static_cast<int>(activeEffect_)];
        k[ctrlIdx] = norm01;
        fx_.setKnobs(k[0], k[1], k[2]);
        std::string val3 = dsp::SP303EffectsProcessor::paramValue3(activeEffect_, ctrlIdx, norm01, computeSyncBpm());
        showTempDisplay(val3, 1.1);
    }
}

void SP303Machine::setMicLevel(float norm01) {
    std::lock_guard<std::mutex> lock(mutex_);
    micLevel_ = std::clamp(norm01, 0.0f, 1.0f);
}

// ---- MIDI Input Handler (Manual Chapter 7 & p. 71 MIDI Implementation Chart) ----
void SP303Machine::onMidiShortMessage(uint8_t status, uint8_t data1, uint8_t data2) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poweredOn_) return;

    // System Real-Time Messages (no channel)
    if (status == 0xF8) { // MIDI Clock (24 PPQN) — microsecond steady_clock 24-clock sliding window!
        if (midiSyncMode_ == MidiSyncMode::Off) return;
        auto now = std::chrono::steady_clock::now();
        if (hasMidiClockSteady_) {
            double dt = std::chrono::duration<double>(now - lastMidiClockSteady_).count();
            if (dt > 0.35) {
                midiClockRingCount_ = 0;
                midiClockRingHead_ = 0;
            }
        }
        lastMidiClockSteady_ = now;
        hasMidiClockSteady_ = true;

        midiClockRing_[midiClockRingHead_] = now;
        midiClockRingHead_ = (midiClockRingHead_ + 1) % 25;
        if (midiClockRingCount_ < 25) midiClockRingCount_++;

        if (midiClockRingCount_ >= 4) {
            int spanTicks = midiClockRingCount_ - 1; // up to 24 ticks = 1 exact quarter note!
            int oldestIdx = (midiClockRingHead_ - midiClockRingCount_ + 25) % 25;
            double spanSec = std::chrono::duration<double>(now - midiClockRing_[oldestIdx]).count();
            if (spanSec > 0.01) {
                double avgTickSec = spanSec / static_cast<double>(spanTicks);
                double bpm = 60.0 / (avgTickSec * 24.0);
                if (bpm >= 35.0 && bpm <= 220.0) {
                    patternBpm_ = std::clamp(static_cast<float>(bpm), 40.0f, 200.0f);
                    midiClockActive_ = true;
                }
            }
        }
        return;
    }
    if (status == 0xFA) { // MIDI Start
        if (midiSyncMode_ == MidiSyncMode::Auto && mode_ == MachineMode::Normal) {
            if (patterns_[armedSyncPatternIdx_].hasData) {
                playingPatternIdx_ = armedSyncPatternIdx_;
                patternPlaying_ = true;
                seqTickPos_ = 0.0;
                seqLastTickInt_ = -1;
            }
        }
        return;
    }
    if (status == 0xFB) { // MIDI Continue
        if (midiSyncMode_ == MidiSyncMode::Auto && mode_ == MachineMode::Normal) {
            if (patterns_[armedSyncPatternIdx_].hasData) {
                playingPatternIdx_ = armedSyncPatternIdx_;
                patternPlaying_ = true;
            }
        }
        return;
    }
    if (status == 0xFC) { // MIDI Stop
        if (midiSyncMode_ == MidiSyncMode::Auto && mode_ == MachineMode::Normal) {
            patternPlaying_ = false;
            playingPatternIdx_ = -1;
        }
        return;
    }

    // Channel Voice Messages
    uint8_t msgType = status & 0xF0;
    int ch = (status & 0x0F) + 1;
    if (ch != midiChannel_) return;

    // All Sound Off (CC 120) — recognized per MIDI Implementation Chart p. 71!
    if (msgType == 0xB0 && data1 == 120) {
        voices_.stopAll();
        return;
    }

    bool isNoteOn = (msgType == 0x90 && data2 > 0);
    bool isNoteOff = (msgType == 0x80 || (msgType == 0x90 && data2 == 0));
    if (!isNoteOn && !isNoteOff) return;

    int baseNote = rhythmModuleMap_ ? 95 : 35; // 35 = EXT SOURCE, 36..67 = A1..D8 (or 95..127!)
    int rel = static_cast<int>(data1) - baseNote;
    if (rel < 0 || rel > 32) return;

    if (rel == 0) {
        // EXT SOURCE note
        if (isNoteOn) {
            currentPad_ = kExtSourcePad;
            if (extSourceGate_) extSourceActive_ = true;
            else extSourceActive_ = !extSourceActive_;
        } else if (extSourceGate_) {
            extSourceActive_ = false;
        }
        return;
    }

    int padIdx = rel - 1; // 0..31 (A1..D8)
    if (padIdx >= 16 && (!cardInserted_ || !cardFormatted_)) return;
    if (isNoteOn) {
        currentPad_ = padIdx; // Manual p. 54: last pad played becomes current pad
        float velGain = static_cast<float>(data2) / 127.0f;
        if (samples_[padIdx].hasData) {
            voices_.triggerPad(padIdx, samples_[padIdx], velGain, mode_ == MachineMode::ResamplingActive, false);
        }
    } else {
        voices_.releasePad(padIdx, samples_[padIdx]);
    }
}

void SP303Machine::setMidiChannel(int ch1to16) {
    std::lock_guard<std::mutex> lock(mutex_);
    midiChannel_ = std::clamp(ch1to16, 1, 16);
}

// ---- Timers & Count-In Metronome ----
void SP303Machine::advanceTimersAndMetronome(double dtSec) {
    elapsedSec_ += dtSec;

    if (hasMidiClockSteady_ && midiClockActive_) {
        double sinceClock = std::chrono::duration<double>(std::chrono::steady_clock::now() - lastMidiClockSteady_).count();
        if (sinceClock > 0.6) midiClockActive_ = false;
    }

    if (tempDisplayTimer_ > 0.0) {
        tempDisplayTimer_ -= dtSec;
        if (tempDisplayTimer_ <= 0.0) {
            tempDisplayTimer_ = 0.0;
            tempDisplayBlinkDots_ = false;
        }
    }
    if (mode_ == MachineMode::Booting) {
        bootTimerSec_ -= dtSec;
        if (bootTimerSec_ <= 0.0) mode_ = MachineMode::Normal;
        return;
    }
    if (mode_ == MachineMode::BusyProgress) {
        busyTimerSec_ -= dtSec;
        if (busyTimerSec_ <= 0.0) mode_ = busyNextMode_;
        return;
    }

    // Metronome in PatternRecSelectPad / PatternRecStandby / PatternRecCountIn
    double beatsPerSec = static_cast<double>(patternBpm_) / 60.0;
    if (mode_ == MachineMode::PatternRecSelectPad || mode_ == MachineMode::PatternRecStandby) {
        double prevBeat = std::floor(countInPhase_);
        countInPhase_ += dtSec * beatsPerSec;
        if (std::floor(countInPhase_) > prevBeat) {
            int b = static_cast<int>(std::floor(countInPhase_)) % 4;
            fireMetronomeClick(b == 0);
        }
        return;
    }

    if (mode_ == MachineMode::PatternRecCountIn) {
        double prevBeat = std::floor(countInPhase_);
        countInPhase_ += dtSec * beatsPerSec;
        if (std::floor(countInPhase_) > prevBeat) {
            countInBeatsLeft_--;
            if (countInBeatsLeft_ <= 0) {
                mode_ = MachineMode::PatternRecActive;
                seqTickPos_ = 0.0;
                seqLastTickInt_ = -1;
                recPassSkipEvents_.clear();
                fireMetronomeClick(true);
            } else {
                fireMetronomeClick(false);
            }
        }
        return;
    }
}

// ---- TRUE Sample-Accurate Pattern & 256-Step Song Sequencer (0.02 ms precision!) ----
void SP303Machine::advanceSequencerOneSample() {
    if (mode_ == MachineMode::Booting || mode_ == MachineMode::BusyProgress ||
        mode_ == MachineMode::PatternRecSelectPad || mode_ == MachineMode::PatternRecStandby ||
        mode_ == MachineMode::PatternRecCountIn) {
        return;
    }

    bool isRec = (mode_ == MachineMode::PatternRecActive);
    bool isSong = (!isRec && songPlaying_);
    int activePtnIdx = isRec ? recPatternIdx_ : (patternPlaying_ ? playingPatternIdx_ : -1);
    if (activePtnIdx < 0 || activePtnIdx >= kTotalPads) return;

    PatternSlot* ptn = &patterns_[activePtnIdx];
    int totalTicks = std::max(1, ptn->totalTicks());

    const double dtSec = 1.0 / hostSampleRate_;
    const double ticksPerSec = (static_cast<double>(patternBpm_) / 60.0) * static_cast<double>(kPPQN);
    double nextTickPos = seqTickPos_ + dtSec * ticksPerSec;

    int t0 = seqLastTickInt_ + 1;
    int t1 = static_cast<int>(std::floor(nextTickPos));

    for (int t = t0; t <= t1; ++t) {
        if (isSong && t >= totalTicks) {
            // Advance seamlessly to next filled step in the 256-step Song Arranger!
            int nextStep = findNextSongStep(songCurrentStep_ + 1);
            if (nextStep < 0 && songLoop_) {
                nextStep = findNextSongStep(0);
            }
            if (nextStep < 0) {
                songPlaying_ = false;
                patternPlaying_ = false;
                playingPatternIdx_ = -1;
                songCurrentStep_ = -1;
                seqTickPos_ = 0.0;
                seqLastTickInt_ = -1;
                return;
            }
            songCurrentStep_ = nextStep;
            playingPatternIdx_ = songSteps_[nextStep];
            activePtnIdx = playingPatternIdx_;
            ptn = &patterns_[activePtnIdx];
            nextTickPos -= static_cast<double>(totalTicks);
            t -= totalTicks;
            t1 -= totalTicks;
            totalTicks = std::max(1, ptn->totalTicks());
        }

        int wrapped = ((t % totalTicks) + totalTicks) % totalTicks;
        // Metronome click on every quarter note during recording
        if (isRec && (wrapped % kPPQN == 0)) {
            fireMetronomeClick((wrapped % (4 * kPPQN)) == 0);
        }
        // Real-Time Erase while holding pad during Pattern Recording (manual p. 46)
        if (isRec && patternEraseMode_) {
            for (int lp = 0; lp < 8; ++lp) {
                if (btnHeld_[localPadToControl(lp)]) {
                    uint8_t erasePad = static_cast<uint8_t>(activeSampleBank_ * 8 + lp);
                    ptn->events.erase(
                        std::remove_if(ptn->events.begin(), ptn->events.end(),
                            [&](const PatternEvent& ev) {
                                int diff = std::abs(ev.tick - wrapped);
                                return ev.padIndex == erasePad && (diff <= 12 || diff >= totalTicks - 12);
                            }),
                        ptn->events.end());
                }
            }
        }
        // Trigger recorded events at this exact sample tick
        for (const auto& ev : ptn->events) {
            if (ev.tick == wrapped && ev.padIndex < kTotalPads) {
                if (ev.isNoteOn) {
                    // Check forward-quantize skip guard so freshly recorded notes never flam/double-trigger!
                    bool skipNow = false;
                    if (isRec && !recPassSkipEvents_.empty()) {
                        for (auto it = recPassSkipEvents_.begin(); it != recPassSkipEvents_.end(); ++it) {
                            if (it->tick == wrapped && it->padIndex == ev.padIndex) {
                                recPassSkipEvents_.erase(it);
                                skipNow = true;
                                break;
                            }
                        }
                    }
                    if (!skipNow && samples_[ev.padIndex].hasData) {
                        voices_.triggerPad(ev.padIndex, samples_[ev.padIndex],
                                           static_cast<float>(ev.velocity) / 127.0f,
                                           false, false);
                    }
                } else {
                    voices_.releasePad(ev.padIndex, samples_[ev.padIndex]);
                }
            }
        }
    }

    seqLastTickInt_ = ((t1 % totalTicks) + totalTicks) % totalTicks;
    seqTickPos_ = std::fmod(nextTickPos, static_cast<double>(totalTicks));
    if (seqTickPos_ < 0.0) seqTickPos_ += static_cast<double>(totalTicks);
}

// ---- Main Stereo Duplex Audio Callback (supports 44.1 / 48 / 88.2 / 96 kHz!) ----
void SP303Machine::processAudioBlock(const float* inInterleaved, float* outInterleaved, int numFrames, int inChannels) {
    std::lock_guard<std::mutex> lock(mutex_);
    lastBlockSteadyTime_ = std::chrono::steady_clock::now();
    hasBlockSteadyTime_ = true;
    lastBlockFrames_ = numFrames;

    if (!poweredOn_ || mode_ == MachineMode::PowerOff) {
        std::memset(outInterleaved, 0, sizeof(float) * numFrames * 2);
        return;
    }

    const double sr = hostSampleRate_;
    advanceTimersAndMetronome(static_cast<double>(numFrames) / sr);
    fx_.setSyncBpm(computeSyncBpm());

    float masterVol = knobs_[ui::KNOB_VOLUME];
    // Logarithmic volume taper
    float volGain = (masterVol <= 0.005f) ? 0.0f : (masterVol * masterVol * 1.15f);
    bool fxActive = (activeEffect_ != EffectType::None);

    float blockPeak = 0.0f;

    for (int i = 0; i < numFrames; ++i) {
        // 0. Advance Pattern / Song Sequencer sample-accurately (zero buffer-size jitter!)
        advanceSequencerOneSample();

        // 1. Capture live external audio input (Line/Mic)
        float inL = 0.f, inR = 0.f;
        if (inInterleaved && inChannels > 0) {
            inL = inInterleaved[i * inChannels];
            inR = (inChannels >= 2) ? inInterleaved[i * inChannels + 1] : inL;
            float inGain = micLevel_ * 1.4f;
            inL *= inGain;
            inR *= inGain;
            if (!extSourceStereo_) {
                float m = 0.5f * (inL + inR);
                inL = inR = m;
            }
        }

        // 2. Render polyphonic sampler voices into dry & fx buses
        float dryL = 0.f, dryR = 0.f, fxL = 0.f, fxR = 0.f;
        voices_.renderFrame(samples_, fxActive, fxAllPads_, patternBpm_, dryL, dryR, fxL, fxR, sr);

        // 3. Mix EXT SOURCE (or monitor input during Sampling Standby/Active)
        bool monitoringInput = extSourceActive_ ||
            mode_ == MachineMode::SampleStandbyArmed ||
            mode_ == MachineMode::SampleWaitingAutoTrigger ||
            mode_ == MachineMode::SamplingActive;
        if (monitoringInput) {
            float g = (mode_ == MachineMode::SampleStandbyArmed ||
                       mode_ == MachineMode::SampleWaitingAutoTrigger ||
                       mode_ == MachineMode::SamplingActive)
                      ? recInputGain_ : extSourceLevel_;
            float eL = inL * g;
            float eR = inR * g;
            blockPeak = std::max(blockPeak, std::max(std::fabs(eL), std::fabs(eR)));

            // Auto Sampling trigger check (manual p. 31: levels 1..8)
            if (mode_ == MachineMode::SampleWaitingAutoTrigger) {
                float thresh = 0.015f * std::pow(1.65f, static_cast<float>(autoSampleThreshold_ - 1));
                if (std::max(std::fabs(eL), std::fabs(eR)) >= thresh) {
                    startSamplingNow();
                }
            }

            if (fxActive && (fxAllPads_ || extSourceFxAssign_ || mode_ == MachineMode::SamplingActive || mode_ == MachineMode::SampleStandbyArmed)) {
                fxL += eL;
                fxR += eR;
            } else {
                dryL += eL;
                dryR += eR;
            }
        }

        // 4. Process single active DSP Effect bus
        if (fxActive) {
            fx_.process(fxL, fxR);
        }

        float sumL = dryL + fxL;
        float sumR = dryR + fxR;

        // 5. Capture audio into Sampling / Resampling buffer (at selected grade 44.1 / 22.05 / 11.025 kHz!)
        if (mode_ == MachineMode::SamplingActive || mode_ == MachineMode::ResamplingActive) {
            float capL = (mode_ == MachineMode::ResamplingActive) ? (sumL * recInputGain_) : sumL;
            float capR = (mode_ == MachineMode::ResamplingActive) ? (sumR * recInputGain_) : sumR;
            blockPeak = std::max(blockPeak, std::max(std::fabs(capL), std::fabs(capR)));

            int targetSr = gradeSampleRate(recGrade_);
            // Anti-alias pre-filter when downsampling from host rate to target grade rate
            if (static_cast<double>(targetSr) < sr) {
                float ratio = static_cast<float>(targetSr / sr);
                float alpha = std::clamp(ratio * 0.95f, 0.08f, 0.70f);
                recLpStateL_ += alpha * (capL - recLpStateL_);
                recLpStateR_ += alpha * (capR - recLpStateR_);
                capL = recLpStateL_;
                capR = recLpStateR_;
            }
            recDecimAccum_ += static_cast<double>(targetSr) / sr;
            if (recDecimAccum_ >= 1.0) {
                recDecimAccum_ -= 1.0;
                // Check memory remaining ("FuL" stops sampling automatically, manual p. 16 & 69!)
                bool isCard = (recTargetPad_ >= 16);
                double recSecNow = static_cast<double>(recBufL_.size()) / static_cast<double>(targetSr);
                double recCost = recSecNow * gradeCostMultiplier(recGrade_) * (recStereo_ ? 2.0 : 1.0);
                if (recCost >= remainingStdMonoSeconds(isCard)) {
                    finishSampling(false);
                    showTempDisplay("FuL", 2.0);
                } else {
                    if (recStereo_) {
                        recBufL_.push_back(std::clamp(capL, -1.f, 1.f));
                        recBufR_.push_back(std::clamp(capR, -1.f, 1.f));
                    } else {
                        recBufL_.push_back(std::clamp(0.5f * (capL + capR), -1.f, 1.f));
                    }
                }
            }
        }

        // 6. Add Pattern Sequencer Metronome Click (not captured into resampling)
        if (metroClickSamplesLeft_ > 0) {
            metroClickPhase_ += kTwoPi * metroClickFreq_ / static_cast<float>(sr);
            float env = static_cast<float>(metroClickSamplesLeft_) / static_cast<float>(0.022 * sr);
            float click = std::sin(metroClickPhase_) * env * metronomeLevel_ * 0.45f;
            sumL += click;
            sumR += click;
            metroClickSamplesLeft_--;
        }

        // 7. Authentic SP-303 20-bit DAC warm soft limiter + master VOLUME knob
        float outL = std::tanh(sumL * 0.92f) * volGain;
        float outR = std::tanh(sumR * 0.92f) * volGain;

        // 8. Mix Built-in Sample Browser / Waveform Audition Player (works seamlessly on WASAPI & exclusive ASIO!)
        if (audition_.playing && !audition_.left.empty()) {
            const int n = static_cast<int>(audition_.left.size());
            const int s0 = std::clamp(audition_.startFrame, 0, std::max(0, n - 1));
            const int s1 = std::clamp(audition_.endFrame, s0 + 1, n);
            if (audition_.playPos >= static_cast<double>(s1)) {
                if (audition_.loop) {
                    audition_.playPos = static_cast<double>(s0);
                } else {
                    audition_.playing = false;
                }
            }
            if (audition_.playing) {
                int i0 = std::clamp(static_cast<int>(audition_.playPos), 0, n - 1);
                int i1 = std::min(i0 + 1, n - 1);
                float frac = static_cast<float>(audition_.playPos - i0);
                float aL = audition_.left[i0] + frac * (audition_.left[i1] - audition_.left[i0]);
                float aR = (audition_.right.size() == audition_.left.size())
                               ? (audition_.right[i0] + frac * (audition_.right[i1] - audition_.right[i0]))
                               : aL;
                outL = std::clamp(outL + aL * audition_.gain, -1.f, 1.f);
                outR = std::clamp(outR + aR * audition_.gain, -1.f, 1.f);
                audition_.playPos += static_cast<double>(audition_.sampleRate) / sr;
            }
        }

        blockPeak = std::max(blockPeak, std::max(std::fabs(sumL), std::fabs(sumR)));

        outInterleaved[i * 2]     = outL;
        outInterleaved[i * 2 + 1] = outR;
    }

    // If pad finished playing naturally while waiting for End Point in MARK mode, commit Start Point only!
    if (markWaitingEnd_ && currentPad_ >= 0 && currentPad_ < kTotalPads &&
        samples_[currentPad_].hasData && !voices_.isPadPlaying(currentPad_)) {
        SampleSlot& s = samples_[currentPad_];
        s.startFrame = markTempStartFrame_;
        s.endFrame = s.totalFrames();
        s.markActive = (s.startFrame > 0);
        s.originalBpm = estimateBpmFromDuration(static_cast<double>(s.playEnd() - s.playStart()) / s.sampleRate);
        markWaitingEnd_ = false;
    }

    // Update PEAK LED (lights above ~0.78 linear / -2.1 dBFS, smooth decay)
    if (blockPeak >= 0.78f) {
        peakMeter_ = 1.0f;
        peakHoldTimer_ = 0.09f;
    } else if (peakHoldTimer_ > 0.f) {
        peakHoldTimer_ -= static_cast<float>(numFrames) / static_cast<float>(sr);
    } else {
        peakMeter_ *= 0.80f;
    }
}

// ---- Built-in Sample Browser & Waveform Audition Player ----
void SP303Machine::startAudition(std::vector<float> left, std::vector<float> right, int sampleRate,
                                 bool loop, int startFrame, int endFrame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (left.empty()) {
        audition_.playing = false;
        return;
    }
    const int n = static_cast<int>(left.size());
    audition_.left = std::move(left);
    audition_.right = std::move(right);
    audition_.sampleRate = std::clamp(sampleRate, 8000, 192000);
    audition_.startFrame = std::clamp(startFrame, 0, std::max(0, n - 1));
    audition_.endFrame = (endFrame <= audition_.startFrame || endFrame > n) ? n : endFrame;
    audition_.playPos = static_cast<double>(audition_.startFrame);
    audition_.loop = loop;
    audition_.playing = true;
}

void SP303Machine::stopAudition() {
    std::lock_guard<std::mutex> lock(mutex_);
    audition_.playing = false;
}

void SP303Machine::seekAudition(int frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (audition_.left.empty()) return;
    int n = static_cast<int>(audition_.left.size());
    int s0 = std::clamp(audition_.startFrame, 0, std::max(0, n - 1));
    int s1 = std::clamp(audition_.endFrame, s0 + 1, n);
    audition_.playPos = static_cast<double>(std::clamp(frame, s0, std::max(s0, s1 - 1)));
}

void SP303Machine::setAuditionLoop(bool loop) {
    std::lock_guard<std::mutex> lock(mutex_);
    audition_.loop = loop;
}

void SP303Machine::setAuditionGain(float gain01) {
    std::lock_guard<std::mutex> lock(mutex_);
    audition_.gain = std::clamp(gain01, 0.0f, 1.25f);
}

SP303Machine::AuditionState SP303Machine::getAuditionState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    AuditionState st{};
    st.playing = audition_.playing;
    st.loop = audition_.loop;
    st.currentFrame = static_cast<int>(audition_.playPos);
    st.totalFrames = static_cast<int>(audition_.left.size());
    st.sampleRate = audition_.sampleRate;
    st.gain = audition_.gain;
    return st;
}

SP303Machine::PadWaveformSnapshot SP303Machine::getPadWaveformSnapshot(int bank0to3, int pad0to7) const {
    std::lock_guard<std::mutex> lock(mutex_);
    PadWaveformSnapshot snap{};
    if (bank0to3 < 0 || bank0to3 >= 4 || pad0to7 < 0 || pad0to7 >= 8) return snap;
    const SampleSlot& s = samples_[bank0to3 * 8 + pad0to7];
    if (!s.hasData || s.left.empty()) return snap;
    snap.hasData = true;
    snap.isStereo = s.isStereo;
    snap.sampleRate = s.sampleRate;
    snap.startFrame = s.playStart();
    snap.endFrame = s.playEnd();
    snap.markActive = s.markActive;
    snap.loopMode = s.loopMode;
    snap.originalBpm = s.originalBpm;
    snap.left = s.left;
    snap.right = s.right;
    return snap;
}

bool SP303Machine::setPadStartEnd(int bank0to3, int pad0to7, int startFrame, int endFrame, bool snapZeroCrossing) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (bank0to3 < 0 || bank0to3 >= 4 || pad0to7 < 0 || pad0to7 >= 8) return false;
    int idx = bank0to3 * 8 + pad0to7;
    SampleSlot& s = samples_[idx];
    if (!s.hasData || s.left.empty()) return false;
    const int total = s.totalFrames();
    const int minGap = std::min(total, std::max(1, s.sampleRate / 50)); // 20 ms min gap
    int sf = std::clamp(startFrame, 0, std::max(0, total - minGap));
    int ef = std::clamp(endFrame, std::min(total, sf + minGap), total);
    if (snapZeroCrossing) {
        int rad = std::max(16, s.sampleRate / 700);
        sf = std::clamp(snapFrameToZeroCrossing(s, sf, rad), 0, std::max(0, ef - minGap));
        ef = std::clamp(snapFrameToZeroCrossing(s, ef, rad), std::min(total, sf + minGap), total);
    }
    s.startFrame = sf;
    s.endFrame = ef;
    s.markActive = (sf > 0 || ef < total);
    s.originalBpm = estimateBpmFromDuration(static_cast<double>(std::max(1, ef - sf)) / s.sampleRate);
    currentPad_ = idx;
    activeSampleBank_ = bank0to3;
    char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(s.originalBpm)));
    showTempDisplay(buf, 1.3);
    return true;
}

// ---- Host Convenience & SmartMedia Persistence ----
bool SP303Machine::loadAudioToPad(int bank0to3, int pad0to7, const std::string& filePath) {
    std::string samplesDirCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (bank0to3 < 0 || bank0to3 >= 4 || pad0to7 < 0 || pad0to7 >= 8) return false;
        if (bank0to3 >= 2 && !cardInserted_) return false;
        int idx = bank0to3 * 8 + pad0to7;
        if (checkWriteProtected(bank0to3 >= 2)) return false;

        SampleSlot tmp;
        if (!loadAudioFileToSlot(filePath, tmp, recGrade_, false)) {
            showTempDisplay("Err", 1.5);
            return false;
        }
        voices_.stopPad(idx);
        samples_[idx] = std::move(tmp);
        padArchivedInSamplesDir_[idx] = !userSamplesDir_.empty();
        activeSampleBank_ = bank0to3;
        currentPad_ = idx;
        samplesDirCopy = userSamplesDir_;
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(samples_[idx].originalBpm)));
        showTempDisplay(buf, 1.3);
    }
    // Copy outside mutex so audio callback is never blocked by file copying!
    if (!samplesDirCopy.empty()) {
        copyFileToUserSamplesDir(filePath, samplesDirCopy);
    }
    return true;
}

bool SP303Machine::exportPadToWav(int bank0to3, int pad0to7, const std::string& filePath, bool trimmedOnly) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (bank0to3 < 0 || bank0to3 >= 4 || pad0to7 < 0 || pad0to7 >= 8) return false;
    return exportSlotToWav(filePath, samples_[bank0to3 * 8 + pad0to7], trimmedOnly);
}

void SP303Machine::setCardInserted(bool inserted) {
    std::lock_guard<std::mutex> lock(mutex_);
    cardInserted_ = inserted;
    if (!inserted) {
        if (activeSampleBank_ >= 2) activeSampleBank_ = 0;
        if (activePatternBank_ >= 2) activePatternBank_ = 0;
    }
}

void SP303Machine::setSmartMediaDir(const std::string& dirPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    smartMediaDir_ = dirPath;
    if (!dirPath.empty()) {
        std::error_code ec;
        fs::create_directories(utf8ToFsPath(dirPath), ec);
    }
}

void SP303Machine::setUserSamplesDir(const std::string& dirPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    userSamplesDir_ = dirPath;
    if (!dirPath.empty()) {
        std::error_code ec;
        fs::create_directories(utf8ToFsPath(dirPath), ec);
    }
}

bool SP303Machine::importCardFolderWavs(int destBank0to3) {
    std::vector<std::string> importedFiles;
    std::string samplesDirCopy;
    bool any = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (smartMediaDir_.empty() || destBank0to3 < 0 || destBank0to3 > 3) return false;
        samplesDirCopy = userSamplesDir_;
        for (int p = 0; p < 8; ++p) {
            char fnW[32], fnA[32];
            std::snprintf(fnW, sizeof(fnW), "SMPL%04d.WAV", p + 1);
            std::snprintf(fnA, sizeof(fnA), "SMPL%04d.AIF", p + 1);
            fs::path pW = utf8ToFsPath(smartMediaDir_) / fnW;
            fs::path pA = utf8ToFsPath(smartMediaDir_) / fnA;
            fs::path chosen = fs::exists(pW) ? pW : (fs::exists(pA) ? pA : fs::path{});
            if (!chosen.empty()) {
                std::string chosenUtf8 = fsPathToUtf8(chosen);
                SampleSlot tmp;
                if (loadAudioFileToSlot(chosenUtf8, tmp, SamplingGrade::Standard, false)) {
                    samples_[destBank0to3 * 8 + p] = std::move(tmp);
                    padArchivedInSamplesDir_[destBank0to3 * 8 + p] = !userSamplesDir_.empty();
                    importedFiles.push_back(std::move(chosenUtf8));
                    any = true;
                }
            }
        }
        if (any) {
            activeSampleBank_ = destBank0to3;
            startBusyAnimation(0.45, MachineMode::Normal);
        }
    }
    if (!samplesDirCopy.empty()) {
        for (const auto& srcF : importedFiles) {
            copyFileToUserSamplesDir(srcF, samplesDirCopy);
        }
    }
    return any;
}

bool SP303Machine::saveProjectToFile(const std::string& filePath) {
    std::vector<std::pair<std::string, SampleSlot>> unarchivedPads;
    std::string samplesDirCopy;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        fs::path fp = utf8ToFsPath(filePath);
        if (fp.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(fp.parent_path(), ec);
        }
        std::ofstream f(fp, std::ios::binary);
        if (!f) return false;

        const uint32_t magic = 0x3330334Du; // "M303"
        const uint32_t ver = 2;
        f.write(reinterpret_cast<const char*>(&magic), 4);
        f.write(reinterpret_cast<const char*>(&ver), 4);
        f.write(reinterpret_cast<const char*>(&patternBpm_), sizeof(float));
        f.write(reinterpret_cast<const char*>(&midiChannel_), sizeof(int));
        f.write(reinterpret_cast<const char*>(&internalProtect_), sizeof(bool));
        f.write(reinterpret_cast<const char*>(&cardWriteProtect_), sizeof(bool));

        for (const auto& s : samples_) {
            f.write(reinterpret_cast<const char*>(&s.hasData), sizeof(bool));
            if (!s.hasData) continue;
            f.write(reinterpret_cast<const char*>(&s.isStereo), sizeof(bool));
            f.write(reinterpret_cast<const char*>(&s.grade), sizeof(SamplingGrade));
            f.write(reinterpret_cast<const char*>(&s.sampleRate), sizeof(int));
            f.write(reinterpret_cast<const char*>(&s.gateMode), sizeof(bool));
            f.write(reinterpret_cast<const char*>(&s.loopMode), sizeof(bool));
            f.write(reinterpret_cast<const char*>(&s.reverseMode), sizeof(bool));
            f.write(reinterpret_cast<const char*>(&s.markActive), sizeof(bool));
            f.write(reinterpret_cast<const char*>(&s.level), sizeof(int));
            f.write(reinterpret_cast<const char*>(&s.startFrame), sizeof(int));
            f.write(reinterpret_cast<const char*>(&s.endFrame), sizeof(int));
            f.write(reinterpret_cast<const char*>(&s.originalBpm), sizeof(float));
            f.write(reinterpret_cast<const char*>(&s.timeModifyMode), sizeof(int));
            f.write(reinterpret_cast<const char*>(&s.fxAssign), sizeof(bool));
            uint32_t nL = static_cast<uint32_t>(s.left.size());
            uint32_t nR = static_cast<uint32_t>(s.right.size());
            f.write(reinterpret_cast<const char*>(&nL), 4);
            f.write(reinterpret_cast<const char*>(&nR), 4);
            if (nL) f.write(reinterpret_cast<const char*>(s.left.data()), nL * sizeof(float));
            if (nR) f.write(reinterpret_cast<const char*>(s.right.data()), nR * sizeof(float));
        }
        for (const auto& p : patterns_) {
            f.write(reinterpret_cast<const char*>(&p.hasData), sizeof(bool));
            if (!p.hasData) continue;
            f.write(reinterpret_cast<const char*>(&p.lengthMeasures), sizeof(int));
            uint32_t nE = static_cast<uint32_t>(p.events.size());
            f.write(reinterpret_cast<const char*>(&nE), 4);
            if (nE) f.write(reinterpret_cast<const char*>(p.events.data()), nE * sizeof(PatternEvent));
        }
        // v2 extension: 256-step Song Arranger + active FX & knobs!
        f.write(reinterpret_cast<const char*>(&songLoop_), sizeof(bool));
        f.write(reinterpret_cast<const char*>(songSteps_.data()), kSongMaxSteps);
        f.write(reinterpret_cast<const char*>(&activeEffect_), sizeof(EffectType));
        f.write(reinterpret_cast<const char*>(&selectedMfx_), sizeof(int));
        f.write(reinterpret_cast<const char*>(&fxAllPads_), sizeof(bool));
        f.write(reinterpret_cast<const char*>(knobs_.data()), knobs_.size() * sizeof(float));
        for (const auto& fk : fxKnobStore_) {
            f.write(reinterpret_cast<const char*>(fk.data()), fk.size() * sizeof(float));
        }
        ok = f.good();
        if (ok) {
            savedProjectHash_ = computeProjectStateHashLocked();
            showTempDisplay("SAV", 1.0);
            if (!userSamplesDir_.empty()) {
                samplesDirCopy = userSamplesDir_;
                std::string stemUtf8 = fsPathToUtf8(fp.stem());
                if (stemUtf8.empty()) stemUtf8 = "MR303";
                static const char kBanks[4] = {'A', 'B', 'C', 'D'};
                for (int i = 0; i < kTotalPads; ++i) {
                    if (samples_[i].hasData && !padArchivedInSamplesDir_[i]) {
                        char padTag[16];
                        std::snprintf(padTag, sizeof(padTag), "_Pad_%c%d.wav", kBanks[i / 8], (i % 8) + 1);
                        unarchivedPads.emplace_back(stemUtf8 + padTag, samples_[i]);
                        padArchivedInSamplesDir_[i] = true;
                    }
                }
            }
        }
    }
    // Export any live-sampled / resampled pads to Documents\Mr. Recko MR303\Samples\ outside mutex!
    if (ok && !samplesDirCopy.empty() && !unarchivedPads.empty()) {
        std::error_code ec;
        fs::path dstDir = utf8ToFsPath(samplesDirCopy);
        fs::create_directories(dstDir, ec);
        for (const auto& item : unarchivedPads) {
            fs::path outPath = dstDir / utf8ToFsPath(item.first);
            exportSlotToWav(fsPathToUtf8(outPath), item.second, false);
        }
    }
    return ok;
}

bool SP303Machine::loadProjectFromFile(const std::string& filePath) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream f(utf8ToFsPath(filePath), std::ios::binary);
    if (!f) return false;
    uint32_t magic = 0, ver = 0;
    f.read(reinterpret_cast<char*>(&magic), 4);
    f.read(reinterpret_cast<char*>(&ver), 4);
    if (magic != 0x3330334Du || (ver != 1 && ver != 2)) return false;

    voices_.stopAll();
    patternPlaying_ = false;
    playingPatternIdx_ = -1;
    songPlaying_ = false;
    songCurrentStep_ = -1;
    songSteps_.fill(-1);
    padArchivedInSamplesDir_.fill(true);

    f.read(reinterpret_cast<char*>(&patternBpm_), sizeof(float));
    f.read(reinterpret_cast<char*>(&midiChannel_), sizeof(int));
    f.read(reinterpret_cast<char*>(&internalProtect_), sizeof(bool));
    f.read(reinterpret_cast<char*>(&cardWriteProtect_), sizeof(bool));

    for (auto& s : samples_) {
        s.clear();
        f.read(reinterpret_cast<char*>(&s.hasData), sizeof(bool));
        if (!s.hasData) continue;
        f.read(reinterpret_cast<char*>(&s.isStereo), sizeof(bool));
        f.read(reinterpret_cast<char*>(&s.grade), sizeof(SamplingGrade));
        f.read(reinterpret_cast<char*>(&s.sampleRate), sizeof(int));
        f.read(reinterpret_cast<char*>(&s.gateMode), sizeof(bool));
        f.read(reinterpret_cast<char*>(&s.loopMode), sizeof(bool));
        f.read(reinterpret_cast<char*>(&s.reverseMode), sizeof(bool));
        f.read(reinterpret_cast<char*>(&s.markActive), sizeof(bool));
        f.read(reinterpret_cast<char*>(&s.level), sizeof(int));
        f.read(reinterpret_cast<char*>(&s.startFrame), sizeof(int));
        f.read(reinterpret_cast<char*>(&s.endFrame), sizeof(int));
        f.read(reinterpret_cast<char*>(&s.originalBpm), sizeof(float));
        f.read(reinterpret_cast<char*>(&s.timeModifyMode), sizeof(int));
        if (ver >= 2) {
            f.read(reinterpret_cast<char*>(&s.fxAssign), sizeof(bool));
        }
        uint32_t nL = 0, nR = 0;
        f.read(reinterpret_cast<char*>(&nL), 4);
        f.read(reinterpret_cast<char*>(&nR), 4);
        s.left.resize(nL);
        s.right.resize(nR);
        if (nL) f.read(reinterpret_cast<char*>(s.left.data()), nL * sizeof(float));
        if (nR) f.read(reinterpret_cast<char*>(s.right.data()), nR * sizeof(float));
    }
    for (auto& p : patterns_) {
        p.clear();
        f.read(reinterpret_cast<char*>(&p.hasData), sizeof(bool));
        if (!p.hasData) continue;
        f.read(reinterpret_cast<char*>(&p.lengthMeasures), sizeof(int));
        uint32_t nE = 0;
        f.read(reinterpret_cast<char*>(&nE), 4);
        p.events.resize(nE);
        if (nE) f.read(reinterpret_cast<char*>(p.events.data()), nE * sizeof(PatternEvent));
    }
    if (ver >= 2) {
        f.read(reinterpret_cast<char*>(&songLoop_), sizeof(bool));
        f.read(reinterpret_cast<char*>(songSteps_.data()), kSongMaxSteps);
        for (auto& v : songSteps_) {
            if (v < -1 || v >= kTotalPads) v = -1;
        }
        f.read(reinterpret_cast<char*>(&activeEffect_), sizeof(EffectType));
        f.read(reinterpret_cast<char*>(&selectedMfx_), sizeof(int));
        f.read(reinterpret_cast<char*>(&fxAllPads_), sizeof(bool));
        f.read(reinterpret_cast<char*>(knobs_.data()), knobs_.size() * sizeof(float));
        for (auto& fk : fxKnobStore_) {
            f.read(reinterpret_cast<char*>(fk.data()), fk.size() * sizeof(float));
        }
        fx_.setEffect(activeEffect_);
        if (activeEffect_ != EffectType::None) {
            auto& k = fxKnobStore_[static_cast<int>(activeEffect_)];
            fx_.setKnobs(k[0], k[1], k[2]);
        }
    }
    if (f.good()) {
        patternBpm_ = std::clamp(patternBpm_, 40.0f, 200.0f);
        activeSampleBank_ = 0;
        activePatternBank_ = 0;
        currentPad_ = 0;
        mode_ = MachineMode::Normal;
        savedProjectHash_ = computeProjectStateHashLocked();
        showTempDisplay("Ld ", 1.0);
    }
    return f.good();
}

bool SP303Machine::hasAnyProjectDataLocked() const {
    for (const auto& s : samples_) {
        if (s.hasData && !s.left.empty()) return true;
    }
    for (const auto& p : patterns_) {
        if (p.hasData && !p.events.empty()) return true;
    }
    for (auto v : songSteps_) {
        if (v >= 0) return true;
    }
    return false;
}

uint64_t SP303Machine::computeProjectStateHashLocked() const {
    uint64_t h = 14695981039346656037ULL;
    auto mixBytes = [&](const void* ptr, size_t n) {
        const auto* b = static_cast<const uint8_t*>(ptr);
        for (size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ULL;
        }
    };
    auto mixVal = [&](const auto& v) { mixBytes(&v, sizeof(v)); };

    mixVal(patternBpm_);
    mixVal(songLoop_);
    mixBytes(songSteps_.data(), songSteps_.size());
    mixVal(activeEffect_);
    mixVal(selectedMfx_);
    mixVal(fxAllPads_);
    mixBytes(knobs_.data(), knobs_.size() * sizeof(float));

    for (const auto& s : samples_) {
        mixVal(s.hasData);
        if (!s.hasData) continue;
        mixVal(s.isStereo);
        mixVal(s.sampleRate);
        mixVal(s.gateMode);
        mixVal(s.loopMode);
        mixVal(s.reverseMode);
        mixVal(s.markActive);
        mixVal(s.level);
        mixVal(s.startFrame);
        mixVal(s.endFrame);
        mixVal(s.fxAssign);
        uint32_t nL = static_cast<uint32_t>(s.left.size());
        uint32_t nR = static_cast<uint32_t>(s.right.size());
        mixVal(nL);
        mixVal(nR);
        // Fast sparse sample content fingerprint (64 evenly spaced points)
        if (nL > 0) {
            size_t step = std::max<size_t>(1, nL / 64);
            for (size_t i = 0; i < nL; i += step) mixVal(s.left[i]);
        }
    }
    for (const auto& p : patterns_) {
        mixVal(p.hasData);
        if (!p.hasData) continue;
        mixVal(p.lengthMeasures);
        uint32_t nE = static_cast<uint32_t>(p.events.size());
        mixVal(nE);
        for (const auto& ev : p.events) mixVal(ev);
    }
    return h;
}

bool SP303Machine::hasUnsavedProjectChanges() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasAnyProjectDataLocked()) return false;
    return computeProjectStateHashLocked() != savedProjectHash_;
}

bool SP303Machine::saveStateToDir(const std::string& dirPath) {
    fs::path p = utf8ToFsPath(dirPath) / "mr303_state.bin";
    return saveProjectToFile(fsPathToUtf8(p));
}

bool SP303Machine::loadStateFromDir(const std::string& dirPath) {
    fs::path p = utf8ToFsPath(dirPath) / "mr303_state.bin";
    bool ok = loadProjectFromFile(fsPathToUtf8(p));
    if (ok) {
        // Legacy v1 song sidecar fallback if present
        std::lock_guard<std::mutex> lock(mutex_);
        bool anySong = false;
        for (auto v : songSteps_) if (v >= 0) { anySong = true; break; }
        if (!anySong) {
            std::ifstream sf(utf8ToFsPath(dirPath) / "mr303_song.dat", std::ios::binary);
            if (sf) {
                uint32_t smagic = 0;
                sf.read(reinterpret_cast<char*>(&smagic), 4);
                if (smagic == 0x534F4E47u) {
                    sf.read(reinterpret_cast<char*>(&songLoop_), sizeof(bool));
                    sf.read(reinterpret_cast<char*>(songSteps_.data()), kSongMaxSteps);
                    for (auto& v : songSteps_) {
                        if (v < -1 || v >= kTotalPads) v = -1;
                    }
                }
            }
        }
    }
    return ok;
}

// ---- 256-Step Song Arranger (Playback + Offline WAV & 320 kbps MP3 Export) ----
int SP303Machine::findNextSongStep(int startFrom) const {
    if (startFrom < 0) startFrom = 0;
    for (int i = startFrom; i < kSongMaxSteps; ++i) {
        int p = songSteps_[i];
        if (p >= 0 && p < kTotalPads) return i;
    }
    return -1;
}

void SP303Machine::setSongStep(int step0to255, int pattern0to31) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (step0to255 < 0 || step0to255 >= kSongMaxSteps) return;
    if (pattern0to31 < 0 || pattern0to31 >= kTotalPads) {
        songSteps_[step0to255] = -1;
        if (songPlaying_ && songCurrentStep_ == step0to255 && findNextSongStep(0) < 0) {
            songPlaying_ = false;
            patternPlaying_ = false;
            playingPatternIdx_ = -1;
            songCurrentStep_ = -1;
        }
    } else {
        songSteps_[step0to255] = static_cast<int8_t>(pattern0to31);
    }
}

void SP303Machine::clearSongSteps() {
    std::lock_guard<std::mutex> lock(mutex_);
    songSteps_.fill(-1);
    if (songPlaying_) {
        songPlaying_ = false;
        patternPlaying_ = false;
        playingPatternIdx_ = -1;
        songCurrentStep_ = -1;
        voices_.stopAll();
    }
}

void SP303Machine::setSongLoop(bool loop) {
    std::lock_guard<std::mutex> lock(mutex_);
    songLoop_ = loop;
}

void SP303Machine::startSongPlay(int startStep) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poweredOn_) return;
    int first = findNextSongStep(std::clamp(startStep, 0, kSongMaxSteps - 1));
    if (first < 0) first = findNextSongStep(0);
    if (first < 0) return;

    songPlaying_ = true;
    songCurrentStep_ = first;
    playingPatternIdx_ = songSteps_[first];
    patternPlaying_ = true;
    seqTickPos_ = 0.0;
    seqLastTickInt_ = -1;
    mode_ = MachineMode::Normal;
}

void SP303Machine::stopSongPlay() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (songPlaying_) {
        songPlaying_ = false;
        songCurrentStep_ = -1;
        patternPlaying_ = false;
        playingPatternIdx_ = -1;
        voices_.stopAll();
    }
}

void SP303Machine::toggleSongPlayStop() {
    bool isPlaying = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        isPlaying = songPlaying_;
    }
    if (isPlaying) stopSongPlay();
    else startSongPlay(0);
}

SP303Machine::SongSnapshot SP303Machine::getSongSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    SongSnapshot snap{};
    snap.steps = songSteps_;
    snap.playing = songPlaying_;
    snap.loop = songLoop_;
    snap.currentStep = songCurrentStep_;
    snap.bpm = std::clamp(patternBpm_, 40.0f, 200.0f);

    double totalSec = 0.0;
    int filled = 0;
    const double secPerBar = (60.0 / static_cast<double>(snap.bpm)) * 4.0;
    for (int i = 0; i < kTotalPads; ++i) {
        snap.patternHasData[i] = patterns_[i].hasData;
        snap.patternMeasures[i] = std::max(1, patterns_[i].lengthMeasures);
    }
    for (int i = 0; i < kSongMaxSteps; ++i) {
        int p = songSteps_[i];
        if (p >= 0 && p < kTotalPads) {
            ++filled;
            totalSec += secPerBar * static_cast<double>(std::max(1, patterns_[p].lengthMeasures));
        }
    }
    snap.filledSteps = filled;
    snap.totalDurationSec = totalSec;
    return snap;
}

bool SP303Machine::renderSongOffline(std::vector<float>& outStereoInterleaved, std::string& errOut) {
    outStereoInterleaved.clear();
    errOut.clear();

    // Snapshot all samples, patterns, song arrangement, FX, and master volume cleanly under lock
    std::array<SampleSlot, kTotalPads> snapSamples;
    std::array<PatternSlot, kTotalPads> snapPatterns;
    std::array<int8_t, kSongMaxSteps> snapSteps{};
    float bpm = 92.0f;
    EffectType eff = EffectType::None;
    bool fxAll = false;
    float k1 = 0.5f, k2 = 0.5f, k3 = 0.5f, masterVol = 0.85f;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        snapSamples = samples_;
        snapPatterns = patterns_;
        snapSteps = songSteps_;
        bpm = std::clamp(patternBpm_, 40.0f, 200.0f);
        eff = activeEffect_;
        fxAll = fxAllPads_;
        k1 = knobs_[ui::KNOB_CTRL1];
        k2 = knobs_[ui::KNOB_CTRL2];
        k3 = knobs_[ui::KNOB_CTRL3];
        masterVol = knobs_[ui::KNOB_VOLUME];
    }

    // Collect sequence of filled pattern steps
    std::vector<int> stepPatterns;
    for (int i = 0; i < kSongMaxSteps; ++i) {
        if (snapSteps[i] >= 0 && snapSteps[i] < kTotalPads) {
            stepPatterns.push_back(snapSteps[i]);
        }
    }
    if (stepPatterns.empty()) {
        errOut = "Song Arranger is empty — add at least one pattern step (P1, P2, ...) before exporting.";
        return false;
    }

    // Compute exact sample count + 1.5 second natural FX/reverb tail
    const double beatsPerSec = static_cast<double>(bpm) / 60.0;
    const double ticksPerSec = beatsPerSec * static_cast<double>(kPPQN);
    const double samplesPerTick = static_cast<double>(kSampleRate) / ticksPerSec;

    double totalTicksSong = 0.0;
    for (int pIdx : stepPatterns) {
        totalTicksSong += static_cast<double>(std::max(1, snapPatterns[pIdx].totalTicks()));
    }
    const size_t tailFrames = static_cast<size_t>(kSampleRate * 1.5);
    const size_t estFrames = static_cast<size_t>(std::ceil(totalTicksSong * samplesPerTick)) + tailFrames + 256;
    if (estFrames > static_cast<size_t>(kSampleRate) * 60 * 30) { // 30-minute safety cap
        errOut = "Song length exceeds 30 minute export limit.";
        return false;
    }
    outStereoInterleaved.reserve(estFrames * 2);

    // Offline DSP engine matching the live SP-303 identically!
    dsp::VoiceEngine offVoices;
    dsp::SP303EffectsProcessor offFx;
    offFx.setEffect(eff);
    offFx.setKnobs(k1, k2, k3);
    offFx.setSyncBpm(bpm);
    const bool fxActive = (eff != EffectType::None);
    const float volGain = std::pow(std::clamp(masterVol, 0.0f, 1.0f), 1.6f) * 1.15f;

    auto renderOneSample = [&]() {
        float dryL = 0.f, dryR = 0.f, fxL = 0.f, fxR = 0.f;
        offVoices.renderFrame(snapSamples, fxActive, fxAll, bpm, dryL, dryR, fxL, fxR);
        if (fxActive) offFx.process(fxL, fxR);
        float sumL = dryL + fxL;
        float sumR = dryR + fxR;
        outStereoInterleaved.push_back(std::tanh(sumL * 0.92f) * volGain);
        outStereoInterleaved.push_back(std::tanh(sumR * 0.92f) * volGain);
    };

    double fracSamples = 0.0;
    for (int pIdx : stepPatterns) {
        const PatternSlot& ptn = snapPatterns[pIdx];
        const int totalTicks = std::max(1, ptn.totalTicks());
        for (int tick = 0; tick < totalTicks; ++tick) {
            // Fire all recorded events on this exact 96-PPQN tick
            for (const auto& ev : ptn.events) {
                if (ev.tick == tick && ev.padIndex < kTotalPads) {
                    if (ev.isNoteOn) {
                        if (snapSamples[ev.padIndex].hasData) {
                            offVoices.triggerPad(ev.padIndex, snapSamples[ev.padIndex],
                                                 static_cast<float>(ev.velocity) / 127.0f,
                                                 false, false);
                        }
                    } else {
                        offVoices.releasePad(ev.padIndex, snapSamples[ev.padIndex]);
                    }
                }
            }
            fracSamples += samplesPerTick;
            int nSamp = static_cast<int>(std::floor(fracSamples));
            fracSamples -= static_cast<double>(nSamp);
            for (int s = 0; s < nSamp; ++s) {
                renderOneSample();
            }
        }
    }

    // Render natural 1.5s tail (reverb / tape echo / drum decay) with smooth 20ms end fade-out
    for (size_t s = 0; s < tailFrames; ++s) {
        renderOneSample();
        if (s > tailFrames - 882) {
            float fade = static_cast<float>(tailFrames - s) / 882.0f;
            size_t idx = outStereoInterleaved.size() - 2;
            outStereoInterleaved[idx]     *= fade;
            outStereoInterleaved[idx + 1] *= fade;
        }
    }

    return !outStereoInterleaved.empty();
}

bool SP303Machine::exportSongToWav(const std::string& filePath, std::string& errOut) {
    std::vector<float> pcm;
    if (!renderSongOffline(pcm, errOut)) return false;

    WavStreamRecorder rec;
    if (!rec.start(filePath, kSampleRate)) {
        errOut = "Could not create output WAV file: " + filePath;
        return false;
    }
    const size_t totalFrames = pcm.size() / 2;
    size_t offset = 0;
    while (offset < totalFrames) {
        int chunk = static_cast<int>(std::min<size_t>(4096, totalFrames - offset));
        rec.writeFrames(pcm.data() + offset * 2, chunk);
        offset += static_cast<size_t>(chunk);
    }
    rec.stop();
    return true;
}

bool SP303Machine::exportSongToMp3(const std::string& filePath, int bitrateKbps, std::string& errOut) {
    std::vector<float> pcm;
    if (!renderSongOffline(pcm, errOut)) return false;

    shine_config_t cfg{};
    shine_set_config_mpeg_defaults(&cfg.mpeg);
    cfg.wave.channels = PCM_STEREO;
    cfg.wave.samplerate = kSampleRate;
    cfg.mpeg.mode = STEREO;
    cfg.mpeg.bitr = (bitrateKbps == 128 || bitrateKbps == 192 || bitrateKbps == 256 || bitrateKbps == 320)
                        ? bitrateKbps : 320;

    if (shine_check_config(cfg.wave.samplerate, cfg.mpeg.bitr) < 0) {
        errOut = "Unsupported MP3 encoder sample rate/bitrate configuration.";
        return false;
    }

    shine_t enc = shine_initialise(&cfg);
    if (!enc) {
        errOut = "Failed to initialize embedded MP3 encoder.";
        return false;
    }

    std::ofstream out(filePath, std::ios::binary);
    if (!out) {
        shine_close(enc);
        errOut = "Could not create output MP3 file: " + filePath;
        return false;
    }

    const int spp = shine_samples_per_pass(enc); // 1152 frames per MPEG-1 Layer III pass
    std::vector<int16_t> chunkI16(static_cast<size_t>(spp) * 2, 0);
    const size_t totalFrames = pcm.size() / 2;
    size_t offset = 0;

    while (offset < totalFrames) {
        const size_t n = std::min<size_t>(static_cast<size_t>(spp), totalFrames - offset);
        for (size_t i = 0; i < n; ++i) {
            float l = std::clamp(pcm[(offset + i) * 2 + 0], -1.0f, 1.0f);
            float r = std::clamp(pcm[(offset + i) * 2 + 1], -1.0f, 1.0f);
            chunkI16[i * 2 + 0] = static_cast<int16_t>(std::lrintf(l * 32767.0f));
            chunkI16[i * 2 + 1] = static_cast<int16_t>(std::lrintf(r * 32767.0f));
        }
        if (n < static_cast<size_t>(spp)) {
            std::memset(chunkI16.data() + n * 2, 0, (static_cast<size_t>(spp) - n) * 2 * sizeof(int16_t));
        }
        int written = 0;
        unsigned char* mp3Data = shine_encode_buffer_interleaved(enc, chunkI16.data(), &written);
        if (mp3Data && written > 0) {
            out.write(reinterpret_cast<const char*>(mp3Data), written);
        }
        offset += n;
    }

    int flushed = 0;
    unsigned char* flushData = shine_flush(enc, &flushed);
    if (flushData && flushed > 0) {
        out.write(reinterpret_cast<const char*>(flushData), flushed);
    }

    shine_close(enc);
    out.flush();
    if (!out.good()) {
        errOut = "I/O error while writing MP3 file.";
        return false;
    }
    return true;
}

// ---- UI Snapshot Generation (LED states + 3-char 7-segment display!) ----
float SP303Machine::calcBlinkWave(LedMode m) const {
    switch (m) {
        case LedMode::Off: return 0.0f;
        case LedMode::On:  return 1.0f;
        case LedMode::BlinkSlow:  return (std::fmod(elapsedSec_ * 2.2, 1.0) < 0.5) ? 1.0f : 0.0f;
        case LedMode::BlinkFast:  return (std::fmod(elapsedSec_ * 5.2, 1.0) < 0.5) ? 1.0f : 0.0f;
        case LedMode::BlinkLong:  return (std::fmod(elapsedSec_ * 2.2, 1.0) < 0.75) ? 1.0f : 0.0f;
        case LedMode::BlinkShort: return (std::fmod(elapsedSec_ * 2.2, 1.0) < 0.25) ? 1.0f : 0.0f;
    }
    return 0.0f;
}

SP303Machine::UiSnapshot SP303Machine::getUiSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    UiSnapshot snap;
    snap.poweredOn = poweredOn_;
    snap.knobValues = knobs_;
    snap.micLevel = micLevel_;
    snap.activeBank = patternSelectMode_ ? activePatternBank_ : activeSampleBank_;
    snap.currentPad = currentPad_;
    snap.patternSelect = patternSelectMode_;
    snap.activeEffect = activeEffect_;
    snap.selectedMfx = selectedMfx_;
    snap.patternBpm = patternBpm_;

    if (!poweredOn_) return snap;

    auto setLed = [&](int id, LedMode m) {
        if (id >= 0 && id < ui::kControlCount) snap.ledBrightness[id] = calcBlinkWave(m);
    };

    snap.peakLed = peakMeter_;

    // Boot animation: "303" + blinking dots (manual p. 12)
    if (mode_ == MachineMode::Booting) {
        setDisplayText(snap.display, "303");
        snap.display.blinkDots = (std::fmod(elapsedSec_ * 5.0, 1.0) < 0.5);
        return snap;
    }

    // Busy animation: Pads 1..8 sequentially turn off showing progress (manual p. 33, 41, 49)
    if (mode_ == MachineMode::BusyProgress) {
        double progress = 1.0 - std::clamp(busyTimerSec_ / std::max(0.01, busyTotalSec_), 0.0, 1.0);
        int offCount = static_cast<int>(progress * 8.0);
        for (int p = 0; p < 8; ++p) {
            setLed(localPadToControl(p), p >= offCount ? LedMode::On : LedMode::Off);
        }
        snap.display.blinkDots = (std::fmod(elapsedSec_ * 6.0, 1.0) < 0.5);
        if (tempDisplayTimer_ > 0.0) setDisplayText(snap.display, tempDisplayText_);
        return snap;
    }

    // Active Effect LED (solid = selected pads, blinking = ALL 32 pads, manual p. 23!)
    LedMode fxLedMode = fxAllPads_ ? LedMode::BlinkSlow : LedMode::On;
    switch (activeEffect_) {
        case EffectType::FilterDrive: setLed(ui::BTN_FILTER_DRIVE, fxLedMode); break;
        case EffectType::Pitch:       setLed(ui::BTN_PITCH, fxLedMode); break;
        case EffectType::Delay:       setLed(ui::BTN_DELAY, fxLedMode); break;
        case EffectType::VinylSim:    setLed(ui::BTN_VINYL_SIM, fxLedMode); break;
        case EffectType::Isolator:    setLed(ui::BTN_ISOLATOR, fxLedMode); break;
        case EffectType::None: break;
        default:                      setLed(ui::BTN_MFX, fxLedMode); break;
    }

    // Bank LEDs
    int dispBank = patternSelectMode_ ? activePatternBank_ : activeSampleBank_;
    if (mode_ == MachineMode::DeleteAllSelectMem || mode_ == MachineMode::CardImportSelectBank) {
        for (int b = 0; b < 4; ++b) setLed(ui::BTN_BANK_A + b, (b < 2 || cardInserted_) ? LedMode::BlinkSlow : LedMode::Off);
    } else if (mode_ == MachineMode::DeleteAllConfirm) {
        int s = pendingMemIsCard_ ? 2 : 0;
        setLed(ui::BTN_BANK_A + s, LedMode::On);
        setLed(ui::BTN_BANK_A + s + 1, LedMode::On);
    } else if (mode_ == MachineMode::CardFormatSelectBank) {
        setLed(ui::BTN_BANK_C, LedMode::BlinkSlow); setLed(ui::BTN_BANK_D, LedMode::BlinkSlow);
    } else if (mode_ == MachineMode::CardFormatConfirm || mode_ == MachineMode::CardSaveSelectArea || mode_ == MachineMode::CardSaveConfirm) {
        setLed(ui::BTN_BANK_C, LedMode::On); setLed(ui::BTN_BANK_D, LedMode::On);
    } else if (mode_ == MachineMode::CardLoadSelectArea || mode_ == MachineMode::CardLoadConfirm) {
        setLed(ui::BTN_BANK_A, LedMode::On); setLed(ui::BTN_BANK_B, LedMode::On);
    } else {
        setLed(ui::BTN_BANK_A + dispBank, LedMode::On);
    }

    // Sample Mode LEDs (reflect current pad or sampling setup)
    if (mode_ == MachineMode::SampleStandbyArmed || mode_ == MachineMode::SamplingActive ||
        mode_ == MachineMode::ResampleArmed || mode_ == MachineMode::ResamplingActive) {
        setLed(ui::BTN_LONG_LOFI, recGrade_ == SamplingGrade::Standard ? LedMode::Off :
                                  (recGrade_ == SamplingGrade::Long ? LedMode::On : LedMode::BlinkSlow));
        setLed(ui::BTN_STEREO, recStereo_ ? LedMode::On : LedMode::Off);
    } else if (currentPad_ == kExtSourcePad) {
        setLed(ui::BTN_STEREO, extSourceStereo_ ? LedMode::On : LedMode::Off);
        setLed(ui::BTN_GATE, extSourceGate_ ? LedMode::On : LedMode::Off);
    } else if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
        const SampleSlot& s = samples_[currentPad_];
        setLed(ui::BTN_LONG_LOFI, s.grade == SamplingGrade::Standard ? LedMode::Off :
                                  (s.grade == SamplingGrade::Long ? LedMode::On : LedMode::BlinkSlow));
        setLed(ui::BTN_STEREO, s.isStereo ? LedMode::On : LedMode::Off);
        setLed(ui::BTN_GATE, s.gateMode ? LedMode::On : LedMode::Off);
        setLed(ui::BTN_LOOP, s.loopMode ? LedMode::On : LedMode::Off);
        setLed(ui::BTN_REVERSE, s.reverseMode ? LedMode::On : LedMode::Off);
        setLed(ui::BTN_MARK, markWaitingEnd_ ? LedMode::BlinkFast : (s.markActive ? LedMode::On : LedMode::Off));
    }

    // EXT SOURCE LED (HOLD never lights per manual p. 19!)
    if (extSourceActive_) setLed(ui::PAD_EXT_SOURCE, LedMode::On);

    // Edit & Function button LEDs
    if (patternSelectMode_) setLed(ui::BTN_PATTERN_SEL, LedMode::On);
    if (mode_ == MachineMode::EditStartEndLevel || recMetronomeLevelEdit_) setLed(ui::BTN_START_END, LedMode::On);
    if (mode_ == MachineMode::EditTimeBpm || recTimeBpmEdit_ || mode_ == MachineMode::BootMidiSyncEdit) setLed(ui::BTN_TIME_BPM, LedMode::On);
    if (recLengthEdit_) setLed(ui::BTN_LENGTH, LedMode::On);
    if (recQuantizeEdit_) setLed(ui::BTN_QUANTIZE, LedMode::On);

    // REC / RESAMPLE / DEL LEDs
    if (mode_ == MachineMode::SampleStandbySelectPad || mode_ == MachineMode::PatternRecSelectPad ||
        mode_ == MachineMode::SamplingActive || mode_ == MachineMode::ResamplingActive ||
        mode_ == MachineMode::PatternRecCountIn || mode_ == MachineMode::PatternRecActive ||
        mode_ == MachineMode::SampleWaitingAutoTrigger) {
        setLed(ui::BTN_REC, LedMode::On);
    } else if (mode_ == MachineMode::SampleStandbyArmed || mode_ == MachineMode::ResampleArmed ||
               mode_ == MachineMode::PatternRecStandby || mode_ == MachineMode::AutoSampleThresholdEdit ||
               mode_ == MachineMode::ExchangeConfirm || mode_ == MachineMode::CardSaveConfirm ||
               mode_ == MachineMode::CardLoadConfirm || mode_ == MachineMode::CardImportConfirm ||
               mode_ == MachineMode::BootInitConfirm) {
        setLed(ui::BTN_REC, LedMode::BlinkFast);
    }
    if (mode_ == MachineMode::ResampleSelectSource || mode_ == MachineMode::ResampleSelectDestPad ||
        mode_ == MachineMode::ResampleArmed || mode_ == MachineMode::ResamplingActive) {
        setLed(ui::BTN_RESAMPLE, LedMode::On);
    }
    if (mode_ == MachineMode::DeleteSelectPad || mode_ == MachineMode::DeleteAllSelectMem ||
        mode_ == MachineMode::ExchangeSelectFirst || mode_ == MachineMode::ExchangeSelectSecond ||
        mode_ == MachineMode::ExchangeConfirm || patternEraseMode_) {
        setLed(ui::BTN_DEL, LedMode::On);
    } else if (mode_ == MachineMode::DeleteConfirm || mode_ == MachineMode::TruncateConfirm ||
               mode_ == MachineMode::DeleteAllConfirm || mode_ == MachineMode::CardFormatConfirm) {
        setLed(ui::BTN_DEL, LedMode::BlinkFast);
    }

    // Pads 1-8 LEDs
    for (int p = 0; p < 8; ++p) {
        int cid = localPadToControl(p);
        int gSample = activeSampleBank_ * 8 + p;
        int gPattern = activePatternBank_ * 8 + p;

        if (mode_ == MachineMode::SampleStandbySelectPad || mode_ == MachineMode::ResampleSelectDestPad) {
            setLed(cid, !samples_[gSample].hasData ? LedMode::BlinkSlow : LedMode::Off);
        } else if (mode_ == MachineMode::SampleStandbyArmed || mode_ == MachineMode::SampleWaitingAutoTrigger ||
                   mode_ == MachineMode::SamplingActive) {
            setLed(cid, gSample == recTargetPad_ ? LedMode::On : LedMode::Off);
        } else if (mode_ == MachineMode::PatternRecSelectPad) {
            setLed(cid, !patterns_[gPattern].hasData ? LedMode::BlinkSlow : LedMode::Off);
        } else if (mode_ == MachineMode::PatternRecStandby || mode_ == MachineMode::PatternRecCountIn) {
            setLed(cid, gPattern == recPatternIdx_ ? LedMode::On : LedMode::Off);
        } else if (mode_ == MachineMode::DeleteSelectPad) {
            bool has = pendingOpIsPattern_ ? patterns_[gPattern].hasData : samples_[gSample].hasData;
            setLed(cid, has ? LedMode::BlinkSlow : LedMode::Off);
        } else if (mode_ == MachineMode::DeleteConfirm) {
            int idx = pendingOpIsPattern_ ? gPattern : gSample;
            setLed(cid, idx == pendingPadA_ ? LedMode::On : LedMode::Off);
        } else if (mode_ == MachineMode::ExchangeSelectFirst || mode_ == MachineMode::ExchangeSelectSecond) {
            int idx = pendingOpIsPattern_ ? gPattern : gSample;
            if (idx == pendingPadA_) setLed(cid, LedMode::On);
            else {
                bool has = pendingOpIsPattern_ ? patterns_[gPattern].hasData : samples_[gSample].hasData;
                setLed(cid, has ? LedMode::BlinkSlow : LedMode::Off);
            }
        } else if (mode_ == MachineMode::ExchangeConfirm) {
            int idx = pendingOpIsPattern_ ? gPattern : gSample;
            setLed(cid, (idx == pendingPadA_ || idx == pendingPadB_) ? LedMode::On : LedMode::Off);
        } else if (mode_ == MachineMode::CardSaveSelectArea) {
            if (p < kBackupSets) {
                bool used = pendingOpIsPattern_ ? patternBackups_[p].used : sampleBackups_[p].used;
                setLed(cid, !used ? LedMode::BlinkSlow : LedMode::Off);
            }
        } else if (mode_ == MachineMode::CardLoadSelectArea) {
            if (p < kBackupSets) {
                bool used = pendingOpIsPattern_ ? patternBackups_[p].used : sampleBackups_[p].used;
                setLed(cid, used ? LedMode::BlinkSlow : LedMode::Off);
            }
        } else if (mode_ == MachineMode::CardSaveConfirm || mode_ == MachineMode::CardLoadConfirm) {
            setLed(cid, p == pendingArea_ ? LedMode::On : LedMode::Off);
        } else if (patternSelectMode_) {
            if (patternPlaying_ && playingPatternIdx_ == gPattern) setLed(cid, LedMode::On);
            else if (patterns_[gPattern].hasData) setLed(cid, LedMode::BlinkSlow);
        } else if (btnHeld_[ui::BTN_REMAIN] && activeEffect_ != EffectType::None) {
            // Exact manual p. 22 FX routing display while holding REMAIN!
            bool assigned = fxAllPads_ || samples_[gSample].fxAssign;
            if (gSample == currentPad_) {
                setLed(cid, assigned ? LedMode::BlinkLong : LedMode::BlinkShort);
            } else {
                setLed(cid, assigned ? LedMode::On : LedMode::Off);
            }
        } else {
            // Normal sample playback: pad lights while playing (manual p. 13)!
            setLed(cid, voices_.isPadPlaying(gSample) ? LedMode::On : LedMode::Off);
        }
    }

    // ---- 3-Digit 7-Segment Display Priority Logic ----
    if (tempDisplayTimer_ > 0.0) {
        setDisplayText(snap.display, tempDisplayText_);
        snap.display.blinkDots = tempDisplayBlinkDots_;
    } else if (mode_ == MachineMode::BootMidiSyncEdit) {
        setDisplayText(snap.display, midiSyncMode_ == MidiSyncMode::Auto ? "Aut" :
                                     (midiSyncMode_ == MidiSyncMode::Tempo ? "tMP" : "oFF"));
    } else if (mode_ == MachineMode::BootInitConfirm) {
        setDisplayText(snap.display, "ini");
    } else if (mode_ == MachineMode::CardImportSelectBank || mode_ == MachineMode::CardImportConfirm) {
        setDisplayText(snap.display, pendingOpIsPattern_ ? "AiF" : "UAU");
    } else if (mode_ == MachineMode::CardFormatSelectBank || mode_ == MachineMode::CardFormatConfirm) {
        setDisplayText(snap.display, "FMt");
    } else if (mode_ == MachineMode::CardSaveSelectArea || mode_ == MachineMode::CardSaveConfirm) {
        setDisplayText(snap.display, pendingOpIsPattern_ ? "P.SV" : "S.SV");
    } else if (mode_ == MachineMode::CardLoadSelectArea || mode_ == MachineMode::CardLoadConfirm) {
        setDisplayText(snap.display, pendingOpIsPattern_ ? "P.Ld" : "S.Ld");
    } else if (mode_ == MachineMode::DeleteSelectPad || mode_ == MachineMode::DeleteConfirm) {
        setDisplayText(snap.display, "dEL");
    } else if (mode_ == MachineMode::TruncateConfirm) {
        setDisplayText(snap.display, "trC");
    } else if (mode_ == MachineMode::DeleteAllSelectMem || mode_ == MachineMode::DeleteAllConfirm) {
        setDisplayText(snap.display, "dAL");
    } else if (mode_ == MachineMode::ExchangeSelectFirst || mode_ == MachineMode::ExchangeSelectSecond ||
               mode_ == MachineMode::ExchangeConfirm) {
        setDisplayText(snap.display, "CHG");
    } else if (mode_ == MachineMode::SampleWaitingAutoTrigger) {
        setDisplayText(snap.display, "rdY");
    } else if (mode_ == MachineMode::SamplingActive || mode_ == MachineMode::ResamplingActive) {
        setDisplayText(snap.display, "rEC");
    } else if (mode_ == MachineMode::ResampleSelectSource) {
        setDisplayText(snap.display, "LEV");
    } else if (mode_ == MachineMode::PatternRecCountIn) {
        char buf[8]; std::snprintf(buf, sizeof(buf), " -%d", std::clamp(countInBeatsLeft_, 1, 4));
        setDisplayText(snap.display, buf);
    } else if (mode_ == MachineMode::PatternRecActive) {
        if (patternEraseMode_) {
            setDisplayText(snap.display, "ErS");
            for (int p = 0; p < 8; ++p) if (btnHeld_[localPadToControl(p)]) snap.display.blinkDots = true;
        } else if (recQuantizeEdit_) {
            setDisplayText(snap.display, quantizeLabel(quantizeMode_));
        } else {
            int bar = (static_cast<int>(seqTickPos_) / (4 * kPPQN)) + 1;
            int beat = ((static_cast<int>(seqTickPos_) / kPPQN) % 4) + 1;
            char buf[12];
            std::snprintf(buf, sizeof(buf), "%2d.%d", std::min(99, bar), beat);
            setDisplayText(snap.display, buf);
        }
    } else if (mode_ == MachineMode::PatternRecStandby) {
        if (recLengthEdit_) {
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", recPatternLen_);
            setDisplayText(snap.display, buf);
        } else if (recQuantizeEdit_) {
            setDisplayText(snap.display, quantizeLabel(quantizeMode_));
        } else {
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(patternBpm_)));
            setDisplayText(snap.display, buf);
        }
    } else if (mode_ == MachineMode::EditStartEndLevel) {
        setDisplayText(snap.display, "Edt");
    } else if (mode_ == MachineMode::EditTimeBpm) {
        if (patternSelectMode_) {
            char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(patternBpm_)));
            setDisplayText(snap.display, buf);
        } else if (currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData) {
            const SampleSlot& s = samples_[currentPad_];
            if (s.timeModifyMode == -1) setDisplayText(snap.display, "Ptn");
            else if (s.timeModifyMode > 0) {
                char buf[16]; std::snprintf(buf, sizeof(buf), "%3d", std::clamp(s.timeModifyMode, 40, 200));
                setDisplayText(snap.display, buf);
            } else {
                char buf[8]; std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(s.originalBpm)));
                setDisplayText(snap.display, buf);
            }
        }
    } else if (patternSelectMode_) {
        setDisplayText(snap.display, "Ptn");
    } else {
        // Default Normal display: current pad BPM or pattern BPM!
        float dispBpm = patternPlaying_ ? patternBpm_
            : ((currentPad_ >= 0 && currentPad_ < kTotalPads && samples_[currentPad_].hasData)
               ? samples_[currentPad_].originalBpm : patternBpm_);
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%3d", static_cast<int>(std::round(dispBpm)));
        setDisplayText(snap.display, buf);
    }

    return snap;
}

} // namespace mr303
