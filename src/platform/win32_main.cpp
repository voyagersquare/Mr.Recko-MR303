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
#include <ole2.h>
#include <shellapi.h>

#include "core/midi_mapper.h"
#include "core/sp303_machine.h"
#include "core/wav_recorder.h"
#include "miniaudio.h"
#include "platform/asio_host.h"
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

enum class AudioBackendMode : int {
    Wasapi = 0,
    Asio   = 1
};

enum class CaptureSourceMode : int {
    MicOrLineIn   = 0,
    PcSystemAudio = 1 // WASAPI Loopback (YouTube, Spotify, DAW, Windows PC audio!)
};

enum CmdId : UINT {
    IDM_FILE_LOAD_PAD = 1001,
    IDM_FILE_EXPORT_WAV,
    IDM_FILE_EXPORT_TRIM,
    IDM_FILE_RECORD_MASTER,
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

    IDM_AUDIO_USE_WASAPI = 1201,
    IDM_AUDIO_ASIO_PANEL,
    IDM_AUDIO_SRC_MIC,
    IDM_AUDIO_SRC_PC_LOOPBACK,
    IDM_AUDIO_MONITOR_LOOPBACK,
    IDM_AUDIO_REFRESH_DEVS,

    IDM_POWER_TOGGLE = 1250,
    IDM_VIEW_FULLSCREEN,
    IDM_VIEW_SIZE_COMPACT,
    IDM_VIEW_SIZE_NORMAL,
    IDM_VIEW_SIZE_LARGE,
    IDM_VIEW_SIZE_FIT,

    IDM_HELP_SHORTCUTS = 1301,
    IDM_HELP_ABOUT,

    IDM_MIDI_ALL_DEVS = 1401,
    IDM_MIDI_NONE_DEV,
    IDM_MIDI_REFRESH,
    IDM_MIDI_LEARN_NEXT,
    IDM_MIDI_LEARN_CANCEL,
    IDM_MIDI_LEARN_CLEAR,
    IDM_MIDI_OMNI_CH,
    IDM_MIDI_SYNC_AUTO,
    IDM_MIDI_SYNC_TEMPO,
    IDM_MIDI_SYNC_OFF,
    IDM_MIDI_RHYTHM_MAP,

    IDM_CTX_LOAD_PAD = 1501,
    IDM_CTX_EXPORT_FULL,
    IDM_CTX_EXPORT_TRIM,
    IDM_CTX_LEARN_PAD,
    IDM_CTX_CLEAR_PAD,
    IDM_CTX_LEARN_KNOB,
    IDM_CTX_RESET_KNOB,

    IDM_AUDIO_OUT_BASE   = 2000, // 2000..2099
    IDM_AUDIO_IN_BASE    = 2100, // 2100..2199
    IDM_ASIO_DRV_BASE    = 2200, // 2200..2299
    IDM_MIDI_DEV_BASE    = 2300, // 2300..2399
    IDM_MIDI_CH_BASE     = 2400, // 2400..2415
    IDM_MIDI_PRESET_BASE = 2500  // 2500..2515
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
    return wideToUtf8(fs::path(buf).parent_path().wstring());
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
    HMENU hFileMenu = nullptr;
    HMENU hAudioOutMenu = nullptr;
    HMENU hAudioInMenu = nullptr;
    HMENU hAsioMenu = nullptr;
    HMENU hMidiDevMenu = nullptr;

    mr303::SP303Machine machine;
    mr303::MidiMapper midiMapper;
    mr303::WavStreamRecorder masterRecorder;
    mr303::StereoRingBuffer loopbackRing{32768};
    mr303::ui::SP303Renderer renderer;

    // Audio Backend (WASAPI + Loopback OR Native ASIO 2.x)
    AudioBackendMode backendMode = AudioBackendMode::Wasapi;
    CaptureSourceMode captureSource = CaptureSourceMode::MicOrLineIn;
    bool monitorLoopbackLive = false;

    ma_context maCtx{};
    bool maCtxInit = false;
    ma_device audioDev{};
    bool audioDevInit = false;
    bool audioDuplex = false;

    // Dedicated WASAPI Loopback device for sampling PC System Audio (YouTube/Spotify/Windows!)
    ma_device loopbackDev{};
    bool loopbackDevInit = false;

    int selectedOutIdx = -1;
    int selectedInIdx  = -1;
    std::vector<ma_device_info> playbackDevs;
    std::vector<ma_device_info> captureDevs;
    std::vector<float> audioScratchIn;

    // ASIO Host
    mr303::platform::AsioHost asioHost;
    std::vector<mr303::platform::AsioDriverDesc> asioDrivers;
    int selectedAsioIdx = -1;

    // WinMM MIDI IN (supports opening ALL connected controllers simultaneously!)
    std::vector<HMIDIIN> openMidiHandles;
    int selectedMidiMode = -2; // -2 = ALL connected MIDI devices, -1 = None, >=0 = specific port index
    bool midiLearnArmNextClick = false;

    // Directories
    std::string dataDir;
    std::string smartMediaDir;
    std::string midiMapPath;

    // UI Interaction State
    std::array<bool, mr303::ui::kControlCount> mouseHeld{};
    std::array<bool, mr303::ui::kControlCount> keyHeld{};
    std::array<bool, mr303::ui::kControlCount> latchedMod{};
    int activeMouseControl = -1;
    int activeDragKnob = -1;
    bool draggingMicWheel = false;
    int dragStartY = 0;
    float dragStartVal = 0.5f;
    int hoveredControl = -1;
    int hoveredKnob = -1;
    int contextPadLocal = 0;
    int contextKnobId = 0;

    // Rendering & Fullscreen
    BITMAPINFO dibInfo{};
    HBRUSH bgBrush = nullptr;
    bool isFullscreen = false;
    WINDOWPLACEMENT savedPlacement{sizeof(WINDOWPLACEMENT)};
};

AppState* g_app = nullptr;

// Exact aspect-ratio-preserving destination rect centered in client area (fixes maximized & fullscreen!)
RECT calcSamplerRect(HWND hwnd, int srcW, int srcH) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int cw = std::max<int>(1, rc.right - rc.left);
    int ch = std::max<int>(1, rc.bottom - rc.top);
    double srcAspect = static_cast<double>(srcW) / static_cast<double>(std::max(1, srcH));
    double dstAspect = static_cast<double>(cw) / static_cast<double>(ch);

    int dw, dh;
    if (dstAspect > srcAspect) {
        dh = ch;
        dw = static_cast<int>(std::round(dh * srcAspect));
    } else {
        dw = cw;
        dh = static_cast<int>(std::round(dw / srcAspect));
    }
    int ox = (cw - dw) / 2;
    int oy = (ch - dh) / 2;
    return RECT{ox, oy, ox + dw, oy + dh};
}

