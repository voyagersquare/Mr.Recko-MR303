#ifdef _WIN32

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "platform/sample_browser_dialog.h"
#include "core/audio_io.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace mr303::platform {

namespace {

// ---- Theme palette (matches RECKO — Mr. Recko MR303 dark chassis + warm SP-303 amber/crimson) ----
constexpr COLORREF kColBg        = RGB(22, 23, 25);
constexpr COLORREF kColPanel     = RGB(30, 32, 36);
constexpr COLORREF kColListBg    = RGB(17, 18, 21);
constexpr COLORREF kColScopeBg   = RGB(11, 13, 16);
constexpr COLORREF kColGrid      = RGB(28, 33, 40);
constexpr COLORREF kColBorder    = RGB(58, 62, 70);
constexpr COLORREF kColText      = RGB(236, 236, 232);
constexpr COLORREF kColMuted     = RGB(154, 158, 166);
constexpr COLORREF kColWaveFill  = RGB(196, 86, 26);
constexpr COLORREF kColWaveEdge  = RGB(255, 164, 72);
constexpr COLORREF kColAccentRed = RGB(178, 30, 48);
constexpr COLORREF kColStartGrn  = RGB(64, 224, 118);
constexpr COLORREF kColEndRed    = RGB(255, 74, 88);
constexpr COLORREF kColPlayhead  = RGB(255, 248, 220);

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

std::wstring toLowerW(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool isSupportedAudioExt(const std::wstring& extLower) {
    return extLower == L".wav" || extLower == L".aif" || extLower == L".aiff" ||
           extLower == L".mp3" || extLower == L".flac";
}

std::wstring getKnownFolderW(int csidl) {
    wchar_t buf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buf))) {
        return buf;
    }
    return {};
}

void enableDarkTitleBar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
}

// Precomputed per-pixel min/max waveform envelope for zero-lag 30 fps drawing
struct WaveformPeaks {
    int width = 0;
    std::vector<float> minV;
    std::vector<float> maxV;

    void clear() {
        width = 0;
        minV.clear();
        maxV.clear();
    }

