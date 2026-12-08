#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>

#include "core/sp303_machine.h"
#include "miniaudio.h"
#include "platform/resource.h"
#include "ui/sp303_layout.h"
#include "ui/sp303_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Menu command IDs
enum CmdId : UINT {
    IDM_FILE_LOAD_PAD = 1001,
    IDM_FILE_EXPORT_WAV,
    IDM_FILE_EXPORT_TRIM,
    IDM_FILE_SAVE_STATE,
    IDM_FILE_LOAD_STATE,
    IDM_FILE_RESET_FACTORY,
    IDM_FILE_EXIT,

    IDM_CARD_INSERT = 1101,
    IDM_CARD_PROTECT,
    IDM_INT_PROTECT,
    IDM_UNLIMITED_MEM,
    IDM_CARD_IMPORT_A,
    IDM_CARD_IMPORT_B,
    IDM_CARD_IMPORT_C,
    IDM_CARD_IMPORT_D,
    IDM_CARD_OPEN_DIR,

    IDM_POWER_TOGGLE = 1201,
    IDM_HELP_SHORTCUTS = 1301,
    IDM_HELP_ABOUT,

    IDM_MIDI_SYNC_AUTO = 1401,
    IDM_MIDI_SYNC_TEMPO,
    IDM_MIDI_SYNC_OFF,
    IDM_MIDI_RHYTHM_MAP,

    IDM_CTX_LOAD_PAD = 1501,
    IDM_CTX_EXPORT_FULL,
    IDM_CTX_EXPORT_TRIM,
    IDM_CTX_CLEAR_PAD,

    IDM_AUDIO_OUT_BASE = 2000, // 2000..2099
    IDM_AUDIO_IN_BASE  = 2100, // 2100..2199
    IDM_MIDI_DEV_BASE  = 2200, // 2200..2299
    IDM_MIDI_CH_BASE   = 2300, // 2300..2315
};

std::string wideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(sz > 0 ? sz - 1 : 0, '\0');
    if (sz > 1) WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, out.data(), sz, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), sz);
    return out;
}

std::string getExeDirUtf8() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    fs::path p(buf);
    return wideToUtf8(p.parent_path().wstring());
}

bool isModifierControl(int id) {
    using namespace mr303::ui;
    return id == BTN_REMAIN || id == BTN_CANCEL || id == BTN_MFX ||
           id == BTN_DEL || id == BTN_MARK || id == BTN_TAP_TEMPO || id == PAD_HOLD;
}

int padControlToLocal(int ctrlId) {
    using namespace mr303::ui;
    if (ctrlId >= PAD_1 && ctrlId <= PAD_4) return ctrlId - PAD_1;
    if (ctrlId >= PAD_5 && ctrlId <= PAD_8) return 4 + (ctrlId - PAD_5);
    return -1;
}

struct AppState {
    HWND hwnd = nullptr;
    HMENU hMenu = nullptr;
    HMENU hAudioOutMenu = nullptr;
    HMENU hAudioInMenu = nullptr;
    HMENU hMidiDevMenu = nullptr;

    mr303::SP303Machine machine;
    mr303::ui::SP303Renderer renderer;

    // Audio engine (miniaudio WASAPI duplex / playback fallback)
    ma_context maCtx{};
    bool maCtxInit = false;
    ma_device audioDev{};
    bool audioDevInit = false;
    bool audioDuplex = false;
    int selectedOutIdx = -1; // -1 = system default
    int selectedInIdx  = -1; // -1 = system default
    std::vector<ma_device_info> playbackDevs;
    std::vector<ma_device_info> captureDevs;

    // WinMM MIDI IN
    HMIDIIN hMidiIn = nullptr;
    int selectedMidiDev = -1;

    // Directories
    std::string dataDir;
    std::string smartMediaDir;

    // UI Interaction State
    std::array<bool, mr303::ui::kControlCount> mouseHeld{};
    std::array<bool, mr303::ui::kControlCount> keyHeld{};
    std::array<bool, mr303::ui::kControlCount> latchedMod{}; // right-click latched modifier!
    int activeMouseControl = -1;
    int activeDragKnob = -1;
    bool draggingMicWheel = false;
    int dragStartY = 0;
    float dragStartVal = 0.5f;
    int hoveredControl = -1;
    int hoveredKnob = -1;
    int contextPadLocal = 0;

    // Offscreen DIB for flicker-free StretchDIBits
    BITMAPINFO dibInfo{};
};

AppState* g_app = nullptr;

// Miniaudio Real-Time Audio Callback
void audioDataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount) {
    auto* app = static_cast<AppState*>(pDevice->pUserData);
    if (!app) return;
    int inCh = app->audioDuplex ? static_cast<int>(pDevice->capture.channels) : 0;
    app->machine.processAudioBlock(static_cast<const float*>(pInput),
                                   static_cast<float*>(pOutput),
                                   static_cast<int>(frameCount), inCh);
}