void getClientNormCoords(HWND hwnd, int mx, int my, float& nx, float& ny) {
    int sw = g_app ? g_app->renderer.width() : mr303::ui::kBaseWidth;
    int sh = g_app ? g_app->renderer.height() : mr303::ui::kBaseHeight;
    RECT sr = calcSamplerRect(hwnd, sw, sh);
    float dw = static_cast<float>(std::max<LONG>(1, sr.right - sr.left));
    float dh = static_cast<float>(std::max<LONG>(1, sr.bottom - sr.top));
    nx = static_cast<float>(mx - sr.left) / dw;
    ny = static_cast<float>(my - sr.top) / dh;
}

void updateWindowTitle(AppState& app) {
    std::wstring title = L"Mr.Recko MR-303 — BOSS SP-303 Dr. Sample";
    if (app.backendMode == AudioBackendMode::Asio && app.asioHost.isRunning()) {
        title += L"  [ASIO: " + utf8ToWide(app.asioHost.activeDriverName()) + L"]";
    } else if (app.captureSource == CaptureSourceMode::PcSystemAudio) {
        title += L"  [PC Audio Loopback Input]";
    }
    if (app.masterRecorder.isRecording()) {
        title += L"  ● REC WAV";
    }
    if (app.midiLearnArmNextClick) {
        title += L"  [MIDI LEARN: Click any Pad/Button/Knob]";
    } else if (app.midiMapper.isLearning()) {
        title += L"  [" + utf8ToWide(app.midiMapper.learnPromptText()) + L"]";
    }
    if (app.hwnd) SetWindowTextW(app.hwnd, title.c_str());
}

// WASAPI Loopback Capture Callback (captures Windows PC System Audio!)
void loopbackDataCallback(ma_device* pDevice, void* /*pOutput*/, const void* pInput, ma_uint32 frameCount) {
    auto* app = static_cast<AppState*>(pDevice->pUserData);
    if (!app || !pInput || frameCount == 0) return;
    app->loopbackRing.push(static_cast<const float*>(pInput), frameCount);
}

// Unified Audio Block Processing (called from either WASAPI or ASIO!)
void processUnifiedAudio(AppState& app, const float* hwIn, float* outStereo, int numFrames, int hwInCh) {
    const float* feedIn = hwIn;
    int feedCh = hwInCh;

    if (app.captureSource == CaptureSourceMode::PcSystemAudio && app.loopbackDevInit) {
        if (static_cast<int>(app.audioScratchIn.size()) < numFrames * 2) {
            app.audioScratchIn.resize(static_cast<size_t>(numFrames) * 2);
        }
        app.loopbackRing.pop(app.audioScratchIn.data(), static_cast<size_t>(numFrames));
        feedIn = app.audioScratchIn.data();
        feedCh = 2;
    }

    app.machine.processAudioBlock(feedIn, outStereo, numFrames, feedCh);

    // Record master stereo output to WAV file if session recording is active
    if (app.masterRecorder.isRecording()) {
        app.masterRecorder.writeFrames(outStereo, numFrames);
    }
}

void wasapiDataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount) {
    auto* app = static_cast<AppState*>(pDevice->pUserData);
    if (!app) return;
    int inCh = app->audioDuplex ? static_cast<int>(pDevice->capture.channels) : 0;
    processUnifiedAudio(*app, static_cast<const float*>(pInput), static_cast<float*>(pOutput),
                        static_cast<int>(frameCount), inCh);
}

void CALLBACK midiInCallback(HMIDIIN /*hMidiIn*/, UINT wMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR /*dwParam2*/) {
    auto* app = reinterpret_cast<AppState*>(dwInstance);
    if (!app) return;
    if (wMsg == MIM_DATA) {
        uint8_t status = static_cast<uint8_t>(dwParam1 & 0xFF);
        uint8_t data1  = static_cast<uint8_t>((dwParam1 >> 8) & 0xFF);
        uint8_t data2  = static_cast<uint8_t>((dwParam1 >> 16) & 0xFF);
        if (app->midiMapper.handleMidiMessage(status, data1, data2, app->machine)) {
            app->midiMapper.saveToFile(app->midiMapPath);
            if (app->hwnd) PostMessageW(app->hwnd, WM_APP + 1, 0, 0);
        }
    }
}

void stopLoopbackCapture(AppState& app) {
    if (app.loopbackDevInit) {
        ma_device_uninit(&app.loopbackDev);
        app.loopbackDevInit = false;
    }
    app.loopbackRing.clear();
}

bool startLoopbackCapture(AppState& app) {
    stopLoopbackCapture(app);
    if (!app.maCtxInit) {
        if (ma_context_init(nullptr, 0, nullptr, &app.maCtx) != MA_SUCCESS) return false;
        app.maCtxInit = true;
    }
    ma_device_config cfg = ma_device_config_init(ma_device_type_loopback);
    cfg.sampleRate = mr303::kSampleRate;
    cfg.capture.format = ma_format_f32;
    cfg.capture.channels = 2;
    if (app.selectedOutIdx >= 0 && app.selectedOutIdx < static_cast<int>(app.playbackDevs.size())) {
        cfg.capture.pDeviceID = &app.playbackDevs[app.selectedOutIdx].id;
    }
    cfg.dataCallback = loopbackDataCallback;
    cfg.pUserData = &app;

    if (ma_device_init(&app.maCtx, &cfg, &app.loopbackDev) == MA_SUCCESS) {
        if (ma_device_start(&app.loopbackDev) == MA_SUCCESS) {
            app.loopbackDevInit = true;
            return true;
        }
        ma_device_uninit(&app.loopbackDev);
    }
    return false;
}

void stopAllAudio(AppState& app) {
    stopLoopbackCapture(app);
    app.asioHost.stopAndClose();
    if (app.audioDevInit) {
        ma_device_uninit(&app.audioDev);
        app.audioDevInit = false;
        app.audioDuplex = false;
    }
}

