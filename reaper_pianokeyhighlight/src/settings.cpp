#include "settings.h"
#include "reaper_api.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rpk
{

Settings g_settings{};

static constexpr const char* EXT_SECTION = "ReaperPianoKeyHighlight";

static bool ReadBoolExt(const char* key, bool defVal)
{
    if (!g_api.GetExtState) return defVal;
    const char* s = g_api.GetExtState(EXT_SECTION, key);
    if (!s || !s[0]) return defVal;
    return std::atoi(s) != 0;
}

static int ReadIntExt(const char* key, int defVal, int minVal, int maxVal)
{
    if (!g_api.GetExtState) return defVal;
    const char* s = g_api.GetExtState(EXT_SECTION, key);
    if (!s || !s[0]) return defVal;
    return std::clamp(std::atoi(s), minVal, maxVal);
}

static double ReadDoubleExt(const char* key, double defVal, double minVal, double maxVal)
{
    if (!g_api.GetExtState) return defVal;
    const char* s = g_api.GetExtState(EXT_SECTION, key);
    if (!s || !s[0]) return defVal;
    char* endp = nullptr;
    const double v = std::strtod(s, &endp);
    if (endp == s) return defVal;
    return std::clamp(v, minVal, maxVal);
}

static COLORREF ReadColorExt(const char* key, COLORREF defVal)
{
    if (!g_api.GetExtState) return defVal;
    const char* s = g_api.GetExtState(EXT_SECTION, key);
    if (!s || !s[0]) return defVal;
    char* endp = nullptr;
    const unsigned long v = std::strtoul(s, &endp, 16);
    if (endp == s) return defVal;
    return static_cast<COLORREF>(v & 0x00FFFFFFu);
}

static void WriteBoolExt(const char* key, bool v)
{
    if (g_api.SetExtState) g_api.SetExtState(EXT_SECTION, key, v ? "1" : "0", true);
}

static void WriteIntExt(const char* key, int v)
{
    if (!g_api.SetExtState) return;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%d", v);
    g_api.SetExtState(EXT_SECTION, key, buf, true);
}

static void WriteDoubleExt(const char* key, double v)
{
    if (!g_api.SetExtState) return;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    g_api.SetExtState(EXT_SECTION, key, buf, true);
}

static void WriteColorExt(const char* key, COLORREF c)
{
    if (!g_api.SetExtState) return;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06X", static_cast<unsigned int>(c & 0x00FFFFFFu));
    g_api.SetExtState(EXT_SECTION, key, buf, true);
}

void LoadSettings()
{
    g_settings.enabled = ReadBoolExt("enabled", true);
    g_settings.highlightPlayback = ReadBoolExt("highlight_playback", true);
    g_settings.highlightSelection = ReadBoolExt("highlight_selection", true);
    g_settings.highlightScrub = ReadBoolExt("highlight_scrub", true);
    g_settings.scrubOnlyWhileDragging = ReadBoolExt("scrub_only_while_dragging_v2", false);
    g_settings.includeSecondaryTakes = ReadBoolExt("include_secondary_takes", true);
    g_settings.usePianoKeyShape = ReadBoolExt("use_piano_key_shape", true);
    g_settings.useThemeSprites = ReadBoolExt("use_theme_sprites", true);
    g_settings.useNativePlaybackColor = ReadBoolExt("use_native_playback_color", true);
    g_settings.replaceClickFlash = ReadBoolExt("replace_click_flash", true);
    g_settings.recolorHoverKey = ReadBoolExt("recolor_hover_key", false);

    g_settings.playbackColor = ReadColorExt("playback_color", RGB(56, 189, 248));
    g_settings.selectionColor = ReadColorExt("selection_color", RGB(250, 204, 21));
    g_settings.scrubColor = ReadColorExt("scrub_color", RGB(74, 222, 128));
    g_settings.clickColor = ReadColorExt("click_color", RGB(254, 193, 58));
    g_settings.hoverColor = ReadColorExt("hover_color", RGB(168, 85, 247));

    g_settings.playbackAlpha = static_cast<uint8_t>(ReadIntExt("playback_alpha", 135, 16, 245));
    g_settings.selectionAlpha = static_cast<uint8_t>(ReadIntExt("selection_alpha", 115, 16, 245));
    g_settings.scrubAlpha = static_cast<uint8_t>(ReadIntExt("scrub_alpha", 125, 16, 245));

    g_settings.playbackOffsetMs = ReadDoubleExt("playback_offset_ms", 0.0, -250.0, 250.0);
}

void SaveSettings()
{
    WriteBoolExt("enabled", g_settings.enabled);
    WriteBoolExt("highlight_playback", g_settings.highlightPlayback);
    WriteBoolExt("highlight_selection", g_settings.highlightSelection);
    WriteBoolExt("highlight_scrub", g_settings.highlightScrub);
    WriteBoolExt("scrub_only_while_dragging_v2", g_settings.scrubOnlyWhileDragging);
    WriteBoolExt("include_secondary_takes", g_settings.includeSecondaryTakes);
    WriteBoolExt("use_piano_key_shape", g_settings.usePianoKeyShape);
    WriteBoolExt("use_theme_sprites", g_settings.useThemeSprites);
    WriteBoolExt("use_native_playback_color", g_settings.useNativePlaybackColor);
    WriteBoolExt("replace_click_flash", g_settings.replaceClickFlash);
    WriteBoolExt("recolor_hover_key", g_settings.recolorHoverKey);

    WriteColorExt("playback_color", g_settings.playbackColor);
    WriteColorExt("selection_color", g_settings.selectionColor);
    WriteColorExt("scrub_color", g_settings.scrubColor);
    WriteColorExt("click_color", g_settings.clickColor);
    WriteColorExt("hover_color", g_settings.hoverColor);

    WriteIntExt("playback_alpha", g_settings.playbackAlpha);
    WriteIntExt("selection_alpha", g_settings.selectionAlpha);
    WriteIntExt("scrub_alpha", g_settings.scrubAlpha);

    WriteDoubleExt("playback_offset_ms", g_settings.playbackOffsetMs);
}

// --- Settings Dialog UI ---
namespace
{

enum ControlId : int
{
    IDC_CHK_ENABLED = 2001,
    IDC_CHK_PLAYBACK,
    IDC_CHK_SELECTION,
    IDC_CHK_SCRUB,
    IDC_CHK_SCRUB_DRAG_ONLY,
    IDC_CHK_SECONDARY_TAKES,
    IDC_CHK_PIANO_SHAPE,
    IDC_CHK_THEME_SPRITES,
    IDC_CHK_NATIVE_PLAYBACK_COLOR,
    IDC_CHK_REPLACE_CLICK_FLASH,
    IDC_CHK_RECOLOR_HOVER,

    IDC_BTN_COL_PLAYBACK,
    IDC_BTN_COL_SELECTION,
    IDC_BTN_COL_SCRUB,
    IDC_BTN_COL_CLICK,
    IDC_BTN_COL_HOVER,

    IDC_SLD_ALPHA_PLAYBACK,
    IDC_LBL_ALPHA_PLAYBACK,
    IDC_SLD_ALPHA_SELECTION,
    IDC_LBL_ALPHA_SELECTION,
    IDC_SLD_ALPHA_SCRUB,
    IDC_LBL_ALPHA_SCRUB,

    IDC_SLD_OFFSET_MS,
    IDC_LBL_OFFSET_MS,

    IDC_BTN_RESET
};

HWND g_settingsHwnd = nullptr;
HFONT g_uiFont = nullptr;
HBRUSH g_darkBgBrush = nullptr;
bool g_isDarkUi = false;
std::function<void()> g_onChanged;
COLORREF g_customColors[16]{};

constexpr COLORREF DARK_BG_COL = RGB(43, 43, 43);       // Matches Windows DarkMode_Explorer checkbox bg
constexpr COLORREF DARK_BTN_COL = RGB(56, 56, 56);
constexpr COLORREF DARK_BTN_PRESSED = RGB(46, 46, 46);
constexpr COLORREF DARK_BORDER_COL = RGB(84, 84, 84);
constexpr COLORREF DARK_TEXT_COL = RGB(238, 238, 238);

bool DetectWindowsDarkMode()
{
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS)
    {
        return val == 0;
    }
    return false;
}

void ApplyControlDarkTheme(HWND ctrl, bool dark)
{
    if (!ctrl || !dark) return;
    using SetWindowTheme_t = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    static SetWindowTheme_t fnSetWindowTheme = []() -> SetWindowTheme_t
    {
        HMODULE h = GetModuleHandleW(L"uxtheme.dll");
        if (!h) h = LoadLibraryW(L"uxtheme.dll");
        return h ? reinterpret_cast<SetWindowTheme_t>(GetProcAddress(h, "SetWindowTheme")) : nullptr;
    }();
    if (fnSetWindowTheme)
    {
        fnSetWindowTheme(ctrl, L"DarkMode_Explorer", nullptr);
    }
}

void ApplyTitleBarDarkMode(HWND hwnd, bool dark)
{
    if (!hwnd || !dark) return;
    BOOL useDark = TRUE;
    // Attribute 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 2004+ / Win11), fallback 19 for older Win10
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &useDark, sizeof(useDark))))
    {
        DwmSetWindowAttribute(hwnd, 19, &useDark, sizeof(useDark));
    }
}