// WinMM MIDI Input Callback
void CALLBACK midiInCallback(HMIDIIN /*hMidiIn*/, UINT wMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR /*dwParam2*/) {
    auto* app = reinterpret_cast<AppState*>(dwInstance);
    if (!app) return;
    if (wMsg == MIM_DATA) {
        uint8_t status = static_cast<uint8_t>(dwParam1 & 0xFF);
        uint8_t data1  = static_cast<uint8_t>((dwParam1 >> 8) & 0xFF);
        uint8_t data2  = static_cast<uint8_t>((dwParam1 >> 16) & 0xFF);
        app->machine.onMidiShortMessage(status, data1, data2);
    }
}

bool startAudioDevice(AppState& app) {
    if (app.audioDevInit) {
        ma_device_uninit(&app.audioDev);
        app.audioDevInit = false;
    }
    if (!app.maCtxInit) {
        if (ma_context_init(nullptr, 0, nullptr, &app.maCtx) != MA_SUCCESS) return false;
        app.maCtxInit = true;
    }

    // Enumerate devices
    ma_device_info* pPlay = nullptr; ma_uint32 nPlay = 0;
    ma_device_info* pCap  = nullptr; ma_uint32 nCap  = 0;
    if (ma_context_get_devices(&app.maCtx, &pPlay, &nPlay, &pCap, &nCap) == MA_SUCCESS) {
        app.playbackDevs.assign(pPlay, pPlay + nPlay);
        app.captureDevs.assign(pCap, pCap + nCap);
    }

    // Try Duplex (playback + capture for EXT SOURCE & live sampling) first
    if (!app.captureDevs.empty()) {
        ma_device_config cfg = ma_device_config_init(ma_device_type_duplex);
        cfg.sampleRate = mr303::kSampleRate;
        cfg.periodSizeInFrames = 256;
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 2;
        if (app.selectedOutIdx >= 0 && app.selectedOutIdx < static_cast<int>(app.playbackDevs.size()))
            cfg.playback.pDeviceID = &app.playbackDevs[app.selectedOutIdx].id;
        cfg.capture.format = ma_format_f32;
        cfg.capture.channels = 2;
        if (app.selectedInIdx >= 0 && app.selectedInIdx < static_cast<int>(app.captureDevs.size()))
            cfg.capture.pDeviceID = &app.captureDevs[app.selectedInIdx].id;
        cfg.dataCallback = audioDataCallback;
        cfg.pUserData = &app;

        if (ma_device_init(&app.maCtx, &cfg, &app.audioDev) == MA_SUCCESS) {
            if (ma_device_start(&app.audioDev) == MA_SUCCESS) {
                app.audioDevInit = true;
                app.audioDuplex = true;
                return true;
            }
            ma_device_uninit(&app.audioDev);
        }
    }

    // Graceful fallback to Playback-only if no microphone/line-in is enabled
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.sampleRate = mr303::kSampleRate;
    cfg.periodSizeInFrames = 256;
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    if (app.selectedOutIdx >= 0 && app.selectedOutIdx < static_cast<int>(app.playbackDevs.size()))
        cfg.playback.pDeviceID = &app.playbackDevs[app.selectedOutIdx].id;
    cfg.dataCallback = audioDataCallback;
    cfg.pUserData = &app;

    if (ma_device_init(&app.maCtx, &cfg, &app.audioDev) == MA_SUCCESS) {
        if (ma_device_start(&app.audioDev) == MA_SUCCESS) {
            app.audioDevInit = true;
            app.audioDuplex = false;
            return true;
        }
        ma_device_uninit(&app.audioDev);
    }
    return false;
}

