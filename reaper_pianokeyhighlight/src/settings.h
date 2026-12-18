#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <functional>

namespace rpk
{

struct Settings
{
    bool enabled = true;
    bool highlightPlayback = true;
    bool highlightSelection = true;
    bool highlightScrub = true;
    bool scrubOnlyWhileDragging = false;
    bool includeSecondaryTakes = true;
    bool usePianoKeyShape = true;        // true = L/T piano key geometry, false = uniform horizontal rows
    bool useThemeSprites = true;         // true = render active theme's piano_*_key_sel.png sprites
    bool useNativePlaybackColor = true;  // true = untouched native theme sprite color for playback
    bool replaceClickFlash = true;       // true = replace REAPER's flat midi_noteon_flash with 3D theme sprite
    bool recolorHoverKey = false;        // true = recolor REAPER's native mouse-hover key sprite

    // Colors stored as Win32 COLORREF (0x00BBGGRR)
    COLORREF playbackColor = RGB(56, 189, 248);   // Vibrant sky cyan-blue
    COLORREF selectionColor = RGB(250, 204, 21);  // Warm amber-gold
    COLORREF scrubColor = RGB(74, 222, 128);      // Crisp emerald green
    COLORREF clickColor = RGB(254, 193, 58);      // Reapertips warm amber-orange
    COLORREF hoverColor = RGB(168, 85, 247);      // Crisp violet (used when recolorHoverKey is enabled)

    // Alpha 0..255 (semi-transparent so native theme hover/click remains visible)
    uint8_t playbackAlpha = 135;
    uint8_t selectionAlpha = 115;
    uint8_t scrubAlpha = 125;

    // Optional timing offset in milliseconds (+ = earlier, - = later), default 0
    double playbackOffsetMs = 0.0;
};

extern Settings g_settings;

void LoadSettings();
void SaveSettings();

// Non-modal Win32 settings dialog
void OpenSettingsWindow(HINSTANCE hInst, HWND parentHwnd, std::function<void()> onChanged);
void CloseSettingsWindow();
bool IsSettingsWindowHwnd(HWND hwnd);

} // namespace rpk
