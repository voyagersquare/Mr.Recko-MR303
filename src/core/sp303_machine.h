#pragma once
#include "core/sp303_types.h"
#include "dsp/sp303_effects.h"
#include "dsp/voice_engine.h"
#include "ui/sp303_layout.h"
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

namespace mr303 {

enum class MachineMode : uint8_t {
    PowerOff = 0,
    Booting,
    Normal,
    // Sample / Resample workflow
    SampleStandbySelectPad,
    SampleStandbyArmed,
    SampleWaitingAutoTrigger,
    SamplingActive,
    ResampleSelectSource,
    ResampleSelectDestPad,
    ResampleArmed,
    ResamplingActive,
    AutoSampleThresholdEdit,
    // Edit modes
    EditStartEndLevel,
    EditTimeBpm,
    // Delete / Truncate / Exchange
    DeleteSelectPad,
    DeleteConfirm,
    TruncateConfirm,
    DeleteAllSelectMem,
    DeleteAllConfirm,
    ExchangeSelectFirst,
    ExchangeSelectSecond,
    ExchangeConfirm,
    // Pattern Sequencer
    PatternRecSelectPad,
    PatternRecStandby,
    PatternRecCountIn,
    PatternRecActive,
    // SmartMedia Card operations
    CardFormatSelectBank,
    CardFormatConfirm,
    CardSaveSelectArea,
    CardSaveConfirm,
    CardLoadSelectArea,
    CardLoadConfirm,
    CardImportSelectBank,
    CardImportConfirm,
    // Boot utility modes
    BootMidiSyncEdit,
    BootInitConfirm,
    BusyProgress // Short animated Pads 1..8 progress bar like real SP-303
};

class SP303Machine {
public:
    SP303Machine();

    // Power & Boot
    void powerOn(bool skipBootDelay = false);
    void powerOff();
    bool isPoweredOn() const { return poweredOn_; }

    // Front Panel Interaction (called from UI thread)
    void onButtonDown(int controlId);
    void onButtonUp(int controlId);
    void onKnobChanged(int knobId, float norm01);
    void setMicLevel(float norm01);

    // Direct Host Convenience Helpers (Drag&Drop, Menu actions, SmartMedia card)
    bool loadAudioToPad(int bank0to3, int pad0to7, const std::string& filePath);
    bool exportPadToWav(int bank0to3, int pad0to7, const std::string& filePath, bool trimmedOnly = false);
    void setCardInserted(bool inserted);
    bool isCardInserted() const { return cardInserted_; }
    void setCardWriteProtect(bool protect) { cardWriteProtect_ = protect; }
    bool isCardWriteProtect() const { return cardWriteProtect_; }
    void setInternalProtect(bool protect) { internalProtect_ = protect; }
    bool isInternalProtect() const { return internalProtect_; }
    void setUnlimitedMemory(bool unlimited) { unlimitedMemory_ = unlimited; }
    bool isUnlimitedMemory() const { return unlimitedMemory_; }
    void clearAllData();
    void resetFactoryData();
    void setSmartMediaDir(const std::string& dirPath);
    bool importCardFolderWavs(int destBank0to3);

    // Dedicated user Samples folder (Documents\Mr. Recko MR303\Samples) where all used samples are auto-copied
    void setUserSamplesDir(const std::string& dirPath);
    std::string userSamplesDir() const { return userSamplesDir_; }

    // Save/Load complete machine state to/from folder or single .mr303 project file
    bool saveStateToDir(const std::string& dirPath);
    bool loadStateFromDir(const std::string& dirPath);
    bool saveProjectToFile(const std::string& filePath);
    bool loadProjectFromFile(const std::string& filePath);
    bool hasUnsavedProjectChanges() const;

    // MIDI Input (called from WinMM MIDI callback thread)
    void onMidiShortMessage(uint8_t status, uint8_t data1, uint8_t data2);
    void setMidiChannel(int ch1to16);
    int midiChannel() const { return midiChannel_; }
    void setMidiSyncMode(MidiSyncMode m) { midiSyncMode_ = m; }
    MidiSyncMode midiSyncMode() const { return midiSyncMode_; }
    void setRhythmModuleMap(bool enable) { rhythmModuleMap_ = enable; }
    bool rhythmModuleMap() const { return rhythmModuleMap_; }

