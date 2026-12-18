#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace rpk
{

struct KeyVisualRects
{
    int count = 0;      // 0 (not visible), 1 (black key or strip), or 2 (white key L/T shape)
    RECT rects[2]{};
};

struct PianoGeometry
{
    bool valid = false;
    bool supported = false;      // false when in Event List, Notation, or Hide Unused/Unnamed rows
    bool isNamedNotes = false;   // true when in Named Notes mode (always draw uniform strips)
    bool needsVisualScan = true; // true until rulerTopPx & blackKeyRightX are scanned from painted pixels

    int clientWidth = 0;
    int clientHeight = 0;
    int dpi = 96;

    int rulerTopPx = 64;
    int pianoBottomPx = 0;
    int blackKeyRightX = 0;
    int blackKeyTopOverhangPx = 0;
    int blackKeyBottomOverhangPx = 0;
    double lastScannedRowHeight = 0.0;

    double rowHeightPx = 16.0;
    double scrollOffsetPx = 0.0; // pixel distance from top of pitch 127 to rulerTopPx

    // Raw diagnostic telemetry (for Console diagnostics dump)
    bool scrollInfoOk = false;
    double scrollUnitsPerRow = 100.0;
    SCROLLINFO lastScrollInfo{};
    bool cfgEditViewOk = false;
    int cfgTopPitch = 127;
    double cfgPixelsPerPitch = 16.0;
    int vellaneTotalPx = 0;
    std::string lastCfgLine;
    void* lastTake = nullptr;

    void MarkFullDirty() noexcept
    {
        needsVisualScan = true;
        cfgEditViewOk = false;
    }

    // Refreshes mode, chunk fallback, client dimensions, and scrollbar metrics.
    // Expensive chunk parsing only runs when take changed or cfgEditViewOk == false (never per vblank).
    void Refresh(HWND editorHwnd, HWND midiviewHwnd, HWND pianoHwnd, bool forceChunkRefresh = false);

    // Ultra-cheap scroll/size-only refresh (safe on WM_VSCROLL / WM_MOUSEWHEEL / WM_PAINT).
    void RefreshScrollFast(HWND editorHwnd, HWND midiviewHwnd, HWND pianoHwnd);

    // One-shot pixel scan of the freshly painted piano pane to lock exact rulerTopPx & blackKey metrics.
    // Only reads pixels strictly inside [validMinX, validMaxX) x [validMinY, validMaxY).
    void ScanVisualMetricsFromDC(HDC hdc, int validMinX, int validMinY, int validMaxX, int validMaxY);

    // Returns vertical [yTop, yBottom] strip for a MIDI pitch (0..127) in client coordinates.
    bool GetPitchRowY(int pitch, int& outTop, int& outBottom) const noexcept;

    // Computes 1 or 2 non-overlapping visual rects for a MIDI pitch (clipped to piano roll bounds).
    KeyVisualRects GetKeyRects(int pitch, bool usePianoShape) const noexcept;

    // Computes the unclipped full-width white-key sprite frame [0, rightTopRaw, clientWidth, rightBot]
    // and its exact visible sub-rects (excluding adjacent black keys) for 9-slice theme sprite rendering.
    bool GetWhiteKeySpriteLayout(int pitch, RECT& outFullFrame, KeyVisualRects& outDrawRects) const noexcept;

    // Computes the union bounding rect for a set of changed pitches (for minimal InvalidateRect).
    bool ComputeDirtyRect(uint64_t diffLo, uint64_t diffHi, bool usePianoShape, RECT& outRect) const noexcept;

    static bool IsBlackKey(int pitch) noexcept
    {
        const int s = pitch % 12;
        return s == 1 || s == 3 || s == 6 || s == 8 || s == 10;
    }
};

} // namespace rpk
