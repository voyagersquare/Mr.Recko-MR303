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
#include <dwmapi.h>

#include "platform/settings_dialog.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace mr303::platform {

namespace {

std::wstring u2w(const std::string& s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(sz > 0 ? sz - 1 : 0, L'\0');
    if (sz > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), sz);
    return out;
}

// Exact dark color palette sampled from Screenshot_(393).png
constexpr COLORREF COL_BG          = RGB(37, 41, 46);
constexpr COLORREF COL_FIELD_BG    = RGB(28, 32, 36);
constexpr COLORREF COL_POPUP_BG    = RGB(24, 27, 31);
constexpr COLORREF COL_BTN_BG      = RGB(42, 47, 53);
constexpr COLORREF COL_BTN_HOVER   = RGB(54, 61, 70);
constexpr COLORREF COL_BTN_PRESS   = RGB(34, 38, 43);
constexpr COLORREF COL_BORDER      = RGB(82, 92, 104);
constexpr COLORREF COL_BORDER_HOV  = RGB(114, 148, 186);
constexpr COLORREF COL_HIGHLIGHT   = RGB(56, 118, 208);
constexpr COLORREF COL_TEXT        = RGB(232, 236, 240);
constexpr COLORREF COL_TEXT_DIM    = RGB(128, 136, 146);
constexpr COLORREF COL_STATUS_WARN = RGB(242, 186, 84);

enum class DropdownId : int {
    None = -1,
    DeviceType = 0,
    Device = 1,
    SampleRate = 2,
    BufferSize = 3,
    MidiPreset = 4,
    MidiChannel = 5,
    MidiSync = 6
};

enum class ButtonId : int {
    None = -1,
    Test = 0,
    ControlPanel = 1,
    ResetDevice = 2,
    MidiLearn = 3
};

struct LayoutRects {
    RECT cbDeviceType{};
    RECT cbDevice{};
    RECT btnTest{};
    RECT listOutCh{};
    RECT listInCh{};
    RECT cbSampleRate{};
    RECT cbBufferSize{};
    RECT btnControlPanel{};
    RECT btnResetDevice{};
    RECT listMidiIn{};
    RECT cbMidiPreset{};
    RECT cbMidiChannel{};
    RECT cbMidiSync{};
    RECT btnMidiLearn{};
    RECT statusArea{};
};

struct DialogCtx {
    HWND hwnd = nullptr;
    HWND parent = nullptr;
    SettingsDialogCallbacks cb;
    SettingsDialogState state;
    LayoutRects rc{};

    HFONT fontMain = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontLabel = nullptr;

    DropdownId openDropdown = DropdownId::None;
    std::vector<std::wstring> popupItems;
    int popupSelectedIdx = -1;
    int popupHoverIdx = -1;
    RECT popupRect{};
    int popupItemH = 30;

    ButtonId hoverBtn = ButtonId::None;
    ButtonId pressBtn = ButtonId::None;
    DropdownId hoverCb = DropdownId::None;

    int scrollOut = 0;
    int scrollIn = 0;
    int scrollMidi = 0;

    bool closed = false;
};

constexpr int kDlgW = 660;
constexpr int kDlgH = 650;
constexpr int kListItemH = 24;