    // Real-Time Audio Callback (Stereo Duplex at active hostSampleRate_)
    void setHostSampleRate(double sr);
    double hostSampleRate() const { return hostSampleRate_; }
    void processAudioBlock(const float* inInterleaved, float* outInterleaved, int numFrames, int inChannels);

    // Built-in Sample Browser / Waveform Audition Player (routes through active WASAPI / ASIO output!)
    struct AuditionState {
        bool playing = false;
        bool loop = false;
        int currentFrame = 0;
        int totalFrames = 0;
        int sampleRate = 44100;
        float gain = 0.85f;
    };
    void startAudition(std::vector<float> left, std::vector<float> right, int sampleRate,
                       bool loop, int startFrame = 0, int endFrame = -1);
    void stopAudition();
    void seekAudition(int frame);
    void setAuditionLoop(bool loop);
    void setAuditionGain(float gain01);
    AuditionState getAuditionState() const;

    // Precision Pad Start/End/MARK Waveform API
    struct PadWaveformSnapshot {
        bool hasData = false;
        bool isStereo = false;
        int sampleRate = 44100;
        int startFrame = 0;
        int endFrame = 0;
        bool markActive = false;
        bool loopMode = false;
        float originalBpm = 120.0f;
        std::vector<float> left;
        std::vector<float> right;
    };
    PadWaveformSnapshot getPadWaveformSnapshot(int bank0to3, int pad0to7) const;
    bool setPadStartEnd(int bank0to3, int pad0to7, int startFrame, int endFrame, bool snapZeroCrossing = true);
    static int snapFrameToZeroCrossing(const SampleSlot& slot, int targetFrame, int radiusFrames = 66);

    // UI Snapshot for 60 FPS rendering
    struct UiSnapshot {
        bool poweredOn = true;
        std::array<float, ui::kControlCount> ledBrightness{}; // 0.0 .. 1.0
        std::array<float, ui::kKnobCount> knobValues{};
        float peakLed = 0.0f;
        float micLevel = 0.5f;
        Display3Seg display{};
        int activeBank = 0;
        int currentPad = 0;
        bool patternSelect = false;
        EffectType activeEffect = EffectType::None;
        int selectedMfx = 1;
        float patternBpm = 92.0f;
        std::string statusHint; // Optional subtle tooltip for Windows menu/titlebar
    };
    UiSnapshot getUiSnapshot() const;

    // Inspection helpers (for unit tests & status bar)
    const SampleSlot& sampleSlot(int idx) const { return samples_[idx]; }
    const PatternSlot& patternSlot(int idx) const { return patterns_[idx]; }
    MachineMode mode() const { return mode_; }
    double remainingStdMonoSeconds(bool card) const;

    // 256-Step Song Arranger (chains SP-303 patterns P1..P32 into a full song + WAV/MP3 export!)
    static constexpr int kSongMaxSteps = 256;
    struct SongSnapshot {
        std::array<int8_t, kSongMaxSteps> steps{};  // -1 = empty, 0..31 = P1..P32
        std::array<bool, kTotalPads> patternHasData{};
        std::array<int, kTotalPads> patternMeasures{};
        bool playing = false;
        bool loop = true;
        int currentStep = -1; // 0..255 when playing, -1 when stopped
        float bpm = 92.0f;
        double totalDurationSec = 0.0;
        int filledSteps = 0;
    };
    void setSongStep(int step0to255, int pattern0to31); // -1 clears step
    void clearSongSteps();
    void setSongLoop(bool loop);
    void startSongPlay(int startStep = 0);
    void stopSongPlay();
    void toggleSongPlayStop();
    SongSnapshot getSongSnapshot() const;
    bool exportSongToWav(const std::string& filePath, std::string& errOut);
    bool exportSongToMp3(const std::string& filePath, int bitrateKbps, std::string& errOut);

private:
    mutable std::mutex mutex_;

    double hostSampleRate_ = static_cast<double>(kSampleRate);
    std::chrono::steady_clock::time_point lastBlockSteadyTime_{};
    bool hasBlockSteadyTime_ = false;
    int lastBlockFrames_ = 256;

