#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "core/midi_mapper.h"
#include "core/sp303_machine.h"
#include "core/wav_recorder.h"
#include "miniaudio.h"
#include "platform/asio_host.h"
#include "platform/resource.h"
#include "platform/sample_browser_dialog.h"
#include "platform/settings_dialog.h"
#include "platform/song_arranger_window.h"
#include "ui/sp303_layout.h"
#include "ui/sp303_renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kMenuBarH = 30;
constexpr int kMaxRecentProjects = 10;

enum class AudioBackendMode : int {
    Wasapi = 0,
    Asio   = 1,
    None   = 2
};

enum class CaptureSourceMode : int {
    MicOrLineIn   = 0,
    PcSystemAudio = 1 // WASAPI Loopback (YouTube, Spotify, DAW, Windows PC audio!)
};

enum CmdId : UINT {
    IDM_FILE_SETTINGS = 1001,
    IDM_FILE_SONG_ARRANGER,
    IDM_FILE_LOAD_PAD,
    IDM_FILE_EDIT_MARK_WAVE,
    IDM_FILE_EXPORT_WAV,
    IDM_FILE_EXPORT_TRIM,
    IDM_FILE_RECORD_MASTER,
    IDM_FILE_NEW_EMPTY,
    IDM_FILE_OPEN_PROJECT,
    IDM_FILE_SAVE_PROJECT,
    IDM_FILE_SAVE_PROJECT_AS,
    IDM_FILE_SAVE_AS,
    IDM_FILE_OPEN_DOCS_DIR,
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

    IDM_VIEW_FULLSCREEN = 1201,
    IDM_VIEW_SIZE_COMPACT,
    IDM_VIEW_SIZE_NORMAL,
    IDM_VIEW_SIZE_LARGE,
    IDM_VIEW_SIZE_FIT,
    IDM_POWER_TOGGLE,

    IDM_HELP_SHORTCUTS = 1301,
    IDM_HELP_ABOUT,

    IDM_CTX_LOAD_PAD = 1501,
    IDM_CTX_EDIT_MARK_WAVE,
    IDM_CTX_EXPORT_FULL,
    IDM_CTX_EXPORT_TRIM,
    IDM_CTX_LEARN_PAD,
    IDM_CTX_CLEAR_PAD,
    IDM_CTX_LEARN_KNOB,
    IDM_CTX_RESET_KNOB,

    IDM_FILE_RECENT_BASE  = 1600,
    IDM_FILE_RECENT_CLEAR = 1620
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

struct TopMenuItem {
    const wchar_t* label;
    RECT rc;
};

struct AppState {
    HWND hwnd = nullptr;
    HFONT menuFont = nullptr;
    TopMenuItem topMenus[3] = {
        { L"File", { 4,  0,  54, kMenuBarH } },
        { L"View", { 56, 0, 114, kMenuBarH } },
        { L"Help", { 116, 0, 174, kMenuBarH } }
    };
    int hoveredTopMenu = -1;

    mr303::SP303Machine machine;
    mr303::MidiMapper midiMapper;
    mr303::WavStreamRecorder masterRecorder;
    mr303::StereoRingBuffer loopbackRing{32768};
    mr303::ui::SP303Renderer renderer;

    // Audio Configuration (driven cleanly by the dark Audio / MIDI Settings dialog!)
    AudioBackendMode backendMode = AudioBackendMode::Wasapi;
    int uiDeviceType = 0; // 0 = WASAPI, 1 = ASIO
    CaptureSourceMode captureSource = CaptureSourceMode::MicOrLineIn;
    int requestedSampleRate = mr303::kSampleRate;
    int requestedBufferSize = 256;
    int asioOutPair = 0;       // 0 = Out 1+2, 1 = Out 3+4, ...
    int asioInPair = 0;        // 0 = In 1+2, 1 = In 3+4, ...
    bool asioEnableInputs = true;
    std::string lastAudioStatus;

    // Built-in 440 Hz test tone for the "Test" button in Audio / MIDI Settings
    std::atomic<int> testToneSamplesLeft{0};
    double testTonePhase = 0.0;

    ma_context maCtx{};
    bool maCtxInit = false;
    ma_device audioDev{};
    bool audioDevInit = false;
    bool audioDuplex = false;

    ma_device loopbackDev{};
    bool loopbackDevInit = false;

    int selectedOutIdx = -1; // -1 = System Default, -2 = << none >>, >=0 = specific WASAPI device
    int selectedInIdx  = -1; // -1 = System Default, -2 = Disabled, >=0 = specific WASAPI capture device
    std::vector<ma_device_info> playbackDevs;
    std::vector<ma_device_info> captureDevs;
    std::vector<float> audioScratchIn;

    // ASIO Host
    mr303::platform::AsioHost asioHost;
    std::vector<mr303::platform::AsioDriverDesc> asioDrivers;
    std::string selectedAsioClsid;

    // WinMM MIDI IN (individual per-device enable/disable checkboxes!)
    std::vector<HMIDIIN> openMidiHandles;
    std::vector<std::string> midiDeviceNames;
    std::set<std::string> disabledMidiDevices; // empty = ALL connected MIDI devices enabled by default!
    bool midiLearnArmNextClick = false;

    // Directories & Project Tracking
    std::string dataDir;
    std::string smartMediaDir;
    std::string midiMapPath;
    std::string recentProjectsPath;
    std::string userDocsDir;
    std::string userProjectsDir;
    std::string userSamplesDir;
    std::string userExportsDir;
    std::string currentProjectPath;
    std::vector<std::string> recentProjects;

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

int activeTopBarHeight(const AppState& app) {
    return app.isFullscreen ? 0 : kMenuBarH;
}

// Exact aspect-ratio-preserving destination rect below the dark top menu bar
RECT calcSamplerRect(const AppState& app, HWND hwnd, int srcW, int srcH) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int topBar = activeTopBarHeight(app);
    const int cw = std::max<int>(1, rc.right - rc.left);
    const int ch = std::max<int>(1, (rc.bottom - rc.top) - topBar);
    const double srcAspect = static_cast<double>(srcW) / static_cast<double>(std::max(1, srcH));
    const double dstAspect = static_cast<double>(cw) / static_cast<double>(ch);

    int dw, dh;
    if (dstAspect > srcAspect) {
        dh = ch;
        dw = static_cast<int>(std::round(dh * srcAspect));
    } else {
        dw = cw;
        dh = static_cast<int>(std::round(dw / srcAspect));
    }
    const int ox = (cw - dw) / 2;
    const int oy = topBar + (ch - dh) / 2;
    return RECT{ox, oy, ox + dw, oy + dh};
}

void getClientNormCoords(const AppState& app, HWND hwnd, int mx, int my, float& nx, float& ny) {
    int sw = app.renderer.width();
    int sh = app.renderer.height();
    RECT sr = calcSamplerRect(app, hwnd, sw, sh);
    float dw = static_cast<float>(std::max<LONG>(1, sr.right - sr.left));
    float dh = static_cast<float>(std::max<LONG>(1, sr.bottom - sr.top));
    nx = static_cast<float>(mx - sr.left) / dw;
    ny = static_cast<float>(my - sr.top) / dh;
}

std::string getWritableAppBaseDirUtf8() {
    // When installed into C:\Program Files\..., standard users cannot write next to the .exe.
    // Use %LOCALAPPDATA%\Recko\MrRecko-MR303 cleanly!
    wchar_t localApp[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp)) && localApp[0]) {
        fs::path p = fs::path(localApp) / L"Recko" / L"MrRecko-MR303";
        std::error_code ec;
        fs::create_directories(p, ec);
        if (!ec) return wideToUtf8(p.wstring());
    }
    return getExeDirUtf8();
}

std::string getUserDocumentsWorkspaceDirUtf8() {
    // Dedicated user workspace in My Documents: Documents\Mr. Recko MR303\{Projects, Samples, Exports}
    wchar_t docsBuf[MAX_PATH]{};
    fs::path root;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docsBuf)) && docsBuf[0]) {
        root = fs::path(docsBuf) / L"Mr. Recko MR303";
    } else {
        root = fs::path(utf8ToWide(getWritableAppBaseDirUtf8())) / L"Mr. Recko MR303";
    }
    std::error_code ec;
    fs::create_directories(root / L"Projects", ec);
    fs::create_directories(root / L"Samples", ec);
    fs::create_directories(root / L"Exports", ec);
    return wideToUtf8(root.wstring());
}