void NotifyChanged()
{
    SaveSettings();
    if (g_onChanged)
    {
        g_onChanged();
    }
}

void UpdateLabels(HWND hwnd)
{
    wchar_t buf[64]{};
    std::swprintf(buf, 64, L"Playback Opacity: %d%%", static_cast<int>(g_settings.playbackAlpha * 100 / 255));
    SetDlgItemTextW(hwnd, IDC_LBL_ALPHA_PLAYBACK, buf);

    std::swprintf(buf, 64, L"Selection Opacity: %d%%", static_cast<int>(g_settings.selectionAlpha * 100 / 255));
    SetDlgItemTextW(hwnd, IDC_LBL_ALPHA_SELECTION, buf);

    std::swprintf(buf, 64, L"Scrub Opacity: %d%%", static_cast<int>(g_settings.scrubAlpha * 100 / 255));
    SetDlgItemTextW(hwnd, IDC_LBL_ALPHA_SCRUB, buf);

    std::swprintf(buf, 64, L"Playback Visual Offset: %+.0f ms", g_settings.playbackOffsetMs);
    SetDlgItemTextW(hwnd, IDC_LBL_OFFSET_MS, buf);
}

void SyncControlsFromSettings(HWND hwnd)
{
    CheckDlgButton(hwnd, IDC_CHK_ENABLED, g_settings.enabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PLAYBACK, g_settings.highlightPlayback ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_SELECTION, g_settings.highlightSelection ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_SCRUB, g_settings.highlightScrub ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_SCRUB_DRAG_ONLY, g_settings.scrubOnlyWhileDragging ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_SECONDARY_TAKES, g_settings.includeSecondaryTakes ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PIANO_SHAPE, g_settings.usePianoKeyShape ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_THEME_SPRITES, g_settings.useThemeSprites ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_NATIVE_PLAYBACK_COLOR, g_settings.useNativePlaybackColor ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_REPLACE_CLICK_FLASH, g_settings.replaceClickFlash ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_RECOLOR_HOVER, g_settings.recolorHoverKey ? BST_CHECKED : BST_UNCHECKED);

    SendDlgItemMessageW(hwnd, IDC_SLD_ALPHA_PLAYBACK, TBM_SETPOS, TRUE, g_settings.playbackAlpha);
    SendDlgItemMessageW(hwnd, IDC_SLD_ALPHA_SELECTION, TBM_SETPOS, TRUE, g_settings.selectionAlpha);
    SendDlgItemMessageW(hwnd, IDC_SLD_ALPHA_SCRUB, TBM_SETPOS, TRUE, g_settings.scrubAlpha);
    SendDlgItemMessageW(hwnd, IDC_SLD_OFFSET_MS, TBM_SETPOS, TRUE, static_cast<LPARAM>(g_settings.playbackOffsetMs + 100.0));

    UpdateLabels(hwnd);
    InvalidateRect(hwnd, nullptr, TRUE);
}

