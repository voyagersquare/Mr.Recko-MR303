#include "core/midi_mapper.h"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace mr303 {

const char* midiPresetName(MidiControllerPreset p) {
    switch (p) {
        case MidiControllerPreset::UniversalOmni:     return "Universal / Auto (All Controllers, Omni)";
        case MidiControllerPreset::BossSp303Standard: return "BOSS SP-303 Standard (Notes 35-67)";
        case MidiControllerPreset::BossSp303Rhythm:   return "BOSS SP-303 Rhythm Module (Ch 10, Notes 95-127)";
        case MidiControllerPreset::AkaiMpdMpcMpk:     return "Akai MPD / MPC / MPK (Pads + Q-Link Knobs)";
        case MidiControllerPreset::RolandSp404:       return "Roland SP-404 / MKII / TR Series";
        case MidiControllerPreset::NovationLaunch:    return "Novation Launchpad / Launchkey";
        case MidiControllerPreset::NiMaschine:        return "NI Maschine / Komplete Kontrol";
        case MidiControllerPreset::ArturiaBeatMini:   return "Arturia BeatStep / MiniLab / KeyLab";
        case MidiControllerPreset::KorgNanoPad:       return "Korg nanoPAD / padKONTROL / nanoKONTROL";
        default: return "Universal";
    }
}

MidiMapper::MidiMapper() = default;

void MidiMapper::setPreset(MidiControllerPreset preset) {
    std::lock_guard<std::mutex> lock(mutex_);
    preset_ = preset;
    omniChannel_ = (preset != MidiControllerPreset::BossSp303Standard &&
                    preset != MidiControllerPreset::BossSp303Rhythm);
}

void MidiMapper::beginLearnKnob(int knobId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (knobId >= 0 && knobId < ui::kKnobCount) {
        learnTargetType_ = 1;
        learnTargetId_ = knobId;
    }
}

void MidiMapper::beginLearnControl(int controlId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (controlId >= 0 && controlId < ui::kControlCount) {
        learnTargetType_ = 2;
        learnTargetId_ = controlId;
    }
}

void MidiMapper::cancelLearn() {
    std::lock_guard<std::mutex> lock(mutex_);
    learnTargetType_ = 0;
    learnTargetId_ = -1;
}

std::string MidiMapper::learnPromptText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (learnTargetType_ == 1 && learnTargetId_ >= 0 && learnTargetId_ < ui::kKnobCount) {
        return std::string("MIDI LEARN: Move knob/fader for ") + ui::kKnobs[learnTargetId_].id;
    }
    if (learnTargetType_ == 2 && learnTargetId_ >= 0 && learnTargetId_ < ui::kControlCount) {
        return std::string("MIDI LEARN: Press pad/button for ") + ui::kControls[learnTargetId_].id;
    }
    return {};
}

void MidiMapper::clearCustomLearn() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& b : knobBindings_) b = MidiBinding{};
    for (auto& b : controlBindings_) b = MidiBinding{};
    learnTargetType_ = 0;
    learnTargetId_ = -1;
}

bool MidiMapper::matchBinding(const MidiBinding& b, bool isCC, int ch1to16, int num) const {
    if (!b.bound || b.isCC != isCC || b.number != num) return false;
    return (b.channel == 0 || b.channel == ch1to16);
}