void loadRecentProjects(AppState& app) {
    app.recentProjects.clear();
    std::ifstream f(fs::path(utf8ToWide(app.recentProjectsPath)));
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty() && static_cast<int>(app.recentProjects.size()) < kMaxRecentProjects) {
            app.recentProjects.push_back(line);
        }
    }
}

void saveRecentProjects(const AppState& app) {
    fs::path p(utf8ToWide(app.recentProjectsPath));
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream f(p, std::ios::trunc);
    if (!f) return;
    for (const auto& s : app.recentProjects) {
        if (!s.empty()) f << s << "\n";
    }
}

void pushRecentProject(AppState& app, const std::string& utf8Path) {
    if (utf8Path.empty()) return;
    app.recentProjects.erase(
        std::remove(app.recentProjects.begin(), app.recentProjects.end(), utf8Path),
        app.recentProjects.end());
    app.recentProjects.insert(app.recentProjects.begin(), utf8Path);
    if (static_cast<int>(app.recentProjects.size()) > kMaxRecentProjects) {
        app.recentProjects.resize(kMaxRecentProjects);
    }
    saveRecentProjects(app);
}

void updateWindowTitle(AppState& app) {
    std::wstring title = L"RECKO — Mr. Recko MR303";
    if (!app.currentProjectPath.empty()) {
        fs::path pp(utf8ToWide(app.currentProjectPath));
        title += L"  —  " + pp.filename().wstring();
    }
    if (app.backendMode == AudioBackendMode::Asio && app.asioHost.isRunning()) {
        title += L"  [ASIO: " + utf8ToWide(app.asioHost.activeDriverName()) + L"]";
    } else if (app.backendMode == AudioBackendMode::None) {
        title += L"  [Audio Off]";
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

    // Mix gentle 440 Hz test tone when user clicks "Test" in Audio / MIDI Settings
    int rem = app.testToneSamplesLeft.load(std::memory_order_relaxed);
    if (rem > 0) {
        const double sr = (app.backendMode == AudioBackendMode::Asio && app.asioHost.isRunning())
                              ? app.asioHost.sampleRate()
                              : static_cast<double>(std::max(8000, app.requestedSampleRate));
        const double inc = 2.0 * 3.14159265358979323846 * 440.0 / sr;
        const int n = std::min(rem, numFrames);
        for (int i = 0; i < n; ++i) {
            float env = 1.0f;
            int left = rem - i;
            if (left < 1200) env = static_cast<float>(left) / 1200.0f;
            float s = static_cast<float>(std::sin(app.testTonePhase)) * 0.22f * env;
            app.testTonePhase += inc;
            if (app.testTonePhase > 6.283185307179586) app.testTonePhase -= 6.283185307179586;
            outStereo[i * 2 + 0] = std::clamp(outStereo[i * 2 + 0] + s, -1.0f, 1.0f);
            outStereo[i * 2 + 1] = std::clamp(outStereo[i * 2 + 1] + s, -1.0f, 1.0f);
        }
        app.testToneSamplesLeft.store(rem - n, std::memory_order_relaxed);
    }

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
    cfg.sampleRate = static_cast<ma_uint32>(std::max(8000, app.requestedSampleRate));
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

void refreshAudioDeviceLists(AppState& app) {
    if (!app.maCtxInit) {
        if (ma_context_init(nullptr, 0, nullptr, &app.maCtx) == MA_SUCCESS) {
            app.maCtxInit = true;
        }
    }
    if (app.maCtxInit) {
        ma_device_info* pPlay = nullptr; ma_uint32 nPlay = 0;
        ma_device_info* pCap  = nullptr; ma_uint32 nCap  = 0;
        if (ma_context_get_devices(&app.maCtx, &pPlay, &nPlay, &pCap, &nCap) == MA_SUCCESS) {
            app.playbackDevs.assign(pPlay, pPlay + nPlay);
            app.captureDevs.assign(pCap, pCap + nCap);
        }
    }
    app.asioDrivers = mr303::platform::AsioHost::enumerateDrivers();
}

bool startAudioEngine(AppState& app, std::string* errOut = nullptr) {
    app.lastAudioStatus.clear();

    const bool hadWasapi = app.audioDevInit || app.loopbackDevInit;
    stopAllAudio(app);
    if (hadWasapi && app.backendMode == AudioBackendMode::Asio) {
        Sleep(45);
    }

    refreshAudioDeviceLists(app);

    if (app.backendMode == AudioBackendMode::None) {
        updateWindowTitle(app);
        return true;
    }

    // Mode 1: Native 64-bit ASIO 2.x Driver
    if (app.backendMode == AudioBackendMode::Asio) {
        if (app.selectedAsioClsid.empty()) {
            updateWindowTitle(app);
            return true; // "<< none >>" selected under ASIO
        }
        std::string err;
        HWND targetHwnd = app.hwnd;
        bool ok = app.asioHost.openAndStart(
            app.selectedAsioClsid,
            app.hwnd,
            static_cast<double>(app.requestedSampleRate),
            app.requestedBufferSize,
            app.asioOutPair * 2,
            app.asioInPair * 2,
            app.asioEnableInputs && (app.captureSource == CaptureSourceMode::MicOrLineIn),
            [&app](const float* inBuf, float* outBuf, int frames, int inCh) {
                processUnifiedAudio(app, inBuf, outBuf, frames, inCh);
            },
            err,
            [targetHwnd]() {
                if (targetHwnd) PostMessageW(targetHwnd, WM_APP + 2, 0, 0);
            });
        if (ok) {
            app.requestedSampleRate = static_cast<int>(std::round(app.asioHost.sampleRate()));
            app.requestedBufferSize = app.asioHost.bufferSize();
            app.machine.setHostSampleRate(app.asioHost.sampleRate());
            if (app.captureSource == CaptureSourceMode::PcSystemAudio) {
                startLoopbackCapture(app);
            }
            updateWindowTitle(app);
            return true;
        }
        app.lastAudioStatus = err;
        if (errOut) *errOut = err;
        updateWindowTitle(app);
        return false;
    }

    // Mode 2: Native Windows 11 WASAPI
    if (app.selectedOutIdx == -2) {
        updateWindowTitle(app);
        return true; // "<< none >>" selected under WASAPI
    }

    if (app.captureSource == CaptureSourceMode::PcSystemAudio) {
        startLoopbackCapture(app);
    }

    const ma_uint32 sr = static_cast<ma_uint32>(std::clamp(app.requestedSampleRate, 8000, 192000));
    const ma_uint32 buf = static_cast<ma_uint32>(std::clamp(app.requestedBufferSize, 32, 4096));

    bool wantDuplex = (app.captureSource == CaptureSourceMode::MicOrLineIn &&
                       app.selectedInIdx != -2 && !app.captureDevs.empty());
    if (wantDuplex) {
        ma_device_config cfg = ma_device_config_init(ma_device_type_duplex);
        cfg.sampleRate = sr;
        cfg.periodSizeInFrames = buf;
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
                app.machine.setHostSampleRate(static_cast<double>(app.audioDev.sampleRate > 0 ? app.audioDev.sampleRate : sr));
                updateWindowTitle(app);
                return true;
            }
            ma_device_uninit(&app.audioDev);
        }
    }

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.sampleRate = sr;
    cfg.periodSizeInFrames = buf;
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
            app.machine.setHostSampleRate(static_cast<double>(app.audioDev.sampleRate > 0 ? app.audioDev.sampleRate : sr));
            updateWindowTitle(app);
            return true;
        }
        ma_device_uninit(&app.audioDev);
    }

    app.lastAudioStatus = "Could not open WASAPI audio output device";
    if (errOut) *errOut = app.lastAudioStatus;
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

void refreshAndOpenMidiDevices(AppState& app) {
    closeAllMidiDevices(app);
    app.midiDeviceNames.clear();

    UINT nMidi = midiInGetNumDevs();
    for (UINT i = 0; i < nMidi && i < 64; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            std::string name = wideToUtf8(caps.szPname);
            app.midiDeviceNames.push_back(name);
            if (app.disabledMidiDevices.find(name) == app.disabledMidiDevices.end()) {
                HMIDIIN h = nullptr;
                if (midiInOpen(&h, i, reinterpret_cast<DWORD_PTR>(midiInCallback),
                               reinterpret_cast<DWORD_PTR>(&app), CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
                    midiInStart(h);
                    app.openMidiHandles.push_back(h);
                }
            }
        }
    }
}

