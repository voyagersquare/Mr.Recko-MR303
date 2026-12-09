#ifdef _WIN32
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
#include <shlobj.h>
#include <shobjidl.h>

#include "platform/song_arranger_window.h"
#include "platform/resource.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

namespace mr303::platform {

namespace {

std::string w2u(const std::wstring& ws) {
    if (ws.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(sz > 0 ? sz - 1 : 0, '\0');
    if (sz > 1) WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, out.data(), sz, nullptr, nullptr);
    return out;
}

std::wstring u2w(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), sz);
    return out;
}

// SP-303 Hardware Color Palette (matches Screenshot_(394).png 1:1!)
constexpr COLORREF COL_ABS_OUTER   = RGB(26, 27, 29);
constexpr COLORREF COL_ALU_FACE    = RGB(184, 180, 168);
constexpr COLORREF COL_ALU_STRIPE  = RGB(176, 172, 160);
constexpr COLORREF COL_HEADER_BAR  = RGB(242, 244, 242);
constexpr COLORREF COL_BLACK_DECK  = RGB(19, 20, 22);
constexpr COLORREF COL_WELL_DARK   = RGB(15, 16, 18);
constexpr COLORREF COL_BOSS_RED    = RGB(164, 22, 44);
constexpr COLORREF COL_PAD_OLIVE   = RGB(142, 124, 72);
constexpr COLORREF COL_PAD_HILITE  = RGB(168, 148, 88);
constexpr COLORREF COL_PAD_HOVER   = RGB(162, 142, 84);
constexpr COLORREF COL_PAD_LIT     = RGB(250, 102, 48);
constexpr COLORREF COL_PAD_LIT_HI  = RGB(255, 144, 86);
constexpr COLORREF COL_STEP_EMPTY  = RGB(34, 36, 40);
constexpr COLORREF COL_STEP_HOV    = RGB(52, 56, 62);
constexpr COLORREF COL_LED_BG      = RGB(18, 7, 7);
constexpr COLORREF COL_LED_RED     = RGB(246, 44, 34);
constexpr COLORREF COL_INK_DARK    = RGB(20, 20, 22);
constexpr COLORREF COL_INK_LIGHT   = RGB(232, 232, 226);

constexpr int kWinW = 892;
constexpr int kWinH = 740;
constexpr int kCols = 16;
constexpr int kRows = 16; // 16 x 16 = 256 steps!

enum class ActionBtn : int {
    None = -1,
    PlayStop = 0,
    Loop = 1,
    ExportWav = 2,
    ExportMp3 = 3,
    ClearAll = 4
};

struct ArrangerCtx {
    HWND hwnd = nullptr;
    mr303::SP303Machine* machine = nullptr;
    std::function<void()> onStateChanged;

    HFONT fontTitle = nullptr;
    HFONT fontSub   = nullptr;
    HFONT fontLed   = nullptr;
    HFONT fontBtn   = nullptr;
    HFONT fontPat   = nullptr;
    HFONT fontStep  = nullptr;
    HFONT fontTiny  = nullptr;

    int selectedPattern = 0; // 0..31 => P1..P32
    int hoverStep = -1;
    int hoverPattern = -1;
    ActionBtn hoverBtn = ActionBtn::None;
    ActionBtn pressBtn = ActionBtn::None;

    bool leftPainting = false;
    bool rightErasing = false;
    std::wstring statusText = L"Left-Click/Drag: Place Pattern (P1–P32)   |   Right-Click/Drag: Delete Step   |   Wheel: Cycle P1–P32   |   Space: Play / Stop";

    // Layout rects
    RECT rcPlayStop{};
    RECT rcLoop{};
    RECT rcExportWav{};
    RECT rcExportMp3{};
    RECT rcClear{};
    RECT rcLedBox{};
    RECT rcPatBtns[32]{};
    RECT rcStepCells[256]{};
};

ArrangerCtx* g_arranger = nullptr;