bool MidiMapper::dispatchPresetCC(int cc, int val, SP303Machine& machine) {
    float norm = static_cast<float>(std::clamp(val, 0, 127)) / 127.0f;
    bool pressed = (val >= 64);

    // Universal standard CCs shared across controllers:
    if (cc == 7) { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
    if (cc == 64) { // Sustain pedal => HOLD pad!
        if (pressed) machine.onButtonDown(ui::PAD_HOLD);
        else machine.onButtonUp(ui::PAD_HOLD);
        return true;
    }

    switch (preset_) {
        case MidiControllerPreset::AkaiMpdMpcMpk:
            // Akai MPK Mini (CC 70-77), MPD218/226/232 (CC 3,9,12,13,14,15 / 16-19 / 1-4)
            if (cc == 70 || cc == 3  || cc == 16) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 71 || cc == 9  || cc == 17) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 72 || cc == 12 || cc == 18) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 73 || cc == 13 || cc == 19) { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            // Akai Q-Link bank 2 (CC 74-77 / 14-15) -> direct FX triggers
            if (cc == 74) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 75) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 76) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            // Akai MMC/Transport CCs (115-119)
            if (cc == 117 && pressed) { machine.onButtonDown(ui::BTN_CANCEL); machine.onButtonUp(ui::BTN_CANCEL); return true; }
            if (cc == 118 && pressed) { machine.onButtonDown(ui::BTN_PATTERN_SEL); machine.onButtonUp(ui::BTN_PATTERN_SEL); return true; }
            if (cc == 119 && pressed) { machine.onButtonDown(ui::BTN_REC); machine.onButtonUp(ui::BTN_REC); return true; }
            break;

        case MidiControllerPreset::RolandSp404:
            // Roland SP-404 / MKII CTRL 1-3 (CC 16, 17, 18 / 80-83)
            if (cc == 16 || cc == 74) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 17 || cc == 71) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 18 || cc == 73) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 19)             { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        case MidiControllerPreset::NovationLaunch:
            // Launchkey / LaunchControl encoders CC 21-24
            if (cc == 21) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 22) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 23) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 24 || cc == 41) { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        case MidiControllerPreset::NiMaschine:
            // NI Maschine / Komplete Kontrol macro knobs CC 14-17
            if (cc == 14) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 15) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 16) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 17) { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        case MidiControllerPreset::ArturiaBeatMini:
            // Arturia MiniLab / BeatStep encoders (CC 74, 71, 76, 77 / CC 10, 11, 12, 13)
            if (cc == 74 || cc == 10) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 71 || cc == 11) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 76 || cc == 12) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 77 || cc == 13) { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        case MidiControllerPreset::KorgNanoPad:
            // Korg nanoPAD X/Y pad (CC 1, 2) + nanoKONTROL (CC 16-19, 0-3)
            if (cc == 1  || cc == 16) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 2  || cc == 17) { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 18 || cc == 3)  { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 19 || cc == 0)  { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        case MidiControllerPreset::UniversalOmni:
            // Broadest universal CC support: Mod wheel / Cutoff / Resonance / Drive / Gen Purpose 1-4
            if (cc == 1  || cc == 16 || cc == 70 || cc == 74 || cc == 21 || cc == 14) { machine.onKnobChanged(ui::KNOB_CTRL1, norm); return true; }
            if (cc == 2  || cc == 17 || cc == 71 || cc == 22 || cc == 15)             { machine.onKnobChanged(ui::KNOB_CTRL2, norm); return true; }
            if (cc == 3  || cc == 18 || cc == 72 || cc == 73 || cc == 23 || cc == 76) { machine.onKnobChanged(ui::KNOB_CTRL3, norm); return true; }
            if (cc == 19 || cc == 24 || cc == 77)                                     { machine.onKnobChanged(ui::KNOB_VOLUME, norm); return true; }
            break;

        default: break;
    }
    return false;
}

bool MidiMapper::dispatchPresetNote(bool isNoteOn, int note, int vel, SP303Machine& machine) {
    // Hardware-authentic SP-303 modes go straight to SP303Machine::onMidiShortMessage
    if (preset_ == MidiControllerPreset::BossSp303Standard ||
        preset_ == MidiControllerPreset::BossSp303Rhythm) {
        return false; // let caller pass directly to SP303Machine
    }

    // For Akai MPD/MPC/MPK, Novation, NI Maschine, Arturia, Korg, Roland SP-404, Universal Omni:
    // Map standard 4x4 drum pad ranges cleanly!
    //   - Notes 36..67 => Banks A1..D8 (identical to SP-303!)
    //   - Note 35      => EXT SOURCE
    //   - Notes 68..73 => Direct FX toggle buttons (Filter+Drive, Pitch, Delay, MFX, Vinyl Sim, Isolator)!
    //   - Lower keyboard octaves (Notes 24..31, e.g. C1..G1 on compact 25-key keyboards) => active bank Pads 1..8!
    //   - Higher Akai/Novation banks (Notes 76..83, 84..91) => Bank C & D pads!
    int mappedSp303Note = -1;
    if (note >= 35 && note <= 67) {
        mappedSp303Note = note;
    } else if (note >= 24 && note <= 31) {
        int activeBank = machine.getUiSnapshot().activeBank;
        mappedSp303Note = 36 + activeBank * 8 + (note - 24);
    } else if (note >= 68 && note <= 73) {
        // Convenience FX triggers on extra pads/keys (e.g. Launchpad/MPK upper pads)
        static constexpr int fxBtns[6] = {
            ui::BTN_FILTER_DRIVE, ui::BTN_PITCH, ui::BTN_DELAY,
            ui::BTN_MFX, ui::BTN_VINYL_SIM, ui::BTN_ISOLATOR
        };
        if (isNoteOn) machine.onButtonDown(fxBtns[note - 68]);
        else machine.onButtonUp(fxBtns[note - 68]);
        return true;
    } else if (note >= 95 && note <= 127) {
        mappedSp303Note = 35 + (note - 95);
    }

    if (mappedSp303Note >= 35 && mappedSp303Note <= 67) {
        // Forward on the machine's active receive channel so omni works transparently!
        int ch = machine.midiChannel() - 1;
        uint8_t st = static_cast<uint8_t>((isNoteOn ? 0x90 : 0x80) | (ch & 0x0F));
        // Temporarily ensure normal note map translation
        int sendNote = machine.rhythmModuleMap() ? (95 + (mappedSp303Note - 35)) : mappedSp303Note;
        machine.onMidiShortMessage(st, static_cast<uint8_t>(sendNote), static_cast<uint8_t>(isNoteOn ? vel : 0));
        return true;
    }
    return false;
}