void populateSettingsState(AppState& app, mr303::platform::SettingsDialogState& st) {
    st = {};
    st.deviceType = app.uiDeviceType;
    st.statusMessage = app.lastAudioStatus;

    if (app.uiDeviceType == 1) {
        // ASIO mode
        for (size_t i = 0; i < app.asioDrivers.size(); ++i) {
            st.deviceNames.push_back(app.asioDrivers[i].name);
            if (app.backendMode == AudioBackendMode::Asio &&
                app.asioDrivers[i].clsid == app.selectedAsioClsid) {
                st.selectedDeviceIdx = static_cast<int>(i);
            }
        }
        st.deviceNames.push_back("<< none >>");
        if (app.selectedAsioClsid.empty() || app.backendMode != AudioBackendMode::Asio) {
            st.selectedDeviceIdx = static_cast<int>(st.deviceNames.size()) - 1;
        }

        if (app.asioHost.isRunning()) {
            const auto& caps = app.asioHost.caps();
            for (int ch = 0; ch < caps.totalOutputs; ch += 2) {
                std::string lbl = "Out " + std::to_string(ch + 1);
                if (ch + 1 < caps.totalOutputs) lbl += " + " + std::to_string(ch + 2);
                st.outputChannels.push_back(lbl);
            }
            st.activeOutputPair = app.asioOutPair;

            for (int ch = 0; ch < caps.totalInputs; ch += 2) {
                std::string lbl = "In " + std::to_string(ch + 1);
                if (ch + 1 < caps.totalInputs) lbl += " + " + std::to_string(ch + 2);
                st.inputChannels.push_back(lbl);
                bool en = (app.captureSource == CaptureSourceMode::MicOrLineIn &&
                           app.asioEnableInputs && (app.asioInPair == ch / 2));
                st.inputChannelsEnabled.push_back(en);
            }
            st.inputChannels.push_back("PC System Audio (WASAPI Loopback)");
            st.inputChannelsEnabled.push_back(app.captureSource == CaptureSourceMode::PcSystemAudio);

            for (double r : caps.supportedRates) st.sampleRates.push_back(static_cast<int>(std::round(r)));
            st.selectedSampleRate = static_cast<int>(std::round(app.asioHost.sampleRate()));
            st.bufferSizes = caps.supportedBufSizes;
            st.selectedBufferSize = app.asioHost.bufferSize();
            st.canOpenControlPanel = true;
        } else {
            st.sampleRates = {44100, 48000, 88200, 96000};
            st.selectedSampleRate = app.requestedSampleRate;
            st.bufferSizes = {64, 128, 256, 512, 1024};
            st.selectedBufferSize = app.requestedBufferSize;
            st.canOpenControlPanel = false;
        }
    } else {
        // Windows Audio (WASAPI) mode
        st.deviceNames.push_back("System Default Output");
        for (const auto& d : app.playbackDevs) st.deviceNames.push_back(d.name);
        st.deviceNames.push_back("<< none >>");

        if (app.selectedOutIdx == -2 || app.backendMode == AudioBackendMode::None) {
            st.selectedDeviceIdx = static_cast<int>(st.deviceNames.size()) - 1;
        } else if (app.selectedOutIdx == -1) {
            st.selectedDeviceIdx = 0;
        } else if (app.selectedOutIdx < static_cast<int>(app.playbackDevs.size())) {
            st.selectedDeviceIdx = app.selectedOutIdx + 1;
        } else {
            st.selectedDeviceIdx = 0;
        }

        st.outputChannels = {"Out 1 + 2 (Stereo)"};
        st.activeOutputPair = 0;

        st.inputChannels.push_back("System Default Mic / Line In");
        st.inputChannelsEnabled.push_back(app.captureSource == CaptureSourceMode::MicOrLineIn && app.selectedInIdx == -1);
        for (size_t i = 0; i < app.captureDevs.size(); ++i) {
            st.inputChannels.push_back(app.captureDevs[i].name);
            st.inputChannelsEnabled.push_back(app.captureSource == CaptureSourceMode::MicOrLineIn &&
                                              app.selectedInIdx == static_cast<int>(i));
        }
        st.inputChannels.push_back("PC System Audio (WASAPI Loopback)");
        st.inputChannelsEnabled.push_back(app.captureSource == CaptureSourceMode::PcSystemAudio);

        st.sampleRates = {44100, 48000, 88200, 96000};
        st.selectedSampleRate = app.requestedSampleRate;
        st.bufferSizes = {64, 128, 256, 512, 1024, 2048};
        st.selectedBufferSize = app.requestedBufferSize;
        st.canOpenControlPanel = false;
    }

    // Connected MIDI inputs with individual enable checkboxes
    st.midiInputNames = app.midiDeviceNames;
    for (const auto& name : app.midiDeviceNames) {
        st.midiInputEnabled.push_back(app.disabledMidiDevices.find(name) == app.disabledMidiDevices.end());
    }

    // MIDI presets, channel, sync
    for (int p = 0; p < static_cast<int>(mr303::MidiControllerPreset::kPresetCount); ++p) {
        st.midiPresetNames.push_back(mr303::midiPresetName(static_cast<mr303::MidiControllerPreset>(p)));
    }
    st.selectedMidiPreset = static_cast<int>(app.midiMapper.preset());
    st.midiChannel = app.midiMapper.omniChannel() ? 0 : app.machine.midiChannel();
    auto sm = app.machine.midiSyncMode();
    st.midiSyncMode = (sm == mr303::MidiSyncMode::Auto) ? 0 : (sm == mr303::MidiSyncMode::Tempo ? 1 : 2);
}