bool ptIn(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

void computeLayout(ArrangerCtx& ctx) {
    // Upper black polycarbonate control deck: y = 50..136
    ctx.rcLedBox    = { 34, 62, 294, 124 };
    ctx.rcPlayStop  = { 310, 68, 424, 118 };
    ctx.rcLoop      = { 436, 68, 506, 118 };
    ctx.rcExportWav = { 520, 68, 632, 118 };
    ctx.rcExportMp3 = { 644, 68, 756, 118 };
    ctx.rcClear     = { 768, 68, 858, 118 };

    // Pattern selector P1..P32 (2 rows of 16): y = 160..226
    const int patStartX = 34;
    const int patW = 48;
    const int patH = 26;
    const int patGapX = 4;
    const int patGapY = 6;
    for (int i = 0; i < 32; ++i) {
        int row = i / 16;
        int col = i % 16;
        int bankGap = (col >= 8) ? 8 : 0; // clean divider between Bank A/B and C/D!
        int x = patStartX + col * (patW + patGapX) + bankGap;
        int y = 162 + row * (patH + patGapY);
        ctx.rcPatBtns[i] = { x, y, x + patW, y + patH };
    }

    // 256-step Song Grid (16 x 16): y = 256..700
    const int gridX = 34;
    const int gridY = 258;
    const int cellW = 48;
    const int cellH = 24;
    const int gapX = 4;
    const int gapY = 3;
    for (int r = 0; r < kRows; ++r) {
        for (int c = 0; c < kCols; ++c) {
            int idx = r * kCols + c;
            int groupGap = (c / 4) * 3; // subtle 4-step beat grouping
            int x = gridX + c * (cellW + gapX) + groupGap;
            int y = gridY + r * (cellH + gapY);
            ctx.rcStepCells[idx] = { x, y, x + cellW, y + cellH };
        }
    }
}

void drawRoundRectFill(HDC hdc, const RECT& r, COLORREF fill, COLORREF border, int rad = 5, int penW = 1) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, penW, border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldP = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldP);
    DeleteObject(br);
    DeleteObject(pen);
}

void drawSp303Button(HDC hdc, HFONT font, const RECT& r, const wchar_t* text,
                     bool lit, bool hovered, bool pressed, bool redFrame = false) {
    // Dark recessed bezel well (just like SP-303 rubber buttons!)
    RECT well{ r.left - 3, r.top - 3, r.right + 3, r.bottom + 3 };
    drawRoundRectFill(hdc, well, redFrame ? COL_BOSS_RED : COL_WELL_DARK,
                      redFrame ? COL_BOSS_RED : COL_WELL_DARK, 7, 1);
    if (redFrame) {
        RECT innerWell{ r.left - 1, r.top - 1, r.right + 1, r.bottom + 1 };
        drawRoundRectFill(hdc, innerWell, COL_WELL_DARK, COL_WELL_DARK, 5, 1);
    }

    COLORREF fill = lit ? COL_PAD_LIT : (hovered ? COL_PAD_HOVER : COL_PAD_OLIVE);
    COLORREF hi   = lit ? COL_PAD_LIT_HI : COL_PAD_HILITE;
    RECT cap = r;
    if (pressed) OffsetRect(&cap, 0, 1);

    drawRoundRectFill(hdc, cap, fill, RGB(32, 28, 20), 5, 1);

    // Subtle top bevel sheen
    HPEN hiPen = CreatePen(PS_SOLID, 1, hi);
    HGDIOBJ oldP = SelectObject(hdc, hiPen);
    MoveToEx(hdc, cap.left + 4, cap.top + 2, nullptr);
    LineTo(hdc, cap.right - 4, cap.top + 2);
    SelectObject(hdc, oldP);
    DeleteObject(hiPen);

    HGDIOBJ oldF = SelectObject(hdc, font);
    SetTextColor(hdc, COL_INK_DARK);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, text, -1, &cap, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

std::string saveSongDialog(HWND hwnd, bool isMp3) {
    std::wstring initDirW;
    wchar_t docsBuf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docsBuf)) && docsBuf[0]) {
        std::filesystem::path expDir = std::filesystem::path(docsBuf) / L"Mr. Recko MR303" / L"Exports";
        std::error_code ec;
        std::filesystem::create_directories(expDir, ec);
        initDirW = expDir.wstring();
    }

    IFileSaveDialog* pfd = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileSaveDialog, reinterpret_cast<void**>(&pfd))) && pfd) {
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts))) {
            pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_OVERWRITEPROMPT);
        }
        if (isMp3) {
            static const COMDLG_FILTERSPEC kMp3[] = { { L"MP3 Audio (320 kbps Stereo) (*.mp3)", L"*.mp3" } };
            pfd->SetFileTypes(1, kMp3);
            pfd->SetDefaultExtension(L"mp3");
            pfd->SetFileName(L"MR303_Song.mp3");
            pfd->SetTitle(L"Export 256-Step Song as MP3");
        } else {
            static const COMDLG_FILTERSPEC kWav[] = { { L"WAVE Audio (16-bit 44.1 kHz Stereo) (*.wav)", L"*.wav" } };
            pfd->SetFileTypes(1, kWav);
            pfd->SetDefaultExtension(L"wav");
            pfd->SetFileName(L"MR303_Song.wav");
            pfd->SetTitle(L"Export 256-Step Song as WAV");
        }
        if (!initDirW.empty()) {
            IShellItem* psiFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initDirW.c_str(), nullptr, IID_IShellItem, reinterpret_cast<void**>(&psiFolder))) && psiFolder) {
                pfd->SetFolder(psiFolder);
                pfd->SetDefaultFolder(psiFolder);
                psiFolder->Release();
            }
        }
        std::string res;
        if (SUCCEEDED(pfd->Show(hwnd))) {
            IShellItem* psiRes = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psiRes)) && psiRes) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(psiRes->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    res = w2u(pszPath);
                    CoTaskMemFree(pszPath);
                }
                psiRes->Release();
            }
        }
        pfd->Release();
        return res;
    }
    return {};
}