void openMidiDevice(AppState& app, int devIdx) {
    if (app.hMidiIn) {
        midiInStop(app.hMidiIn);
        midiInClose(app.hMidiIn);
        app.hMidiIn = nullptr;
    }
    app.selectedMidiDev = -1;
    if (devIdx < 0) return;
    if (midiInOpen(&app.hMidiIn, static_cast<UINT>(devIdx),
                   reinterpret_cast<DWORD_PTR>(midiInCallback),
                   reinterpret_cast<DWORD_PTR>(&app), CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
        midiInStart(app.hMidiIn);
        app.selectedMidiDev = devIdx;
    }
}

bool loadEmbeddedAssets(AppState& app) {
    auto loadRes = [](int id, const uint8_t*& ptr, size_t& sz) -> bool {
        HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
        if (!hRes) return false;
        HGLOBAL hMem = LoadResource(nullptr, hRes);
        if (!hMem) return false;
        ptr = static_cast<const uint8_t*>(LockResource(hMem));
        sz = static_cast<size_t>(SizeofResource(nullptr, hRes));
        return ptr && sz > 0;
    };
    const uint8_t *pBase = nullptr, *pLit = nullptr, *pKnob = nullptr;
    size_t sBase = 0, sLit = 0, sKnob = 0;
    if (loadRes(IDR_PNG_BASE, pBase, sBase) &&
        loadRes(IDR_PNG_LIT, pLit, sLit) &&
        loadRes(IDR_PNG_KNOB, pKnob, sKnob)) {
        if (app.renderer.loadFromMemory(pBase, sBase, pLit, sLit, pKnob, sKnob)) return true;
    }
    return app.renderer.loadFromFiles(getExeDirUtf8() + "\\assets");
}

std::string openAudioFileDialog(HWND hwnd) {
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Audio Files (*.wav;*.aif;*.aiff;*.mp3;*.flac)\0*.wav;*.aif;*.aiff;*.mp3;*.flac\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    ofn.lpstrTitle = L"Load Sample into SP-303 Pad";
    if (GetOpenFileNameW(&ofn)) return wideToUtf8(fileBuf);
    return {};
}

std::string saveWavFileDialog(HWND hwnd, const std::wstring& defaultName) {
    wchar_t fileBuf[MAX_PATH * 2]{};
    wcsncpy(fileBuf, defaultName.c_str(), MAX_PATH * 2 - 1);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"WAVE Audio (*.wav)\0*.wav\0";
    ofn.lpstrDefExt = L"wav";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    ofn.lpstrTitle = L"Export SP-303 Pad as WAV";
    if (GetSaveFileNameW(&ofn)) return wideToUtf8(fileBuf);
    return {};
}

void rebuildDynamicMenus(AppState& app) {
    if (!app.hMenu) return;

    // Audio Output submenu
    while (DeleteMenu(app.hAudioOutMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hAudioOutMenu, MF_STRING | (app.selectedOutIdx == -1 ? MF_CHECKED : 0),
                IDM_AUDIO_OUT_BASE, L"System Default Output");
    for (size_t i = 0; i < app.playbackDevs.size() && i < 64; ++i) {
        std::wstring name = utf8ToWide(app.playbackDevs[i].name);
        UINT flags = MF_STRING | (app.selectedOutIdx == static_cast<int>(i) ? MF_CHECKED : 0);
        AppendMenuW(app.hAudioOutMenu, flags, IDM_AUDIO_OUT_BASE + 1 + static_cast<UINT>(i), name.c_str());
    }

    // Audio Input submenu
    while (DeleteMenu(app.hAudioInMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hAudioInMenu, MF_STRING | (app.selectedInIdx == -1 ? MF_CHECKED : 0),
                IDM_AUDIO_IN_BASE, L"System Default Input (Line / Mic)");
    for (size_t i = 0; i < app.captureDevs.size() && i < 64; ++i) {
        std::wstring name = utf8ToWide(app.captureDevs[i].name);
        UINT flags = MF_STRING | (app.selectedInIdx == static_cast<int>(i) ? MF_CHECKED : 0);
        AppendMenuW(app.hAudioInMenu, flags, IDM_AUDIO_IN_BASE + 1 + static_cast<UINT>(i), name.c_str());
    }

    // MIDI Input submenu
    while (DeleteMenu(app.hMidiDevMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hMidiDevMenu, MF_STRING | (app.selectedMidiDev == -1 ? MF_CHECKED : 0),
                IDM_MIDI_DEV_BASE, L"(None / Disabled)");
    UINT nMidi = midiInGetNumDevs();
    for (UINT i = 0; i < nMidi && i < 64; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            UINT flags = MF_STRING | (app.selectedMidiDev == static_cast<int>(i) ? MF_CHECKED : 0);
            AppendMenuW(app.hMidiDevMenu, flags, IDM_MIDI_DEV_BASE + 1 + i, caps.szPname);
        }
    }

    // Sync checkboxes
    CheckMenuItem(app.hMenu, IDM_CARD_INSERT,   MF_BYCOMMAND | (app.machine.isCardInserted() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_CARD_PROTECT,  MF_BYCOMMAND | (app.machine.isCardWriteProtect() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_INT_PROTECT,   MF_BYCOMMAND | (app.machine.isInternalProtect() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_UNLIMITED_MEM, MF_BYCOMMAND | (app.machine.isUnlimitedMemory() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_RHYTHM_MAP, MF_BYCOMMAND | (app.machine.rhythmModuleMap() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_AUTO,  MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Auto ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_TEMPO, MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Tempo ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_OFF,   MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Off ? MF_CHECKED : MF_UNCHECKED));
    for (int ch = 1; ch <= 16; ++ch) {
        CheckMenuItem(app.hMenu, IDM_MIDI_CH_BASE + (ch - 1),
                      MF_BYCOMMAND | (app.machine.midiChannel() == ch ? MF_CHECKED : MF_UNCHECKED));
    }
}

HMENU createMainMenu(AppState& app) {
    HMENU hBar = CreateMenu();

    HMENU hFile = CreatePopupMenu();
    AppendMenuW(hFile, MF_STRING, IDM_FILE_LOAD_PAD,      L"&Load Sample to Current Pad...\tCtrl+O");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXPORT_WAV,    L"&Export Current Pad to WAV...");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXPORT_TRIM,   L"Export Current Pad (&Trimmed Mark) to WAV...");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_SAVE_STATE,    L"&Save SP-303 State\tCtrl+S");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_LOAD_STATE,    L"Re&load Saved State");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_RESET_FACTORY, L"&Reset Factory Bank A + Demo Pattern");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXIT,          L"E&xit");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hFile), L"&File");

    HMENU hCard = CreatePopupMenu();
    AppendMenuW(hCard, MF_STRING, IDM_CARD_INSERT,   L"64MB SmartMedia Card &Inserted (Banks C/D)");
    AppendMenuW(hCard, MF_STRING, IDM_CARD_PROTECT,  L"Card Write-Protect Sticker (&Prt)");
    AppendMenuW(hCard, MF_STRING, IDM_INT_PROTECT,   L"Internal Memory Protect (Prt)");
    AppendMenuW(hCard, MF_STRING, IDM_UNLIMITED_MEM, L"Unlimited Memory Mode (Modern PC)");
    AppendMenuW(hCard, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_A, L"Import SMPL0001-0008 from Card -> Bank &A");
    AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_B, L"Import SMPL0001-0008 from Card -> Bank &B");
    AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_C, L"Import SMPL0001-0008 from Card -> Bank &C");
    AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_D, L"Import SMPL0001-0008 from Card -> Bank &D");
    AppendMenuW(hCard, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hCard, MF_STRING, IDM_CARD_OPEN_DIR, L"&Open Virtual SmartMedia Folder...");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hCard), L"&SmartMedia");

    HMENU hAudio = CreatePopupMenu();
    app.hAudioOutMenu = CreatePopupMenu();
    app.hAudioInMenu  = CreatePopupMenu();
    AppendMenuW(hAudio, MF_POPUP, reinterpret_cast<UINT_PTR>(app.hAudioOutMenu), L"Audio &Output Device");
    AppendMenuW(hAudio, MF_POPUP, reinterpret_cast<UINT_PTR>(app.hAudioInMenu),  L"Audio &Input Device (Mic / Line In)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hAudio), L"&Audio");

    HMENU hMidi = CreatePopupMenu();
    app.hMidiDevMenu = CreatePopupMenu();
    HMENU hMidiCh = CreatePopupMenu();
    for (int ch = 1; ch <= 16; ++ch) {
        wchar_t lbl[32]; swprintf(lbl, 32, L"Channel %d", ch);
        AppendMenuW(hMidiCh, MF_STRING, IDM_MIDI_CH_BASE + (ch - 1), lbl);
    }
    AppendMenuW(hMidi, MF_POPUP, reinterpret_cast<UINT_PTR>(app.hMidiDevMenu), L"MIDI &Input Port");
    AppendMenuW(hMidi, MF_POPUP, reinterpret_cast<UINT_PTR>(hMidiCh),          L"MIDI Receive &Channel");
    AppendMenuW(hMidi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_AUTO,  L"Sync: Auto (Aut — Clock + Start/Stop)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_TEMPO, L"Sync: Tempo Only (tMP)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_OFF,   L"Sync: Off (oFF)");
    AppendMenuW(hMidi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_RHYTHM_MAP, L"Rhythm Sound Module Note Map (95-127)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hMidi), L"&MIDI");

    HMENU hPower = CreatePopupMenu();
    AppendMenuW(hPower, MF_STRING, IDM_POWER_TOGGLE, L"&Power Switch (ON / OFF)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hPower), L"&Power");

    HMENU hHelp = CreatePopupMenu();
    AppendMenuW(hHelp, MF_STRING, IDM_HELP_SHORTCUTS, L"&Controls & SP-303 Quick Guide");
    AppendMenuW(hHelp, MF_STRING, IDM_HELP_ABOUT,     L"&About Mr.Recko MR-303");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hHelp), L"&Help");

    app.hMenu = hBar;
    rebuildDynamicMenus(app);
    return hBar;
}

