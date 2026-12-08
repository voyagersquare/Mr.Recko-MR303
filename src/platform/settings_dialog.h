#pragma once
#ifdef _WIN32

#include <functional>
#include <string>
#include <vector>

namespace mr303::platform {

struct SettingsDialogState {
    // 0 = Windows Audio (WASAPI), 1 = ASIO
    int deviceType = 0;

    // Device names for current deviceType (last entry is always "<< none >>")
    std::vector<std::string> deviceNames;
    int selectedDeviceIdx = 0; // index into deviceNames

    // Output channel pairs (e.g. "Out 1 + 2", "Out 3 + 4")
    std::vector<std::string> outputChannels;
    int activeOutputPair = 0;

    // Input channel pairs / sources (e.g. "In 1 + 2", "In 3 + 4", "PC System Audio (WASAPI Loopback)")
    std::vector<std::string> inputChannels;
    std::vector<bool> inputChannelsEnabled; // active input selection (radio/check)

    // Sample rates (e.g. 44100, 48000, ...)
    std::vector<int> sampleRates;
    int selectedSampleRate = 44100;

    // Buffer sizes in samples (e.g. 64, 128, 256, 512, 1024)
    std::vector<int> bufferSizes;
    int selectedBufferSize = 256;

    bool canOpenControlPanel = false;

    // Connected MIDI input ports with individual enable checkboxes
    std::vector<std::string> midiInputNames;
    std::vector<bool> midiInputEnabled;

    // MIDI Controller preset, channel, sync
    std::vector<std::string> midiPresetNames;
    int selectedMidiPreset = 0;
    int midiChannel = 0; // 0 = Omni, 1..16 = specific channel
    int midiSyncMode = 0; // 0 = Auto, 1 = Tempo, 2 = Off

    std::string statusMessage;
};

struct SettingsDialogCallbacks {
    std::function<void(SettingsDialogState&)> refreshState;
    std::function<void(int newDeviceType)> onDeviceTypeChanged;
    std::function<void(int newDeviceIdx)> onDeviceChanged;
    std::function<void(int outPairIdx)> onOutputChannelSelected;
    std::function<void(int inIdx, bool enabled)> onInputChannelToggled;
    std::function<void(int newSampleRate)> onSampleRateChanged;
    std::function<void(int newBufferSize)> onBufferSizeChanged;
    std::function<void()> onTestTone;
    std::function<void()> onControlPanel;
    std::function<void()> onResetDevice;
    std::function<void(int midiIdx, bool enabled)> onMidiInputToggled;
    std::function<void(int presetIdx)> onMidiPresetChanged;
    std::function<void(int channel)> onMidiChannelChanged;
    std::function<void(int syncMode)> onMidiSyncChanged;
    std::function<void()> onMidiLearnStart;
};

// Opens the dark-themed Audio / MIDI Settings modal window (matching JUCE AudioDeviceSelector layout).
void showAudioMidiSettingsDialog(void* parentHwnd, SettingsDialogCallbacks callbacks);

} // namespace mr303::platform

#endif // _WIN32