    bool poweredOn_ = false;
    MachineMode mode_ = MachineMode::PowerOff;
    double elapsedSec_ = 0.0;
    double bootTimerSec_ = 0.0;

    // Memory & Protection
    bool internalProtect_ = false; // Unlocked by default for smooth PC UX (toggleable via menu or REMAIN+Power)
    bool cardInserted_ = true;     // Virtual 64MB SmartMedia inserted by default
    bool cardFormatted_ = true;
    bool cardWriteProtect_ = false;
    bool unlimitedMemory_ = false;
    std::string smartMediaDir_;
    std::string userSamplesDir_;
    std::array<bool, kTotalPads> padArchivedInSamplesDir_{};
    uint64_t savedProjectHash_ = 0;
    bool hasAnyProjectDataLocked() const;
    uint64_t computeProjectStateHashLocked() const;

    std::array<SampleSlot, kTotalPads> samples_{};
    std::array<PatternSlot, kTotalPads> patterns_{};

    // 7 SmartMedia Backup Sets (each stores 16 internal samples or 16 internal patterns)
    struct SampleBackupSet { bool used = false; std::array<SampleSlot, 16> banksAB{}; };
    struct PatternBackupSet { bool used = false; std::array<PatternSlot, 16> banksAB{}; };
    std::array<SampleBackupSet, kBackupSets> sampleBackups_{};
    std::array<PatternBackupSet, kBackupSets> patternBackups_{};

    // Knobs (0..1)
    std::array<float, ui::kKnobCount> knobs_{0.78f, 0.50f, 0.50f, 0.50f};
    float micLevel_ = 0.70f;

    // Held button states for multi-button hardware combos
    std::array<bool, ui::kControlCount> btnHeld_{};

    // Panel State
    int activeSampleBank_ = 0;  // 0..3 (A..D)
    int activePatternBank_ = 0; // 0..3 (A..D)
    int currentPad_ = 0;        // 0..31 (or kExtSourcePad)
    bool patternSelectMode_ = false;

    // External Source
    bool extSourceActive_ = false;
    bool extSourceStereo_ = true;
    bool extSourceGate_ = false;
    bool extSourceFxAssign_ = true;
    float extSourceLevel_ = 0.85f;

    // Effects State
    EffectType activeEffect_ = EffectType::None;
    EffectType grabPrevEffect_ = EffectType::None;
    bool effectGrabActive_ = false;
    int selectedMfx_ = 1; // 1..21
    bool fxAllPads_ = false;
    // Per-effect stored knob settings (CTRL 1, 2, 3) so switching effects recalls naturally
    std::array<std::array<float, 3>, 27> fxKnobStore_{};

    // Sampling / Resampling State
    SamplingGrade recGrade_ = SamplingGrade::Standard;
    bool recStereo_ = true;
    int recTargetPad_ = -1;
    int autoSampleThreshold_ = 0; // 0 = OFF, 1..8
    float recPreBpm_ = 0.0f;      // 0 = unset ("---"), else 40..200
    float recInputGain_ = 1.0f;
    std::vector<float> recBufL_, recBufR_;
    double recDecimAccum_ = 0.0;
    float recLpStateL_ = 0.f, recLpStateR_ = 0.f;

    // Mark / Fine Edit State
    bool markWaitingEnd_ = false;
    int markTempStartFrame_ = 0;
    int editOrigStartFrame_ = 0;
    int editOrigEndFrame_ = 0;
    bool editOrigMarkActive_ = false;
    bool editWasMarked_ = false;
    bool editTouchedStart_ = false;
    bool editTouchedEnd_ = false;
    int editFineOffsetStart_ = 0;
    int editFineOffsetEnd_ = 0;

    // Delete / Exchange / Backup temp state
    int pendingPadA_ = -1;
    int pendingPadB_ = -1;
    bool pendingMemIsCard_ = false;
    int pendingArea_ = -1;
    bool pendingOpIsPattern_ = false;
    double busyTimerSec_ = 0.0;
    double busyTotalSec_ = 0.45;
    MachineMode busyNextMode_ = MachineMode::Normal;

    // Pattern Sequencer State
    float patternBpm_ = 92.0f;
    bool patternPlaying_ = false;
    int playingPatternIdx_ = -1;
    int armedSyncPatternIdx_ = 0;
    double seqTickPos_ = 0.0;
    int seqLastTickInt_ = -1;