void openAudioMidiSettings(AppState& app) {
    refreshAudioDeviceLists(app);
    refreshAndOpenMidiDevices(app);

    mr303::platform::SettingsDialogCallbacks cb{};
    cb.refreshState = [&app](mr303::platform::SettingsDialogState& st) {
        populateSettingsState(app, st);
    };
    cb.onDeviceTypeChanged = [&app](int newType) {
        app.uiDeviceType = newType;
        if (newType == 1) {
            app.backendMode = AudioBackendMode::Asio;
            refreshAudioDeviceLists(app);
            if (app.selectedAsioClsid.empty() && !app.asioDrivers.empty()) {
                app.selectedAsioClsid = app.asioDrivers[0].clsid;
            }
            app.asioOutPair = 0;
            app.asioInPair = 0;
            startAudioEngine(app);
        } else {
            app.backendMode = AudioBackendMode::Wasapi;
            if (app.selectedOutIdx == -2) app.selectedOutIdx = -1;
            startAudioEngine(app);
        }
    };
    cb.onDeviceChanged = [&app](int idx) {
        if (app.uiDeviceType == 1) {
            if (idx >= 0 && idx < static_cast<int>(app.asioDrivers.size())) {
                app.backendMode = AudioBackendMode::Asio;
                app.selectedAsioClsid = app.asioDrivers[idx].clsid;
                app.asioOutPair = 0;
                app.asioInPair = 0;
                startAudioEngine(app);
            } else {
                app.backendMode = AudioBackendMode::Asio;
                app.selectedAsioClsid.clear();
                startAudioEngine(app);
            }
        } else {
            if (idx == 0) {
                app.backendMode = AudioBackendMode::Wasapi;
                app.selectedOutIdx = -1;
            } else if (idx >= 1 && idx <= static_cast<int>(app.playbackDevs.size())) {
                app.backendMode = AudioBackendMode::Wasapi;
                app.selectedOutIdx = idx - 1;
            } else {
                app.backendMode = AudioBackendMode::Wasapi;
                app.selectedOutIdx = -2;
            }
            startAudioEngine(app);
        }
    };
    cb.onOutputChannelSelected = [&app](int outPair) {
        if (app.uiDeviceType == 1 && app.asioHost.isRunning()) {
            app.asioOutPair = outPair;
            startAudioEngine(app);
        }
    };
    cb.onInputChannelToggled = [&app](int inIdx, bool enabled) {
        if (app.uiDeviceType == 1) {
            int nPairs = (app.asioHost.caps().totalInputs + 1) / 2;
            if (inIdx == nPairs) {
                // PC System Audio Loopback
                app.captureSource = enabled ? CaptureSourceMode::PcSystemAudio : CaptureSourceMode::MicOrLineIn;
                startAudioEngine(app);
            } else if (inIdx >= 0 && inIdx < nPairs) {
                app.captureSource = CaptureSourceMode::MicOrLineIn;
                app.asioEnableInputs = enabled;
                if (enabled) app.asioInPair = inIdx;
                startAudioEngine(app);
            }
        } else {
            int loopbackIdx = 1 + static_cast<int>(app.captureDevs.size());
            if (inIdx == loopbackIdx) {
                app.captureSource = enabled ? CaptureSourceMode::PcSystemAudio : CaptureSourceMode::MicOrLineIn;
                startAudioEngine(app);
            } else if (inIdx == 0) {
                app.captureSource = CaptureSourceMode::MicOrLineIn;
                app.selectedInIdx = enabled ? -1 : -2;
                startAudioEngine(app);
            } else if (inIdx >= 1 && inIdx < loopbackIdx) {
                app.captureSource = CaptureSourceMode::MicOrLineIn;
                app.selectedInIdx = enabled ? (inIdx - 1) : -2;
                startAudioEngine(app);
            }
        }
    };
    cb.onSampleRateChanged = [&app](int sr) {
        app.requestedSampleRate = sr;
        startAudioEngine(app);
    };
    cb.onBufferSizeChanged = [&app](int bufSz) {
        app.requestedBufferSize = bufSz;
        startAudioEngine(app);
    };
    cb.onTestTone = [&app]() {
        int sr = (app.backendMode == AudioBackendMode::Asio && app.asioHost.isRunning())
                     ? static_cast<int>(app.asioHost.sampleRate())
                     : app.requestedSampleRate;
        app.testTonePhase = 0.0;
        app.testToneSamplesLeft.store(static_cast<int>(sr * 0.75), std::memory_order_relaxed);
    };
    cb.onControlPanel = [&app]() {
        app.asioHost.openControlPanel();
    };
    cb.onResetDevice = [&app]() {
        refreshAudioDeviceLists(app);
        refreshAndOpenMidiDevices(app);
        startAudioEngine(app);
    };
    cb.onMidiInputToggled = [&app](int midiIdx, bool enabled) {
        if (midiIdx >= 0 && midiIdx < static_cast<int>(app.midiDeviceNames.size())) {
            const std::string& name = app.midiDeviceNames[midiIdx];
            if (enabled) app.disabledMidiDevices.erase(name);
            else app.disabledMidiDevices.insert(name);
            refreshAndOpenMidiDevices(app);
        }
    };
    cb.onMidiPresetChanged = [&app](int presetIdx) {
        auto pr = static_cast<mr303::MidiControllerPreset>(presetIdx);
        app.midiMapper.setPreset(pr);
        if (pr == mr303::MidiControllerPreset::BossSp303Rhythm) {
            app.machine.setMidiChannel(10);
            app.machine.setRhythmModuleMap(true);
        } else if (pr == mr303::MidiControllerPreset::BossSp303Standard) {
            app.machine.setRhythmModuleMap(false);
        }
        app.midiMapper.saveToFile(app.midiMapPath);
    };
    cb.onMidiChannelChanged = [&app](int ch) {
        if (ch <= 0) {
            app.midiMapper.setOmniChannel(true);
        } else {
            app.midiMapper.setOmniChannel(false);
            app.machine.setMidiChannel(ch);
        }
        app.midiMapper.saveToFile(app.midiMapPath);
    };
    cb.onMidiSyncChanged = [&app](int sm) {
        app.machine.setMidiSyncMode(sm == 0 ? mr303::MidiSyncMode::Auto
                                            : (sm == 1 ? mr303::MidiSyncMode::Tempo : mr303::MidiSyncMode::Off));
    };
    cb.onMidiLearnStart = [&app]() {
        app.midiMapper.cancelLearn();
        app.midiLearnArmNextClick = true;
        updateWindowTitle(app);
    };

    mr303::platform::showAudioMidiSettingsDialog(app.hwnd, std::move(cb));
    updateWindowTitle(app);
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

std::string runModernFileDialog(HWND hwnd,
                                bool isSave,
                                const wchar_t* title,
                                const std::wstring& defaultName,
                                const wchar_t* defaultExt,
                                const COMDLG_FILTERSPEC* filters,
                                UINT filterCount,
                                const std::string& forceDirUtf8) {
    std::wstring dirW = utf8ToWide(forceDirUtf8);
    if (!dirW.empty()) {
        std::error_code ec;
        fs::create_directories(fs::path(dirW), ec);
    }

    IFileDialog* pfd = nullptr;
    HRESULT hr = isSave
        ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileSaveDialog, reinterpret_cast<void**>(&pfd))
        : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, reinterpret_cast<void**>(&pfd));
    if (SUCCEEDED(hr) && pfd) {
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts))) {
            opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
            if (isSave) opts |= FOS_OVERWRITEPROMPT;
            else        opts |= FOS_FILEMUSTEXIST;
            pfd->SetOptions(opts);
        }
        if (title) pfd->SetTitle(title);
        if (filters && filterCount > 0) {
            pfd->SetFileTypes(filterCount, filters);
            pfd->SetFileTypeIndex(1);
        }
        if (defaultExt && *defaultExt) pfd->SetDefaultExtension(defaultExt);
        if (isSave && !defaultName.empty()) pfd->SetFileName(defaultName.c_str());

        if (!dirW.empty()) {
            IShellItem* psiFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(dirW.c_str(), nullptr, IID_IShellItem, reinterpret_cast<void**>(&psiFolder))) && psiFolder) {
                // SetFolder() FORCES the exact folder even when Windows ComDlg32 LastVisitedPidlMRU remembers Desktop!
                pfd->SetFolder(psiFolder);
                pfd->SetDefaultFolder(psiFolder);
                psiFolder->Release();
            }
        }

        std::string resultUtf8;
        if (SUCCEEDED(pfd->Show(hwnd))) {
            IShellItem* psiResult = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psiResult)) && psiResult) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(psiResult->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    resultUtf8 = wideToUtf8(pszPath);
                    CoTaskMemFree(pszPath);
                }
                psiResult->Release();
            }
        }
        pfd->Release();
        return resultUtf8;
    }
    return {};
}

std::string saveWavFileDialog(HWND hwnd,
                              const std::wstring& defaultName,
                              const wchar_t* title = L"Export RECKO — Mr. Recko MR303 WAV",
                              const std::string& initialDirUtf8 = {}) {
    static const COMDLG_FILTERSPEC kFilters[] = {
        { L"WAVE Audio (*.wav)", L"*.wav" }
    };
    return runModernFileDialog(hwnd, true, title, defaultName, L"wav", kFilters, 1, initialDirUtf8);
}

std::string openProjectFileDialog(HWND hwnd, const std::string& initialDirUtf8 = {}) {
    static const COMDLG_FILTERSPEC kFilters[] = {
        { L"Mr. Recko MR303 Project (*.mr303)", L"*.mr303" },
        { L"All Files (*.*)", L"*.*" }
    };
    return runModernFileDialog(hwnd, false, L"Open Mr. Recko MR303 Project", L"", L"mr303", kFilters, 2, initialDirUtf8);
}

std::string saveProjectFileDialog(HWND hwnd,
                                  const std::wstring& defaultName,
                                  const wchar_t* title,
                                  const std::string& initialDirUtf8 = {}) {
    static const COMDLG_FILTERSPEC kFilters[] = {
        { L"Mr. Recko MR303 Project (*.mr303)", L"*.mr303" },
        { L"All Files (*.*)", L"*.*" }
    };
    return runModernFileDialog(hwnd, true, title, defaultName, L"mr303", kFilters, 2, initialDirUtf8);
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
    if (app.isFullscreen) toggleFullscreen(app);
    if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const int workW = std::max<int>(640, mi.rcWork.right - mi.rcWork.left);
    const int workH = std::max<int>(540, mi.rcWork.bottom - mi.rcWork.top);

    DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    RECT adj{0, 0, 0, 0};
    AdjustWindowRectEx(&adj, style, FALSE, exStyle);
    const int ncW = adj.right - adj.left;
    const int ncH = adj.bottom - adj.top;

    const double aspect = static_cast<double>(app.renderer.width()) /
                          static_cast<double>(std::max(1, app.renderer.height()));
    int samplerH = static_cast<int>(std::round((workH - ncH - kMenuBarH) * heightFraction));
    samplerH = std::clamp(samplerH, 480, std::max(480, workH - ncH - kMenuBarH));
    int clientW = static_cast<int>(std::round(samplerH * aspect));
    if (clientW > workW - ncW) {
        clientW = std::max(340, workW - ncW);
        samplerH = static_cast<int>(std::round(clientW / aspect));
    }

    const int winW = clientW + ncW;
    const int winH = samplerH + kMenuBarH + ncH;
    const int x = mi.rcWork.left + (workW - winW) / 2;
    const int y = mi.rcWork.top  + (workH - winH) / 2;
    SetWindowPos(hwnd, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd, nullptr, TRUE);
}

