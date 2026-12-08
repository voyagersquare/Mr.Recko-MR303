#pragma once
#ifdef _WIN32

#include "core/sp303_machine.h"
#include <functional>

namespace mr303::platform {

// Opens (or focuses if already open) the modeless SP-303 hardware-styled 256-Step Song Arranger window.
void openSongArrangerWindow(void* parentHwnd, mr303::SP303Machine* machine,
                            std::function<void()> onStateChanged = nullptr);

// Closes the Song Arranger window cleanly during app shutdown.
void closeSongArrangerWindow();

} // namespace mr303::platform

#endif // _WIN32