bool MidiMapper::handleMidiMessage(uint8_t status, uint8_t data1, uint8_t data2, SP303Machine& machine) {
    // System Real-Time (Clock 0xF8, Start 0xFA, Continue 0xFB, Stop 0xFC) always go straight to SP303Machine
    if (status >= 0xF8) {
        machine.onMidiShortMessage(status, data1, data2);
        return false;
    }

    uint8_t msgType = status & 0xF0;
    int ch1to16 = (status & 0x0F) + 1;
    bool isCC = (msgType == 0xB0);
    bool isNoteOn = (msgType == 0x90 && data2 > 0);
    bool isNoteOff = (msgType == 0x80 || (msgType == 0x90 && data2 == 0));

    std::lock_guard<std::mutex> lock(mutex_);

    // 1. Capture Interactive MIDI Learn!
    if (learnTargetType_ != 0) {
        if (learnTargetType_ == 1 && isCC) {
            knobBindings_[learnTargetId_] = MidiBinding{true, true, omniChannel_ ? 0 : ch1to16, static_cast<int>(data1)};
            learnTargetType_ = 0;
            learnTargetId_ = -1;
            return true;
        }
        if (learnTargetType_ == 2 && (isNoteOn || (isCC && data2 >= 64))) {
            controlBindings_[learnTargetId_] = MidiBinding{true, isCC, omniChannel_ ? 0 : ch1to16, static_cast<int>(data1)};
            learnTargetType_ = 0;
            learnTargetId_ = -1;
            return true;
        }
        return false;
    }

    // 2. Check Custom MIDI Learn bindings first (highest priority!)
    if (isCC) {
        // CC 120 = All Sound Off
        if (data1 == 120) {
            machine.onMidiShortMessage(static_cast<uint8_t>(0xB0 | ((machine.midiChannel() - 1) & 0x0F)), 120, 0);
            return false;
        }
        for (int k = 0; k < ui::kKnobCount; ++k) {
            if (matchBinding(knobBindings_[k], true, ch1to16, data1)) {
                machine.onKnobChanged(k, static_cast<float>(data2) / 127.0f);
                return false;
            }
        }
        for (int c = 0; c < ui::kControlCount; ++c) {
            if (matchBinding(controlBindings_[c], true, ch1to16, data1)) {
                if (data2 >= 64) machine.onButtonDown(c);
                else machine.onButtonUp(c);
                return false;
            }
        }
        // Fallback to controller preset CC mapping
        if (omniChannel_ || ch1to16 == machine.midiChannel()) {
            dispatchPresetCC(data1, data2, machine);
        }
        return false;
    }

    if (isNoteOn || isNoteOff) {
        for (int c = 0; c < ui::kControlCount; ++c) {
            if (matchBinding(controlBindings_[c], false, ch1to16, data1)) {
                if (isNoteOn) machine.onButtonDown(c);
                else machine.onButtonUp(c);
                return false;
            }
        }
        if (!omniChannel_ && ch1to16 != machine.midiChannel()) return false;

        if (!dispatchPresetNote(isNoteOn, data1, data2, machine)) {
            machine.onMidiShortMessage(status, data1, data2);
        }
    }
    return false;
}

bool MidiMapper::saveToFile(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ofstream f(path);
    if (!f) return false;
    f << "preset=" << static_cast<int>(preset_) << "\n";
    f << "omni=" << (omniChannel_ ? 1 : 0) << "\n";
    for (int k = 0; k < ui::kKnobCount; ++k) {
        const auto& b = knobBindings_[k];
        if (b.bound) f << "knob " << k << " " << (b.isCC ? 1 : 0) << " " << b.channel << " " << b.number << "\n";
    }
    for (int c = 0; c < ui::kControlCount; ++c) {
        const auto& b = controlBindings_[c];
        if (b.bound) f << "ctrl " << c << " " << (b.isCC ? 1 : 0) << " " << b.channel << " " << b.number << "\n";
    }
    return f.good();
}

bool MidiMapper::loadFromFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("preset=", 0) == 0) {
            int p = std::clamp(std::stoi(line.substr(7)), 0, static_cast<int>(MidiControllerPreset::kPresetCount) - 1);
            preset_ = static_cast<MidiControllerPreset>(p);
        } else if (line.rfind("omni=", 0) == 0) {
            omniChannel_ = (std::stoi(line.substr(5)) != 0);
        } else if (line.rfind("knob ", 0) == 0) {
            std::istringstream iss(line.substr(5));
            int id, iscc, ch, num;
            if (iss >> id >> iscc >> ch >> num && id >= 0 && id < ui::kKnobCount) {
                knobBindings_[id] = MidiBinding{true, iscc != 0, ch, num};
            }
        } else if (line.rfind("ctrl ", 0) == 0) {
            std::istringstream iss(line.substr(5));
            int id, iscc, ch, num;
            if (iss >> id >> iscc >> ch >> num && id >= 0 && id < ui::kControlCount) {
                controlBindings_[id] = MidiBinding{true, iscc != 0, ch, num};
            }
        }
    }
    return true;
}

} // namespace mr303
