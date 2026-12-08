#pragma once
#include "core/sp303_machine.h"
#include "ui/sp303_layout.h"
#include <array>
#include <cstdint>
#include <mutex>
#include <string>

namespace mr303 {

enum class MidiControllerPreset : int {
    UniversalOmni = 0,     // Works out-of-the-box with ANY controller (all channels, pads 36-67, std CCs)
    BossSp303Standard = 1, // Authentic SP-303 hardware (selected ch, notes 35-67)
    BossSp303Rhythm = 2,   // Authentic SP-303 Rhythm Module (ch 10, notes 95-127)
    AkaiMpdMpcMpk = 3,     // Akai MPD218/226/232, MPC Studio/One/Live, MPK Mini/249/261
    RolandSp404 = 4,       // Roland SP-404 / SP-404SX / SP-404A / SP-404MKII / TR-8S
    NovationLaunch = 5,    // Novation Launchpad / Launchkey / Circuit
    NiMaschine = 6,        // Native Instruments Maschine / Mikro / Komplete Kontrol
    ArturiaBeatMini = 7,   // Arturia BeatStep / KeyStep / MiniLab / KeyLab
    KorgNanoPad = 8,       // Korg nanoPAD / nanoKONTROL / padKONTROL / SQ-64
    kPresetCount = 9
};

const char* midiPresetName(MidiControllerPreset p);

struct MidiBinding {
    bool bound = false;
    bool isCC = false;      // false = Note, true = Control Change
    int channel = 0;        // 0 = Omni (any channel), 1..16 = specific channel
    int number = -1;        // Note 0..127 or CC 0..127
};

class MidiMapper {
public:
    MidiMapper();

    void setPreset(MidiControllerPreset preset);
    MidiControllerPreset preset() const { return preset_; }

    void setOmniChannel(bool omni) { omniChannel_ = omni; }
    bool omniChannel() const { return omniChannel_; }

    // Interactive MIDI Learn: call before user twists knob or hits pad/button on any MIDI controller
    void beginLearnKnob(int knobId);
    void beginLearnControl(int controlId);
    void cancelLearn();
    bool isLearning() const { return learnTargetType_ != 0; }
    std::string learnPromptText() const;
    void clearCustomLearn();

    // Process incoming raw MIDI short message -> dispatches to SP303Machine!
    // Returns true if a MIDI Learn binding was just captured!
    bool handleMidiMessage(uint8_t status, uint8_t data1, uint8_t data2, SP303Machine& machine);

    bool saveToFile(const std::string& path) const;
    bool loadFromFile(const std::string& path);

private:
    mutable std::mutex mutex_;
    MidiControllerPreset preset_ = MidiControllerPreset::UniversalOmni;
    bool omniChannel_ = true;

    // Custom MIDI Learn bindings (override preset defaults!)
    std::array<MidiBinding, ui::kKnobCount> knobBindings_{};
    std::array<MidiBinding, ui::kControlCount> controlBindings_{};

    // Learn state: 0 = idle, 1 = learning knob, 2 = learning control
    int learnTargetType_ = 0;
    int learnTargetId_ = -1;

    bool matchBinding(const MidiBinding& b, bool isCC, int ch1to16, int num) const;
    bool dispatchPresetCC(int cc, int val, SP303Machine& machine);
    bool dispatchPresetNote(bool isNoteOn, int note, int vel, SP303Machine& machine);
};

} // namespace mr303