    void build(const std::vector<float>& left, const std::vector<float>& right, int targetWidth) {
        clear();
        if (left.empty() || targetWidth <= 0) return;
        width = targetWidth;
        minV.assign(width, 0.f);
        maxV.assign(width, 0.f);
        const size_t n = left.size();
        const bool stereo = (right.size() == n);
        for (int x = 0; x < width; ++x) {
            size_t i0 = (static_cast<size_t>(x) * n) / static_cast<size_t>(width);
            size_t i1 = (static_cast<size_t>(x + 1) * n) / static_cast<size_t>(width);
            if (i1 <= i0) i1 = std::min(n, i0 + 1);
            size_t stride = std::max<size_t>(1, (i1 - i0) / 256);
            float lo = 0.f, hi = 0.f;
            for (size_t i = i0; i < i1; i += stride) {
                float v = stereo ? 0.5f * (left[i] + right[i]) : left[i];
                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
            minV[x] = std::clamp(lo, -1.f, 1.f);
            maxV[x] = std::clamp(hi, -1.f, 1.f);
        }
    }
};

void drawWaveformScope(HDC hdc,
                       const RECT& rc,
                       const WaveformPeaks& peaks,
                       int totalFrames,
                       int sampleRate,
                       int playFrame,
                       bool isPlaying,
                       int markStartFrame,
                       int markEndFrame,
                       bool showMarkers,
                       const std::wstring& infoTopLeft,
                       const std::wstring& infoTopRight,
                       HFONT fontSmall,
                       HFONT fontBold) {
    const int w = std::max<int>(1, rc.right - rc.left);
    const int h = std::max<int>(1, rc.bottom - rc.top);

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    RECT local{0, 0, w, h};
    HBRUSH bgBr = CreateSolidBrush(kColScopeBg);
    FillRect(memDc, &local, bgBr);
    DeleteObject(bgBr);

    // Subtle oscilloscope grid
    HPEN gridPen = CreatePen(PS_SOLID, 1, kColGrid);
    HGDIOBJ oldPen = SelectObject(memDc, gridPen);
    for (int g = 1; g < 8; ++g) {
        int gx = (w * g) / 8;
        MoveToEx(memDc, gx, 0, nullptr);
        LineTo(memDc, gx, h);
    }
    for (int g = 1; g < 4; ++g) {
        int gy = (h * g) / 4;
        MoveToEx(memDc, 0, gy, nullptr);
        LineTo(memDc, w, gy);
    }
    SelectObject(memDc, oldPen);
    DeleteObject(gridPen);

    // Center zero-axis
    const int cy = h / 2;
    const int ampH = std::max(8, (h - 36) / 2);
    HPEN zeroPen = CreatePen(PS_SOLID, 1, RGB(52, 58, 68));
    oldPen = SelectObject(memDc, zeroPen);
    MoveToEx(memDc, 0, cy, nullptr);
    LineTo(memDc, w, cy);
    SelectObject(memDc, oldPen);
    DeleteObject(zeroPen);

    // Compute marker pixel positions
    int sx = 0, ex = w;
    if (showMarkers && totalFrames > 0) {
        sx = std::clamp(static_cast<int>(std::round((static_cast<double>(markStartFrame) / totalFrames) * w)), 0, w);
        ex = std::clamp(static_cast<int>(std::round((static_cast<double>(markEndFrame) / totalFrames) * w)), sx, w);
    }

    // Draw shaded active region if showing MARK Start/End
    if (showMarkers && totalFrames > 0 && ex > sx) {
        RECT selRc{sx, 0, ex, h};
        HBRUSH selBr = CreateSolidBrush(RGB(22, 30, 26));
        FillRect(memDc, &selRc, selBr);
        DeleteObject(selBr);
    }

    // Draw waveform bars
    if (peaks.width > 0 && totalFrames > 0) {
        HPEN penFillActive   = CreatePen(PS_SOLID, 1, kColWaveFill);
        HPEN penEdgeActive   = CreatePen(PS_SOLID, 1, kColWaveEdge);
        HPEN penFillInactive = CreatePen(PS_SOLID, 1, RGB(64, 52, 46));
        HPEN penEdgeInactive = CreatePen(PS_SOLID, 1, RGB(94, 78, 68));

        for (int x = 0; x < w; ++x) {
            int pi = std::clamp((x * peaks.width) / w, 0, peaks.width - 1);
            int yTop = cy - static_cast<int>(std::round(peaks.maxV[pi] * ampH));
            int yBot = cy - static_cast<int>(std::round(peaks.minV[pi] * ampH));
            if (yBot == yTop) yBot = yTop + 1;

            bool inside = (!showMarkers) || (x >= sx && x <= ex);
            SelectObject(memDc, inside ? penFillActive : penFillInactive);
            MoveToEx(memDc, x, yTop, nullptr);
            LineTo(memDc, x, yBot);

            SelectObject(memDc, inside ? penEdgeActive : penEdgeInactive);
            SetPixelV(memDc, x, yTop, inside ? kColWaveEdge : RGB(104, 86, 74));
            SetPixelV(memDc, x, yBot, inside ? kColWaveEdge : RGB(104, 86, 74));
        }

        SelectObject(memDc, oldPen);
        DeleteObject(penFillActive);
        DeleteObject(penEdgeActive);
        DeleteObject(penFillInactive);
        DeleteObject(penEdgeInactive);
    } else {
        SetBkMode(memDc, TRANSPARENT);
        SetTextColor(memDc, kColMuted);
        HGDIOBJ oldF = SelectObject(memDc, fontSmall);
        RECT tr{0, 0, w, h};
        DrawTextW(memDc, L"Select an audio file (WAV / AIFF / MP3 / FLAC) to view waveform & preview",
                  -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(memDc, oldF);
    }

    // Draw Start & End marker vertical lines + flags
    if (showMarkers && totalFrames > 0) {
        HPEN startPen = CreatePen(PS_SOLID, 2, kColStartGrn);
        oldPen = SelectObject(memDc, startPen);
        MoveToEx(memDc, sx, 0, nullptr);
        LineTo(memDc, sx, h);
        SelectObject(memDc, oldPen);
        DeleteObject(startPen);

        RECT sFlag{sx, 0, std::min(w, sx + 44), 17};
        HBRUSH sBr = CreateSolidBrush(kColStartGrn);
        FillRect(memDc, &sFlag, sBr);
        DeleteObject(sBr);
        SetBkMode(memDc, TRANSPARENT);
        SetTextColor(memDc, RGB(12, 16, 12));
        HGDIOBJ oldF = SelectObject(memDc, fontBold);
        DrawTextW(memDc, L"START", -1, &sFlag, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        HPEN endPen = CreatePen(PS_SOLID, 2, kColEndRed);
        SelectObject(memDc, endPen);
        MoveToEx(memDc, std::max(0, ex - 1), 0, nullptr);
        LineTo(memDc, std::max(0, ex - 1), h);
        SelectObject(memDc, oldPen);
        DeleteObject(endPen);

        RECT eFlag{std::max(0, ex - 38), h - 17, ex, h};
        HBRUSH eBr = CreateSolidBrush(kColEndRed);
        FillRect(memDc, &eFlag, eBr);
        DeleteObject(eBr);
        SetTextColor(memDc, RGB(255, 255, 255));
        DrawTextW(memDc, L"END", -1, &eFlag, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(memDc, oldF);
    }

    // Animated playhead cursor
    if (isPlaying && totalFrames > 0) {
        int px = std::clamp(static_cast<int>(std::round((static_cast<double>(playFrame) / totalFrames) * w)), 0, w - 1);
        HPEN phPen = CreatePen(PS_SOLID, 2, kColPlayhead);
        oldPen = SelectObject(memDc, phPen);
        MoveToEx(memDc, px, 0, nullptr);
        LineTo(memDc, px, h);
        SelectObject(memDc, oldPen);
        DeleteObject(phPen);
    }

    // Metadata overlays
    SetBkMode(memDc, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(memDc, fontSmall);
    if (!infoTopLeft.empty()) {
        RECT rL{8, showMarkers ? 20 : 5, w - 160, 42};
        SetTextColor(memDc, RGB(230, 232, 238));
        DrawTextW(memDc, infoTopLeft.c_str(), -1, &rL, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (!infoTopRight.empty()) {
        RECT rR{w / 2, showMarkers ? 20 : 5, w - 8, 42};
        SetTextColor(memDc, RGB(255, 190, 110));
        DrawTextW(memDc, infoTopRight.c_str(), -1, &rR, DT_RIGHT | DT_TOP | DT_SINGLELINE);
    }
    (void)sampleRate;
    SelectObject(memDc, oldF);

    // Crisp outer border
    HBRUSH borderBr = CreateSolidBrush(kColBorder);
    FrameRect(memDc, &local, borderBr);
    DeleteObject(borderBr);

    BitBlt(hdc, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

// =================================================================================================
// 1. SAMPLE BROWSER DIALOG (Auto-Preview + Manual Play/Stop + Loop + Volume + Interactive Waveform)
// =================================================================================================
enum BrowserCtrlId : int {
    IDC_SB_DRIVE = 201,
    IDC_SB_UP,
    IDC_SB_DESKTOP,
    IDC_SB_MUSIC,
    IDC_SB_DOCS,
    IDC_SB_FAVORITES,
    IDC_SB_PATH_EDIT,
    IDC_SB_GO,
    IDC_SB_FILTER_EDIT,
    IDC_SB_LIST,
    IDC_SB_PLAY_STOP,
    IDC_SB_AUTO_PREVIEW,
    IDC_SB_LOOP,
    IDC_SB_VOL_SLIDER,
    IDC_SB_LOAD,
    IDC_SB_CANCEL,
    IDT_SB_TIMER = 901
};

struct BrowserEntry {
    bool isDir = false;
    bool isParentLink = false;
    std::wstring displayName;
    fs::path fullPath;
    uintmax_t fileSize = 0;
};

static std::wstring g_lastBrowseDir;
static bool g_autoPreviewPref = true;
static bool g_loopPreviewPref = false;
static int  g_volPreviewPref  = 85;

fs::path getFavoritesStorePath() {
    std::wstring base = getKnownFolderW(CSIDL_LOCAL_APPDATA);
    if (!base.empty()) {
        fs::path dir = fs::path(base) / L"Recko" / L"MrRecko-MR303" / L"mr303_data";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir / L"favorite_folders.txt";
    }
    return fs::path(L"favorite_folders.txt");
}

std::wstring normalizeDirKey(const fs::path& p) {
    std::wstring s = toLowerW(p.wstring());
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

std::vector<std::wstring> loadFavoriteFolders() {
    std::vector<std::wstring> out;
    std::ifstream f(getFavoritesStorePath());
    if (!f) return out;
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty()) continue;
        std::wstring wp = utf8ToWide(line);
        if (!wp.empty()) out.push_back(wp);
    }
    return out;
}

void saveFavoriteFolders(const std::vector<std::wstring>& favs) {
    std::ofstream f(getFavoritesStorePath(), std::ios::trunc);
    if (!f) return;
    for (const auto& w : favs) {
        if (!w.empty()) f << wideToUtf8(w) << "\n";
    }
}

bool isFolderFavorite(const std::vector<std::wstring>& favs, const fs::path& p) {
    std::wstring key = normalizeDirKey(p);
    for (const auto& w : favs) {
        if (normalizeDirKey(fs::path(w)) == key) return true;
    }
    return false;
}

void addFavoriteFolder(std::vector<std::wstring>& favs, const fs::path& p) {
    if (isFolderFavorite(favs, p)) return;
    std::wstring ws = p.wstring();
    while (ws.size() > 3 && (ws.back() == L'\\' || ws.back() == L'/')) ws.pop_back();
    favs.push_back(ws);
    saveFavoriteFolders(favs);
}

void removeFavoriteFolder(std::vector<std::wstring>& favs, const fs::path& p) {
    std::wstring key = normalizeDirKey(p);
    favs.erase(std::remove_if(favs.begin(), favs.end(), [&](const std::wstring& w) {
        return normalizeDirKey(fs::path(w)) == key;
    }), favs.end());
    saveFavoriteFolders(favs);
}

struct SampleBrowserState {
    HWND hwnd = nullptr;
    SP303Machine* machine = nullptr;
    int targetBank = 0;
    int targetPad = 0;

    fs::path currentDir;
    std::vector<BrowserEntry> entries;
    std::vector<std::wstring> favorites;
    int selectedEntry = -1;

    // Decoded preview audio
    std::wstring previewPath;
    std::vector<float> audioL;
    std::vector<float> audioR;
    int audioSr = 44100;
    int audioCh = 1;
    WaveformPeaks peaks;
    std::wstring infoLeft;
    std::wstring infoRight;

    // Controls
    HWND cbDrive = nullptr;
    HWND btnFavorites = nullptr;
    HWND edPath = nullptr;
    HWND edFilter = nullptr;
    HWND lbFiles = nullptr;
    WNDPROC origListProc = nullptr;
    HWND btnPlay = nullptr;
    HWND chkAuto = nullptr;
    HWND chkLoop = nullptr;
    HWND slVol = nullptr;
    HWND btnLoad = nullptr;

    RECT rcWave{};
    HFONT fontUi = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH brBg = nullptr;
    HBRUSH brPanel = nullptr;
    HBRUSH brList = nullptr;

    bool done = false;
    bool accepted = false;
    std::string chosenUtf8Path;
};

void refreshPlayButtonLabel(SampleBrowserState& st) {
    auto ast = st.machine->getAuditionState();
    SetWindowTextW(st.btnPlay, ast.playing ? L"■  STOP" : L"▶  PLAY");
}

void populateFileList(SampleBrowserState& st) {
    st.entries.clear();
    SendMessageW(st.lbFiles, LB_RESETCONTENT, 0, 0);
    st.selectedEntry = -1;

    wchar_t filterBuf[128]{};
    GetWindowTextW(st.edFilter, filterBuf, 128);
    std::wstring filterLower = toLowerW(filterBuf);

    SetWindowTextW(st.edPath, st.currentDir.wstring().c_str());
    g_lastBrowseDir = st.currentDir.wstring();

    // Parent directory item
    if (st.currentDir.has_parent_path() && st.currentDir.parent_path() != st.currentDir) {
        BrowserEntry up{};
        up.isDir = true;
        up.isParentLink = true;
        up.displayName = L"[..]  (Parent Folder)";
        up.fullPath = st.currentDir.parent_path();
        st.entries.push_back(std::move(up));
    }

    std::vector<BrowserEntry> dirs;
    std::vector<BrowserEntry> files;
    std::error_code ec;
    for (auto it = fs::directory_iterator(st.currentDir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code ec2;
        bool isD = it->is_directory(ec2);
        if (ec2) continue;
        std::wstring fname = it->path().filename().wstring();
        if (fname.empty() || fname[0] == L'.') continue;
        std::wstring fl = toLowerW(fname);

        if (isD) {
            if (!filterLower.empty() && fl.find(filterLower) == std::wstring::npos) continue;
            BrowserEntry e{};
            e.isDir = true;
            bool fav = isFolderFavorite(st.favorites, it->path());
            e.displayName = (fav ? L"★ [DIR]  " : L"[DIR]  ") + fname;
            e.fullPath = it->path();
            dirs.push_back(std::move(e));
        } else {
            std::wstring ext = toLowerW(it->path().extension().wstring());
            if (!isSupportedAudioExt(ext)) continue;
            if (!filterLower.empty() && fl.find(filterLower) == std::wstring::npos) continue;
            BrowserEntry e{};
            e.isDir = false;
            e.fullPath = it->path();
            e.fileSize = it->file_size(ec2);
            wchar_t szBuf[64]{};
            if (e.fileSize >= 1024 * 1024) {
                std::swprintf(szBuf, 64, L"   (%.1f MB)", static_cast<double>(e.fileSize) / (1024.0 * 1024.0));
            } else {
                std::swprintf(szBuf, 64, L"   (%llu KB)", static_cast<unsigned long long>((e.fileSize + 1023) / 1024));
            }
            e.displayName = L"♪  " + fname + szBuf;
            files.push_back(std::move(e));
        }
    }

    auto cmpName = [](const BrowserEntry& a, const BrowserEntry& b) {
        return toLowerW(a.fullPath.filename().wstring()) < toLowerW(b.fullPath.filename().wstring());
    };
    std::sort(dirs.begin(), dirs.end(), cmpName);
    std::sort(files.begin(), files.end(), cmpName);

    for (auto& d : dirs) st.entries.push_back(std::move(d));
    for (auto& f : files) st.entries.push_back(std::move(f));

    for (const auto& e : st.entries) {
        SendMessageW(st.lbFiles, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(e.displayName.c_str()));
    }
    EnableWindow(st.btnLoad, FALSE);
}

void selectAndDecodeEntry(SampleBrowserState& st, int idx, bool allowAutoPlay) {
    if (idx < 0 || idx >= static_cast<int>(st.entries.size())) return;
    st.selectedEntry = idx;
    const BrowserEntry& e = st.entries[idx];
    if (e.isDir) {
        EnableWindow(st.btnLoad, FALSE);
        return;
    }

    std::wstring wpath = e.fullPath.wstring();
    std::string utf8 = wideToUtf8(wpath);
    EnableWindow(st.btnLoad, TRUE);

    if (wpath != st.previewPath) {
        st.machine->stopAudition();
        st.audioL.clear();
        st.audioR.clear();
        st.peaks.clear();
        st.previewPath = wpath;

        int sr = 44100, ch = 1;
        if (decodeAudioFileForPreview(utf8, st.audioL, st.audioR, sr, ch, 45.0) && !st.audioL.empty()) {
            st.audioSr = sr;
            st.audioCh = ch;
            int waveW = std::max<int>(200, st.rcWave.right - st.rcWave.left);
            st.peaks.build(st.audioL, st.audioR, waveW);
            double dur = static_cast<double>(st.audioL.size()) / static_cast<double>(std::max(1, sr));
            float bpm = estimateBpmFromDuration(dur);
            st.infoLeft = e.fullPath.filename().wstring();
            wchar_t rbuf[128]{};
            std::swprintf(rbuf, 128, L"%.1f kHz • %ls • %.2fs • ~%.0f BPM",
                          static_cast<double>(sr) / 1000.0,
                          (ch >= 2 ? L"Stereo" : L"Mono"),
                          dur, bpm);
            st.infoRight = rbuf;
        } else {
            st.infoLeft = L"Unable to decode: " + e.fullPath.filename().wstring();
            st.infoRight.clear();
        }
    }

    if (allowAutoPlay && g_autoPreviewPref && !st.audioL.empty()) {
        st.machine->setAuditionGain(static_cast<float>(g_volPreviewPref) / 100.0f);
        st.machine->startAudition(st.audioL, st.audioR, st.audioSr, g_loopPreviewPref, 0, -1);
    }
    refreshPlayButtonLabel(st);
    InvalidateRect(st.hwnd, &st.rcWave, FALSE);
}

void triggerPreviewPlayToggle(SampleBrowserState& st) {
    auto ast = st.machine->getAuditionState();
    if (ast.playing) {
        st.machine->stopAudition();
    } else if (!st.audioL.empty()) {
        st.machine->setAuditionGain(static_cast<float>(g_volPreviewPref) / 100.0f);
        st.machine->startAudition(st.audioL, st.audioR, st.audioSr, g_loopPreviewPref, 0, -1);
    }
    refreshPlayButtonLabel(st);
    InvalidateRect(st.hwnd, &st.rcWave, FALSE);
}

void acceptSelectedFile(SampleBrowserState& st) {
    if (st.selectedEntry < 0 || st.selectedEntry >= static_cast<int>(st.entries.size())) return;
    const BrowserEntry& e = st.entries[st.selectedEntry];
    if (e.isDir) {
        st.currentDir = e.fullPath;
        populateFileList(st);
        return;
    }
    st.machine->stopAudition();
    st.chosenUtf8Path = wideToUtf8(e.fullPath.wstring());
    st.accepted = true;
    st.done = true;
}

void showFavoritesPopupMenu(SampleBrowserState& st) {
    RECT br{};
    GetWindowRect(st.btnFavorites, &br);
    HMENU hMenu = CreatePopupMenu();

    constexpr UINT kBaseJump  = 1000;
    constexpr UINT kBaseRem   = 2000;
    constexpr UINT kAddCurr   = 3001;
    constexpr UINT kMr303Samp = 3002;

    // Pinned quick jump to the user's dedicated Documents\Mr. Recko MR303\Samples folder
    fs::path mr303SamplesDir;
    std::wstring docs = getKnownFolderW(CSIDL_PERSONAL);
    if (!docs.empty()) {
        mr303SamplesDir = fs::path(docs) / L"Mr. Recko MR303" / L"Samples";
        std::error_code ec;
        fs::create_directories(mr303SamplesDir, ec);
        AppendMenuW(hMenu, MF_STRING, kMr303Samp, L"★  Mr. Recko MR303 Samples  (Documents)");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    }

    if (st.favorites.empty()) {
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, L"(No custom favorite folders yet — right-click a folder to add)");
    } else {
        for (size_t i = 0; i < st.favorites.size() && i < 64; ++i) {
            fs::path fp(st.favorites[i]);
            std::wstring name = fp.filename().wstring();
            if (name.empty()) name = fp.wstring();
            std::wstring lbl = L"★  " + name + L"   (" + fp.wstring() + L")";
            AppendMenuW(hMenu, MF_STRING, kBaseJump + static_cast<UINT>(i), lbl.c_str());
        }
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    bool curFav = isFolderFavorite(st.favorites, st.currentDir);
    AppendMenuW(hMenu, MF_STRING, kAddCurr,
                curFav ? L"✕  Remove Current Folder from Favorites"
                       : L"+  Add Current Folder to Favorites");

    if (!st.favorites.empty()) {
        HMENU hRem = CreatePopupMenu();
        for (size_t i = 0; i < st.favorites.size() && i < 64; ++i) {
            fs::path fp(st.favorites[i]);
            std::wstring name = fp.filename().wstring();
            if (name.empty()) name = fp.wstring();
            std::wstring lbl = name + L"  (" + fp.wstring() + L")";
            AppendMenuW(hRem, MF_STRING, kBaseRem + static_cast<UINT>(i), lbl.c_str());
        }
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hRem), L"Remove Favorite");
    }

    UINT cmd = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD,
                              br.left, br.bottom + 2, 0, st.hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd == kMr303Samp && !mr303SamplesDir.empty()) {
        st.currentDir = mr303SamplesDir;
        populateFileList(st);
    } else if (cmd == kAddCurr) {
        if (curFav) removeFavoriteFolder(st.favorites, st.currentDir);
        else addFavoriteFolder(st.favorites, st.currentDir);
        populateFileList(st);
    } else if (cmd >= kBaseJump && cmd < kBaseJump + st.favorites.size()) {
        fs::path target(st.favorites[cmd - kBaseJump]);
        std::error_code ec;
        if (fs::is_directory(target, ec)) {
            st.currentDir = target;
            populateFileList(st);
        }
    } else if (cmd >= kBaseRem && cmd < kBaseRem + st.favorites.size()) {
        fs::path target(st.favorites[cmd - kBaseRem]);
        removeFavoriteFolder(st.favorites, target);
        populateFileList(st);
    }
}

LRESULT CALLBACK fileListSubclassProc(HWND lb, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SampleBrowserState*>(GetWindowLongPtrW(lb, GWLP_USERDATA));
    if (st && msg == WM_RBUTTONDOWN) {
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        LRESULT res = SendMessageW(lb, LB_ITEMFROMPOINT, 0, MAKELPARAM(x, y));
        int idx = LOWORD(res);
        bool outside = (HIWORD(res) != 0);
        if (!outside && idx >= 0 && idx < static_cast<int>(st->entries.size())) {
            SendMessageW(lb, LB_SETCURSEL, idx, 0);
            st->selectedEntry = idx;
            const BrowserEntry& e = st->entries[idx];
            if (e.isDir && !e.isParentLink) {
                POINT pt{x, y};
                ClientToScreen(lb, &pt);
                HMENU hPop = CreatePopupMenu();
                bool fav = isFolderFavorite(st->favorites, e.fullPath);
                AppendMenuW(hPop, MF_STRING, 1, fav ? L"✕  Remove folder from Favorites"
                                                    : L"★  Add folder to Favorites");
                AppendMenuW(hPop, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hPop, MF_STRING, 2, L"Open Folder");
                UINT cmd = TrackPopupMenu(hPop, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD,
                                          pt.x, pt.y, 0, st->hwnd, nullptr);
                DestroyMenu(hPop);
                if (cmd == 1) {
                    if (fav) removeFavoriteFolder(st->favorites, e.fullPath);
                    else addFavoriteFolder(st->favorites, e.fullPath);
                    populateFileList(*st);
                    if (idx < static_cast<int>(st->entries.size())) {
                        SendMessageW(lb, LB_SETCURSEL, idx, 0);
                        st->selectedEntry = idx;
                    }
                } else if (cmd == 2) {
                    st->currentDir = e.fullPath;
                    populateFileList(*st);
                }
                return 0;
            }
        }
    }
    return CallWindowProcW(st ? st->origListProc : DefWindowProcW, lb, msg, wp, lp);
}

LRESULT CALLBACK sampleBrowserProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SampleBrowserState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            st = reinterpret_cast<SampleBrowserState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            st->hwnd = hwnd;
            st->favorites = loadFavoriteFolders();
            enableDarkTitleBar(hwnd);

            st->fontUi    = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->fontBold  = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->fontSmall = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->brBg    = CreateSolidBrush(kColBg);
            st->brPanel = CreateSolidBrush(kColPanel);
            st->brList  = CreateSolidBrush(kColListBg);

            auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) {
                HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontUi), TRUE);
                return c;
            };

            // Row 1: Drive picker + Up + Desktop + Music + Documents + ★ Favorites + Search Filter
            st->cbDrive = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 14, 14, 72, 220, IDC_SB_DRIVE);
            wchar_t drives[256]{};
            if (GetLogicalDriveStringsW(255, drives) > 0) {
                for (const wchar_t* p = drives; *p; p += wcslen(p) + 1) {
                    SendMessageW(st->cbDrive, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p));
                }
            }
            SendMessageW(st->cbDrive, CB_SETCURSEL, 0, 0);