bool startAudioEngine(AppState& app, std::string* errOut = nullptr) {
    // Capture target ASIO CLSID before stopping or re-enumerating devices!
    std::string targetAsioClsid;
    if (app.backendMode == AudioBackendMode::Asio &&
        app.selectedAsioIdx >= 0 && app.selectedAsioIdx < static_cast<int>(app.asioDrivers.size())) {
        targetAsioClsid = app.asioDrivers[app.selectedAsioIdx].clsid;
    }

    const bool hadWasapi = app.audioDevInit || app.loopbackDevInit;
    stopAllAudio(app);
    if (hadWasapi && app.backendMode == AudioBackendMode::Asio) {
        // Give Windows WASAPI/WDM a brief moment to release hardware endpoints before ASIO opens them
        Sleep(45);
    }

    if (!app.maCtxInit) {
        if (ma_context_init(nullptr, 0, nullptr, &app.maCtx) != MA_SUCCESS) return false;
        app.maCtxInit = true;
    }

    // Refresh WASAPI & verified 64-bit ASIO lists
    ma_device_info* pPlay = nullptr; ma_uint32 nPlay = 0;
    ma_device_info* pCap  = nullptr; ma_uint32 nCap  = 0;
    if (ma_context_get_devices(&app.maCtx, &pPlay, &nPlay, &pCap, &nCap) == MA_SUCCESS) {
        app.playbackDevs.assign(pPlay, pPlay + nPlay);
        app.captureDevs.assign(pCap, pCap + nCap);
    }
    app.asioDrivers = mr303::platform::AsioHost::enumerateDrivers();

    // Re-sync selectedAsioIdx by CLSID after refresh
    if (!targetAsioClsid.empty()) {
        app.selectedAsioIdx = -1;
        for (size_t i = 0; i < app.asioDrivers.size(); ++i) {
            if (app.asioDrivers[i].clsid == targetAsioClsid) {
                app.selectedAsioIdx = static_cast<int>(i);
                break;
            }
        }
    }

    // Mode 1: Native Windows ASIO 2.x Driver
    if (app.backendMode == AudioBackendMode::Asio && !targetAsioClsid.empty()) {
        std::string err;
        HWND targetHwnd = app.hwnd;
        bool ok = app.asioHost.openAndStart(
            targetAsioClsid,
            app.hwnd,
            static_cast<double>(mr303::kSampleRate),
            [&app](const float* inBuf, float* outBuf, int frames, int inCh) {
                processUnifiedAudio(app, inBuf, outBuf, frames, inCh);
            },
            err,
            [targetHwnd]() {
                if (targetHwnd) PostMessageW(targetHwnd, WM_APP + 2, 0, 0);
            });
        if (ok) {
            if (app.captureSource == CaptureSourceMode::PcSystemAudio) {
                startLoopbackCapture(app);
            }
            updateWindowTitle(app);
            return true;
        }
        if (errOut) *errOut = err;
        // Fallback safely to WASAPI if ASIO failed
        app.backendMode = AudioBackendMode::Wasapi;
        app.selectedAsioIdx = -1;
    }

    // Start PC System Audio Loopback capture if selected
    if (app.captureSource == CaptureSourceMode::PcSystemAudio) {
        startLoopbackCapture(app);
    }

    // Mode 2: Native Windows 11 WASAPI (Duplex when Mic/Line selected, Playback-only when Loopback selected!)
    bool wantDuplex = (app.captureSource == CaptureSourceMode::MicOrLineIn && !app.captureDevs.empty());
    if (wantDuplex) {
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
        cfg.dataCallback = wasapiDataCallback;
        cfg.pUserData = &app;

        if (ma_device_init(&app.maCtx, &cfg, &app.audioDev) == MA_SUCCESS) {
            if (ma_device_start(&app.audioDev) == MA_SUCCESS) {
                app.audioDevInit = true;
                app.audioDuplex = true;
                updateWindowTitle(app);
                return true;
            }
            ma_device_uninit(&app.audioDev);
        }
    }

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.sampleRate = mr303::kSampleRate;
    cfg.periodSizeInFrames = 256;
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    if (app.selectedOutIdx >= 0 && app.selectedOutIdx < static_cast<int>(app.playbackDevs.size()))
        cfg.playback.pDeviceID = &app.playbackDevs[app.selectedOutIdx].id;
    cfg.dataCallback = wasapiDataCallback;
    cfg.pUserData = &app;

    if (ma_device_init(&app.maCtx, &cfg, &app.audioDev) == MA_SUCCESS) {
        if (ma_device_start(&app.audioDev) == MA_SUCCESS) {
            app.audioDevInit = true;
            app.audioDuplex = false;
            updateWindowTitle(app);
            return true;
        }
        ma_device_uninit(&app.audioDev);
    }
    updateWindowTitle(app);
    return false;
}

void closeAllMidiDevices(AppState& app) {
    for (HMIDIIN h : app.openMidiHandles) {
        if (h) {
            midiInStop(h);
            midiInClose(h);
        }
    }
    app.openMidiHandles.clear();
}