void computeLayout(LayoutRects& r) {
    const int xCtrl = 210;
    const int ctrlW = 418;
    const int hCombo = 34;
    const int gap = 12;

    int y = 20;
    r.cbDeviceType = {xCtrl, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + gap;
    const int testW = 74;
    r.cbDevice = {xCtrl, y, xCtrl + ctrlW - testW - 10, y + hCombo};
    r.btnTest  = {r.cbDevice.right + 10, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + gap;
    const int listH = 54;
    r.listOutCh = {xCtrl, y, xCtrl + ctrlW, y + listH};

    y += listH + gap;
    const int listInH = 74;
    r.listInCh = {xCtrl, y, xCtrl + ctrlW, y + listInH};

    y += listInH + gap;
    r.cbSampleRate = {xCtrl, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + gap;
    r.cbBufferSize = {xCtrl, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + 14;
    const int btnW = 148;
    const int btnH = 34;
    r.btnControlPanel = {xCtrl, y, xCtrl + btnW, y + btnH};
    r.btnResetDevice  = {r.btnControlPanel.right + 12, y, r.btnControlPanel.right + 12 + btnW, y + btnH};

    y += btnH + 16;
    const int midiListH = 82;
    r.listMidiIn = {xCtrl, y, xCtrl + ctrlW, y + midiListH};

    y += midiListH + gap;
    r.cbMidiPreset = {xCtrl, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + gap;
    const int chW = 146;
    const int syncW = 152;
    r.cbMidiChannel = {xCtrl, y, xCtrl + chW, y + hCombo};
    r.cbMidiSync    = {r.cbMidiChannel.right + 10, y, r.cbMidiChannel.right + 10 + syncW, y + hCombo};
    r.btnMidiLearn  = {r.cbMidiSync.right + 10, y, xCtrl + ctrlW, y + hCombo};

    y += hCombo + 12;
    r.statusArea = {24, y, kDlgW - 24, kDlgH - 12};
}

bool ptInRect(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

void drawRoundBox(HDC hdc, const RECT& r, COLORREF fill, COLORREF border, int rad = 4) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}

void drawCheckbox(HDC hdc, int x, int y, int sz, bool checked) {
    RECT box{x, y, x + sz, y + sz};
    drawRoundBox(hdc, box, checked ? RGB(36, 46, 58) : COL_FIELD_BG,
                 checked ? COL_BORDER_HOV : COL_BORDER, 3);
    if (checked) {
        HPEN pen = CreatePen(PS_SOLID, 2, COL_TEXT);
        HGDIOBJ oldP = SelectObject(hdc, pen);
        MoveToEx(hdc, x + 3, y + sz / 2, nullptr);
        LineTo(hdc, x + sz * 4 / 10, y + sz - 4);
        LineTo(hdc, x + sz - 3, y + 3);
        SelectObject(hdc, oldP);
        DeleteObject(pen);
    }
}

void drawChevronDown(HDC hdc, int cx, int cy, COLORREF col) {
    HPEN pen = CreatePen(PS_SOLID, 2, col);
    HGDIOBJ oldP = SelectObject(hdc, pen);
    MoveToEx(hdc, cx - 5, cy - 2, nullptr);
    LineTo(hdc, cx, cy + 3);
    LineTo(hdc, cx + 5, cy - 2);
    SelectObject(hdc, oldP);
    DeleteObject(pen);
}

void drawLabel(HDC hdc, HFONT font, int rightX, int topY, int h, const wchar_t* text) {
    HGDIOBJ oldF = SelectObject(hdc, font);
    SetTextColor(hdc, COL_TEXT);
    SetBkMode(hdc, TRANSPARENT);
    RECT r{12, topY, rightX - 12, topY + h};
    DrawTextW(hdc, text, -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

void drawComboBox(HDC hdc, HFONT font, const RECT& r, const std::wstring& text, bool hovered, bool opened) {
    COLORREF bdr = (hovered || opened) ? COL_BORDER_HOV : COL_BORDER;
    drawRoundBox(hdc, r, COL_FIELD_BG, bdr, 4);
    HGDIOBJ oldF = SelectObject(hdc, font);
    SetTextColor(hdc, COL_TEXT);
    SetBkMode(hdc, TRANSPARENT);
    RECT tr{r.left + 10, r.top, r.right - 28, r.bottom};
    DrawTextW(hdc, text.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(hdc, oldF);
    drawChevronDown(hdc, r.right - 15, (r.top + r.bottom) / 2, COL_TEXT);
}

void drawButton(HDC hdc, HFONT font, const RECT& r, const wchar_t* text, bool enabled, bool hovered, bool pressed) {
    COLORREF bg = !enabled ? RGB(34, 38, 43) : (pressed ? COL_BTN_PRESS : (hovered ? COL_BTN_HOVER : COL_BTN_BG));
    COLORREF bdr = !enabled ? RGB(58, 64, 72) : (hovered ? COL_BORDER_HOV : COL_BORDER);
    drawRoundBox(hdc, r, bg, bdr, 5);
    HGDIOBJ oldF = SelectObject(hdc, font);
    SetTextColor(hdc, enabled ? COL_TEXT : COL_TEXT_DIM);
    SetBkMode(hdc, TRANSPARENT);
    RECT tr = r;
    DrawTextW(hdc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

void drawCheckList(HDC hdc, HFONT font, const RECT& r,
                   const std::vector<std::string>& items,
                   const std::vector<bool>& checked,
                   int scrollOffset, const wchar_t* emptyText) {
    drawRoundBox(hdc, r, COL_FIELD_BG, COL_BORDER, 4);
    int save = SaveDC(hdc);
    IntersectClipRect(hdc, r.left + 2, r.top + 2, r.right - 2, r.bottom - 2);

    HGDIOBJ oldF = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);

    if (items.empty()) {
        SetTextColor(hdc, COL_TEXT_DIM);
        RECT tr{r.left + 10, r.top + 4, r.right - 10, r.bottom - 4};
        DrawTextW(hdc, emptyText, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < items.size(); ++i) {
            int iy = r.top + 4 + static_cast<int>(i) * kListItemH - scrollOffset;
            if (iy + kListItemH < r.top || iy > r.bottom) continue;
            bool isChk = (i < checked.size()) ? checked[i] : false;
            drawCheckbox(hdc, r.left + 8, iy + 4, 15, isChk);
            SetTextColor(hdc, isChk ? COL_TEXT : RGB(188, 196, 206));
            std::wstring ws = u2w(items[i]);
            RECT tr{r.left + 30, iy, r.right - 14, iy + kListItemH};
            DrawTextW(hdc, ws.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        // Subtle scrollbar indicator if overflowing
        int contentH = static_cast<int>(items.size()) * kListItemH + 8;
        int viewH = r.bottom - r.top;
        if (contentH > viewH) {
            int barH = std::max(14, (viewH * viewH) / contentH);
            int maxScr = std::max(1, contentH - viewH);
            int barY = r.top + 2 + ((viewH - 4 - barH) * scrollOffset) / maxScr;
            RECT sb{r.right - 6, barY, r.right - 2, barY + barH};
            HBRUSH br = CreateSolidBrush(RGB(96, 108, 122));
            FillRect(hdc, &sb, br);
            DeleteObject(br);
        }
    }

    SelectObject(hdc, oldF);
    RestoreDC(hdc, save);
}

std::wstring formatBufferLabel(int bufSz, int sampleRate) {
    double sr = sampleRate > 0 ? static_cast<double>(sampleRate) : 44100.0;
    double ms = (static_cast<double>(bufSz) * 1000.0) / sr;
    wchar_t buf[64];
    swprintf(buf, 64, L"%d samples (%.1f ms)", bufSz, ms);
    return buf;
}

std::wstring formatRateLabel(int sr) {
    wchar_t buf[48];
    swprintf(buf, 48, L"%d Hz", sr);
    return buf;
}

void openDropdownPopup(DialogCtx& ctx, DropdownId id) {
    if (ctx.openDropdown == id) {
        ctx.openDropdown = DropdownId::None;
        InvalidateRect(ctx.hwnd, nullptr, FALSE);
        return;
    }

    ctx.popupItems.clear();
    ctx.popupSelectedIdx = -1;
    RECT anchor{};

    switch (id) {
        case DropdownId::DeviceType:
            anchor = ctx.rc.cbDeviceType;
            ctx.popupItems = {L"Windows Audio (WASAPI)", L"ASIO"};
            ctx.popupSelectedIdx = ctx.state.deviceType;
            break;
        case DropdownId::Device:
            anchor = ctx.rc.cbDevice;
            for (const auto& s : ctx.state.deviceNames) ctx.popupItems.push_back(u2w(s));
            ctx.popupSelectedIdx = ctx.state.selectedDeviceIdx;
            break;
        case DropdownId::SampleRate:
            anchor = ctx.rc.cbSampleRate;
            for (size_t i = 0; i < ctx.state.sampleRates.size(); ++i) {
                ctx.popupItems.push_back(formatRateLabel(ctx.state.sampleRates[i]));
                if (ctx.state.sampleRates[i] == ctx.state.selectedSampleRate) {
                    ctx.popupSelectedIdx = static_cast<int>(i);
                }
            }
            break;
        case DropdownId::BufferSize:
            anchor = ctx.rc.cbBufferSize;
            for (size_t i = 0; i < ctx.state.bufferSizes.size(); ++i) {
                ctx.popupItems.push_back(formatBufferLabel(ctx.state.bufferSizes[i], ctx.state.selectedSampleRate));
                if (ctx.state.bufferSizes[i] == ctx.state.selectedBufferSize) {
                    ctx.popupSelectedIdx = static_cast<int>(i);
                }
            }
            break;
        case DropdownId::MidiPreset:
            anchor = ctx.rc.cbMidiPreset;
            for (const auto& s : ctx.state.midiPresetNames) ctx.popupItems.push_back(u2w(s));
            ctx.popupSelectedIdx = ctx.state.selectedMidiPreset;
            break;
        case DropdownId::MidiChannel:
            anchor = ctx.rc.cbMidiChannel;
            ctx.popupItems.push_back(L"Omni (Ch 1-16)");
            for (int ch = 1; ch <= 16; ++ch) {
                wchar_t b[32]; swprintf(b, 32, L"Channel %d", ch);
                ctx.popupItems.push_back(b);
            }
            ctx.popupSelectedIdx = ctx.state.midiChannel;
            break;
        case DropdownId::MidiSync:
            anchor = ctx.rc.cbMidiSync;
            ctx.popupItems = {L"Sync: Auto (Aut)", L"Sync: Tempo (tMP)", L"Sync: Off (oFF)"};
            ctx.popupSelectedIdx = ctx.state.midiSyncMode;
            break;
        default:
            return;
    }

    if (ctx.popupItems.empty()) return;

    ctx.openDropdown = id;
    ctx.popupHoverIdx = ctx.popupSelectedIdx;
    ctx.popupItemH = (ctx.popupItems.size() > 12) ? 24 : 30;
    int totalH = static_cast<int>(ctx.popupItems.size()) * ctx.popupItemH + 8;
    int pw = std::max<int>(anchor.right - anchor.left, 220);

    int px = anchor.left;
    if (px + pw > kDlgW - 12) px = kDlgW - 12 - pw;
    int py = anchor.bottom + 2;
    if (py + totalH > kDlgH - 10) {
        py = std::max<int>(10, anchor.top - totalH - 2);
    }

    ctx.popupRect = {px, py, px + pw, py + totalH};
    InvalidateRect(ctx.hwnd, nullptr, FALSE);
}

void applyDropdownSelection(DialogCtx& ctx, int idx) {
    DropdownId id = ctx.openDropdown;
    ctx.openDropdown = DropdownId::None;
    if (idx < 0 || idx >= static_cast<int>(ctx.popupItems.size())) {
        InvalidateRect(ctx.hwnd, nullptr, FALSE);
        return;
    }

    switch (id) {
        case DropdownId::DeviceType:
            if (ctx.cb.onDeviceTypeChanged) ctx.cb.onDeviceTypeChanged(idx);
            break;
        case DropdownId::Device:
            if (ctx.cb.onDeviceChanged) ctx.cb.onDeviceChanged(idx);
            break;
        case DropdownId::SampleRate:
            if (idx < static_cast<int>(ctx.state.sampleRates.size()) && ctx.cb.onSampleRateChanged) {
                ctx.cb.onSampleRateChanged(ctx.state.sampleRates[idx]);
            }
            break;
        case DropdownId::BufferSize:
            if (idx < static_cast<int>(ctx.state.bufferSizes.size()) && ctx.cb.onBufferSizeChanged) {
                ctx.cb.onBufferSizeChanged(ctx.state.bufferSizes[idx]);
            }
            break;
        case DropdownId::MidiPreset:
            if (ctx.cb.onMidiPresetChanged) ctx.cb.onMidiPresetChanged(idx);
            break;
        case DropdownId::MidiChannel:
            if (ctx.cb.onMidiChannelChanged) ctx.cb.onMidiChannelChanged(idx);
            break;
        case DropdownId::MidiSync:
            if (ctx.cb.onMidiSyncChanged) ctx.cb.onMidiSyncChanged(idx);
            break;
        default: break;
    }

    if (ctx.cb.refreshState) ctx.cb.refreshState(ctx.state);
    InvalidateRect(ctx.hwnd, nullptr, FALSE);
}

void paintDialog(DialogCtx& ctx, HDC hdc) {
    RECT client{};
    GetClientRect(ctx.hwnd, &client);
    const int w = std::max<int>(1, client.right - client.left);
    const int h = std::max<int>(1, client.bottom - client.top);

    // Double-buffered GDI paint for zero flicker
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    HBRUSH bgBr = CreateSolidBrush(COL_BG);
    FillRect(mem, &client, bgBr);
    DeleteObject(bgBr);

    // Labels (right-aligned, matching Screenshot_(393).png)
    const int lx = ctx.rc.cbDeviceType.left;
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbDeviceType.top, 34, L"Audio device type:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbDevice.top,     34, L"Device:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.listOutCh.top,    26, L"Active output channels:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.listInCh.top,     26, L"Active input channels:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbSampleRate.top, 34, L"Sample rate:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbBufferSize.top, 34, L"Audio buffer size:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.listMidiIn.top,   26, L"Active MIDI inputs:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbMidiPreset.top, 34, L"MIDI controller preset:");
    drawLabel(mem, ctx.fontLabel, lx, ctx.rc.cbMidiChannel.top,34, L"MIDI channel / Sync:");

    // Combo boxes
    std::wstring devTypeTxt = (ctx.state.deviceType == 1) ? L"ASIO" : L"Windows Audio (WASAPI)";
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbDeviceType, devTypeTxt,
                 ctx.hoverCb == DropdownId::DeviceType, ctx.openDropdown == DropdownId::DeviceType);

    std::wstring devTxt = L"<< none >>";
    if (ctx.state.selectedDeviceIdx >= 0 && ctx.state.selectedDeviceIdx < static_cast<int>(ctx.state.deviceNames.size())) {
        devTxt = u2w(ctx.state.deviceNames[ctx.state.selectedDeviceIdx]);
    }
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbDevice, devTxt,
                 ctx.hoverCb == DropdownId::Device, ctx.openDropdown == DropdownId::Device);

    drawButton(mem, ctx.fontMain, ctx.rc.btnTest, L"Test", true,
               ctx.hoverBtn == ButtonId::Test, ctx.pressBtn == ButtonId::Test);

    // Output channel list
    std::vector<bool> outChk(ctx.state.outputChannels.size(), false);
    if (ctx.state.activeOutputPair >= 0 && ctx.state.activeOutputPair < static_cast<int>(outChk.size())) {
        outChk[ctx.state.activeOutputPair] = true;
    }
    drawCheckList(mem, ctx.fontSmall, ctx.rc.listOutCh, ctx.state.outputChannels, outChk,
                  ctx.scrollOut, L"(No output channels)");

    // Input channel list
    drawCheckList(mem, ctx.fontSmall, ctx.rc.listInCh, ctx.state.inputChannels, ctx.state.inputChannelsEnabled,
                  ctx.scrollIn, L"(No input channels)");

    // Sample rate & Buffer size
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbSampleRate, formatRateLabel(ctx.state.selectedSampleRate),
                 ctx.hoverCb == DropdownId::SampleRate, ctx.openDropdown == DropdownId::SampleRate);
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbBufferSize,
                 formatBufferLabel(ctx.state.selectedBufferSize, ctx.state.selectedSampleRate),
                 ctx.hoverCb == DropdownId::BufferSize, ctx.openDropdown == DropdownId::BufferSize);

    // Control Panel & Reset Device buttons
    drawButton(mem, ctx.fontMain, ctx.rc.btnControlPanel, L"Control Panel", ctx.state.canOpenControlPanel,
               ctx.hoverBtn == ButtonId::ControlPanel, ctx.pressBtn == ButtonId::ControlPanel);
    drawButton(mem, ctx.fontMain, ctx.rc.btnResetDevice, L"Reset Device", true,
               ctx.hoverBtn == ButtonId::ResetDevice, ctx.pressBtn == ButtonId::ResetDevice);

    // Active MIDI inputs checklist
    drawCheckList(mem, ctx.fontSmall, ctx.rc.listMidiIn, ctx.state.midiInputNames, ctx.state.midiInputEnabled,
                  ctx.scrollMidi, L"(No MIDI controllers connected)");

    // MIDI Preset
    std::wstring presetTxt = L"Universal Omni";
    if (ctx.state.selectedMidiPreset >= 0 && ctx.state.selectedMidiPreset < static_cast<int>(ctx.state.midiPresetNames.size())) {
        presetTxt = u2w(ctx.state.midiPresetNames[ctx.state.selectedMidiPreset]);
    }
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbMidiPreset, presetTxt,
                 ctx.hoverCb == DropdownId::MidiPreset, ctx.openDropdown == DropdownId::MidiPreset);

    // MIDI Channel, Sync, Learn
    std::wstring chTxt = L"Omni (Ch 1-16)";
    if (ctx.state.midiChannel >= 1 && ctx.state.midiChannel <= 16) {
        wchar_t b[32]; swprintf(b, 32, L"Channel %d", ctx.state.midiChannel);
        chTxt = b;
    }
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbMidiChannel, chTxt,
                 ctx.hoverCb == DropdownId::MidiChannel, ctx.openDropdown == DropdownId::MidiChannel);

    const wchar_t* syncLbls[3] = {L"Sync: Auto", L"Sync: Tempo", L"Sync: Off"};
    int sm = std::clamp(ctx.state.midiSyncMode, 0, 2);
    drawComboBox(mem, ctx.fontMain, ctx.rc.cbMidiSync, syncLbls[sm],
                 ctx.hoverCb == DropdownId::MidiSync, ctx.openDropdown == DropdownId::MidiSync);

    drawButton(mem, ctx.fontMain, ctx.rc.btnMidiLearn, L"MIDI Learn", true,
               ctx.hoverBtn == ButtonId::MidiLearn, ctx.pressBtn == ButtonId::MidiLearn);

    // Status message line (bottom)
    if (!ctx.state.statusMessage.empty()) {
        HGDIOBJ oldF = SelectObject(mem, ctx.fontSmall);
        SetTextColor(mem, COL_STATUS_WARN);
        SetBkMode(mem, TRANSPARENT);
        std::wstring stW = u2w(ctx.state.statusMessage);
        RECT sr = ctx.rc.statusArea;
        DrawTextW(mem, stW.c_str(), -1, &sr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(mem, oldF);
    }

    // Active dropdown popup overlay (drawn ON TOP with checkmark + blue highlight matching Screenshot_(393).png!)
    if (ctx.openDropdown != DropdownId::None && !ctx.popupItems.empty()) {
        // Subtle drop shadow
        RECT sh{ctx.popupRect.left + 3, ctx.popupRect.top + 3, ctx.popupRect.right + 3, ctx.popupRect.bottom + 3};
        HBRUSH shBr = CreateSolidBrush(RGB(14, 16, 19));
        FillRect(mem, &sh, shBr);
        DeleteObject(shBr);

        drawRoundBox(mem, ctx.popupRect, COL_POPUP_BG, RGB(105, 118, 132), 4);
        HGDIOBJ oldF = SelectObject(mem, ctx.fontMain);
        SetBkMode(mem, TRANSPARENT);

        for (size_t i = 0; i < ctx.popupItems.size(); ++i) {
            int iy = ctx.popupRect.top + 4 + static_cast<int>(i) * ctx.popupItemH;
            RECT ir{ctx.popupRect.left + 2, iy, ctx.popupRect.right - 2, iy + ctx.popupItemH};
            bool isHov = (static_cast<int>(i) == ctx.popupHoverIdx);
            bool isSel = (static_cast<int>(i) == ctx.popupSelectedIdx);
            if (isHov) {
                HBRUSH hbr = CreateSolidBrush(COL_HIGHLIGHT);
                FillRect(mem, &ir, hbr);
                DeleteObject(hbr);
            }
            SetTextColor(mem, COL_TEXT);
            if (isSel) {
                // Crisp checkmark on the left just like "✓ UMC ASIO Driver" in Screenshot_(393).png
                HPEN pen = CreatePen(PS_SOLID, 2, COL_TEXT);
                HGDIOBJ oldP = SelectObject(mem, pen);
                int cx = ir.left + 9;
                int cy = (ir.top + ir.bottom) / 2;
                MoveToEx(mem, cx, cy, nullptr);
                LineTo(mem, cx + 4, cy + 4);
                LineTo(mem, cx + 11, cy - 5);
                SelectObject(mem, oldP);
                DeleteObject(pen);
            }
            RECT tr{ir.left + 28, ir.top, ir.right - 10, ir.bottom};
            DrawTextW(mem, ctx.popupItems[i].c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        SelectObject(mem, oldF);
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK settingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DialogCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = static_cast<DialogCtx*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        return 0;
    }
    if (!ctx) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            paintDialog(*ctx, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));

            if (ctx->openDropdown != DropdownId::None) {
                int newHov = -1;
                if (ptInRect(ctx->popupRect, mx, my)) {
                    int idx = (my - ctx->popupRect.top - 4) / ctx->popupItemH;
                    if (idx >= 0 && idx < static_cast<int>(ctx->popupItems.size())) newHov = idx;
                }
                if (newHov != ctx->popupHoverIdx) {
                    ctx->popupHoverIdx = newHov;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            ButtonId hb = ButtonId::None;
            if (ptInRect(ctx->rc.btnTest, mx, my)) hb = ButtonId::Test;
            else if (ctx->state.canOpenControlPanel && ptInRect(ctx->rc.btnControlPanel, mx, my)) hb = ButtonId::ControlPanel;
            else if (ptInRect(ctx->rc.btnResetDevice, mx, my)) hb = ButtonId::ResetDevice;
            else if (ptInRect(ctx->rc.btnMidiLearn, mx, my)) hb = ButtonId::MidiLearn;

            DropdownId hc = DropdownId::None;
            if (ptInRect(ctx->rc.cbDeviceType, mx, my)) hc = DropdownId::DeviceType;
            else if (ptInRect(ctx->rc.cbDevice, mx, my)) hc = DropdownId::Device;
            else if (ptInRect(ctx->rc.cbSampleRate, mx, my)) hc = DropdownId::SampleRate;
            else if (ptInRect(ctx->rc.cbBufferSize, mx, my)) hc = DropdownId::BufferSize;
            else if (ptInRect(ctx->rc.cbMidiPreset, mx, my)) hc = DropdownId::MidiPreset;
            else if (ptInRect(ctx->rc.cbMidiChannel, mx, my)) hc = DropdownId::MidiChannel;
            else if (ptInRect(ctx->rc.cbMidiSync, mx, my)) hc = DropdownId::MidiSync;

            if (hb != ctx->hoverBtn || hc != ctx->hoverCb) {
                ctx->hoverBtn = hb;
                ctx->hoverCb = hc;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = static_cast<short>(LOWORD(lParam));
            int my = static_cast<short>(HIWORD(lParam));

            if (ctx->openDropdown != DropdownId::None) {
                if (ptInRect(ctx->popupRect, mx, my)) {
                    int idx = (my - ctx->popupRect.top - 4) / ctx->popupItemH;
                    applyDropdownSelection(*ctx, idx);
                } else {
                    ctx->openDropdown = DropdownId::None;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            // Dropdowns
            if (ptInRect(ctx->rc.cbDeviceType, mx, my))  { openDropdownPopup(*ctx, DropdownId::DeviceType); return 0; }
            if (ptInRect(ctx->rc.cbDevice, mx, my))      { openDropdownPopup(*ctx, DropdownId::Device); return 0; }
            if (ptInRect(ctx->rc.cbSampleRate, mx, my))  { openDropdownPopup(*ctx, DropdownId::SampleRate); return 0; }
            if (ptInRect(ctx->rc.cbBufferSize, mx, my))  { openDropdownPopup(*ctx, DropdownId::BufferSize); return 0; }
            if (ptInRect(ctx->rc.cbMidiPreset, mx, my))  { openDropdownPopup(*ctx, DropdownId::MidiPreset); return 0; }
            if (ptInRect(ctx->rc.cbMidiChannel, mx, my)) { openDropdownPopup(*ctx, DropdownId::MidiChannel); return 0; }
            if (ptInRect(ctx->rc.cbMidiSync, mx, my))    { openDropdownPopup(*ctx, DropdownId::MidiSync); return 0; }

            // Buttons
            if (ptInRect(ctx->rc.btnTest, mx, my)) {
                ctx->pressBtn = ButtonId::Test;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ctx->state.canOpenControlPanel && ptInRect(ctx->rc.btnControlPanel, mx, my)) {
                ctx->pressBtn = ButtonId::ControlPanel;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ptInRect(ctx->rc.btnResetDevice, mx, my)) {
                ctx->pressBtn = ButtonId::ResetDevice;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ptInRect(ctx->rc.btnMidiLearn, mx, my)) {
                ctx->pressBtn = ButtonId::MidiLearn;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            // Active Output Channels checklist
            if (ptInRect(ctx->rc.listOutCh, mx, my)) {
                int idx = (my - ctx->rc.listOutCh.top - 4 + ctx->scrollOut) / kListItemH;
                if (idx >= 0 && idx < static_cast<int>(ctx->state.outputChannels.size())) {
                    if (ctx->cb.onOutputChannelSelected) ctx->cb.onOutputChannelSelected(idx);
                    if (ctx->cb.refreshState) ctx->cb.refreshState(ctx->state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            // Active Input Channels checklist
            if (ptInRect(ctx->rc.listInCh, mx, my)) {
                int idx = (my - ctx->rc.listInCh.top - 4 + ctx->scrollIn) / kListItemH;
                if (idx >= 0 && idx < static_cast<int>(ctx->state.inputChannels.size())) {
                    bool cur = (idx < static_cast<int>(ctx->state.inputChannelsEnabled.size()))
                                   ? ctx->state.inputChannelsEnabled[idx] : false;
                    if (ctx->cb.onInputChannelToggled) ctx->cb.onInputChannelToggled(idx, !cur);
                    if (ctx->cb.refreshState) ctx->cb.refreshState(ctx->state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            // Active MIDI Inputs checklist
            if (ptInRect(ctx->rc.listMidiIn, mx, my)) {
                int idx = (my - ctx->rc.listMidiIn.top - 4 + ctx->scrollMidi) / kListItemH;
                if (idx >= 0 && idx < static_cast<int>(ctx->state.midiInputNames.size())) {
                    bool cur = (idx < static_cast<int>(ctx->state.midiInputEnabled.size()))
                                   ? ctx->state.midiInputEnabled[idx] : false;
                    if (ctx->cb.onMidiInputToggled) ctx->cb.onMidiInputToggled(idx, !cur);
                    if (ctx->cb.refreshState) ctx->cb.refreshState(ctx->state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            ButtonId b = ctx->pressBtn;
            ctx->pressBtn = ButtonId::None;
            if (b != ButtonId::None) {
                int mx = static_cast<short>(LOWORD(lParam));
                int my = static_cast<short>(HIWORD(lParam));
                if (b == ButtonId::Test && ptInRect(ctx->rc.btnTest, mx, my)) {
                    if (ctx->cb.onTestTone) ctx->cb.onTestTone();
                } else if (b == ButtonId::ControlPanel && ctx->state.canOpenControlPanel &&
                           ptInRect(ctx->rc.btnControlPanel, mx, my)) {
                    if (ctx->cb.onControlPanel) ctx->cb.onControlPanel();
                } else if (b == ButtonId::ResetDevice && ptInRect(ctx->rc.btnResetDevice, mx, my)) {
                    if (ctx->cb.onResetDevice) ctx->cb.onResetDevice();
                    if (ctx->cb.refreshState) ctx->cb.refreshState(ctx->state);
                } else if (b == ButtonId::MidiLearn && ptInRect(ctx->rc.btnMidiLearn, mx, my)) {
                    if (ctx->cb.onMidiLearnStart) ctx->cb.onMidiLearnStart();
                    DestroyWindow(hwnd);
                    return 0;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd, &pt);
            int step = (delta > 0) ? -kListItemH : kListItemH;

            auto scrollBox = [&](const RECT& r, int count, int& scr) {
                int maxScr = std::max<int>(0, count * kListItemH + 8 - (r.bottom - r.top));
                scr = std::clamp(scr + step, 0, maxScr);
                InvalidateRect(hwnd, nullptr, FALSE);
            };
            if (ptInRect(ctx->rc.listOutCh, pt.x, pt.y)) {
                scrollBox(ctx->rc.listOutCh, static_cast<int>(ctx->state.outputChannels.size()), ctx->scrollOut);
            } else if (ptInRect(ctx->rc.listInCh, pt.x, pt.y)) {
                scrollBox(ctx->rc.listInCh, static_cast<int>(ctx->state.inputChannels.size()), ctx->scrollIn);
            } else if (ptInRect(ctx->rc.listMidiIn, pt.x, pt.y)) {
                scrollBox(ctx->rc.listMidiIn, static_cast<int>(ctx->state.midiInputNames.size()), ctx->scrollMidi);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (ctx->openDropdown != DropdownId::None) {
                    ctx->openDropdown = DropdownId::None;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            ctx->closed = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void showAudioMidiSettingsDialog(void* parentHwnd, SettingsDialogCallbacks callbacks) {
    HWND parent = static_cast<HWND>(parentHwnd);
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    static bool classReg = false;
    const wchar_t* kCls = L"MrReckoAudioMidiSettingsDlg";
    if (!classReg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = settingsWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        classReg = true;
    }

    DialogCtx ctx{};
    ctx.parent = parent;
    ctx.cb = std::move(callbacks);
    computeLayout(ctx.rc);
    if (ctx.cb.refreshState) ctx.cb.refreshState(ctx.state);

    ctx.fontMain  = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx.fontLabel = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    ctx.fontSmall = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT wr{0, 0, kDlgW, kDlgH};
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;

    int posX = CW_USEDEFAULT, posY = CW_USEDEFAULT;
    if (parent) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        posX = pr.left + ((pr.right - pr.left) - winW) / 2;
        posY = pr.top + ((pr.bottom - pr.top) - winH) / 2;
    }

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, L"Audio / MIDI Settings",
        style, posX, posY, winW, winH,
        parent, nullptr, hInst, &ctx);
    ctx.hwnd = dlg;

    if (dlg) {
        BOOL darkMode = TRUE;
        DwmSetWindowAttribute(dlg, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

        if (parent) EnableWindow(parent, FALSE);
        ShowWindow(dlg, SW_SHOWNORMAL);
        UpdateWindow(dlg);

        MSG msg{};
        while (!ctx.closed && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (parent) {
            EnableWindow(parent, TRUE);
            SetForegroundWindow(parent);
        }
    }

    if (ctx.fontMain)  DeleteObject(ctx.fontMain);
    if (ctx.fontLabel) DeleteObject(ctx.fontLabel);
    if (ctx.fontSmall) DeleteObject(ctx.fontSmall);
}

} // namespace mr303::platform
#endif
