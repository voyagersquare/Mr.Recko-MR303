#pragma once
#ifdef _WIN32

#include "core/sp303_machine.h"
#include <string>
#include <windows.h>

namespace mr303::platform {

// Opens the Recko Mr. MR303 Sample Browser with live Auto-Preview, Play/Stop, Loop,
// Volume control, and interactive Waveform display (routed through active WASAPI/ASIO engine).
// Returns true and sets outUtf8Path if the user chose a sample to load onto the target pad.
bool openSampleBrowserDialog(HWND owner,
                             SP303Machine& machine,
                             int targetBank0to3,
                             int targetPad0to7,
                             std::string& outUtf8Path);

// Opens the surgical visual MARK / Start-End Waveform Editor for a loaded pad.
// Allows sample-accurate Start/End dragging, +/- 1ms nudging, zero-crossing snap, and live audition.
// Returns true if the user applied updated Start/End markers.
bool openPadMarkWaveformDialog(HWND owner,
                               SP303Machine& machine,
                               int bank0to3,
                               int pad0to7);

} // namespace mr303::platform

#endif // _WIN32