int vkToControlId(WPARAM vk, bool shiftDown) {
    using namespace mr303::ui;
    switch (vk) {
        case '1': case VK_NUMPAD1: case 'Q': return PAD_1;
        case '2': case VK_NUMPAD2: case 'W': return PAD_2;
        case '3': case VK_NUMPAD3: case 'A': return PAD_3;
        case '4': case VK_NUMPAD4: case 'S': return PAD_4;
        case '5': case VK_NUMPAD5: case 'Z': return PAD_5;
        case '6': case VK_NUMPAD6: case 'X': return PAD_6;
        case '7': case VK_NUMPAD7: case 'C': return PAD_7;
        case '8': case VK_NUMPAD8: case 'V': return PAD_8;
        case VK_SPACE: return PAD_HOLD;
        case 'E': return PAD_EXT_SOURCE;
        case VK_F1: return BTN_BANK_A;
        case VK_F2: return BTN_BANK_B;
        case VK_F3: return BTN_BANK_C;
        case VK_F4: return BTN_BANK_D;
        case 'P': return BTN_PATTERN_SEL;
        case VK_ESCAPE: case VK_BACK: return BTN_CANCEL;
        case VK_TAB: return BTN_REMAIN;
        case 'T': return BTN_TAP_TEMPO;
        case 'M': return BTN_MARK;
        case 'R': return shiftDown ? BTN_REC : -1;
        case 'D': return shiftDown ? BTN_DEL : -1;
        case 'F': return BTN_FILTER_DRIVE;
        case 'G': return BTN_VINYL_SIM;
        case 'H': return BTN_ISOLATOR;
        case 'J': return BTN_MFX;
        default: return -1;
    }
}