void showTopPopupMenu(AppState& app, int menuIdx, POINT screenPt) {
    HMENU hPop = CreatePopupMenu();
    if (menuIdx == 0) {
        // File menu — Project management at top (New, Open, Open Recent, Save, Save Project As, Save As)
        AppendMenuW(hPop, MF_STRING, IDM_FILE_NEW_EMPTY,       L"&New Empty Project\tCtrl+N");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_OPEN_PROJECT,    L"&Open Project (.mr303)...\tCtrl+Shift+O");

        HMENU hRecent = CreatePopupMenu();
        if (app.recentProjects.empty()) {
            AppendMenuW(hRecent, MF_STRING | MF_GRAYED, 0, L"(No recent projects)");
        } else {
            for (size_t i = 0; i < app.recentProjects.size() && i < kMaxRecentProjects; ++i) {
                fs::path rp(utf8ToWide(app.recentProjects[i]));
                std::wstring lbl = std::to_wstring(i + 1) + L".  " + rp.filename().wstring() +
                                   L"   (" + rp.parent_path().wstring() + L")";
                AppendMenuW(hRecent, MF_STRING, IDM_FILE_RECENT_BASE + static_cast<UINT>(i), lbl.c_str());
            }
            AppendMenuW(hRecent, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hRecent, MF_STRING, IDM_FILE_RECENT_CLEAR, L"Clear Recent Projects");
        }
        AppendMenuW(hPop, MF_POPUP, reinterpret_cast<UINT_PTR>(hRecent), L"Open &Recent Project");

        AppendMenuW(hPop, MF_STRING, IDM_FILE_SAVE_PROJECT_AS, L"Save &Project As...\tCtrl+Shift+S");
        AppendMenuW(hPop, MF_STRING | (app.currentProjectPath.empty() ? MF_GRAYED : 0),
                    IDM_FILE_SAVE_PROJECT, L"&Save Project\tCtrl+S");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_OPEN_DOCS_DIR,   L"Open Mr. Recko MR303 &Folder (Documents)...");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(hPop, MF_STRING, IDM_FILE_SETTINGS,        L"&Audio / MIDI Settings...\tCtrl+,");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_SONG_ARRANGER,   L"Song &Arranger (256 Steps — Play / WAV / MP3)...\tCtrl+G");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(hPop, MF_STRING, IDM_FILE_LOAD_PAD,        L"&Browse && Load Sample to Current Pad (Preview + Waveform)...\tCtrl+O");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_EDIT_MARK_WAVE,  L"Edit Pad &MARK / Start-End (Waveform)...\tCtrl+M");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_EXPORT_WAV,      L"&Export Current Pad to WAV...");
        AppendMenuW(hPop, MF_STRING, IDM_FILE_EXPORT_TRIM,     L"Export Current Pad (&Trimmed Mark) to WAV...");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(hPop, MF_STRING, IDM_FILE_RECORD_MASTER,
                    app.masterRecorder.isRecording() ? L"■ &Stop Recording Master Output WAV\tCtrl+R"
                                                     : L"● &Record Master Output to WAV...\tCtrl+R");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(hPop, MF_STRING, IDM_FILE_RESET_FACTORY,   L"Load Factory Demo Kit (Bank A + Pattern A1)");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);

        HMENU hCard = CreatePopupMenu();
        AppendMenuW(hCard, MF_STRING | (app.machine.isCardInserted() ? MF_CHECKED : 0),    IDM_CARD_INSERT,   L"64MB SmartMedia Card &Inserted (Banks C/D)");
        AppendMenuW(hCard, MF_STRING | (app.machine.isCardWriteProtect() ? MF_CHECKED : 0),IDM_CARD_PROTECT,  L"Card Write-Protect Sticker (&Prt)");
        AppendMenuW(hCard, MF_STRING | (app.machine.isInternalProtect() ? MF_CHECKED : 0), IDM_INT_PROTECT,   L"Internal Memory Protect (Prt)");
        AppendMenuW(hCard, MF_STRING | (app.machine.isUnlimitedMemory() ? MF_CHECKED : 0), IDM_UNLIMITED_MEM, L"Unlimited Memory Mode (Modern PC)");
        AppendMenuW(hCard, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_A, L"Import SMPL0001-0008 -> Bank &A");
        AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_B, L"Import SMPL0001-0008 -> Bank &B");
        AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_C, L"Import SMPL0001-0008 -> Bank &C");
        AppendMenuW(hCard, MF_STRING, IDM_CARD_IMPORT_D, L"Import SMPL0001-0008 -> Bank &D");
        AppendMenuW(hCard, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hCard, MF_STRING, IDM_CARD_OPEN_DIR, L"&Open Virtual SmartMedia Folder...");
        AppendMenuW(hPop, MF_POPUP, reinterpret_cast<UINT_PTR>(hCard), L"Smart&Media Card");

        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hPop, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    } else if (menuIdx == 1) {
        // View menu
        AppendMenuW(hPop, MF_STRING | (app.isFullscreen ? MF_CHECKED : 0), IDM_VIEW_FULLSCREEN, L"&Fullscreen Mode\tF11");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hPop, MF_STRING, IDM_VIEW_SIZE_COMPACT, L"Window Size: &Compact (70%)");
        AppendMenuW(hPop, MF_STRING, IDM_VIEW_SIZE_NORMAL,  L"Window Size: &Normal (86%)");
        AppendMenuW(hPop, MF_STRING, IDM_VIEW_SIZE_LARGE,   L"Window Size: &Large (96%)");
        AppendMenuW(hPop, MF_STRING, IDM_VIEW_SIZE_FIT,     L"Window Size: &Fit Screen (100%)");
        AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hPop, MF_STRING | (app.machine.isPoweredOn() ? MF_CHECKED : 0), IDM_POWER_TOGGLE, L"&Power Switch (ON / OFF)");
    } else {
        // Help menu
        AppendMenuW(hPop, MF_STRING, IDM_HELP_SHORTCUTS, L"&Controls, Audio/ASIO && MIDI Guide");
        AppendMenuW(hPop, MF_STRING, IDM_HELP_ABOUT,     L"&About Mr.Recko MR-303");
    }

    TrackPopupMenu(hPop, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON, screenPt.x, screenPt.y, 0, app.hwnd, nullptr);
    DestroyMenu(hPop);
}