void paintArranger(ArrangerCtx& ctx, HDC hdc) {
    RECT client{};
    GetClientRect(ctx.hwnd, &client);
    const int w = std::max<int>(1, client.right - client.left);
    const int h = std::max<int>(1, client.bottom - client.top);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    auto snap = ctx.machine ? ctx.machine->getSongSnapshot() : mr303::SP303Machine::SongSnapshot{};

    // 1. Outer deep charcoal-black ABS chassis frame
    HBRUSH absBr = CreateSolidBrush(COL_ABS_OUTER);
    FillRect(mem, &client, absBr);
    DeleteObject(absBr);

    // 2. Brushed aluminum faceplate (inset like real SP-303!)
    RECT plate{ 14, 10, w - 14, h - 26 };
    drawRoundRectFill(mem, plate, COL_ALU_FACE, RGB(12, 12, 14), 8, 2);
    // Subtle horizontal brushed-aluminum hairline grain
    HPEN brushPen = CreatePen(PS_SOLID, 1, COL_ALU_STRIPE);
    HGDIOBJ oldPen = SelectObject(mem, brushPen);
    for (int y = plate.top + 40; y < plate.bottom - 2; y += 3) {
        MoveToEx(mem, plate.left + 2, y, nullptr);
        LineTo(mem, plate.right - 2, y);
    }
    SelectObject(mem, oldPen);
    DeleteObject(brushPen);

    // 3. Top bright silver-white SP-303 header strip
    RECT hdr{ plate.left + 2, plate.top + 2, plate.right - 2, plate.top + 38 };
    HBRUSH hdrBr = CreateSolidBrush(COL_HEADER_BAR);
    FillRect(mem, &hdr, hdrBr);
    DeleteObject(hdrBr);

    SetBkMode(mem, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(mem, ctx.fontTitle);
    SetTextColor(mem, COL_INK_DARK);
    RECT hdrL{ hdr.left + 16, hdr.top, hdr.left + 480, hdr.bottom };
    DrawTextW(mem, L"RECKO  •  Mr. Recko MR303  —  SONG ARRANGER", -1, &hdrL, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Red BOSS badge on right side of header
    RECT badge{ hdr.right - 210, hdr.top + 6, hdr.right - 16, hdr.bottom - 6 };
    drawRoundRectFill(mem, badge, COL_BOSS_RED, COL_BOSS_RED, 6, 1);
    SelectObject(mem, ctx.fontSub);
    SetTextColor(mem, COL_INK_LIGHT);
    DrawTextW(mem, L"256-STEP SEQUENCER", -1, &badge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // 4. Upper Satin Black Polycarbonate Control Panel
    RECT deck{ 22, 50, w - 22, 134 };
    drawRoundRectFill(mem, deck, COL_BLACK_DECK, RGB(34, 36, 40), 6, 1);

    // Subtle white hairline rule at bottom of black deck
    HPEN wRule = CreatePen(PS_SOLID, 1, RGB(180, 180, 174));
    SelectObject(mem, wRule);
    MoveToEx(mem, deck.left + 10, deck.bottom - 5, nullptr);
    LineTo(mem, deck.right - 10, deck.bottom - 5);
    SelectObject(mem, oldPen);
    DeleteObject(wRule);

    // Red 7-Segment LED Readout Window
    drawRoundRectFill(mem, ctx.rcLedBox, COL_LED_BG, RGB(42, 44, 48), 4, 1);
    SelectObject(mem, ctx.fontTiny);
    SetTextColor(mem, RGB(180, 180, 174));
    RECT ledCap{ ctx.rcLedBox.left + 6, ctx.rcLedBox.top + 3, ctx.rcLedBox.right - 6, ctx.rcLedBox.top + 17 };
    DrawTextW(mem, L"STEP      PAT     BPM      TIME", -1, &ledCap, DT_LEFT | DT_TOP | DT_SINGLELINE);

    int dispStep = snap.playing ? (snap.currentStep + 1) : (ctx.hoverStep >= 0 ? ctx.hoverStep + 1 : 0);
    int dispPatIdx = -1;
    if (snap.playing && snap.currentStep >= 0 && snap.currentStep < 256) {
        dispPatIdx = snap.steps[snap.currentStep];
    } else if (ctx.hoverStep >= 0 && ctx.hoverStep < 256) {
        dispPatIdx = snap.steps[ctx.hoverStep];
    } else {
        dispPatIdx = ctx.selectedPattern;
    }
    int totalSec = static_cast<int>(std::round(snap.totalDurationSec));
    wchar_t ledBuf[64];
    if (dispStep > 0 && dispPatIdx >= 0) {
        swprintf(ledBuf, 64, L"%03d   P%-2d   %3d   %02d:%02d",
                 dispStep, dispPatIdx + 1, static_cast<int>(std::round(snap.bpm)),
                 totalSec / 60, totalSec % 60);
    } else if (dispStep > 0) {
        swprintf(ledBuf, 64, L"%03d   ---   %3d   %02d:%02d",
                 dispStep, static_cast<int>(std::round(snap.bpm)),
                 totalSec / 60, totalSec % 60);
    } else {
        swprintf(ledBuf, 64, L"---   P%-2d   %3d   %02d:%02d",
                 ctx.selectedPattern + 1, static_cast<int>(std::round(snap.bpm)),
                 totalSec / 60, totalSec % 60);
    }
    SelectObject(mem, ctx.fontLed);
    SetTextColor(mem, COL_LED_RED);
    RECT ledVal{ ctx.rcLedBox.left + 8, ctx.rcLedBox.top + 19, ctx.rcLedBox.right - 8, ctx.rcLedBox.bottom - 4 };
    DrawTextW(mem, ledBuf, -1, &ledVal, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Transport & Export Buttons on Upper Black Deck
    drawSp303Button(mem, ctx.fontBtn, ctx.rcPlayStop,
                    snap.playing ? L"■  STOP" : L"▶  PLAY",
                    snap.playing, ctx.hoverBtn == ActionBtn::PlayStop, ctx.pressBtn == ActionBtn::PlayStop, true);
    drawSp303Button(mem, ctx.fontBtn, ctx.rcLoop, L"LOOP",
                    snap.loop, ctx.hoverBtn == ActionBtn::Loop, ctx.pressBtn == ActionBtn::Loop, false);
    drawSp303Button(mem, ctx.fontBtn, ctx.rcExportWav, L"EXPORT WAV",
                    false, ctx.hoverBtn == ActionBtn::ExportWav, ctx.pressBtn == ActionBtn::ExportWav, false);
    drawSp303Button(mem, ctx.fontBtn, ctx.rcExportMp3, L"EXPORT MP3",
                    false, ctx.hoverBtn == ActionBtn::ExportMp3, ctx.pressBtn == ActionBtn::ExportMp3, false);
    drawSp303Button(mem, ctx.fontBtn, ctx.rcClear, L"CLEAR",
                    false, ctx.hoverBtn == ActionBtn::ClearAll, ctx.pressBtn == ActionBtn::ClearAll, true);

    // 5. Pattern Palette Section (P1..P32)
    RECT patHeader{ 26, 140, w - 26, 158 };
    SelectObject(mem, ctx.fontSub);
    SetTextColor(mem, COL_BOSS_RED);
    DrawTextW(mem, L"PATTERN PALETTE  (BANK A: P1–P8  |  BANK B: P9–P16  |  BANK C: P17–P24  |  BANK D: P25–P32)",
              -1, &patHeader, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT patBox{ 26, 157, w - 26, 226 };
    drawRoundRectFill(mem, patBox, RGB(26, 27, 30), RGB(40, 42, 46), 6, 1);

    for (int i = 0; i < 32; ++i) {
        const RECT& pr = ctx.rcPatBtns[i];
        bool isSel = (ctx.selectedPattern == i);
        bool isHov = (ctx.hoverPattern == i);
        bool hasData = snap.patternHasData[i];

        COLORREF bg = isSel ? COL_PAD_LIT : (isHov ? COL_PAD_HOVER : (hasData ? COL_PAD_OLIVE : RGB(78, 72, 54)));
        drawRoundRectFill(mem, pr, bg, COL_WELL_DARK, 4, 1);

        wchar_t lbl[12];
        swprintf(lbl, 12, L"P%d", i + 1);
        SelectObject(mem, ctx.fontPat);
        SetTextColor(mem, isSel || hasData ? COL_INK_DARK : RGB(28, 28, 30));
        RECT tr = pr;
        DrawTextW(mem, lbl, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        // Glowing crimson LED indicator dot if this pattern contains recorded music!
        if (hasData) {
            HBRUSH dotBr = CreateSolidBrush(isSel ? RGB(255, 240, 190) : RGB(228, 36, 36));
            HPEN dotPen = CreatePen(PS_SOLID, 1, RGB(60, 12, 12));
            HGDIOBJ ob = SelectObject(mem, dotBr);
            HGDIOBJ op = SelectObject(mem, dotPen);
            Ellipse(mem, pr.right - 8, pr.top + 3, pr.right - 3, pr.top + 8);
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(dotBr);
            DeleteObject(dotPen);
        }
    }

    // 6. 256-Step Song Grid Header
    RECT gridHdr{ 26, 234, w - 26, 253 };
    SelectObject(mem, ctx.fontSub);
    SetTextColor(mem, COL_INK_DARK);
    wchar_t gridTitle[128];
    swprintf(gridTitle, 128, L"SONG ARRANGEMENT  (256 STEPS  —  %d FILLED)", snap.filledSteps);
    DrawTextW(mem, gridTitle, -1, &gridHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Red accent bar right of title
    HPEN redPen = CreatePen(PS_SOLID, 2, COL_BOSS_RED);
    SelectObject(mem, redPen);
    MoveToEx(mem, 355, 243, nullptr);
    LineTo(mem, w - 28, 243);
    SelectObject(mem, oldPen);
    DeleteObject(redPen);

    // Dark recessed grid container
    RECT gridBox{ 26, 252, w - 26, 694 };
    drawRoundRectFill(mem, gridBox, COL_WELL_DARK, RGB(46, 48, 52), 6, 1);

    // Draw all 256 step pads!
    for (int i = 0; i < 256; ++i) {
        const RECT& sr = ctx.rcStepCells[i];
        int p = snap.steps[i];
        bool isPlaying = (snap.playing && snap.currentStep == i);
        bool isHov = (ctx.hoverStep == i);

        COLORREF bg;
        COLORREF bdr;
        if (isPlaying) {
            bg = COL_PAD_LIT;
            bdr = COL_PAD_LIT_HI;
        } else if (p >= 0) {
            bg = isHov ? COL_PAD_HOVER : COL_PAD_OLIVE;
            bdr = RGB(40, 36, 26);
        } else {
            bg = isHov ? COL_STEP_HOV : COL_STEP_EMPTY;
            bdr = RGB(46, 50, 56);
        }
        drawRoundRectFill(mem, sr, bg, bdr, 4, 1);

        // Step index (1..256) in top-left corner
        wchar_t numBuf[8];
        swprintf(numBuf, 8, L"%d", i + 1);
        SelectObject(mem, ctx.fontTiny);
        SetTextColor(mem, (p >= 0 || isPlaying) ? RGB(44, 38, 24) : RGB(104, 112, 122));
        RECT nr{ sr.left + 2, sr.top + 1, sr.right - 2, sr.top + 11 };
        DrawTextW(mem, numBuf, -1, &nr, DT_LEFT | DT_TOP | DT_SINGLELINE);

        // Pattern label ("P1", "P2", ..., "P32") bold in center when step is filled!
        if (p >= 0) {
            wchar_t pBuf[8];
            swprintf(pBuf, 8, L"P%d", p + 1);
            SelectObject(mem, ctx.fontStep);
            SetTextColor(mem, COL_INK_DARK);
            RECT pr{ sr.left + 6, sr.top + 5, sr.right - 2, sr.bottom - 1 };
            DrawTextW(mem, pBuf, -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // 7. Bottom status bar on outer ABS bezel
    SelectObject(mem, ctx.fontTiny);
    SetTextColor(mem, RGB(188, 194, 202));
    RECT stRc{ 18, h - 22, w - 18, h - 4 };
    DrawTextW(mem, ctx.statusText.c_str(), -1, &stRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(mem, oldF);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

int hitTestStep(const ArrangerCtx& ctx, int mx, int my) {
    for (int i = 0; i < 256; ++i) {
        if (ptIn(ctx.rcStepCells[i], mx, my)) return i;
    }
    return -1;
}

int hitTestPattern(const ArrangerCtx& ctx, int mx, int my) {
    for (int i = 0; i < 32; ++i) {
        if (ptIn(ctx.rcPatBtns[i], mx, my)) return i;
    }
    return -1;
}

ActionBtn hitTestAction(const ArrangerCtx& ctx, int mx, int my) {
    if (ptIn(ctx.rcPlayStop, mx, my))  return ActionBtn::PlayStop;
    if (ptIn(ctx.rcLoop, mx, my))      return ActionBtn::Loop;
    if (ptIn(ctx.rcExportWav, mx, my)) return ActionBtn::ExportWav;
    if (ptIn(ctx.rcExportMp3, mx, my)) return ActionBtn::ExportMp3;
    if (ptIn(ctx.rcClear, mx, my))     return ActionBtn::ClearAll;
    return ActionBtn::None;
}

LRESULT CALLBACK arrangerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = g_arranger;
    if (!ctx) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            paintArranger(*ctx, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            int hs = hitTestStep(*ctx, mx, my);
            int hp = hitTestPattern(*ctx, mx, my);
            ActionBtn hb = hitTestAction(*ctx, mx, my);

            if (ctx->leftPainting && hs >= 0 && ctx->machine) {
                ctx->machine->setSongStep(hs, ctx->selectedPattern);
            } else if (ctx->rightErasing && hs >= 0 && ctx->machine) {
                ctx->machine->setSongStep(hs, -1);
            }

            if (hs != ctx->hoverStep || hp != ctx->hoverPattern || hb != ctx->hoverBtn ||
                ctx->leftPainting || ctx->rightErasing) {
                ctx->hoverStep = hs;
                ctx->hoverPattern = hp;
                ctx->hoverBtn = hb;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));

            ActionBtn ab = hitTestAction(*ctx, mx, my);
            if (ab != ActionBtn::None) {
                ctx->pressBtn = ab;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            int hp = hitTestPattern(*ctx, mx, my);
            if (hp >= 0) {
                ctx->selectedPattern = hp;
                wchar_t buf[96];
                swprintf(buf, 96, L"Selected pattern P%d — Left-click any step (1–256) to place, Right-click step to delete.", hp + 1);
                ctx->statusText = buf;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            int hs = hitTestStep(*ctx, mx, my);
            if (hs >= 0 && ctx->machine) {
                ctx->leftPainting = true;
                ctx->machine->setSongStep(hs, ctx->selectedPattern);
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (ctx->leftPainting) {
                ctx->leftPainting = false;
                ReleaseCapture();
                if (ctx->onStateChanged) ctx->onStateChanged();
            }
            if (ctx->pressBtn != ActionBtn::None) {
                ActionBtn b = ctx->pressBtn;
                ctx->pressBtn = ActionBtn::None;
                ReleaseCapture();
                int mx = static_cast<short>(LOWORD(lParam));
                int my = static_cast<short>(HIWORD(lParam));

                if (ctx->machine && hitTestAction(*ctx, mx, my) == b) {
                    if (b == ActionBtn::PlayStop) {
                        auto snap = ctx->machine->getSongSnapshot();
                        if (!snap.playing && snap.filledSteps == 0) {
                            ctx->statusText = L"Song is empty! Left-click steps (1–256) to place P1, P2, ... first.";
                        } else {
                            ctx->machine->toggleSongPlayStop();
                            ctx->statusText = ctx->machine->getSongSnapshot().playing
                                ? L"Playing 256-Step Song Arrangement... (Click STOP or press Space to stop)"
                                : L"Song playback stopped.";
                        }
                    } else if (b == ActionBtn::Loop) {
                        auto snap = ctx->machine->getSongSnapshot();
                        ctx->machine->setSongLoop(!snap.loop);
                        if (ctx->onStateChanged) ctx->onStateChanged();
                    } else if (b == ActionBtn::ExportWav || b == ActionBtn::ExportMp3) {
                        bool isMp3 = (b == ActionBtn::ExportMp3);
                        std::string path = saveSongDialog(hwnd, isMp3);
                        if (!path.empty()) {
                            HCURSOR oldCur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
                            ctx->statusText = isMp3 ? L"Rendering & encoding 320 kbps MP3..." : L"Rendering 44.1 kHz 16-bit WAV...";
                            InvalidateRect(hwnd, nullptr, FALSE);
                            UpdateWindow(hwnd);

                            std::string err;
                            bool ok = isMp3 ? ctx->machine->exportSongToMp3(path, 320, err)
                                            : ctx->machine->exportSongToWav(path, err);
                            SetCursor(oldCur);

                            if (ok) {
                                ctx->statusText = (isMp3 ? L"Exported MP3: " : L"Exported WAV: ") + u2w(path);
                                MessageBoxW(hwnd, ctx->statusText.c_str(), L"Mr.Recko MR-303 — Song Export", MB_OK | MB_ICONINFORMATION);
                            } else {
                                ctx->statusText = L"Export failed: " + u2w(err);
                                MessageBoxW(hwnd, u2w(err).c_str(), L"Mr.Recko MR-303 — Song Export Error", MB_OK | MB_ICONWARNING);
                            }
                        }
                    } else if (b == ActionBtn::ClearAll) {
                        if (MessageBoxW(hwnd, L"Clear all 256 steps in Song Arranger?",
                                        L"Mr.Recko MR-303 — Song Arranger", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                            ctx->machine->clearSongSteps();
                            ctx->statusText = L"All 256 song steps cleared.";
                            if (ctx->onStateChanged) ctx->onStateChanged();
                        }
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            SetFocus(hwnd);
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));
            int hs = hitTestStep(*ctx, mx, my);
            if (hs >= 0 && ctx->machine) {
                // Right-click on any step deletes/clears it immediately!
                ctx->rightErasing = true;
                ctx->machine->setSongStep(hs, -1);
                SetCapture(hwnd);
                wchar_t buf[64];
                swprintf(buf, 64, L"Deleted step %d.", hs + 1);
                ctx->statusText = buf;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (ctx->rightErasing) {
                ctx->rightErasing = false;
                ReleaseCapture();
                if (ctx->onStateChanged) ctx->onStateChanged();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd, &pt);
            int hs = hitTestStep(*ctx, pt.x, pt.y);
            if (hs >= 0 && ctx->machine) {
                auto snap = ctx->machine->getSongSnapshot();
                int cur = snap.steps[hs];
                if (cur < 0) cur = ctx->selectedPattern;
                else cur = (cur + (delta > 0 ? 1 : 31)) % 32;
                ctx->machine->setSongStep(hs, cur);
                ctx->selectedPattern = cur;
                if (ctx->onStateChanged) ctx->onStateChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (wParam == VK_SPACE && ctx->machine) {
                ctx->machine->toggleSongPlayStop();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            return 0;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY: {
            KillTimer(hwnd, 1);
            if (ctx->fontTitle) DeleteObject(ctx->fontTitle);
            if (ctx->fontSub)   DeleteObject(ctx->fontSub);
            if (ctx->fontLed)   DeleteObject(ctx->fontLed);
            if (ctx->fontBtn)   DeleteObject(ctx->fontBtn);
            if (ctx->fontPat)   DeleteObject(ctx->fontPat);
            if (ctx->fontStep)  DeleteObject(ctx->fontStep);
            if (ctx->fontTiny)  DeleteObject(ctx->fontTiny);
            delete ctx;
            g_arranger = nullptr;
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void openSongArrangerWindow(void* parentHwnd, mr303::SP303Machine* machine,
                            std::function<void()> onStateChanged) {
    if (!machine) return;
    if (g_arranger && g_arranger->hwnd && IsWindow(g_arranger->hwnd)) {
        ShowWindow(g_arranger->hwnd, SW_RESTORE);
        SetForegroundWindow(g_arranger->hwnd);
        return;
    }

    HWND parent = static_cast<HWND>(parentHwnd);
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    static bool classReg = false;
    const wchar_t* kCls = L"MrReckoSongArrangerWindow";
    if (!classReg) {
        HICON hIco = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        HICON hIcoSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 16, 16, LR_SHARED));
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = arrangerWndProc;
        wc.hInstance = hInst;
        wc.hIcon = hIco;
        wc.hIconSm = hIcoSm ? hIcoSm : hIco;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        classReg = true;
    }

    auto* ctx = new ArrangerCtx();
    ctx->machine = machine;
    ctx->onStateChanged = std::move(onStateChanged);
    computeLayout(*ctx);

    ctx->fontTitle = CreateFontW(-19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx->fontSub   = CreateFontW(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx->fontLed   = CreateFontW(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    ctx->fontBtn   = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx->fontPat   = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx->fontStep  = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx->fontTiny  = CreateFontW(-10, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    g_arranger = ctx;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{0, 0, kWinW, kWinH};
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;

    int posX = CW_USEDEFAULT, posY = CW_USEDEFAULT;
    if (parent) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        posX = pr.left + 40;
        posY = pr.top + 30;
    }

    HWND hwnd = CreateWindowExW(
        0, kCls, L"RECKO — Mr. Recko MR303  •  Song Arranger (256 Steps)",
        style, posX, posY, winW, winH,
        parent, nullptr, hInst, nullptr);
    ctx->hwnd = hwnd;

    if (hwnd) {
        BOOL darkMode = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
        SetTimer(hwnd, 1, 33, nullptr);
    } else {
        delete ctx;
        g_arranger = nullptr;
    }
}

void closeSongArrangerWindow() {
    if (g_arranger && g_arranger->hwnd && IsWindow(g_arranger->hwnd)) {
        DestroyWindow(g_arranger->hwnd);
    }
}

} // namespace mr303::platform
#endif