void getClientNormCoords(HWND hwnd, int mx, int my, float& nx, float& ny) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
    float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
    nx = static_cast<float>(mx) / cw;
    ny = static_cast<float>(my) / ch;
}

void showShortcutsDialog(HWND hwnd) {
    const wchar_t* msg =
        L"Mr.Recko MR-303 — BOSS SP-303 Dr. Sample Hardware Emulator\n\n"
        L"MOUSE CONTROLS:\n"
        L"• Left-click & hold Pads/Buttons (authentic Gate/Trigger/Hold)\n"
        L"• Right-click modifier buttons (MFX, REMAIN, CANCEL, DEL, MARK, TAP TEMPO, HOLD)\n"
        L"  to LATCH-HOLD them for effortless 1-handed SP-303 multi-button combos!\n"
        L"• Drag knobs vertically or scroll Mouse Wheel to turn knobs (Double-click = 12 o'clock)\n"
        L"• Drag & Drop WAV / AIFF / MP3 / FLAC files directly onto any Pad 1–8!\n"
        L"• Right-click any Pad 1–8 to Load Audio, Export WAV, or Clear Pad\n"
        L"• Click 'POWER ON' on top bezel to toggle power, scroll 'MIC LEVEL' wheel on bottom\n\n"
        L"KEYBOARD SHORTCUTS:\n"
        L"• Pads 1–8: Keys 1–8  (or Q,W,A,S,Z,X,C,V / Numpad 1–8)\n"
        L"• HOLD: Space   |   EXT SOURCE: E   |   Banks A–D: F1–F4\n"
        L"• PATTERN SELECT: P   |   CANCEL / PATTERN STOP: Esc / Backspace\n"
        L"• REMAIN: Tab   |   TAP TEMPO / EFFECT GRAB: T   |   MARK: M\n"
        L"• Quick FX: F (Filter+Drive), G (Vinyl Sim), H (Isolator), J (MFX)\n\n"
        L"CLASSIC SP-303 COMBOS (All Implemented!):\n"
        L"• Hold MFX + turn CTRL 3/MFX: Select MFX 1–21\n"
        L"• Hold REMAIN + Pad: Route FX per pad  |  REMAIN + FX Button: FX on ALL 32 pads\n"
        L"• Hold TAP TEMPO + FX Button: Momentary Effect Grab\n"
        L"• PATTERN SELECT -> Pad 1: Play Factory Demo Groove! (CANCEL stops)\n"
        L"• RESAMPLE -> Select Pad + FX -> REC -> Dest Pad -> REC -> Source Pad: Digital Resampling!";
    MessageBoxW(hwnd, msg, L"Mr.Recko MR-303 — Controls & Quick Guide", MB_OK | MB_ICONINFORMATION);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState* app = g_app;
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1; // Flicker-free custom paint

        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int cw = std::max<int>(1, rc.right - rc.left);
            int ch = std::max<int>(1, rc.bottom - rc.top);

            std::array<bool, mr303::ui::kControlCount> pressed{};
            for (int i = 0; i < mr303::ui::kControlCount; ++i) {
                pressed[i] = app->mouseHeld[i] || app->keyHeld[i] || app->latchedMod[i];
            }
            auto snap = app->machine.getUiSnapshot();
            app->renderer.renderFrame(snap, pressed, app->hoveredControl, app->hoveredKnob);

            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, nullptr);
            StretchDIBits(hdc, 0, 0, cw, ch,
                          0, 0, app->renderer.width(), app->renderer.height(),
                          app->renderer.framebufferBGRA(), &app->dibInfo,
                          DIB_RGB_COLORS, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SIZING: {
            // Preserve exact BOSS SP-303 aspect ratio (840 : 1210) while resizing!
            auto* r = reinterpret_cast<RECT*>(lParam);
            RECT adj{0, 0, 0, 0};
            DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            AdjustWindowRectEx(&adj, style, TRUE, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)));
            int ncW = adj.right - adj.left;
            int ncH = adj.bottom - adj.top;
            double aspect = static_cast<double>(mr303::ui::kBaseWidth) / static_cast<double>(mr303::ui::kBaseHeight);

            int w = std::max(340, static_cast<int>((r->right - r->left) - ncW));
            int h = std::max(490, static_cast<int>((r->bottom - r->top) - ncH));
            if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) {
                h = static_cast<int>(std::round(w / aspect));
                r->bottom = r->top + h + ncH;
            } else {
                w = static_cast<int>(std::round(h * aspect));
                r->right = r->left + w + ncW;
            }
            return TRUE;
        }

        case WM_MOUSEMOVE: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            if (app->activeDragKnob >= 0) {
                float delta = static_cast<float>(app->dragStartY - my) / 180.0f;
                float nv = std::clamp(app->dragStartVal + delta, 0.0f, 1.0f);
                app->machine.onKnobChanged(app->activeDragKnob, nv);
                return 0;
            }
            if (app->draggingMicWheel) {
                float delta = static_cast<float>(app->dragStartY - my) / 140.0f;
                app->machine.setMicLevel(std::clamp(app->dragStartVal + delta, 0.0f, 1.0f));
                return 0;
            }
            float nx, ny;
            getClientNormCoords(hwnd, mx, my, nx, ny);
            app->hoveredKnob = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            app->hoveredControl = (app->hoveredKnob < 0) ? mr303::ui::SP303Renderer::hitTestControl(nx, ny) : -1;
            return 0;
        }

        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            float nx, ny;
            getClientNormCoords(hwnd, mx, my, nx, ny);

            // Top bezel Power switch
            if (mr303::ui::SP303Renderer::hitTestPowerSwitch(nx, ny)) {
                if (app->machine.isPoweredOn()) app->machine.powerOff();
                else app->machine.powerOn(false);
                return 0;
            }
            // Bottom bezel MIC LEVEL wheel
            if (mr303::ui::SP303Renderer::hitTestMicWheel(nx, ny)) {
                app->draggingMicWheel = true;
                app->dragStartY = my;
                app->dragStartVal = app->machine.getUiSnapshot().micLevel;
                SetCapture(hwnd);
                return 0;
            }

            int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            if (kb >= 0) {
                app->activeDragKnob = kb;
                app->dragStartY = my;
                app->dragStartVal = app->machine.getUiSnapshot().knobValues[kb];
                SetCapture(hwnd);
                return 0;
            }

            int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
            if (cid >= 0) {
                // If user left-clicks a latched modifier, release its latch cleanly
                if (app->latchedMod[cid]) {
                    app->latchedMod[cid] = false;
                    app->machine.onButtonUp(cid);
                    return 0;
                }
                app->activeMouseControl = cid;
                app->mouseHeld[cid] = true;
                app->machine.onButtonDown(cid);
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (app->activeDragKnob >= 0) {
                app->activeDragKnob = -1;
                ReleaseCapture();
            }
            if (app->draggingMicWheel) {
                app->draggingMicWheel = false;
                ReleaseCapture();
            }
            if (app->activeMouseControl >= 0) {
                int cid = app->activeMouseControl;
                app->activeMouseControl = -1;
                app->mouseHeld[cid] = false;
                if (!app->latchedMod[cid]) app->machine.onButtonUp(cid);
                ReleaseCapture();
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            float nx, ny;
            getClientNormCoords(hwnd, mx, my, nx, ny);
            int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            if (kb >= 0) {
                // Double-click snaps knob cleanly to 12 o'clock center (0.5)!
                app->machine.onKnobChanged(kb, 0.5f);
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            float nx, ny;
            getClientNormCoords(hwnd, mx, my, nx, ny);
            int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
            if (cid >= 0 && isModifierControl(cid)) {
                // Toggle 1-hand latch for hardware combo buttons (MFX, REMAIN, CANCEL, DEL, MARK, TAP, HOLD)!
                app->latchedMod[cid] = !app->latchedMod[cid];
                if (app->latchedMod[cid]) app->machine.onButtonDown(cid);
                else app->machine.onButtonUp(cid);
                return 0;
            }
            int lp = padControlToLocal(cid);
            if (lp >= 0) {
                app->contextPadLocal = lp;
                POINT pt{mx, my};
                ClientToScreen(hwnd, &pt);
                HMENU hPop = CreatePopupMenu();
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LOAD_PAD,    L"Load Audio File (WAV/AIFF/MP3/FLAC)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_FULL, L"Export Pad as WAV (Full)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_TRIM, L"Export Pad as WAV (Trimmed Start/End)...");
                AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hPop, MF_STRING, IDM_CTX_CLEAR_PAD,   L"Clear Pad");
                TrackPopupMenu(hPop, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(hPop);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd, &pt);
            float nx, ny;
            getClientNormCoords(hwnd, pt.x, pt.y, nx, ny);
            int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            if (kb >= 0) {
                float step = (delta > 0 ? 1.0f : -1.0f) * ((GetKeyState(VK_SHIFT) & 0x8000) ? 0.01f : 0.035f);
                float cur = app->machine.getUiSnapshot().knobValues[kb];
                app->machine.onKnobChanged(kb, std::clamp(cur + step, 0.0f, 1.0f));
            } else if (mr303::ui::SP303Renderer::hitTestMicWheel(nx, ny)) {
                float step = (delta > 0 ? 0.05f : -0.05f);
                app->machine.setMicLevel(std::clamp(app->machine.getUiSnapshot().micLevel + step, 0.0f, 1.0f));
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            POINT pt{};
            DragQueryPoint(hDrop, &pt);
            float nx, ny;
            getClientNormCoords(hwnd, pt.x, pt.y, nx, ny);
            int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
            int lp = padControlToLocal(cid);
            auto snap = app->machine.getUiSnapshot();
            int startPad = (lp >= 0) ? lp : (snap.currentPad % 8);
            int bank = snap.activeBank;

            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count && (startPad + static_cast<int>(i)) < 8; ++i) {
                wchar_t pathBuf[MAX_PATH * 2]{};
                if (DragQueryFileW(hDrop, i, pathBuf, MAX_PATH * 2)) {
                    app->machine.loadAudioToPad(bank, startPad + static_cast<int>(i), wideToUtf8(pathBuf));
                }
            }
            DragFinish(hDrop);
            return 0;
        }

        case WM_KEYDOWN: {
            if (lParam & (1 << 30)) return 0; // Ignore OS auto-repeat
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (ctrl && wParam == 'O') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_LOAD_PAD, 0); return 0; }
            if (ctrl && wParam == 'S') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_SAVE_STATE, 0); return 0; }
            int cid = vkToControlId(wParam, shift);
            if (cid >= 0 && !app->keyHeld[cid]) {
                app->keyHeld[cid] = true;
                app->machine.onButtonDown(cid);
            }
            return 0;
        }

        case WM_KEYUP: {
            int cid = vkToControlId(wParam, true);
            if (cid < 0) cid = vkToControlId(wParam, false);
            if (cid >= 0 && app->keyHeld[cid]) {
                app->keyHeld[cid] = false;
                app->machine.onButtonUp(cid);
            }
            return 0;
        }

        case WM_COMMAND: {
            UINT cmd = LOWORD(wParam);
            auto snap = app->machine.getUiSnapshot();

            if (cmd == IDM_FILE_LOAD_PAD) {
                std::string p = openAudioFileDialog(hwnd);
                if (!p.empty()) {
                    int cp = (snap.currentPad >= 0 && snap.currentPad < 32) ? snap.currentPad : 0;
                    app->machine.loadAudioToPad(cp / 8, cp % 8, p);
                }
            } else if (cmd == IDM_FILE_EXPORT_WAV || cmd == IDM_FILE_EXPORT_TRIM) {
                int cp = (snap.currentPad >= 0 && snap.currentPad < 32) ? snap.currentPad : 0;
                wchar_t def[64]; swprintf(def, 64, L"SP303_%c%d.wav", L"ABCD"[cp / 8], (cp % 8) + 1);
                std::string p = saveWavFileDialog(hwnd, def);
                if (!p.empty()) app->machine.exportPadToWav(cp / 8, cp % 8, p, cmd == IDM_FILE_EXPORT_TRIM);
            } else if (cmd == IDM_FILE_SAVE_STATE) {
                app->machine.saveStateToDir(app->dataDir);
            } else if (cmd == IDM_FILE_LOAD_STATE) {
                app->machine.loadStateFromDir(app->dataDir);
            } else if (cmd == IDM_FILE_RESET_FACTORY) {
                if (MessageBoxW(hwnd, L"Restore Factory Bank A (Pads 1-8) and Demo Pattern A1?",
                                L"Mr.Recko MR-303", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    app->machine.resetFactoryData();
                }
            } else if (cmd == IDM_FILE_EXIT) {
                DestroyWindow(hwnd);
            } else if (cmd == IDM_CARD_INSERT) {
                app->machine.setCardInserted(!app->machine.isCardInserted());
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_CARD_PROTECT) {
                app->machine.setCardWriteProtect(!app->machine.isCardWriteProtect());
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_INT_PROTECT) {
                app->machine.setInternalProtect(!app->machine.isInternalProtect());
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_UNLIMITED_MEM) {
                app->machine.setUnlimitedMemory(!app->machine.isUnlimitedMemory());
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_CARD_IMPORT_A && cmd <= IDM_CARD_IMPORT_D) {
                app->machine.importCardFolderWavs(static_cast<int>(cmd - IDM_CARD_IMPORT_A));
            } else if (cmd == IDM_CARD_OPEN_DIR) {
                std::wstring wdir = utf8ToWide(app->smartMediaDir);
                ShellExecuteW(hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (cmd == IDM_POWER_TOGGLE) {
                if (app->machine.isPoweredOn()) app->machine.powerOff();
                else app->machine.powerOn(false);
            } else if (cmd == IDM_MIDI_SYNC_AUTO) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Auto); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_SYNC_TEMPO) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Tempo); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_SYNC_OFF) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Off); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_RHYTHM_MAP) {
                app->machine.setRhythmModuleMap(!app->machine.rhythmModuleMap()); rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_MIDI_CH_BASE && cmd < IDM_MIDI_CH_BASE + 16) {
                app->machine.setMidiChannel(static_cast<int>(cmd - IDM_MIDI_CH_BASE) + 1);
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_AUDIO_OUT_BASE && cmd < IDM_AUDIO_OUT_BASE + 80) {
                app->selectedOutIdx = static_cast<int>(cmd - IDM_AUDIO_OUT_BASE) - 1;
                startAudioDevice(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_AUDIO_IN_BASE && cmd < IDM_AUDIO_IN_BASE + 80) {
                app->selectedInIdx = static_cast<int>(cmd - IDM_AUDIO_IN_BASE) - 1;
                startAudioDevice(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_MIDI_DEV_BASE && cmd < IDM_MIDI_DEV_BASE + 80) {
                openMidiDevice(*app, static_cast<int>(cmd - IDM_MIDI_DEV_BASE) - 1);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_CTX_LOAD_PAD) {
                std::string p = openAudioFileDialog(hwnd);
                if (!p.empty()) app->machine.loadAudioToPad(snap.activeBank, app->contextPadLocal, p);
            } else if (cmd == IDM_CTX_EXPORT_FULL || cmd == IDM_CTX_EXPORT_TRIM) {
                wchar_t def[64]; swprintf(def, 64, L"SP303_%c%d.wav", L"ABCD"[snap.activeBank], app->contextPadLocal + 1);
                std::string p = saveWavFileDialog(hwnd, def);
                if (!p.empty()) app->machine.exportPadToWav(snap.activeBank, app->contextPadLocal, p, cmd == IDM_CTX_EXPORT_TRIM);
            } else if (cmd == IDM_CTX_CLEAR_PAD) {
                // Quick clear via SP-303 DEL sequence
                app->machine.onButtonDown(mr303::ui::BTN_DEL);
                app->machine.onButtonUp(mr303::ui::BTN_DEL);
                int pid = (app->contextPadLocal < 4) ? (mr303::ui::PAD_1 + app->contextPadLocal)
                                                     : (mr303::ui::PAD_5 + app->contextPadLocal - 4);
                app->machine.onButtonDown(pid); app->machine.onButtonUp(pid);
                app->machine.onButtonDown(mr303::ui::BTN_DEL); app->machine.onButtonUp(mr303::ui::BTN_DEL);
            } else if (cmd == IDM_HELP_SHORTCUTS) {
                showShortcutsDialog(hwnd);
            } else if (cmd == IDM_HELP_ABOUT) {
                MessageBoxW(hwnd,
                    L"Mr.Recko MR-303 (v1.0)\n"
                    L"Hardware-Accurate BOSS SP-303 Dr. Sample Standalone Emulator for Windows 11\n\n"
                    L"• 1:1 3D Blender Cycles Photorealistic Chassis, Knobs & Translucent Pads\n"
                    L"• All 26 Hardware DSP Effects (including authentic SP-303 Vinyl Sim)\n"
                    L"• 8-Voice Polyphony, Standard/Long/Lo-Fi Grades, Real-Time Time Modify\n"
                    L"• 96 PPQN Pattern Sequencer, Digital Resampling, Virtual 64MB SmartMedia & MIDI",
                    L"About Mr.Recko MR-303", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }

        case WM_DESTROY:
            app->machine.saveStateToDir(app->dataDir);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDPIAware();

    AppState app;
    g_app = &app;

    // Setup persistent local data + SmartMedia card folders next to the .exe
    std::string exeDir = getExeDirUtf8();
    app.dataDir = exeDir + "\\mr303_data";
    app.smartMediaDir = exeDir + "\\smartmedia";
    app.machine.setSmartMediaDir(app.smartMediaDir);
    app.machine.loadStateFromDir(app.dataDir); // Restores saved banks if present, else Factory Bank A!

    if (!loadEmbeddedAssets(app)) {
        MessageBoxW(nullptr, L"Failed to load SP-303 Blender visual assets.", L"Mr.Recko MR-303", MB_OK | MB_ICONERROR);
        return 1;
    }

    // Prepare top-down 32-bit BGRA DIB header
    app.dibInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    app.dibInfo.bmiHeader.biWidth = app.renderer.width();
    app.dibInfo.bmiHeader.biHeight = -app.renderer.height(); // Top-down!
    app.dibInfo.bmiHeader.biPlanes = 1;
    app.dibInfo.bmiHeader.biBitCount = 32;
    app.dibInfo.bmiHeader.biCompression = BI_RGB;

    // Start low-latency WASAPI audio
    startAudioDevice(app);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"MrReckoMR303Window";
    RegisterClassExW(&wc);

    // Choose crisp default desktop window size (~82% of work-area height, exact SP-303 aspect)
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int maxH = std::max<int>(640, static_cast<int>((workArea.bottom - workArea.top) * 0.84));
    int clientH = std::min(920, maxH);
    int clientW = static_cast<int>(std::round(clientH * static_cast<double>(mr303::ui::kBaseWidth) / mr303::ui::kBaseHeight));

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT winRect{0, 0, clientW, clientH};
    AdjustWindowRectEx(&winRect, style, TRUE, WS_EX_ACCEPTFILES);

    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES, wc.lpszClassName,
        L"Mr.Recko MR-303 — BOSS SP-303 Dr. Sample",
        style, CW_USEDEFAULT, CW_USEDEFAULT,
        winRect.right - winRect.left, winRect.bottom - winRect.top,
        nullptr, createMainMenu(app), hInst, nullptr);
    app.hwnd = hwnd;

    // Enable native Windows 11 Dark Title Bar
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // 60 FPS hardware LED & 7-segment refresh timer
    SetTimer(hwnd, 1, 16, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(hwnd, 1);
    openMidiDevice(app, -1);
    if (app.audioDevInit) ma_device_uninit(&app.audioDev);
    if (app.maCtxInit) ma_context_uninit(&app.maCtx);
    return 0;
}