bool PickColor(HWND owner, COLORREF& color)
{
    // Prefer REAPER's built-in modern color picker (HSV/RGB/Hex, Project Palette, dark mode)
    if (g_api.GR_SelectColor)
    {
        int col = static_cast<int>(color & 0x00FFFFFFu);
        if (g_api.GR_SelectColor(owner, &col) != 0)
        {
            color = static_cast<COLORREF>(col & 0x00FFFFFFu);
            return true;
        }
        return false;
    }

    // Fallback to legacy Win32 picker if GR_SelectColor is unavailable
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = color;
    cc.lpCustColors = g_customColors;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc))
    {
        color = cc.rgbResult;
        return true;
    }
    return false;
}

void DrawColorSwatch(const DRAWITEMSTRUCT* dis, COLORREF color, const wchar_t* label)
{
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    if (g_isDarkUi)
    {
        HBRUSH bg = CreateSolidBrush(pressed ? DARK_BTN_PRESSED : DARK_BTN_COL);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);

        HBRUSH border = CreateSolidBrush(DARK_BORDER_COL);
        FrameRect(hdc, &rc, border);
        DeleteObject(border);
    }
    else
    {
        HBRUSH bg = CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        DrawEdge(hdc, &rc, pressed ? EDGE_SUNKEN : EDGE_RAISED, BF_RECT);
    }

    RECT swatch = rc;
    swatch.left += 5;
    swatch.top += 4;
    swatch.bottom -= 4;
    swatch.right = swatch.left + 22;

    HBRUSH cb = CreateSolidBrush(color);
    FillRect(hdc, &swatch, cb);
    DeleteObject(cb);
    HBRUSH swBorder = CreateSolidBrush(g_isDarkUi ? RGB(24, 24, 24) : RGB(0, 0, 0));
    FrameRect(hdc, &swatch, swBorder);
    DeleteObject(swBorder);

    RECT textRc = rc;
    textRc.left = swatch.right + 8;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_isDarkUi ? DARK_TEXT_COL : GetSysColor(COLOR_BTNTEXT));
    HFONT oldFont = g_uiFont ? static_cast<HFONT>(SelectObject(hdc, g_uiFont)) : nullptr;
    DrawTextW(hdc, label, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (oldFont) SelectObject(hdc, oldFont);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hInst = reinterpret_cast<LPCREATESTRUCTW>(lParam)->hInstance;
        g_isDarkUi = DetectWindowsDarkMode();
        if (g_isDarkUi)
        {
            g_darkBgBrush = CreateSolidBrush(DARK_BG_COL);
            ApplyTitleBarDarkMode(hwnd, true);
        }

        NONCLIENTMETRICSW ncm{};
        ncm.cbSize = sizeof(ncm);
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        {
            g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);
        }

        auto addCtrl = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) -> HWND
        {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
            if (c && g_uiFont) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), TRUE);
            if (c && g_isDarkUi && ((style & BS_TYPEMASK) != BS_OWNERDRAW))
            {
                ApplyControlDarkTheme(c, true);
            }
            return c;
        };

        int y = 12;
        addCtrl(L"BUTTON", L"Enable Piano Key Highlighter", BS_AUTOCHECKBOX, 14, y, 360, 22, IDC_CHK_ENABLED); y += 26;
        addCtrl(L"BUTTON", L"Highlight during transport playback", BS_AUTOCHECKBOX, 14, y, 360, 22, IDC_CHK_PLAYBACK); y += 24;
        addCtrl(L"BUTTON", L"Highlight selected notes while stopped", BS_AUTOCHECKBOX, 14, y, 360, 22, IDC_CHK_SELECTION); y += 24;
        addCtrl(L"BUTTON", L"Highlight notes under edit/scrub cursor while stopped", BS_AUTOCHECKBOX, 14, y, 360, 22, IDC_CHK_SCRUB); y += 24;
        addCtrl(L"BUTTON", L"Scrub highlight only while dragging/moving cursor", BS_AUTOCHECKBOX, 32, y, 348, 22, IDC_CHK_SCRUB_DRAG_ONLY); y += 24;
        addCtrl(L"BUTTON", L"Include secondary editable/visible takes", BS_AUTOCHECKBOX, 14, y, 360, 22, IDC_CHK_SECONDARY_TAKES); y += 24;
        addCtrl(L"BUTTON", L"Use full L/T piano-key geometry (unchecked = row strips)", BS_AUTOCHECKBOX, 14, y, 366, 22, IDC_CHK_PIANO_SHAPE); y += 24;
        addCtrl(L"BUTTON", L"Use native theme piano key sprites (3D bevels && highlights)", BS_AUTOCHECKBOX, 14, y, 368, 22, IDC_CHK_THEME_SPRITES); y += 24;
        addCtrl(L"BUTTON", L"Keep untouched theme color for playback (unchecked = tint)", BS_AUTOCHECKBOX, 32, y, 356, 22, IDC_CHK_NATIVE_PLAYBACK_COLOR); y += 24;
        addCtrl(L"BUTTON", L"Replace REAPER's flat click/preview flash with 3D sprite", BS_AUTOCHECKBOX, 32, y, 356, 22, IDC_CHK_REPLACE_CLICK_FLASH); y += 24;
        addCtrl(L"BUTTON", L"Custom color for mouse-hover key on MIDI roll", BS_AUTOCHECKBOX, 32, y, 356, 22, IDC_CHK_RECOLOR_HOVER); y += 30;

        addCtrl(L"BUTTON", L"", BS_OWNERDRAW, 14, y, 114, 26, IDC_BTN_COL_PLAYBACK);
        addCtrl(L"BUTTON", L"", BS_OWNERDRAW, 136, y, 114, 26, IDC_BTN_COL_SELECTION);
        addCtrl(L"BUTTON", L"", BS_OWNERDRAW, 258, y, 114, 26, IDC_BTN_COL_SCRUB);
        y += 32;
        addCtrl(L"BUTTON", L"", BS_OWNERDRAW, 14, y, 175, 26, IDC_BTN_COL_CLICK);
        addCtrl(L"BUTTON", L"", BS_OWNERDRAW, 197, y, 175, 26, IDC_BTN_COL_HOVER);
        y += 36;

        auto addSlider = [&](int lblId, int sldId, int minV, int maxV)
        {
            addCtrl(L"STATIC", L"", 0, 14, y, 360, 18, lblId); y += 18;
            HWND s = addCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, 10, y, 366, 24, sldId);
            SendMessageW(s, TBM_SETRANGE, TRUE, MAKELPARAM(minV, maxV));
            y += 28;
        };

        addSlider(IDC_LBL_ALPHA_PLAYBACK, IDC_SLD_ALPHA_PLAYBACK, 16, 245);
        addSlider(IDC_LBL_ALPHA_SELECTION, IDC_SLD_ALPHA_SELECTION, 16, 245);
        addSlider(IDC_LBL_ALPHA_SCRUB, IDC_SLD_ALPHA_SCRUB, 16, 245);
        addSlider(IDC_LBL_OFFSET_MS, IDC_SLD_OFFSET_MS, 0, 200); // -100..+100 ms

        addCtrl(L"BUTTON", L"Reset Defaults", BS_PUSHBUTTON, 14, y + 4, 120, 26, IDC_BTN_RESET);

        SyncControlsFromSettings(hwnd);
        return 0;
    }

    case WM_ERASEBKGND:
        if (g_isDarkUi && g_darkBgBrush)
        {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, g_darkBgBrush);
            return 1;
        }
        break;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORDLG:
        if (g_isDarkUi && g_darkBgBrush)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, DARK_TEXT_COL);
            SetBkColor(hdc, DARK_BG_COL);
            return reinterpret_cast<LRESULT>(g_darkBgBrush);
        }
        break;

    case WM_DRAWITEM:
    {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (dis->CtlID == IDC_BTN_COL_PLAYBACK)
        {
            DrawColorSwatch(dis, g_settings.playbackColor, L"Playback");
            return TRUE;
        }
        if (dis->CtlID == IDC_BTN_COL_SELECTION)
        {
            DrawColorSwatch(dis, g_settings.selectionColor, L"Selection");
            return TRUE;
        }
        if (dis->CtlID == IDC_BTN_COL_SCRUB)
        {
            DrawColorSwatch(dis, g_settings.scrubColor, L"Scrub");
            return TRUE;
        }
        if (dis->CtlID == IDC_BTN_COL_CLICK)
        {
            DrawColorSwatch(dis, g_settings.clickColor, L"Click / Preview");
            return TRUE;
        }
        if (dis->CtlID == IDC_BTN_COL_HOVER)
        {
            DrawColorSwatch(dis, g_settings.hoverColor, L"Mouse Hover");
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
    {
        const int id = LOWORD(wParam);
        switch (id)
        {
        case IDC_CHK_ENABLED:
            g_settings.enabled = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_PLAYBACK:
            g_settings.highlightPlayback = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_SELECTION:
            g_settings.highlightSelection = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_SCRUB:
            g_settings.highlightScrub = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_SCRUB_DRAG_ONLY:
            g_settings.scrubOnlyWhileDragging = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_SECONDARY_TAKES:
            g_settings.includeSecondaryTakes = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_PIANO_SHAPE:
            g_settings.usePianoKeyShape = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_THEME_SPRITES:
            g_settings.useThemeSprites = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_NATIVE_PLAYBACK_COLOR:
            g_settings.useNativePlaybackColor = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_REPLACE_CLICK_FLASH:
            g_settings.replaceClickFlash = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_CHK_RECOLOR_HOVER:
            g_settings.recolorHoverKey = (IsDlgButtonChecked(hwnd, id) == BST_CHECKED);
            NotifyChanged();
            return 0;
        case IDC_BTN_COL_PLAYBACK:
            if (PickColor(hwnd, g_settings.playbackColor))
            {
                // Automatically disable "untouched theme color" when user picks a custom playback color
                g_settings.useNativePlaybackColor = false;
                CheckDlgButton(hwnd, IDC_CHK_NATIVE_PLAYBACK_COLOR, BST_UNCHECKED);
                InvalidateRect(GetDlgItem(hwnd, id), nullptr, TRUE);
                NotifyChanged();
            }
            return 0;
        case IDC_BTN_COL_SELECTION:
            if (PickColor(hwnd, g_settings.selectionColor))
            {
                InvalidateRect(GetDlgItem(hwnd, id), nullptr, TRUE);
                NotifyChanged();
            }
            return 0;
        case IDC_BTN_COL_SCRUB:
            if (PickColor(hwnd, g_settings.scrubColor))
            {
                InvalidateRect(GetDlgItem(hwnd, id), nullptr, TRUE);
                NotifyChanged();
            }
            return 0;
        case IDC_BTN_COL_CLICK:
            if (PickColor(hwnd, g_settings.clickColor))
            {
                g_settings.replaceClickFlash = true;
                CheckDlgButton(hwnd, IDC_CHK_REPLACE_CLICK_FLASH, BST_CHECKED);
                InvalidateRect(GetDlgItem(hwnd, id), nullptr, TRUE);
                NotifyChanged();
            }
            return 0;
        case IDC_BTN_COL_HOVER:
            if (PickColor(hwnd, g_settings.hoverColor))
            {
                g_settings.recolorHoverKey = true;
                CheckDlgButton(hwnd, IDC_CHK_RECOLOR_HOVER, BST_CHECKED);
                InvalidateRect(GetDlgItem(hwnd, id), nullptr, TRUE);
                NotifyChanged();
            }
            return 0;
        case IDC_BTN_RESET:
            g_settings = Settings{};
            SyncControlsFromSettings(hwnd);
            NotifyChanged();
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_HSCROLL:
    {
        HWND sld = reinterpret_cast<HWND>(lParam);
        const int id = GetDlgCtrlID(sld);
        const int pos = static_cast<int>(SendMessageW(sld, TBM_GETPOS, 0, 0));
        if (id == IDC_SLD_ALPHA_PLAYBACK)
        {
            g_settings.playbackAlpha = static_cast<uint8_t>(std::clamp(pos, 16, 245));
        }
        else if (id == IDC_SLD_ALPHA_SELECTION)
        {
            g_settings.selectionAlpha = static_cast<uint8_t>(std::clamp(pos, 16, 245));
        }
        else if (id == IDC_SLD_ALPHA_SCRUB)
        {
            g_settings.scrubAlpha = static_cast<uint8_t>(std::clamp(pos, 16, 245));
        }
        else if (id == IDC_SLD_OFFSET_MS)
        {
            g_settings.playbackOffsetMs = static_cast<double>(pos - 100);
        }
        UpdateLabels(hwnd);
        NotifyChanged();
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_uiFont)
        {
            DeleteObject(g_uiFont);
            g_uiFont = nullptr;
        }
        if (g_darkBgBrush)
        {
            DeleteObject(g_darkBgBrush);
            g_darkBgBrush = nullptr;
        }
        g_settingsHwnd = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void OpenSettingsWindow(HINSTANCE hInst, HWND parentHwnd, std::function<void()> onChanged)
{
    g_onChanged = std::move(onChanged);

    if (g_settingsHwnd && IsWindow(g_settingsHwnd))
    {
        SyncControlsFromSettings(g_settingsHwnd);
        ShowWindow(g_settingsHwnd, SW_SHOW);
        SetForegroundWindow(g_settingsHwnd);
        return;
    }

    static bool classRegistered = false;
    const wchar_t* clsName = L"ReaperPianoKeyHighlightSettingsWnd";
    if (!classRegistered)
    {
        WNDCLASSW wc{};
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = clsName;
        RegisterClassW(&wc);
        classRegistered = true;
    }

    RECT rc{ 0, 0, 404, 604 };
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOOLWINDOW);

    g_settingsHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        clsName,
        L"Piano Key Highlighter Settings",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        parentHwnd, nullptr, hInst, nullptr);

    if (g_settingsHwnd)
    {
        ShowWindow(g_settingsHwnd, SW_SHOW);
        UpdateWindow(g_settingsHwnd);
    }
}

void CloseSettingsWindow()
{
    if (g_settingsHwnd && IsWindow(g_settingsHwnd))
    {
        DestroyWindow(g_settingsHwnd);
    }
    g_settingsHwnd = nullptr;
}

bool IsSettingsWindowHwnd(HWND hwnd)
{
    return hwnd != nullptr && hwnd == g_settingsHwnd;
}

} // namespace rpk