            mk(L"BUTTON", L"↑ Up", BS_PUSHBUTTON, 94, 14, 58, 26, IDC_SB_UP);
            mk(L"BUTTON", L"Desktop", BS_PUSHBUTTON, 158, 14, 76, 26, IDC_SB_DESKTOP);
            mk(L"BUTTON", L"Music", BS_PUSHBUTTON, 240, 14, 68, 26, IDC_SB_MUSIC);
            mk(L"BUTTON", L"Documents", BS_PUSHBUTTON, 314, 14, 88, 26, IDC_SB_DOCS);
            st->btnFavorites = mk(L"BUTTON", L"★ Favorites ▾", BS_PUSHBUTTON, 408, 14, 114, 26, IDC_SB_FAVORITES);

            HWND lblF = mk(L"STATIC", L"Filter:", SS_RIGHT | SS_CENTERIMAGE, 534, 14, 48, 26, 0);
            SendMessageW(lblF, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontSmall), TRUE);
            st->edFilter = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                           588, 14, 218, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SB_FILTER_EDIT)),
                                           GetModuleHandleW(nullptr), nullptr);
            SendMessageW(st->edFilter, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontUi), TRUE);

            // Row 2: Full Path bar + Go button
            st->edPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                         14, 48, 726, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SB_PATH_EDIT)),
                                         GetModuleHandleW(nullptr), nullptr);
            SendMessageW(st->edPath, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontUi), TRUE);
            mk(L"BUTTON", L"Go", BS_PUSHBUTTON, 746, 48, 60, 26, IDC_SB_GO);

            // Row 3: Audio File List (subclassed for right-click "Add folder to Favorites"!)
            st->lbFiles = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                          WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                          14, 82, 792, 276, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SB_LIST)),
                                          GetModuleHandleW(nullptr), nullptr);
            SendMessageW(st->lbFiles, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontUi), TRUE);
            SetWindowLongPtrW(st->lbFiles, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            st->origListProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(st->lbFiles, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(fileListSubclassProc)));

            // Row 4: Interactive Waveform Display area (custom-painted!)
            st->rcWave = RECT{14, 368, 806, 514};

            // Row 5: Preview Controls (PLAY/STOP, Auto-Preview, Loop, Volume) + LOAD / CANCEL
            st->btnPlay = mk(L"BUTTON", L"▶  PLAY", BS_PUSHBUTTON, 14, 526, 108, 34, IDC_SB_PLAY_STOP);
            SendMessageW(st->btnPlay, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBold), TRUE);

            st->chkAuto = mk(L"BUTTON", L"Auto-Preview", BS_AUTOCHECKBOX, 134, 530, 118, 26, IDC_SB_AUTO_PREVIEW);
            SendMessageW(st->chkAuto, BM_SETCHECK, g_autoPreviewPref ? BST_CHECKED : BST_UNCHECKED, 0);

            st->chkLoop = mk(L"BUTTON", L"Loop", BS_AUTOCHECKBOX, 258, 530, 62, 26, IDC_SB_LOOP);
            SendMessageW(st->chkLoop, BM_SETCHECK, g_loopPreviewPref ? BST_CHECKED : BST_UNCHECKED, 0);

            HWND lblVol = mk(L"STATIC", L"Vol:", SS_RIGHT | SS_CENTERIMAGE, 324, 530, 32, 26, 0);
            SendMessageW(lblVol, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontSmall), TRUE);
            st->slVol = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                                        360, 528, 120, 30, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SB_VOL_SLIDER)),
                                        GetModuleHandleW(nullptr), nullptr);
            SendMessageW(st->slVol, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
            SendMessageW(st->slVol, TBM_SETPOS, TRUE, g_volPreviewPref);

            wchar_t loadLbl[64]{};
            const wchar_t bankCh = static_cast<wchar_t>(L'A' + std::clamp(st->targetBank, 0, 3));
            std::swprintf(loadLbl, 64, L"LOAD TO PAD [%lc%d]", bankCh, st->targetPad + 1);
            st->btnLoad = mk(L"BUTTON", loadLbl, BS_DEFPUSHBUTTON, 540, 526, 166, 34, IDC_SB_LOAD);
            SendMessageW(st->btnLoad, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBold), TRUE);
            mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON, 714, 526, 92, 34, IDC_SB_CANCEL);

            populateFileList(*st);
            SetFocus(st->lbFiles);
            SetTimer(hwnd, IDT_SB_TIMER, 33, nullptr); // 30 fps live playhead cursor
            return 0;
        }

        case WM_TIMER:
            if (st && wp == IDT_SB_TIMER) {
                refreshPlayButtonLabel(*st);
                InvalidateRect(hwnd, &st->rcWave, FALSE);
            }
            return 0;

        case WM_HSCROLL:
            if (st && reinterpret_cast<HWND>(lp) == st->slVol) {
                g_volPreviewPref = static_cast<int>(SendMessageW(st->slVol, TBM_GETPOS, 0, 0));
                st->machine->setAuditionGain(static_cast<float>(g_volPreviewPref) / 100.0f);
            }
            return 0;

        case WM_COMMAND: {
            if (!st) break;
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == IDC_SB_LIST) {
                if (code == LBN_SELCHANGE) {
                    int sel = static_cast<int>(SendMessageW(st->lbFiles, LB_GETCURSEL, 0, 0));
                    selectAndDecodeEntry(*st, sel, true);
                } else if (code == LBN_DBLCLK) {
                    int sel = static_cast<int>(SendMessageW(st->lbFiles, LB_GETCURSEL, 0, 0));
                    st->selectedEntry = sel;
                    acceptSelectedFile(*st);
                }
                return 0;
            }
            if (id == IDC_SB_FILTER_EDIT && code == EN_CHANGE) {
                populateFileList(*st);
                return 0;
            }
            if (id == IDC_SB_DRIVE && code == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessageW(st->cbDrive, CB_GETCURSEL, 0, 0));
                wchar_t buf[32]{};
                if (sel >= 0 && SendMessageW(st->cbDrive, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(buf)) > 0) {
                    std::error_code ec;
                    if (fs::exists(buf, ec)) {
                        st->currentDir = buf;
                        populateFileList(*st);
                    }
                }
                return 0;
            }
            if (code == BN_CLICKED) {
                switch (id) {
                    case IDC_SB_UP:
                        if (st->currentDir.has_parent_path() && st->currentDir.parent_path() != st->currentDir) {
                            st->currentDir = st->currentDir.parent_path();
                            populateFileList(*st);
                        }
                        break;
                    case IDC_SB_DESKTOP: {
                        auto p = getKnownFolderW(CSIDL_DESKTOPDIRECTORY);
                        if (!p.empty()) { st->currentDir = p; populateFileList(*st); }
                        break;
                    }
                    case IDC_SB_MUSIC: {
                        auto p = getKnownFolderW(CSIDL_MYMUSIC);
                        if (!p.empty()) { st->currentDir = p; populateFileList(*st); }
                        break;
                    }
                    case IDC_SB_DOCS: {
                        auto p = getKnownFolderW(CSIDL_PERSONAL);
                        if (!p.empty()) { st->currentDir = p; populateFileList(*st); }
                        break;
                    }
                    case IDC_SB_FAVORITES:
                        showFavoritesPopupMenu(*st);
                        break;
                    case IDC_SB_GO: {
                        wchar_t pbuf[1024]{};
                        GetWindowTextW(st->edPath, pbuf, 1024);
                        std::error_code ec;
                        fs::path np(pbuf);
                        if (fs::is_directory(np, ec)) {
                            st->currentDir = np;
                            populateFileList(*st);
                        }
                        break;
                    }
                    case IDC_SB_PLAY_STOP:
                        triggerPreviewPlayToggle(*st);
                        break;
                    case IDC_SB_AUTO_PREVIEW:
                        g_autoPreviewPref = (SendMessageW(st->chkAuto, BM_GETCHECK, 0, 0) == BST_CHECKED);
                        break;
                    case IDC_SB_LOOP:
                        g_loopPreviewPref = (SendMessageW(st->chkLoop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                        st->machine->setAuditionLoop(g_loopPreviewPref);
                        break;
                    case IDC_SB_LOAD:
                        acceptSelectedFile(*st);
                        break;
                    case IDC_SB_CANCEL:
                        st->machine->stopAudition();
                        st->done = true;
                        break;
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (!st) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&st->rcWave, pt) && !st->audioL.empty()) {
                int w = std::max<int>(1, st->rcWave.right - st->rcWave.left);
                double frac = std::clamp(static_cast<double>(pt.x - st->rcWave.left) / static_cast<double>(w), 0.0, 0.999);
                int startF = static_cast<int>(frac * static_cast<double>(st->audioL.size()));
                st->machine->setAuditionGain(static_cast<float>(g_volPreviewPref) / 100.0f);
                st->machine->startAudition(st->audioL, st->audioR, st->audioSr, g_loopPreviewPref, 0, -1);
                st->machine->seekAudition(startF);
                refreshPlayButtonLabel(*st);
                InvalidateRect(hwnd, &st->rcWave, FALSE);
            }
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            if (!st) break;
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kColText);
            SetBkColor(hdc, kColBg);
            return reinterpret_cast<LRESULT>(st->brBg);
        }
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLOREDIT: {
            if (!st) break;
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kColText);
            SetBkColor(hdc, kColListBg);
            return reinterpret_cast<LRESULT>(st->brList);
        }

        case WM_ERASEBKGND:
            if (st) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, st->brBg);
                return 1;
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (st) {
                auto ast = st->machine->getAuditionState();
                drawWaveformScope(hdc, st->rcWave, st->peaks,
                                  static_cast<int>(st->audioL.size()), st->audioSr,
                                  ast.currentFrame, ast.playing,
                                  0, static_cast<int>(st->audioL.size()), false,
                                  st->infoLeft, st->infoRight, st->fontSmall, st->fontBold);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CLOSE:
            if (st) {
                st->machine->stopAudition();
                st->done = true;
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_SB_TIMER);
            if (st) {
                if (st->fontUi) DeleteObject(st->fontUi);
                if (st->fontBold) DeleteObject(st->fontBold);
                if (st->fontSmall) DeleteObject(st->fontSmall);
                if (st->brBg) DeleteObject(st->brBg);
                if (st->brPanel) DeleteObject(st->brPanel);
                if (st->brList) DeleteObject(st->brList);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// =================================================================================================
// 2. VISUAL MARK / START-END WAVEFORM EDITOR (Surgical Sample-Accurate Chopping + Zero-Cross Snap)
// =================================================================================================
enum MarkDlgCtrlId : int {
    IDC_MK_PLAY = 301,
    IDC_MK_LOOP,
    IDC_MK_ZEROCROSS,
    IDC_MK_START_M,
    IDC_MK_START_P,
    IDC_MK_END_M,
    IDC_MK_END_P,
    IDC_MK_RESET,
    IDC_MK_APPLY,
    IDC_MK_CANCEL,
    IDT_MK_TIMER = 902
};

struct MarkWaveformState {
    HWND hwnd = nullptr;
    SP303Machine* machine = nullptr;
    int bank = 0;
    int pad = 0;
    SP303Machine::PadWaveformSnapshot snap;
    WaveformPeaks peaks;

    int startFrame = 0;
    int endFrame = 0;
    bool loopAudition = false;
    bool zeroCrossSnap = true;
    int dragMode = 0; // 0=none, 1=start, 2=end

    RECT rcWave{};
    HWND btnPlay = nullptr;
    HWND chkLoop = nullptr;
    HWND chkSnap = nullptr;
    HWND lblStats = nullptr;

    HFONT fontUi = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH brBg = nullptr;

    bool done = false;
    bool applied = false;
};

void updateMarkStatsLabel(MarkWaveformState& st) {
    const int sr = std::max(1, st.snap.sampleRate);
    double sSec = static_cast<double>(st.startFrame) / sr;
    double eSec = static_cast<double>(st.endFrame) / sr;
    double lenSec = std::max(0.0, eSec - sSec);
    float estBpm = estimateBpmFromDuration(lenSec);
    wchar_t buf[256]{};
    std::swprintf(buf, 256,
                  L"START: %.3fs (%d)   •   END: %.3fs (%d)   •   LENGTH: %.3fs   •   Est. %.0f BPM   [Left-Drag START/END handles • Right-Click sets END]",
                  sSec, st.startFrame, eSec, st.endFrame, lenSec, estBpm);
    SetWindowTextW(st.lblStats, buf);
}

void auditionMarkRegion(MarkWaveformState& st, bool fromNearEnd = false) {
    if (st.snap.left.empty()) return;
    int sr = std::max(1, st.snap.sampleRate);
    int playFrom = st.startFrame;
    if (fromNearEnd) {
        playFrom = std::max(st.startFrame, st.endFrame - static_cast<int>(0.45 * sr));
    }
    st.machine->setAuditionGain(0.90f);
    st.machine->startAudition(st.snap.left, st.snap.right, sr, st.loopAudition, st.startFrame, st.endFrame);
    st.machine->seekAudition(playFrom);
    SetWindowTextW(st.btnPlay, L"■  STOP");
}

LRESULT CALLBACK markWaveformProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<MarkWaveformState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            st = reinterpret_cast<MarkWaveformState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            st->hwnd = hwnd;
            enableDarkTitleBar(hwnd);

            st->fontUi    = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->fontBold  = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->fontSmall = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            st->brBg      = CreateSolidBrush(kColBg);

            auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) {
                HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontUi), TRUE);
                return c;
            };

            st->rcWave = RECT{16, 16, 844, 240};
            st->peaks.build(st->snap.left, st->snap.right, st->rcWave.right - st->rcWave.left);

            st->lblStats = mk(L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, 16, 248, 828, 24, 0);
            SendMessageW(st->lblStats, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontSmall), TRUE);

            st->btnPlay = mk(L"BUTTON", L"▶  PLAY MARK", BS_PUSHBUTTON, 16, 282, 118, 34, IDC_MK_PLAY);
            SendMessageW(st->btnPlay, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBold), TRUE);

            st->chkLoop = mk(L"BUTTON", L"Loop", BS_AUTOCHECKBOX, 144, 286, 56, 26, IDC_MK_LOOP);
            SendMessageW(st->chkLoop, BM_SETCHECK, st->loopAudition ? BST_CHECKED : BST_UNCHECKED, 0);

            st->chkSnap = mk(L"BUTTON", L"Zero-Cross Snap", BS_AUTOCHECKBOX, 206, 286, 126, 26, IDC_MK_ZEROCROSS);
            SendMessageW(st->chkSnap, BM_SETCHECK, BST_CHECKED, 0);

            mk(L"BUTTON", L"S -2ms", BS_PUSHBUTTON, 340, 284, 58, 30, IDC_MK_START_M);
            mk(L"BUTTON", L"S +2ms", BS_PUSHBUTTON, 402, 284, 58, 30, IDC_MK_START_P);
            mk(L"BUTTON", L"E -2ms", BS_PUSHBUTTON, 468, 284, 58, 30, IDC_MK_END_M);
            mk(L"BUTTON", L"E +2ms", BS_PUSHBUTTON, 530, 284, 58, 30, IDC_MK_END_P);

            mk(L"BUTTON", L"Clear Mark", BS_PUSHBUTTON, 600, 284, 80, 30, IDC_MK_RESET);
            HWND bApp = mk(L"BUTTON", L"APPLY MARK", BS_DEFPUSHBUTTON, 688, 282, 92, 34, IDC_MK_APPLY);
            SendMessageW(bApp, WM_SETFONT, reinterpret_cast<WPARAM>(st->fontBold), TRUE);
            mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON, 786, 282, 58, 34, IDC_MK_CANCEL);

            updateMarkStatsLabel(*st);
            SetTimer(hwnd, IDT_MK_TIMER, 33, nullptr);
            return 0;
        }

        case WM_TIMER:
            if (st && wp == IDT_MK_TIMER) {
                auto ast = st->machine->getAuditionState();
                SetWindowTextW(st->btnPlay, ast.playing ? L"■  STOP" : L"▶  PLAY MARK");
                InvalidateRect(hwnd, &st->rcWave, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            if (!st || st->snap.left.empty()) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&st->rcWave, pt)) {
                int w = std::max<int>(1, st->rcWave.right - st->rcWave.left);
                int total = static_cast<int>(st->snap.left.size());
                int sx = st->rcWave.left + static_cast<int>(std::round((static_cast<double>(st->startFrame) / total) * w));
                int ex = st->rcWave.left + static_cast<int>(std::round((static_cast<double>(st->endFrame) / total) * w));
                int dS = std::abs(pt.x - sx);
                int dE = std::abs(pt.x - ex);
                if (dS <= 16 || dS <= dE) {
                    st->dragMode = 1;
                } else {
                    st->dragMode = 2;
                }
                SetCapture(hwnd);
                // Immediately move selected handle to click X
                double frac = std::clamp(static_cast<double>(pt.x - st->rcWave.left) / w, 0.0, 1.0);
                int frame = static_cast<int>(std::round(frac * total));
                int minGap = std::max(1, st->snap.sampleRate / 50);
                if (st->dragMode == 1) {
                    st->startFrame = std::clamp(frame, 0, std::max(0, st->endFrame - minGap));
                } else {
                    st->endFrame = std::clamp(frame, std::min(total, st->startFrame + minGap), total);
                }
                updateMarkStatsLabel(*st);
                InvalidateRect(hwnd, &st->rcWave, FALSE);
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            if (!st || st->snap.left.empty()) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&st->rcWave, pt)) {
                int w = std::max<int>(1, st->rcWave.right - st->rcWave.left);
                int total = static_cast<int>(st->snap.left.size());
                int minGap = std::max(1, st->snap.sampleRate / 50);
                double frac = std::clamp(static_cast<double>(pt.x - st->rcWave.left) / w, 0.0, 1.0);
                st->endFrame = std::clamp(static_cast<int>(std::round(frac * total)), std::min(total, st->startFrame + minGap), total);
                updateMarkStatsLabel(*st);
                auditionMarkRegion(*st, true);
                InvalidateRect(hwnd, &st->rcWave, FALSE);
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!st || st->dragMode == 0 || st->snap.left.empty()) break;
            int x = GET_X_LPARAM(lp);
            int w = std::max<int>(1, st->rcWave.right - st->rcWave.left);
            int total = static_cast<int>(st->snap.left.size());
            int minGap = std::max(1, st->snap.sampleRate / 50);
            double frac = std::clamp(static_cast<double>(x - st->rcWave.left) / w, 0.0, 1.0);
            int frame = static_cast<int>(std::round(frac * total));
            if (st->dragMode == 1) {
                st->startFrame = std::clamp(frame, 0, std::max(0, st->endFrame - minGap));
            } else {
                st->endFrame = std::clamp(frame, std::min(total, st->startFrame + minGap), total);
            }
            updateMarkStatsLabel(*st);
            InvalidateRect(hwnd, &st->rcWave, FALSE);
            return 0;
        }

        case WM_LBUTTONUP:
            if (st && st->dragMode != 0) {
                int wasMode = st->dragMode;
                st->dragMode = 0;
                ReleaseCapture();
                auditionMarkRegion(*st, wasMode == 2);
            }
            return 0;

        case WM_COMMAND: {
            if (!st) break;
            const int id = LOWORD(wp);
            const int total = static_cast<int>(st->snap.left.size());
            const int minGap = std::max(1, st->snap.sampleRate / 50);
            const int nudge = std::max(1, (st->snap.sampleRate * 2) / 1000); // 2 ms
            switch (id) {
                case IDC_MK_PLAY: {
                    auto ast = st->machine->getAuditionState();
                    if (ast.playing) {
                        st->machine->stopAudition();
                        SetWindowTextW(st->btnPlay, L"▶  PLAY MARK");
                    } else {
                        auditionMarkRegion(*st, false);
                    }
                    break;
                }
                case IDC_MK_LOOP:
                    st->loopAudition = (SendMessageW(st->chkLoop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    st->machine->setAuditionLoop(st->loopAudition);
                    break;
                case IDC_MK_ZEROCROSS:
                    st->zeroCrossSnap = (SendMessageW(st->chkSnap, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    break;
                case IDC_MK_START_M:
                    st->startFrame = std::clamp(st->startFrame - nudge, 0, std::max(0, st->endFrame - minGap));
                    updateMarkStatsLabel(*st); auditionMarkRegion(*st, false); InvalidateRect(hwnd, &st->rcWave, FALSE);
                    break;
                case IDC_MK_START_P:
                    st->startFrame = std::clamp(st->startFrame + nudge, 0, std::max(0, st->endFrame - minGap));
                    updateMarkStatsLabel(*st); auditionMarkRegion(*st, false); InvalidateRect(hwnd, &st->rcWave, FALSE);
                    break;
                case IDC_MK_END_M:
                    st->endFrame = std::clamp(st->endFrame - nudge, std::min(total, st->startFrame + minGap), total);
                    updateMarkStatsLabel(*st); auditionMarkRegion(*st, true); InvalidateRect(hwnd, &st->rcWave, FALSE);
                    break;
                case IDC_MK_END_P:
                    st->endFrame = std::clamp(st->endFrame + nudge, std::min(total, st->startFrame + minGap), total);
                    updateMarkStatsLabel(*st); auditionMarkRegion(*st, true); InvalidateRect(hwnd, &st->rcWave, FALSE);
                    break;
                case IDC_MK_RESET:
                    st->startFrame = 0;
                    st->endFrame = total;
                    updateMarkStatsLabel(*st); auditionMarkRegion(*st, false); InvalidateRect(hwnd, &st->rcWave, FALSE);
                    break;
                case IDC_MK_APPLY:
                    st->machine->stopAudition();
                    st->machine->setPadStartEnd(st->bank, st->pad, st->startFrame, st->endFrame, st->zeroCrossSnap);
                    st->applied = true;
                    st->done = true;
                    break;
                case IDC_MK_CANCEL:
                    st->machine->stopAudition();
                    st->done = true;
                    break;
            }
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            if (!st) break;
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kColText);
            SetBkColor(hdc, kColBg);
            return reinterpret_cast<LRESULT>(st->brBg);
        }

        case WM_ERASEBKGND:
            if (st) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, st->brBg);
                return 1;
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (st) {
                auto ast = st->machine->getAuditionState();
                wchar_t leftLbl[64]{};
                std::swprintf(leftLbl, 64, L"PAD %lc%d  (%.1f kHz %ls)",
                              static_cast<wchar_t>(L'A' + st->bank), st->pad + 1,
                              static_cast<double>(st->snap.sampleRate) / 1000.0,
                              st->snap.isStereo ? L"Stereo" : L"Mono");
                drawWaveformScope(hdc, st->rcWave, st->peaks,
                                  static_cast<int>(st->snap.left.size()), st->snap.sampleRate,
                                  ast.currentFrame, ast.playing,
                                  st->startFrame, st->endFrame, true,
                                  leftLbl, L"Precision MARK / Start-End",
                                  st->fontSmall, st->fontBold);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CLOSE:
            if (st) {
                st->machine->stopAudition();
                st->done = true;
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_MK_TIMER);
            if (st) {
                if (st->fontUi) DeleteObject(st->fontUi);
                if (st->fontBold) DeleteObject(st->fontBold);
                if (st->fontSmall) DeleteObject(st->fontSmall);
                if (st->brBg) DeleteObject(st->brBg);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

bool openSampleBrowserDialog(HWND owner,
                             SP303Machine& machine,
                             int targetBank0to3,
                             int targetPad0to7,
                             std::string& outUtf8Path) {
    outUtf8Path.clear();
    static bool s_reg = false;
    const wchar_t* kCls = L"MrReckoSampleBrowserClass";
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = sampleBrowserProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    SampleBrowserState st{};
    st.machine = &machine;
    st.targetBank = std::clamp(targetBank0to3, 0, 3);
    st.targetPad  = std::clamp(targetPad0to7, 0, 7);

    std::error_code ec;
    if (!g_lastBrowseDir.empty() && fs::is_directory(g_lastBrowseDir, ec)) {
        st.currentDir = g_lastBrowseDir;
    } else {
        auto music = getKnownFolderW(CSIDL_MYMUSIC);
        auto desk  = getKnownFolderW(CSIDL_DESKTOPDIRECTORY);
        if (!music.empty() && fs::is_directory(music, ec)) st.currentDir = music;
        else if (!desk.empty() && fs::is_directory(desk, ec)) st.currentDir = desk;
        else st.currentDir = fs::current_path(ec);
    }

    const int cw = 820, ch = 576;
    RECT wr{0, 0, cw, ch};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&wr, style, FALSE);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (owner) {
        RECT orc{};
        GetWindowRect(owner, &orc);
        x = orc.left + ((orc.right - orc.left) - ww) / 2;
        y = orc.top  + ((orc.bottom - orc.top) - wh) / 2;
    }

    wchar_t title[128]{};
    std::swprintf(title, 128, L"RECKO — Mr. Recko MR303 — Sample Browser & Waveform Preview (Pad %lc%d)",
                  static_cast<wchar_t>(L'A' + st.targetBank), st.targetPad + 1);

    if (owner) EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kCls, title, style, x, y, ww, wh,
                               owner, nullptr, GetModuleHandleW(nullptr), &st);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            HWND focus = GetFocus();
            bool inTextEdit = (focus == st.edPath || focus == st.edFilter);
            if (msg.wParam == VK_ESCAPE) {
                machine.stopAudition();
                st.done = true;
                continue;
            }
            if (msg.wParam == VK_SPACE && !inTextEdit) {
                triggerPreviewPlayToggle(st);
                continue;
            }
            if (msg.wParam == VK_RETURN) {
                if (focus == st.edPath) {
                    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_SB_GO, BN_CLICKED), 0);
                } else {
                    acceptSelectedFile(st);
                }
                continue;
            }
            if (msg.wParam == VK_BACK && !inTextEdit) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_SB_UP, BN_CLICKED), 0);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    machine.stopAudition();
    DestroyWindow(dlg);
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }

    if (st.accepted && !st.chosenUtf8Path.empty()) {
        outUtf8Path = st.chosenUtf8Path;
        return true;
    }
    return false;
}