    // 256-Step Song Arranger State
    std::array<int8_t, kSongMaxSteps> songSteps_{};
    bool songPlaying_ = false;
    bool songLoop_ = true;
    int songCurrentStep_ = -1;

    // Pattern Recording State
    int recPatternIdx_ = -1;
    int recPatternLen_ = 2;
    QuantizeMode quantizeMode_ = QuantizeMode::Q16;
    bool recLengthEdit_ = false;
    bool recQuantizeEdit_ = false;
    bool recMetronomeLevelEdit_ = false;
    bool recTimeBpmEdit_ = false;
    bool patternEraseMode_ = false;
    float metronomeLevel_ = 0.65f;
    int countInBeatsLeft_ = 4;
    double countInPhase_ = 0.0;
    // Metronome click synthesis
    int metroClickSamplesLeft_ = 0;
    float metroClickFreq_ = 1200.f;
    float metroClickPhase_ = 0.f;

    // Tap Tempo (high-precision steady_clock, works from 2+ taps)
    std::chrono::steady_clock::time_point tapTimesSteady_[4]{};
    int tapCount_ = 0;

    // Pattern Recording forward-quantize double-trigger prevention
    struct RecordedSkipEvent {
        int tick = -1;
        uint8_t padIndex = 0;
    };
    std::vector<RecordedSkipEvent> recPassSkipEvents_;

    // MIDI State (microsecond steady_clock 24-tick sliding window for rock-solid BPM sync!)
    int midiChannel_ = 1; // 1..16
    MidiSyncMode midiSyncMode_ = MidiSyncMode::Auto;
    bool rhythmModuleMap_ = false;
    bool midiClockActive_ = false;
    std::chrono::steady_clock::time_point lastMidiClockSteady_{};
    bool hasMidiClockSteady_ = false;
    std::array<std::chrono::steady_clock::time_point, 25> midiClockRing_{};
    int midiClockRingCount_ = 0;
    int midiClockRingHead_ = 0;

    // Built-in Audition Player (Sample Browser & Waveform Trim Editor)
    struct AuditionPlayer {
        std::vector<float> left;
        std::vector<float> right;
        int sampleRate = 44100;
        int startFrame = 0;
        int endFrame = 0;
        double playPos = 0.0;
        bool playing = false;
        bool loop = false;
        float gain = 0.85f;
    } audition_;

    // Display Transient Message
    std::string tempDisplayText_;
    double tempDisplayTimer_ = 0.0;
    bool tempDisplayBlinkDots_ = false;

    // Peak Meter
    float peakMeter_ = 0.0f;
    float peakHoldTimer_ = 0.0f;

    // Audio DSP Engines
    dsp::VoiceEngine voices_;
    dsp::SP303EffectsProcessor fx_;

    // Internal helpers
    void initDefaultFxKnobs();
    void showTempDisplay(const std::string& text, double seconds = 1.4, bool blinkDots = false);
    void setDisplayText(Display3Seg& disp, const std::string& s) const;
    float computeSyncBpm() const;
    int quantizeTick(int rawTick, int totalTicks) const;
    void fireMetronomeClick(bool downbeat);
    void startSamplingNow();
    void finishSampling(bool autoPlay);
    void startBusyAnimation(double sec, MachineMode nextMode = MachineMode::Normal);
    void handlePadPressNormal(int localPad, float velocity = 1.0f);
    void handlePadReleaseNormal(int localPad);
    void handleEffectButtonDown(EffectType fxType, int ctrlId);
    void handleEffectButtonUp(EffectType fxType, int ctrlId);
    void handleTapTempo();
    void advanceSequencerOneSample();
    void advanceTimersAndMetronome(double dtSec);
    int computePreciseMarkFrame(int padIdx, const SampleSlot& s) const;
    int findNextSongStep(int startFrom) const;
    bool renderSongOffline(std::vector<float>& outStereoInterleaved, std::string& errOut);
    bool checkWriteProtected(bool isCardOp);
    double usedStdMonoSeconds(bool card) const;
    float calcBlinkWave(LedMode m) const;
};

} // namespace mr303