void drawDarkMenuBar(const AppState& app, HDC hdc, int clientW) {
    if (app.isFullscreen) return;
    RECT bar{0, 0, clientW, kMenuBarH};
    HBRUSH br = CreateSolidBrush(RGB(34, 38, 43));
    FillRect(hdc, &bar, br);
    DeleteObject(br);

    RECT line{0, kMenuBarH - 1, clientW, kMenuBarH};
    HBRUSH lbr = CreateSolidBrush(RGB(20, 22, 26));
    FillRect(hdc, &line, lbr);
    DeleteObject(lbr);

    HGDIOBJ oldF = SelectObject(hdc, app.menuFont);
    SetBkMode(hdc, TRANSPARENT);
    for (int i = 0; i < 3; ++i) {
        const RECT& r = app.topMenus[i].rc;
        if (i == app.hoveredTopMenu) {
            HBRUSH hbr = CreateSolidBrush(RGB(54, 60, 68));
            FillRect(hdc, &r, hbr);
            DeleteObject(hbr);
        }
        SetTextColor(hdc, RGB(214, 219, 226));
        RECT tr = r;
        DrawTextW(hdc, app.topMenus[i].label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(hdc, oldF);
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
        L"Recko — Mr. MR303 Standalone Sampler\n\n"
        L"AUDIO / MIDI POSTAVKE (File -> Audio / MIDI Settings ili Ctrl+,):\n"
        L"• Odaberi Audio device type: ASIO ili Windows Audio (WASAPI)\n"
        L"• Odaberi Device (ASIO4ALL, UMC ASIO, Akai MPC ASIO, Focusrite, Steinberg...)\n"
        L"• Test gumb: pušta kratki 440 Hz test ton za brzu provjeru izlaza\n"
        L"• Active output / input channels: biraj kanale (Out 1+2, Out 3+4, In 1+2, In 3+4)\n"
        L"  ili uključi 'PC System Audio (WASAPI Loopback)' za snimanje zvuka s računala!\n"
        L"• Sample rate, Audio buffer size, Control Panel, Reset Device\n"
        L"• Active MIDI inputs: kvačicama uključi bilo koji spojeni MIDI kontroler\n"
        L"• MIDI Controller Preset (Akai, Roland, Novation, NI, Arturia, Korg) + MIDI Learn!\n\n"
        L"SNIMANJE MASTER IZLAZA & SAMPLOVA:\n"
        L"• File -> Record Master Output to WAV (Ctrl+R): snima cijeli jam u .WAV\n"
        L"• Drag & Drop .WAV/.AIFF/.MP3/.FLAC izravno na bilo koji pad 1–8\n\n"
        L"KONTROLE:\n"
        L"• View -> Fullscreen Mode (F11) ili veličina prozora (70% / 86% / 96% / 100%)\n"
        L"• Desni klik na pad ili potenciometar: Load/Export/MIDI Learn/Reset\n"
        L"• Desni klik na MFX/REMAIN/CANCEL/DEL/MARK/TAP/HOLD: zaključava držanje (latch)\n"
        L"• Tipkovnica: 1–8 (Padovi), Space (HOLD), E (EXT SOURCE), F1–F4 (Banke A–D), P (PATTERN)";
    MessageBoxW(hwnd, msg, L"Mr.Recko MR-303 — Controls, Audio/ASIO & MIDI Guide", MB_OK | MB_ICONINFORMATION);
}

bool saveProjectAsInteractive(AppState& app, HWND hwnd, const wchar_t* dlgTitle) {
    std::wstring defName = L"MR303_Project.mr303";
    if (!app.currentProjectPath.empty()) {
        fs::path curP(utf8ToWide(app.currentProjectPath));
        if (curP.has_filename()) defName = curP.filename().wstring();
    }
    std::string p = saveProjectFileDialog(hwnd, defName, dlgTitle, app.userProjectsDir);
    if (p.empty()) return false;
    if (app.machine.saveProjectToFile(p)) {
        app.currentProjectPath = p;
        pushRecentProject(app, p);
        app.midiMapper.saveToFile(app.midiMapPath);
        updateWindowTitle(app);
        return true;
    }
    MessageBoxW(hwnd, L"Spremanje projekta nije uspjelo. Provjerite ovlasti mape.",
                L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
    return false;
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
            if (app->backendMode == AudioBackendMode::Asio) {
                startAudioEngine(*app);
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
            const int cw = std::max<int>(1, clientRc.right - clientRc.left);
            const int topBar = activeTopBarHeight(*app);

            // Draw sleek dark top bar (File | View | Help)
            drawDarkMenuBar(*app, hdc, cw);

            RECT dst = calcSamplerRect(*app, hwnd, app->renderer.width(), app->renderer.height());

            // Sleek dark studio pillarbox/letterbox margins around exact-aspect SP-303
            if (dst.left > clientRc.left) {
                RECT leftM{clientRc.left, topBar, dst.left, clientRc.bottom};
                FillRect(hdc, &leftM, app->bgBrush);
            }
            if (dst.right < clientRc.right) {
                RECT rightM{dst.right, topBar, clientRc.right, clientRc.bottom};
                FillRect(hdc, &rightM, app->bgBrush);
            }
            if (dst.top > topBar) {
                RECT topM{clientRc.left, topBar, clientRc.right, dst.top};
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
            AdjustWindowRectEx(&adj, style, FALSE, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)));
            int ncW = adj.right - adj.left;
            int ncH = adj.bottom - adj.top;
            double aspect = static_cast<double>(app->renderer.width()) / static_cast<double>(app->renderer.height());

            int w = std::max(340, static_cast<int>((r->right - r->left) - ncW));
            int h = std::max(490, static_cast<int>((r->bottom - r->top) - ncH - kMenuBarH));
            if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) {
                h = static_cast<int>(std::round(w / aspect));
                r->bottom = r->top + h + kMenuBarH + ncH;
            } else {
                w = static_cast<int>(std::round(h * aspect));
                r->right = r->left + w + ncW;
            }
            return TRUE;
        }

        case WM_MOUSEMOVE: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));

            // Hover feedback on dark top menu bar
            int newMenuHov = -1;
            if (!app->isFullscreen && my >= 0 && my < kMenuBarH) {
                for (int i = 0; i < 3; ++i) {
                    const RECT& mr = app->topMenus[i].rc;
                    if (mx >= mr.left && mx < mr.right && my >= mr.top && my < mr.bottom) {
                        newMenuHov = i;
                        break;
                    }
                }
            }
            if (newMenuHov != app->hoveredTopMenu) {
                app->hoveredTopMenu = newMenuHov;
                RECT barRc{0, 0, 240, kMenuBarH};
                InvalidateRect(hwnd, &barRc, FALSE);
            }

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
            getClientNormCoords(*app, hwnd, mx, my, nx, ny);
            app->hoveredKnob = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            app->hoveredControl = (app->hoveredKnob < 0) ? mr303::ui::SP303Renderer::hitTestControl(nx, ny) : -1;
            return 0;
        }

        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));

            // Click on dark top menu bar (File | View | Help)
            if (!app->isFullscreen && my >= 0 && my < kMenuBarH) {
                for (int i = 0; i < 3; ++i) {
                    const RECT& mr = app->topMenus[i].rc;
                    if (mx >= mr.left && mx < mr.right) {
                        POINT pt{mr.left, kMenuBarH};
                        ClientToScreen(hwnd, &pt);
                        showTopPopupMenu(*app, i, pt);
                        return 0;
                    }
                }
                return 0;
            }

            float nx, ny;
            getClientNormCoords(*app, hwnd, mx, my, nx, ny);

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
            if (!app->isFullscreen && my < kMenuBarH) return 0;
            float nx, ny;
            getClientNormCoords(*app, hwnd, mx, my, nx, ny);
            int kb = mr303::ui::SP303Renderer::hitTestKnob(nx, ny);
            if (kb >= 0) app->machine.onKnobChanged(kb, 0.5f);
            return 0;
        }

        case WM_RBUTTONDOWN: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            float nx, ny;
            getClientNormCoords(*app, hwnd, mx, my, nx, ny);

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
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LOAD_PAD,       L"Browse && Load Sample (Auto-Preview + Waveform)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EDIT_MARK_WAVE, L"Edit MARK / Start-End (Waveform)...");
                AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_FULL,    L"Export Pad as WAV (Full)...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_EXPORT_TRIM,    L"Export Pad as WAV (Trimmed Start/End)...");
                AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hPop, MF_STRING, IDM_CTX_LEARN_PAD,      L"MIDI Learn This Pad...");
                AppendMenuW(hPop, MF_STRING, IDM_CTX_CLEAR_PAD,      L"Clear Pad");
                TrackPopupMenu(hPop, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(hPop);
                return 0;
            }
            // Right-clicking empty background opens the File menu (handy in Fullscreen!)
            POINT pt{mx, my}; ClientToScreen(hwnd, &pt);
            showTopPopupMenu(*app, 0, pt);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd, &pt);
            float nx, ny;
            getClientNormCoords(*app, hwnd, pt.x, pt.y, nx, ny);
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
            getClientNormCoords(*app, hwnd, pt.x, pt.y, nx, ny);
            int cid = mr303::ui::SP303Renderer::hitTestControl(nx, ny);
            int lp = padControlToLocal(cid);
            auto snap = app->machine.getUiSnapshot();
            int startPad = (lp >= 0) ? lp : (snap.currentPad % 8);
            int bank = snap.activeBank;

            UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            if (count == 1) {
                wchar_t singleBuf[MAX_PATH * 2]{};
                if (DragQueryFileW(hDrop, 0, singleBuf, MAX_PATH * 2)) {
                    std::wstring ext = fs::path(singleBuf).extension().wstring();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                    if (ext == L".mr303") {
                        std::string projPath = wideToUtf8(singleBuf);
                        if (app->machine.loadProjectFromFile(projPath)) {
                            app->currentProjectPath = projPath;
                            pushRecentProject(*app, projPath);
                            updateWindowTitle(*app);
                        } else {
                            MessageBoxW(hwnd, L"Could not open the dropped .mr303 project file.",
                                        L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
                        }
                        DragFinish(hDrop);
                        return 0;
                    }
                }
            }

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
            if (wParam == VK_F11) { toggleFullscreen(*app); return 0; }
            if (wParam == VK_ESCAPE && (app->midiLearnArmNextClick || app->midiMapper.isLearning())) {
                app->midiLearnArmNextClick = false;
                app->midiMapper.cancelLearn();
                updateWindowTitle(*app);
                return 0;
            }
            if (ctrl && wParam == VK_OEM_COMMA) { openAudioMidiSettings(*app); return 0; }
            if (ctrl && wParam == 'N') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_NEW_EMPTY, 0); return 0; }
            if (ctrl && shift && wParam == 'O') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_OPEN_PROJECT, 0); return 0; }
            if (ctrl && !shift && wParam == 'O') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_LOAD_PAD, 0); return 0; }
            if (ctrl && shift && wParam == 'S') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_SAVE_PROJECT_AS, 0); return 0; }
            if (ctrl && !shift && wParam == 'S') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_SAVE_PROJECT, 0); return 0; }
            if (ctrl && wParam == 'G') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_SONG_ARRANGER, 0); return 0; }
            if (ctrl && wParam == 'M') { SendMessageW(hwnd, WM_COMMAND, IDM_FILE_EDIT_MARK_WAVE, 0); return 0; }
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

            if (cmd == IDM_FILE_SETTINGS) {
                openAudioMidiSettings(*app);
            } else if (cmd == IDM_FILE_SONG_ARRANGER) {
                mr303::platform::openSongArrangerWindow(hwnd, &app->machine, [app]() {
                    if (!app->currentProjectPath.empty()) {
                        app->machine.saveProjectToFile(app->currentProjectPath);
                    }
                });
            } else if (cmd == IDM_FILE_LOAD_PAD) {
                int cp = (snap.currentPad >= 0 && snap.currentPad < 32) ? snap.currentPad : 0;
                std::string p;
                if (mr303::platform::openSampleBrowserDialog(hwnd, app->machine, cp / 8, cp % 8, p) && !p.empty()) {
                    app->machine.loadAudioToPad(cp / 8, cp % 8, p);
                }
            } else if (cmd == IDM_FILE_EDIT_MARK_WAVE) {
                int cp = (snap.currentPad >= 0 && snap.currentPad < 32) ? snap.currentPad : 0;
                mr303::platform::openPadMarkWaveformDialog(hwnd, app->machine, cp / 8, cp % 8);
            } else if (cmd == IDM_FILE_EXPORT_WAV || cmd == IDM_FILE_EXPORT_TRIM) {
                int cp = (snap.currentPad >= 0 && snap.currentPad < 32) ? snap.currentPad : 0;
                wchar_t def[64]; swprintf(def, 64, L"MR303_%c%d.wav", L"ABCD"[cp / 8], (cp % 8) + 1);
                std::string p = saveWavFileDialog(hwnd, def, L"Export RECKO — Mr. Recko MR303 WAV", app->userExportsDir);
                if (!p.empty()) app->machine.exportPadToWav(cp / 8, cp % 8, p, cmd == IDM_FILE_EXPORT_TRIM);
            } else if (cmd == IDM_FILE_RECORD_MASTER) {
                if (app->masterRecorder.isRecording()) {
                    app->masterRecorder.stop();
                } else {
                    std::string p = saveWavFileDialog(hwnd, L"MR303_Session.wav", L"Record RECKO — Mr. Recko MR303 Master Output to WAV", app->userExportsDir);
                    int recSr = static_cast<int>(std::round(app->machine.hostSampleRate()));
                    if (!p.empty()) app->masterRecorder.start(p, recSr > 0 ? recSr : mr303::kSampleRate);
                }
                updateWindowTitle(*app);
            } else if (cmd == IDM_FILE_NEW_EMPTY) {
                app->machine.clearAllData();
                app->currentProjectPath.clear();
                updateWindowTitle(*app);
            } else if (cmd == IDM_FILE_OPEN_PROJECT) {
                std::string p = openProjectFileDialog(hwnd, app->userProjectsDir);
                if (!p.empty()) {
                    if (app->machine.loadProjectFromFile(p)) {
                        app->currentProjectPath = p;
                        pushRecentProject(*app, p);
                        updateWindowTitle(*app);
                    } else {
                        MessageBoxW(hwnd, L"Could not open the selected .mr303 project file.",
                                    L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
                    }
                }
            } else if (cmd == IDM_FILE_SAVE_PROJECT) {
                if (!app->currentProjectPath.empty()) {
                    if (app->machine.saveProjectToFile(app->currentProjectPath)) {
                        pushRecentProject(*app, app->currentProjectPath);
                        app->midiMapper.saveToFile(app->midiMapPath);
                        updateWindowTitle(*app);
                    } else {
                        MessageBoxW(hwnd, L"Failed to save the project file. Try Save Project As...",
                                    L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
                    }
                } else {
                    saveProjectAsInteractive(*app, hwnd, L"Save Project As — RECKO Mr. Recko MR303");
                }
            } else if (cmd == IDM_FILE_SAVE_PROJECT_AS) {
                saveProjectAsInteractive(*app, hwnd, L"Save Project As — RECKO Mr. Recko MR303");
            } else if (cmd == IDM_FILE_SAVE_AS) {
                saveProjectAsInteractive(*app, hwnd, L"Save As — RECKO Mr. Recko MR303");
            } else if (cmd == IDM_FILE_OPEN_DOCS_DIR) {
                std::wstring wdir = utf8ToWide(app->userDocsDir);
                ShellExecuteW(hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (cmd >= IDM_FILE_RECENT_BASE && cmd < IDM_FILE_RECENT_BASE + static_cast<UINT>(kMaxRecentProjects)) {
                size_t idx = static_cast<size_t>(cmd - IDM_FILE_RECENT_BASE);
                if (idx < app->recentProjects.size()) {
                    std::string p = app->recentProjects[idx];
                    if (app->machine.loadProjectFromFile(p)) {
                        app->currentProjectPath = p;
                        pushRecentProject(*app, p);
                        updateWindowTitle(*app);
                    } else {
                        std::wstring msg = L"Project file could not be opened (it may have been moved or deleted):\n\n" +
                                           utf8ToWide(p) + L"\n\nIt will be removed from Recent Projects.";
                        MessageBoxW(hwnd, msg.c_str(), L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONWARNING);
                        app->recentProjects.erase(app->recentProjects.begin() + static_cast<ptrdiff_t>(idx));
                        saveRecentProjects(*app);
                    }
                }
            } else if (cmd == IDM_FILE_RECENT_CLEAR) {
                app->recentProjects.clear();
                saveRecentProjects(*app);
            } else if (cmd == IDM_FILE_SAVE_STATE) {
                app->machine.saveStateToDir(app->dataDir);
                app->midiMapper.saveToFile(app->midiMapPath);
            } else if (cmd == IDM_FILE_LOAD_STATE) {
                app->machine.loadStateFromDir(app->dataDir);
            } else if (cmd == IDM_FILE_RESET_FACTORY) {
                if (MessageBoxW(hwnd, L"Load Factory Demo Kit (Bank A Pads 1-8 and Demo Pattern A1)?",
                                L"RECKO — Mr. Recko MR303", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    app->machine.resetFactoryData();
                    app->currentProjectPath.clear();
                    updateWindowTitle(*app);
                }
            } else if (cmd == IDM_FILE_EXIT) {
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
            } else if (cmd == IDM_VIEW_FULLSCREEN) {
                toggleFullscreen(*app);
            } else if (cmd == IDM_VIEW_SIZE_COMPACT) {
                setWindowScale(*app, 0.70);
            } else if (cmd == IDM_VIEW_SIZE_NORMAL) {
                setWindowScale(*app, 0.86);
            } else if (cmd == IDM_VIEW_SIZE_LARGE) {
                setWindowScale(*app, 0.96);
            } else if (cmd == IDM_VIEW_SIZE_FIT) {
                setWindowScale(*app, 1.00);
            } else if (cmd == IDM_POWER_TOGGLE) {
                if (app->machine.isPoweredOn()) app->machine.powerOff();
                else app->machine.powerOn(false);
            } else if (cmd == IDM_CARD_INSERT) {
                app->machine.setCardInserted(!app->machine.isCardInserted());
            } else if (cmd == IDM_CARD_PROTECT) {
                app->machine.setCardWriteProtect(!app->machine.isCardWriteProtect());
            } else if (cmd == IDM_INT_PROTECT) {
                app->machine.setInternalProtect(!app->machine.isInternalProtect());
            } else if (cmd == IDM_UNLIMITED_MEM) {
                app->machine.setUnlimitedMemory(!app->machine.isUnlimitedMemory());
            } else if (cmd >= IDM_CARD_IMPORT_A && cmd <= IDM_CARD_IMPORT_D) {
                app->machine.importCardFolderWavs(static_cast<int>(cmd - IDM_CARD_IMPORT_A));
            } else if (cmd == IDM_CARD_OPEN_DIR) {
                std::wstring wdir = utf8ToWide(app->smartMediaDir);
                ShellExecuteW(hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (cmd == IDM_CTX_LOAD_PAD) {
                std::string p;
                if (mr303::platform::openSampleBrowserDialog(hwnd, app->machine, snap.activeBank, app->contextPadLocal, p) && !p.empty()) {
                    app->machine.loadAudioToPad(snap.activeBank, app->contextPadLocal, p);
                }
            } else if (cmd == IDM_CTX_EDIT_MARK_WAVE) {
                mr303::platform::openPadMarkWaveformDialog(hwnd, app->machine, snap.activeBank, app->contextPadLocal);
            } else if (cmd == IDM_CTX_EXPORT_FULL || cmd == IDM_CTX_EXPORT_TRIM) {
                wchar_t def[64]; swprintf(def, 64, L"MR303_%c%d.wav", L"ABCD"[snap.activeBank], app->contextPadLocal + 1);
                std::string p = saveWavFileDialog(hwnd, def, L"Export RECKO — Mr. Recko MR303 WAV", app->userExportsDir);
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
                    L"RECKO — Mr. Recko MR303 (v1.7.1)\n"
                    L"Hardware-Accurate Standalone Phrase Sampler for Windows 11\n\n"
                    L"• 1:1 3D Blender Cycles Photorealistic UI (RECKO / Mr. Recko MR303)\n"
                    L"• My Documents Workspace: Documents\\Mr. Recko MR303\\ (Projects, auto-copied Samples, Exports)\n"
                    L"• Portable .mr303 Projects (Open, Open Recent, Save, Save Project As, Save As)\n"
                    L"• Sample Browser with Live Auto-Preview, Waveform & Favorite Folders (Right-Click + Favorites Bar)\n"
                    L"• Precision MARK & Start/End Editor (Zero-Crossing Snap + Sub-Block Accuracy + Waveform)\n"
                    L"• 256-Step Song Arranger (P1–P32 Pattern Chaining, Live Play/Stop, WAV & 320 kbps MP3 Export)\n"
                    L"• Sample-Accurate 96 PPQN Sequencer, Dynamic 44.1–96 kHz ASIO/WASAPI & Microsecond MIDI Sync",
                    L"About RECKO — Mr. Recko MR303", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }

        case WM_CLOSE: {
            if (app->machine.hasUnsavedProjectChanges()) {
                int res = MessageBoxW(hwnd,
                                      L"Želite li spremiti projekt prije izlaska?",
                                      L"RECKO — Mr. Recko MR303",
                                      MB_YESNOCANCEL | MB_ICONQUESTION);
                if (res == IDCANCEL) return 0;
                if (res == IDYES) {
                    if (!app->currentProjectPath.empty()) {
                        if (!app->machine.saveProjectToFile(app->currentProjectPath)) {
                            MessageBoxW(hwnd, L"Spremanje projekta nije uspjelo. Pokušajte Save Project As...",
                                        L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
                            return 0;
                        }
                        pushRecentProject(*app, app->currentProjectPath);
                        app->midiMapper.saveToFile(app->midiMapPath);
                    } else {
                        if (!saveProjectAsInteractive(*app, hwnd, L"Save Project As — RECKO Mr. Recko MR303")) {
                            return 0; // User cancelled Save Project As -> stay in app safely
                        }
                    }
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY:
            mr303::platform::closeSongArrangerWindow();
            app->masterRecorder.stop();
            app->midiMapper.saveToFile(app->midiMapPath);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX icc{sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    const HRESULT oleHr = OleInitialize(nullptr);

    int exitCode = 0;
    {
        AppState app;
        g_app = &app;
        app.bgBrush = CreateSolidBrush(RGB(22, 24, 28));
        app.menuFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        std::string userBaseDir = getWritableAppBaseDirUtf8();
        app.dataDir = userBaseDir + "\\mr303_data";
        app.smartMediaDir = userBaseDir + "\\smartmedia";
        app.midiMapPath = app.dataDir + "\\mr303_midi_map.ini";
        app.recentProjectsPath = app.dataDir + "\\recent_projects.txt";

        // Dedicated My Documents workspace: Documents\Mr. Recko MR303\{Projects, Samples, Exports}
        app.userDocsDir = getUserDocumentsWorkspaceDirUtf8();
        app.userProjectsDir = app.userDocsDir + "\\Projects";
        app.userSamplesDir  = app.userDocsDir + "\\Samples";
        app.userExportsDir  = app.userDocsDir + "\\Exports";

        app.machine.setSmartMediaDir(app.smartMediaDir);
        app.machine.setUserSamplesDir(app.userSamplesDir);
        // Always launch completely empty (zero preloaded samples); user can open projects via File -> Open / Open Recent Project!
        app.midiMapper.loadFromFile(app.midiMapPath);
        loadRecentProjects(app);

        if (!loadEmbeddedAssets(app)) {
            MessageBoxW(nullptr, L"Failed to load MR303 Blender visual assets.", L"RECKO — Mr. Recko MR303", MB_OK | MB_ICONERROR);
            if (app.bgBrush) DeleteObject(app.bgBrush);
            if (app.menuFont) DeleteObject(app.menuFont);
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

        HICON hAppIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        HICON hAppIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 16, 16, LR_SHARED));

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = wndProc;
        wc.hInstance = hInst;
        wc.hIcon = hAppIcon;
        wc.hIconSm = hAppIconSm ? hAppIconSm : hAppIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app.bgBrush;
        wc.lpszClassName = L"MrReckoMR303Window";
        RegisterClassExW(&wc);

        RECT workArea{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        int maxH = std::max<int>(640, static_cast<int>((workArea.bottom - workArea.top) * 0.86));
        int samplerH = std::min(940, maxH - kMenuBarH);
        int clientW = static_cast<int>(std::round(samplerH * static_cast<double>(app.renderer.width()) / app.renderer.height()));
        int clientH = samplerH + kMenuBarH;

        DWORD style = WS_OVERLAPPEDWINDOW;
        RECT winRect{0, 0, clientW, clientH};
        AdjustWindowRectEx(&winRect, style, FALSE, WS_EX_ACCEPTFILES);

        HWND hwnd = CreateWindowExW(
            WS_EX_ACCEPTFILES, wc.lpszClassName,
            L"RECKO — Mr. Recko MR303",
            style, CW_USEDEFAULT, CW_USEDEFAULT,
            winRect.right - winRect.left, winRect.bottom - winRect.top,
            nullptr, nullptr, hInst, nullptr);
        app.hwnd = hwnd;

        BOOL darkMode = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

        // Open by default in Window Size: Large (96% work-area height, centered on screen)
        setWindowScale(app, 0.96);

        // Start WASAPI audio & auto-connect ALL MIDI controllers!
        startAudioEngine(app);
        refreshAndOpenMidiDevices(app);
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
        if (app.menuFont) DeleteObject(app.menuFont);
        g_app = nullptr;
    }

    if (SUCCEEDED(oleHr)) OleUninitialize();
    return exitCode;
}