void openMidiDevices(AppState& app, int mode) {
    closeAllMidiDevices(app);
    app.selectedMidiMode = mode;
    if (mode == -1) return; // Disabled

    UINT nMidi = midiInGetNumDevs();
    auto tryOpen = [&](UINT idx) {
        HMIDIIN h = nullptr;
        if (midiInOpen(&h, idx, reinterpret_cast<DWORD_PTR>(midiInCallback),
                       reinterpret_cast<DWORD_PTR>(&app), CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
            midiInStart(h);
            app.openMidiHandles.push_back(h);
        }
    };

    if (mode == -2) {
        // Open ALL connected MIDI controllers simultaneously!
        for (UINT i = 0; i < nMidi; ++i) tryOpen(i);
    } else if (mode >= 0 && static_cast<UINT>(mode) < nMidi) {
        tryOpen(static_cast<UINT>(mode));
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

std::string saveWavFileDialog(HWND hwnd, const std::wstring& defaultName, const wchar_t* title = L"Export SP-303 WAV") {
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
    ofn.lpstrTitle = title;
    if (GetSaveFileNameW(&ofn)) return wideToUtf8(fileBuf);
    return {};
}

void toggleFullscreen(AppState& app) {
    HWND hwnd = app.hwnd;
    if (!hwnd) return;
    DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    if (!app.isFullscreen) {
        MONITORINFO mi{sizeof(mi)};
        if (GetWindowPlacement(hwnd, &app.savedPlacement) &&
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            app.isFullscreen = true;
        }
    } else {
        SetWindowLongPtrW(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &app.savedPlacement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        app.isFullscreen = false;
    }
    InvalidateRect(hwnd, nullptr, TRUE);
}

void setWindowScale(AppState& app, double heightFraction) {
    HWND hwnd = app.hwnd;
    if (!hwnd) return;
    if (app.isFullscreen) {
        toggleFullscreen(app);
    }
    if (IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const int workW = std::max<int>(640, mi.rcWork.right - mi.rcWork.left);
    const int workH = std::max<int>(540, mi.rcWork.bottom - mi.rcWork.top);

    DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    RECT adj{0, 0, 0, 0};
    AdjustWindowRectEx(&adj, style, TRUE, exStyle);
    const int ncW = adj.right - adj.left;
    const int ncH = adj.bottom - adj.top;

    const double aspect = static_cast<double>(app.renderer.width()) /
                          static_cast<double>(std::max(1, app.renderer.height()));
    int clientH = static_cast<int>(std::round((workH - ncH) * heightFraction));
    clientH = std::clamp(clientH, 480, std::max(480, workH - ncH));
    int clientW = static_cast<int>(std::round(clientH * aspect));
    if (clientW > workW - ncW) {
        clientW = std::max(340, workW - ncW);
        clientH = static_cast<int>(std::round(clientW / aspect));
    }

    const int winW = clientW + ncW;
    const int winH = clientH + ncH;
    const int x = mi.rcWork.left + (workW - winW) / 2;
    const int y = mi.rcWork.top  + (workH - winH) / 2;
    SetWindowPos(hwnd, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd, nullptr, TRUE);
}

void rebuildDynamicMenus(AppState& app) {
    if (!app.hMenu) return;

    // ASIO Drivers submenu
    while (DeleteMenu(app.hAsioMenu, 0, MF_BYPOSITION)) {}
    if (app.asioDrivers.empty()) {
        AppendMenuW(app.hAsioMenu, MF_STRING | MF_GRAYED, 0, L"(No 64-bit ASIO drivers found — install ASIO4ALL / Interface driver)");
    } else {
        for (size_t i = 0; i < app.asioDrivers.size() && i < 64; ++i) {
            std::wstring name = utf8ToWide(app.asioDrivers[i].name);
            bool active = (app.backendMode == AudioBackendMode::Asio && app.selectedAsioIdx == static_cast<int>(i));
            AppendMenuW(app.hAsioMenu, MF_STRING | (active ? MF_CHECKED : 0),
                        IDM_ASIO_DRV_BASE + static_cast<UINT>(i), name.c_str());
        }
    }
    EnableMenuItem(app.hMenu, IDM_AUDIO_ASIO_PANEL,
                   MF_BYCOMMAND | ((app.backendMode == AudioBackendMode::Asio && app.asioHost.isRunning()) ? MF_ENABLED : MF_GRAYED));

    // WASAPI Output submenu
    while (DeleteMenu(app.hAudioOutMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hAudioOutMenu, MF_STRING | (app.backendMode == AudioBackendMode::Wasapi && app.selectedOutIdx == -1 ? MF_CHECKED : 0),
                IDM_AUDIO_OUT_BASE, L"System Default Output (WASAPI)");
    for (size_t i = 0; i < app.playbackDevs.size() && i < 64; ++i) {
        std::wstring name = utf8ToWide(app.playbackDevs[i].name);
        bool chk = (app.backendMode == AudioBackendMode::Wasapi && app.selectedOutIdx == static_cast<int>(i));
        AppendMenuW(app.hAudioOutMenu, MF_STRING | (chk ? MF_CHECKED : 0),
                    IDM_AUDIO_OUT_BASE + 1 + static_cast<UINT>(i), name.c_str());
    }

    // WASAPI Input submenu
    while (DeleteMenu(app.hAudioInMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hAudioInMenu, MF_STRING | (app.selectedInIdx == -1 ? MF_CHECKED : 0),
                IDM_AUDIO_IN_BASE, L"System Default Mic / Line In");
    for (size_t i = 0; i < app.captureDevs.size() && i < 64; ++i) {
        std::wstring name = utf8ToWide(app.captureDevs[i].name);
        UINT flags = MF_STRING | (app.selectedInIdx == static_cast<int>(i) ? MF_CHECKED : 0);
        AppendMenuW(app.hAudioInMenu, flags, IDM_AUDIO_IN_BASE + 1 + static_cast<UINT>(i), name.c_str());
    }

    // MIDI Input submenu
    while (DeleteMenu(app.hMidiDevMenu, 0, MF_BYPOSITION)) {}
    AppendMenuW(app.hMidiDevMenu, MF_STRING | (app.selectedMidiMode == -2 ? MF_CHECKED : 0),
                IDM_MIDI_ALL_DEVS, L"All Connected MIDI Controllers (Akai / Roland / All)");
    AppendMenuW(app.hMidiDevMenu, MF_STRING | (app.selectedMidiMode == -1 ? MF_CHECKED : 0),
                IDM_MIDI_NONE_DEV, L"(Disabled)");
    AppendMenuW(app.hMidiDevMenu, MF_SEPARATOR, 0, nullptr);
    UINT nMidi = midiInGetNumDevs();
    for (UINT i = 0; i < nMidi && i < 64; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            UINT flags = MF_STRING | (app.selectedMidiMode == static_cast<int>(i) ? MF_CHECKED : 0);
            AppendMenuW(app.hMidiDevMenu, flags, IDM_MIDI_DEV_BASE + i, caps.szPname);
        }
    }

    // Update Master WAV Record text
    ModifyMenuW(app.hMenu, IDM_FILE_RECORD_MASTER, MF_BYCOMMAND | MF_STRING, IDM_FILE_RECORD_MASTER,
                app.masterRecorder.isRecording() ? L"■ &Stop Recording Master Output WAV\tCtrl+R"
                                                 : L"● &Record Master Output to WAV...\tCtrl+R");

    // Checkmarks
    CheckMenuItem(app.hMenu, IDM_AUDIO_USE_WASAPI, MF_BYCOMMAND | (app.backendMode == AudioBackendMode::Wasapi ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_AUDIO_SRC_MIC,    MF_BYCOMMAND | (app.captureSource == CaptureSourceMode::MicOrLineIn ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_AUDIO_SRC_PC_LOOPBACK, MF_BYCOMMAND | (app.captureSource == CaptureSourceMode::PcSystemAudio ? MF_CHECKED : MF_UNCHECKED));

    CheckMenuItem(app.hMenu, IDM_CARD_INSERT,   MF_BYCOMMAND | (app.machine.isCardInserted() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_CARD_PROTECT,  MF_BYCOMMAND | (app.machine.isCardWriteProtect() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_INT_PROTECT,   MF_BYCOMMAND | (app.machine.isInternalProtect() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_UNLIMITED_MEM, MF_BYCOMMAND | (app.machine.isUnlimitedMemory() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_VIEW_FULLSCREEN, MF_BYCOMMAND | (app.isFullscreen ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_POWER_TOGGLE,    MF_BYCOMMAND | (app.machine.isPoweredOn() ? MF_CHECKED : MF_UNCHECKED));

    CheckMenuItem(app.hMenu, IDM_MIDI_OMNI_CH,    MF_BYCOMMAND | (app.midiMapper.omniChannel() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_RHYTHM_MAP, MF_BYCOMMAND | (app.machine.rhythmModuleMap() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_AUTO,  MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Auto ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_TEMPO, MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Tempo ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app.hMenu, IDM_MIDI_SYNC_OFF,   MF_BYCOMMAND | (app.machine.midiSyncMode() == mr303::MidiSyncMode::Off ? MF_CHECKED : MF_UNCHECKED));
    for (int ch = 1; ch <= 16; ++ch) {
        CheckMenuItem(app.hMenu, IDM_MIDI_CH_BASE + (ch - 1),
                      MF_BYCOMMAND | (!app.midiMapper.omniChannel() && app.machine.midiChannel() == ch ? MF_CHECKED : MF_UNCHECKED));
    }
    for (int p = 0; p < static_cast<int>(mr303::MidiControllerPreset::kPresetCount); ++p) {
        CheckMenuItem(app.hMenu, IDM_MIDI_PRESET_BASE + p,
                      MF_BYCOMMAND | (static_cast<int>(app.midiMapper.preset()) == p ? MF_CHECKED : MF_UNCHECKED));
    }
}

HMENU createMainMenu(AppState& app) {
    HMENU hBar = CreateMenu();

    // Single unified "File" dropdown menu containing ALL settings (Interface, Audio/ASIO, MIDI, SmartMedia, Samples, Help)
    HMENU hFile = CreatePopupMenu();
    app.hFileMenu = hFile;

    // --- Samples & Master Recording ---
    AppendMenuW(hFile, MF_STRING, IDM_FILE_LOAD_PAD,      L"&Load Sample to Current Pad...\tCtrl+O");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXPORT_WAV,    L"&Export Current Pad to WAV...");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXPORT_TRIM,   L"Export Current Pad (&Trimmed Mark) to WAV...");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_RECORD_MASTER, L"● &Record Master Output to WAV...\tCtrl+R");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_SAVE_STATE,    L"&Save SP-303 State\tCtrl+S");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_LOAD_STATE,    L"Re&load Saved State");
    AppendMenuW(hFile, MF_STRING, IDM_FILE_RESET_FACTORY, L"Reset Factory Bank A + Demo Pattern");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);

    // --- Interface & Display Settings ---
    HMENU hInterface = CreatePopupMenu();
    AppendMenuW(hInterface, MF_STRING, IDM_VIEW_FULLSCREEN,   L"&Fullscreen Mode\tF11");
    AppendMenuW(hInterface, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hInterface, MF_STRING, IDM_VIEW_SIZE_COMPACT, L"Window Size: &Compact (70%)");
    AppendMenuW(hInterface, MF_STRING, IDM_VIEW_SIZE_NORMAL,  L"Window Size: &Normal (86%)");
    AppendMenuW(hInterface, MF_STRING, IDM_VIEW_SIZE_LARGE,   L"Window Size: &Large (96%)");
    AppendMenuW(hInterface, MF_STRING, IDM_VIEW_SIZE_FIT,     L"Window Size: &Fit Screen (100%)");
    AppendMenuW(hInterface, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hInterface, MF_STRING, IDM_POWER_TOGGLE,      L"&Power Switch (ON / OFF)");
    AppendMenuW(hFile, MF_POPUP, reinterpret_cast<UINT_PTR>(hInterface), L"&Interface && Display (Sučelje)");

    // --- Audio & ASIO Driver Settings ---
    HMENU hAudio = CreatePopupMenu();
    app.hAsioMenu     = CreatePopupMenu();
    app.hAudioOutMenu = CreatePopupMenu();
    app.hAudioInMenu  = CreatePopupMenu();
    AppendMenuW(hAudio, MF_POPUP,  reinterpret_cast<UINT_PTR>(app.hAsioMenu), L"&ASIO Drivers (All Installed 64-bit)");
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_ASIO_PANEL, L"Open ASIO &Control Panel...");
    AppendMenuW(hAudio, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_USE_WASAPI, L"Use &WASAPI Audio Engine");
    AppendMenuW(hAudio, MF_POPUP,  reinterpret_cast<UINT_PTR>(app.hAudioOutMenu), L"WASAPI &Output Device");
    AppendMenuW(hAudio, MF_POPUP,  reinterpret_cast<UINT_PTR>(app.hAudioInMenu),  L"WASAPI &Mic / Line Input Device");
    AppendMenuW(hAudio, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_SRC_MIC,         L"Sampling Input: &Microphone / Line-In / ASIO In");
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_SRC_PC_LOOPBACK, L"Sampling Input: &PC System Audio (WASAPI Loopback — YouTube/Spotify/Windows)");
    AppendMenuW(hAudio, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_REFRESH_DEVS, L"&Refresh Audio && ASIO Drivers");
    AppendMenuW(hFile, MF_POPUP, reinterpret_cast<UINT_PTR>(hAudio), L"&Audio && ASIO Drivers");

    // --- MIDI Controllers & Settings ---
    HMENU hMidi = CreatePopupMenu();
    app.hMidiDevMenu = CreatePopupMenu();
    HMENU hMidiPresets = CreatePopupMenu();
    for (int p = 0; p < static_cast<int>(mr303::MidiControllerPreset::kPresetCount); ++p) {
        std::wstring lbl = utf8ToWide(mr303::midiPresetName(static_cast<mr303::MidiControllerPreset>(p)));
        AppendMenuW(hMidiPresets, MF_STRING, IDM_MIDI_PRESET_BASE + p, lbl.c_str());
    }
    HMENU hMidiCh = CreatePopupMenu();
    AppendMenuW(hMidiCh, MF_STRING, IDM_MIDI_OMNI_CH, L"Omni (All Channels 1-16)");
    AppendMenuW(hMidiCh, MF_SEPARATOR, 0, nullptr);
    for (int ch = 1; ch <= 16; ++ch) {
        wchar_t lbl[32]; swprintf(lbl, 32, L"Channel %d", ch);
        AppendMenuW(hMidiCh, MF_STRING, IDM_MIDI_CH_BASE + (ch - 1), lbl);
    }
    AppendMenuW(hMidi, MF_POPUP, reinterpret_cast<UINT_PTR>(app.hMidiDevMenu), L"MIDI &Input Ports");
    AppendMenuW(hMidi, MF_POPUP, reinterpret_cast<UINT_PTR>(hMidiPresets),     L"Controller &Preset (Akai / Roland / Novation / NI / Arturia / Korg)");
    AppendMenuW(hMidi, MF_POPUP, reinterpret_cast<UINT_PTR>(hMidiCh),          L"MIDI Receive &Channel");
    AppendMenuW(hMidi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_LEARN_NEXT,   L"MIDI &Learn (Click any SP-303 Control -> Move Controller)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_LEARN_CANCEL, L"Cancel MIDI Learn");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_LEARN_CLEAR,  L"Clear Custom MIDI Learn Bindings");
    AppendMenuW(hMidi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_AUTO,  L"Sync: Auto (Aut — Clock + Start/Stop)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_TEMPO, L"Sync: Tempo Only (tMP)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_SYNC_OFF,   L"Sync: Off (oFF)");
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_RHYTHM_MAP, L"Rhythm Sound Module Note Map (95-127)");
    AppendMenuW(hMidi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMidi, MF_STRING, IDM_MIDI_REFRESH,    L"&Refresh MIDI Devices");
    AppendMenuW(hFile, MF_POPUP, reinterpret_cast<UINT_PTR>(hMidi), L"&MIDI Controllers && Settings");

    // --- SmartMedia Card Settings ---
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
    AppendMenuW(hFile, MF_POPUP, reinterpret_cast<UINT_PTR>(hCard), L"Smart&Media Card");

    // --- Help & Exit ---
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_HELP_SHORTCUTS, L"&Controls, ASIO, PC Recording && MIDI Guide");
    AppendMenuW(hFile, MF_STRING, IDM_HELP_ABOUT,     L"A&bout Mr.Recko MR-303");
    AppendMenuW(hFile, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXIT,      L"E&xit");

    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hFile), L"&File");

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

void showShortcutsDialog(HWND hwnd) {
    const wchar_t* msg =
        L"Mr.Recko MR-303 — BOSS SP-303 Dr. Sample Standalone\n\n"
        L"SVE POSTAVKE SU U 'FILE' IZBORNIKU:\n"
        L"• File -> Interface & Display (Sučelje): Fullscreen (F11), veličina prozora, Power\n"
        L"• File -> Audio & ASIO Drivers: Odaberi bilo koji 64-bit ASIO driver\n"
        L"  (ASIO4ALL, Focusrite, Steinberg, FL Studio ASIO, Realtek, PreSonus, itd.),\n"
        L"  ASIO Control Panel, WASAPI uređaji i PC System Audio Loopback snimanje\n"
        L"• File -> MIDI Controllers & Settings: MIDI portovi, presetovi (Akai, Roland,\n"
        L"  Novation, NI Maschine, Arturia, Korg), MIDI kanali, MIDI Learn i Sync\n"
        L"• File -> SmartMedia Card: 64MB kartica, zaštita, import SMPL0001-0008\n"
        L"• File -> Record Master Output to WAV (Ctrl+R): Snimi cijeli beat/jam u .WAV!\n\n"
        L"SNIMANJE ZVUKA S RAČUNALA (YOUTUBE / SPOTIFY / DAW):\n"
        L"• File -> Audio & ASIO Drivers -> Sampling Input: PC System Audio (WASAPI Loopback)\n"
        L"• Pritisni REC -> odaberi prazan pad -> pritisni REC za početak/kraj snimanja.\n\n"
        L"KONTROLE MIŠEM I TIPKOVNICOM:\n"
        L"• F11: Puni zaslon (u Fullscreenu desni klik na tamnu pozadinu otvara File izbornik!)\n"
        L"• Desni klik na pad ili potenciometar: Load/Export/MIDI Learn/Reset\n"
        L"• Desni klik na MFX/REMAIN/CANCEL/DEL/MARK/TAP/HOLD: zaključava držanje (latch)\n"
        L"• Drag & Drop .WAV/.AIFF/.MP3/.FLAC izravno na bilo koji pad 1–8\n"
        L"• Tipkovnica: 1–8 (Padovi), Space (HOLD), E (EXT SOURCE), F1–F4 (Banke A–D), P (PATTERN)";
    MessageBoxW(hwnd, msg, L"Mr.Recko MR-303 — Controls, ASIO & MIDI Guide", MB_OK | MB_ICONINFORMATION);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState* app = g_app;
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_APP + 1:
            updateWindowTitle(*app);
            return 0;

        case WM_APP + 2: {
            // Deferred ASIO kAsioResetRequest (e.g., user changed buffer size/device in ASIO Control Panel)
            if (app->backendMode == AudioBackendMode::Asio) {
                std::string err;
                if (!startAudioEngine(*app, &err) || app->backendMode != AudioBackendMode::Asio) {
                    if (!err.empty()) {
                        std::wstring msgW = L"ASIO driver reset failed:\n" + utf8ToWide(err) + L"\n\nSwitched back to WASAPI.";
                        MessageBoxW(hwnd, msgW.c_str(), L"Mr.Recko MR-303 ASIO", MB_OK | MB_ICONWARNING);
                    }
                }
                rebuildDynamicMenus(*app);
                updateWindowTitle(*app);
            }
            return 0;
        }

        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT clientRc{};
            GetClientRect(hwnd, &clientRc);
            RECT dst = calcSamplerRect(hwnd, app->renderer.width(), app->renderer.height());

            // Paint sleek dark matte studio pillarbox/letterbox margins around the exact-aspect SP-303!
            if (dst.left > clientRc.left) {
                RECT leftM{clientRc.left, clientRc.top, dst.left, clientRc.bottom};
                FillRect(hdc, &leftM, app->bgBrush);
            }
            if (dst.right < clientRc.right) {
                RECT rightM{dst.right, clientRc.top, clientRc.right, clientRc.bottom};
                FillRect(hdc, &rightM, app->bgBrush);
            }
            if (dst.top > clientRc.top) {
                RECT topM{clientRc.left, clientRc.top, clientRc.right, dst.top};
                FillRect(hdc, &topM, app->bgBrush);
            }
            if (dst.bottom < clientRc.bottom) {
                RECT botM{clientRc.left, dst.bottom, clientRc.right, clientRc.bottom};
                FillRect(hdc, &botM, app->bgBrush);
            }

            std::array<bool, mr303::ui::kControlCount> pressed{};
            for (int i = 0; i < mr303::ui::kControlCount; ++i) {
                pressed[i] = app->mouseHeld[i] || app->keyHeld[i] || app->latchedMod[i];
            }
            auto snap = app->machine.getUiSnapshot();
            app->renderer.renderFrame(snap, pressed, app->hoveredControl, app->hoveredKnob);

            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, nullptr);
            StretchDIBits(hdc,
                          dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                          0, 0, app->renderer.width(), app->renderer.height(),
                          app->renderer.framebufferBGRA(), &app->dibInfo,
                          DIB_RGB_COLORS, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SIZING: {
            if (app->isFullscreen) return TRUE;
            auto* r = reinterpret_cast<RECT*>(lParam);
            RECT adj{0, 0, 0, 0};
            DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            AdjustWindowRectEx(&adj, style, TRUE, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)));
            int ncW = adj.right - adj.left;
            int ncH = adj.bottom - adj.top;
            double aspect = static_cast<double>(app->renderer.width()) / static_cast<double>(app->renderer.height());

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

            // If MIDI Learn Next Click is armed, capture whichever knob or button/pad was clicked!
            if (app->midiLearnArmNextClick) {
                int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
                int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
                app->midiLearnArmNextClick = false;
                if (kb >= 0) app->midiMapper.beginLearnKnob(kb);
                else if (cid >= 0) app->midiMapper.beginLearnControl(cid);
                updateWindowTitle(*app);
                return 0;
            }

            if (mr303::ui::SP303Renderer::hitTestPowerSwitch(nx, ny)) {
                if (app->machine.isPoweredOn()) app->machine.powerOff();
                else app->machine.powerOn(false);
                return 0;
            }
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
            if (app->activeDragKnob >= 0) { app->activeDragKnob = -1; ReleaseCapture(); }
            if (app->draggingMicWheel)    { app->draggingMicWheel = false; ReleaseCapture(); }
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
            if (kb >= 0) app->machine.onKnobChanged(kb, 0.5f);
            return 0;
        }

        case WM_RBUTTONDOWN: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            float nx, ny;
            getClientNormCoords(hwnd, mx, my, nx, ny);

            int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            if (kb >= 0) {
                app->contextKnobId = kb;
                POINT pt{mx, my}; ClientToScreen(hwnd, &pt);
                HMENU hPop = CreatePopupMenu();
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LEARN_KNOB, L"MIDI Learn This Knob...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_RESET_KNOB, L"Reset Knob to 12 o'clock (50%)");
                TrackPopupMenu(hPop, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(hPop);
                return 0;
            }

            int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
            if (cid >= 0 && isModifierControl(cid)) {
                app->latchedMod[cid] = !app->latchedMod[cid];
                if (app->latchedMod[cid]) app->machine.onButtonDown(cid);
                else app->machine.onButtonUp(cid);
                return 0;
            }
            int lp = padControlToLocal(cid);
            if (lp >= 0) {
                app->contextPadLocal = lp;
                POINT pt{mx, my}; ClientToScreen(hwnd, &pt);
                HMENU hPop = CreatePopupMenu();
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LOAD_PAD,    L"Load Audio File (WAV/AIFF/MP3/FLAC)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_FULL, L"Export Pad as WAV (Full)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_TRIM, L"Export Pad as WAV (Trimmed Start/End)...");
                AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LEARN_PAD,   L"MIDI Learn This Pad...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_CLEAR_PAD,   L"Clear Pad");
                TrackPopupMenu(hPop, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(hPop);
                return 0;
            }
            if (app->hFileMenu) {
                POINT pt{mx, my}; ClientToScreen(hwnd, &pt);
                rebuildDynamicMenus(*app);
                TrackPopupMenu(app->hFileMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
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
            if (lParam & (1 << 30)) return 0;
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_F11) { toggleFullscreen(*app); rebuildDynamicMenus(*app); return 0; }
            if (wParam == VK_ESCAPE && (app->midiLearnArmNextClick || app->midiMapper.isLearning())) {
                app->midiLearnArmNextClick = false;
                app->midiMapper.cancelLearn();
                updateWindowTitle(*app);
                return 0;
            }
            if (ctrl && wParam == 'O') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_LOAD_PAD, 0); return 0; }
            if (ctrl && wParam == 'S') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_SAVE_STATE, 0); return 0; }
            if (ctrl && wParam == 'R') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_RECORD_MASTER, 0); return 0; }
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
            } else if (cmd == IDM_FILE_RECORD_MASTER) {
                if (app->masterRecorder.isRecording()) {
                    app->masterRecorder.stop();
                } else {
                    std::string p = saveWavFileDialog(hwnd, L"MR303_Session.wav", L"Record SP-303 Master Output to WAV");
                    if (!p.empty()) app->masterRecorder.start(p, mr303::kSampleRate);
                }
                rebuildDynamicMenus(*app);
                updateWindowTitle(*app);
            } else if (cmd == IDM_FILE_SAVE_STATE) {
                app->machine.saveStateToDir(app->dataDir);
                app->midiMapper.saveToFile(app->midiMapPath);
            } else if (cmd == IDM_FILE_LOAD_STATE) {
                app->machine.loadStateFromDir(app->dataDir);
            } else if (cmd == IDM_FILE_RESET_FACTORY) {
                if (MessageBoxW(hwnd, L"Restore Factory Bank A (Pads 1-8) and Demo Pattern A1?",
                                L"Mr.Recko MR-303", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    app->machine.resetFactoryData();
                }
            } else if (cmd == IDM_FILE_EXIT) {
                DestroyWindow(hwnd);
            } else if (cmd == IDM_VIEW_FULLSCREEN) {
                toggleFullscreen(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_VIEW_SIZE_COMPACT) {
                setWindowScale(*app, 0.70);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_VIEW_SIZE_NORMAL) {
                setWindowScale(*app, 0.86);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_VIEW_SIZE_LARGE) {
                setWindowScale(*app, 0.96);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_VIEW_SIZE_FIT) {
                setWindowScale(*app, 1.00);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_POWER_TOGGLE) {
                if (app->machine.isPoweredOn()) app->machine.powerOff();
                else app->machine.powerOn(false);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_CARD_INSERT) {
                app->machine.setCardInserted(!app->machine.isCardInserted()); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_CARD_PROTECT) {
                app->machine.setCardWriteProtect(!app->machine.isCardWriteProtect()); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_INT_PROTECT) {
                app->machine.setInternalProtect(!app->machine.isInternalProtect()); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_UNLIMITED_MEM) {
                app->machine.setUnlimitedMemory(!app->machine.isUnlimitedMemory()); rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_CARD_IMPORT_A && cmd <= IDM_CARD_IMPORT_D) {
                app->machine.importCardFolderWavs(static_cast<int>(cmd - IDM_CARD_IMPORT_A));
            } else if (cmd == IDM_CARD_OPEN_DIR) {
                std::wstring wdir = utf8ToWide(app->smartMediaDir);
                ShellExecuteW(hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (cmd == IDM_AUDIO_USE_WASAPI) {
                app->backendMode = AudioBackendMode::Wasapi;
                app->selectedAsioIdx = -1;
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_AUDIO_ASIO_PANEL) {
                app->asioHost.openControlPanel();
            } else if (cmd == IDM_AUDIO_SRC_MIC) {
                app->captureSource = CaptureSourceMode::MicOrLineIn;
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_AUDIO_SRC_PC_LOOPBACK) {
                app->captureSource = CaptureSourceMode::PcSystemAudio;
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_AUDIO_REFRESH_DEVS) {
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_ASIO_DRV_BASE && cmd < IDM_ASIO_DRV_BASE + 64) {
                app->backendMode = AudioBackendMode::Asio;
                app->selectedAsioIdx = static_cast<int>(cmd - IDM_ASIO_DRV_BASE);
                std::string err;
                if (!startAudioEngine(*app, &err) || app->backendMode != AudioBackendMode::Asio) {
                    std::wstring msgW = L"Could not start ASIO driver:\n" + utf8ToWide(err) + L"\n\nSwitched back to WASAPI.";
                    MessageBoxW(hwnd, msgW.c_str(), L"Mr.Recko MR-303 ASIO", MB_OK | MB_ICONWARNING);
                }
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_AUDIO_OUT_BASE && cmd < IDM_AUDIO_OUT_BASE + 80) {
                app->backendMode = AudioBackendMode::Wasapi;
                app->selectedAsioIdx = -1;
                app->selectedOutIdx = static_cast<int>(cmd - IDM_AUDIO_OUT_BASE) - 1;
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_AUDIO_IN_BASE && cmd < IDM_AUDIO_IN_BASE + 80) {
                app->captureSource = CaptureSourceMode::MicOrLineIn;
                app->selectedInIdx = static_cast<int>(cmd - IDM_AUDIO_IN_BASE) - 1;
                startAudioEngine(*app);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_ALL_DEVS) {
                openMidiDevices(*app, -2); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_NONE_DEV) {
                openMidiDevices(*app, -1); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_REFRESH) {
                openMidiDevices(*app, app->selectedMidiMode); rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_MIDI_DEV_BASE && cmd < IDM_MIDI_DEV_BASE + 80) {
                openMidiDevices(*app, static_cast<int>(cmd - IDM_MIDI_DEV_BASE)); rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_MIDI_PRESET_BASE && cmd < IDM_MIDI_PRESET_BASE + 16) {
                auto pr = static_cast<mr303::MidiControllerPreset>(cmd - IDM_MIDI_PRESET_BASE);
                app->midiMapper.setPreset(pr);
                if (pr == mr303::MidiControllerPreset::BossSp303Rhythm) {
                    app->machine.setMidiChannel(10);
                    app->machine.setRhythmModuleMap(true);
                } else if (pr == mr303::MidiControllerPreset::BossSp303Standard) {
                    app->machine.setRhythmModuleMap(false);
                }
                app->midiMapper.saveToFile(app->midiMapPath);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_OMNI_CH) {
                app->midiMapper.setOmniChannel(!app->midiMapper.omniChannel());
                app->midiMapper.saveToFile(app->midiMapPath);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_LEARN_NEXT) {
                app->midiMapper.cancelLearn();
                app->midiLearnArmNextClick = true;
                updateWindowTitle(*app);
            } else if (cmd == IDM_MIDI_LEARN_CANCEL) {
                app->midiLearnArmNextClick = false;
                app->midiMapper.cancelLearn();
                updateWindowTitle(*app);
            } else if (cmd == IDM_MIDI_LEARN_CLEAR) {
                app->midiLearnArmNextClick = false;
                app->midiMapper.clearCustomLearn();
                app->midiMapper.saveToFile(app->midiMapPath);
                updateWindowTitle(*app);
            } else if (cmd == IDM_MIDI_SYNC_AUTO) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Auto); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_SYNC_TEMPO) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Tempo); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_SYNC_OFF) {
                app->machine.setMidiSyncMode(mr303::MidiSyncMode::Off); rebuildDynamicMenus(*app);
            } else if (cmd == IDM_MIDI_RHYTHM_MAP) {
                app->machine.setRhythmModuleMap(!app->machine.rhythmModuleMap()); rebuildDynamicMenus(*app);
            } else if (cmd >= IDM_MIDI_CH_BASE && cmd < IDM_MIDI_CH_BASE + 16) {
                app->midiMapper.setOmniChannel(false);
                app->machine.setMidiChannel(static_cast<int>(cmd - IDM_MIDI_CH_BASE) + 1);
                rebuildDynamicMenus(*app);
            } else if (cmd == IDM_CTX_LOAD_PAD) {
                std::string p = openAudioFileDialog(hwnd);
                if (!p.empty()) app->machine.loadAudioToPad(snap.activeBank, app->contextPadLocal, p);
            } else if (cmd == IDM_CTX_EXPORT_FULL || cmd == IDM_CTX_EXPORT_TRIM) {
                wchar_t def[64]; swprintf(def, 64, L"SP303_%c%d.wav", L"ABCD"[snap.activeBank], app->contextPadLocal + 1);
                std::string p = saveWavFileDialog(hwnd, def);
                if (!p.empty()) app->machine.exportPadToWav(snap.activeBank, app->contextPadLocal, p, cmd == IDM_CTX_EXPORT_TRIM);
            } else if (cmd == IDM_CTX_LEARN_PAD) {
                int pid = (app->contextPadLocal < 4) ? (mr303::ui::PAD_1 + app->contextPadLocal)
                                                     : (mr303::ui::PAD_5 + app->contextPadLocal - 4);
                app->midiMapper.beginLearnControl(pid);
                updateWindowTitle(*app);
            } else if (cmd == IDM_CTX_CLEAR_PAD) {
                app->machine.onButtonDown(mr303::ui::BTN_DEL); app->machine.onButtonUp(mr303::ui::BTN_DEL);
                int pid = (app->contextPadLocal < 4) ? (mr303::ui::PAD_1 + app->contextPadLocal)
                                                     : (mr303::ui::PAD_5 + app->contextPadLocal - 4);
                app->machine.onButtonDown(pid); app->machine.onButtonUp(pid);
                app->machine.onButtonDown(mr303::ui::BTN_DEL); app->machine.onButtonUp(mr303::ui::BTN_DEL);
            } else if (cmd == IDM_CTX_LEARN_KNOB) {
                app->midiMapper.beginLearnKnob(app->contextKnobId);
                updateWindowTitle(*app);
            } else if (cmd == IDM_CTX_RESET_KNOB) {
                app->machine.onKnobChanged(app->contextKnobId, 0.5f);
            } else if (cmd == IDM_HELP_SHORTCUTS) {
                showShortcutsDialog(hwnd);
            } else if (cmd == IDM_HELP_ABOUT) {
                MessageBoxW(hwnd,
                    L"Mr.Recko MR-303 (v1.2)\n"
                    L"Hardware-Accurate BOSS SP-303 Dr. Sample Standalone Emulator for Windows 11\n\n"
                    L"• 1:1 3D Blender Cycles Photorealistic UI (1000x1440, Aspect-Locked Fullscreen)\n"
                    L"• Crash-Safe Native 64-bit ASIO 2.x + WASAPI Duplex + PC System Audio Loopback Capture\n"
                    L"• Universal MIDI Controller Support (Akai, Roland, Novation, NI, Arturia, Korg) + MIDI Learn\n"
                    L"• All 26 Hardware DSP Effects, 8-Voice Polyphony, Pattern Sequencer & Master WAV Recorder\n"
                    L"• Unified File Dropdown Menu for All Interface, Audio/ASIO, MIDI & SmartMedia Settings",
                    L"About Mr.Recko MR-303", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }

        case WM_DESTROY:
            app->masterRecorder.stop();
            app->machine.saveStateToDir(app->dataDir);
            app->midiMapper.saveToFile(app->midiMapPath);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDPIAware();
    const HRESULT oleHr = OleInitialize(nullptr);

    int exitCode = 0;
    {
        AppState app;
        g_app = &app;
        app.bgBrush = CreateSolidBrush(RGB(16, 16, 19));

        std::string exeDir = getExeDirUtf8();
        app.dataDir = exeDir + "\\mr303_data";
        app.smartMediaDir = exeDir + "\\smartmedia";
        app.midiMapPath = app.dataDir + "\\mr303_midi_map.ini";
        app.machine.setSmartMediaDir(app.smartMediaDir);
        app.machine.loadStateFromDir(app.dataDir);
        app.midiMapper.loadFromFile(app.midiMapPath);

        if (!loadEmbeddedAssets(app)) {
            MessageBoxW(nullptr, L"Failed to load SP-303 Blender visual assets.", L"Mr.Recko MR-303", MB_OK | MB_ICONERROR);
            if (app.bgBrush) DeleteObject(app.bgBrush);
            g_app = nullptr;
            if (SUCCEEDED(oleHr)) OleUninitialize();
            return 1;
        }

        app.dibInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        app.dibInfo.bmiHeader.biWidth = app.renderer.width();
        app.dibInfo.bmiHeader.biHeight = -app.renderer.height();
        app.dibInfo.bmiHeader.biPlanes = 1;
        app.dibInfo.bmiHeader.biBitCount = 32;
        app.dibInfo.bmiHeader.biCompression = BI_RGB;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = wndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app.bgBrush;
        wc.lpszClassName = L"MrReckoMR303Window";
        RegisterClassExW(&wc);

        RECT workArea{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        int maxH = std::max<int>(640, static_cast<int>((workArea.bottom - workArea.top) * 0.86));
        int clientH = std::min(960, maxH);
        int clientW = static_cast<int>(std::round(clientH * static_cast<double>(app.renderer.width()) / app.renderer.height()));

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

        BOOL darkMode = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

        // Start WASAPI audio & auto-connect ALL MIDI controllers!
        startAudioEngine(app);
        openMidiDevices(app, -2); // All connected MIDI devices active out of the box!
        rebuildDynamicMenus(app);
        updateWindowTitle(app);

        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
        SetTimer(hwnd, 1, 16, nullptr);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        KillTimer(hwnd, 1);
        closeAllMidiDevices(app);
        stopAllAudio(app);
        if (app.maCtxInit) ma_context_uninit(&app.maCtx);
        if (app.bgBrush) DeleteObject(app.bgBrush);
        g_app = nullptr;
    }

    if (SUCCEEDED(oleHr)) OleUninitialize();
    return exitCode;
}