bool openPadMarkWaveformDialog(HWND owner,
                               SP303Machine& machine,
                               int bank0to3,
                               int pad0to7) {
    auto snap = machine.getPadWaveformSnapshot(bank0to3, pad0to7);
    if (!snap.hasData || snap.left.empty()) return false;

    static bool s_reg = false;
    const wchar_t* kCls = L"MrReckoMarkWaveformClass";
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = markWaveformProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    MarkWaveformState st{};
    st.machine = &machine;
    st.bank = std::clamp(bank0to3, 0, 3);
    st.pad  = std::clamp(pad0to7, 0, 7);
    st.snap = std::move(snap);
    st.startFrame = st.snap.startFrame;
    st.endFrame   = st.snap.endFrame;
    st.loopAudition = st.snap.loopMode;

    const int cw = 860, ch = 334;
    RECT wr{0, 0, cw, ch};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&wr, style, FALSE);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (owner) {
        RECT orc{};
        GetWindowRect(owner, &orc);
        x = orc.left + ((orc.right - orc.left) - ww) / 2;
        y = orc.top  + ((orc.bottom - orc.top) - wh) / 2;
    }

    wchar_t title[128]{};
    std::swprintf(title, 128, L"RECKO — Mr. Recko MR303 — Precision MARK / Start-End Editor (Pad %lc%d)",
                  static_cast<wchar_t>(L'A' + st.bank), st.pad + 1);

    if (owner) EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kCls, title, style, x, y, ww, wh,
                               owner, nullptr, GetModuleHandleW(nullptr), &st);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_ESCAPE) {
                machine.stopAudition();
                st.done = true;
                continue;
            }
            if (msg.wParam == VK_SPACE) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_MK_PLAY, BN_CLICKED), 0);
                continue;
            }
            if (msg.wParam == VK_RETURN) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_MK_APPLY, BN_CLICKED), 0);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    machine.stopAudition();
    DestroyWindow(dlg);
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    return st.applied;
}

} // namespace mr303::platform

#endif // _WIN32
