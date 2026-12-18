#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

#include "note_cache.h"
#include "piano_geometry.h"
#include "settings.h"
#include "theme_sprites.h"

namespace rpk
{

// Composites highlighted piano keys using either:
// 1. Native REAPER theme 9-slice sprites (piano_white_key_sel.png / piano_black_key_sel.png)
//    with automatic C3/C4/C5 label & black-key drop-shadow preservation, or
// 2. Fallback premultiplied-alpha GDI AlphaBlend overlay (for flat themes / strip mode / named notes).
class OverlayRenderer
{
public:
    OverlayRenderer() = default;
    ~OverlayRenderer();

    OverlayRenderer(const OverlayRenderer&) = delete;
    OverlayRenderer& operator=(const OverlayRenderer&) = delete;

    // Ensures an offscreen full-frame 32-bit DIB DC of at least (minW x minH) for atomic BitBlt compositing.
    HDC EnsureFrameBuffer(HDC refDC, int minW, int minH);

    // Scans two 1px columns of the freshly painted piano pane to detect:
    //  - outFlashMask: keys REAPER just filled with its flat solid `midi_noteon_flash` color
    //  - outHoverMask: keys REAPER just painted with its native selected/hover theme sprite
    void DetectNativeKeys(HDC hdc, HRGN updateRgn, const PianoGeometry& geom,
                          COLORREF flashCol, bool detectFlash,
                          const ThemeSprites* themeSprites, bool detectHover,
                          PitchMask& outFlashMask, PitchMask& outHoverMask);

    // Renders active key highlights onto `hdc`, strictly clipped to `updateRgn` (if non-null)
    // and the piano roll vertical bounds [rulerTopPx, pianoBottomPx].
    void Render(HDC hdc, HRGN updateRgn, const PianoGeometry& geom, const HighlightState& state,
                const PitchMask& flashMask, const PitchMask& hoverMask, COLORREF flashCol,
                const Settings& cfg, const ThemeSprites* themeSprites);

    void Cleanup();

private:
    bool EnsureSwatches(HDC refDC, const Settings& cfg);
    bool EnsureKeyBuffer(HDC refDC, int minW, int minH);
    void DrawWhiteKeySprite(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx,
                            COLORREF flashCol, const ThemeSprites& sprites);
    void DrawBlackKeySprite(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx, const ThemeSprites& sprites);
    void DrawFlatKey(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx, bool usePianoShape);
    static uint32_t PackPremulBGRA(COLORREF color, uint8_t alpha) noexcept;

    // Flat AlphaBlend 4x1 swatch DIB
    HDC m_swatchDC = nullptr;
    HBITMAP m_swatchBmp = nullptr;
    HBITMAP m_oldSwatchBmp = nullptr;
    uint32_t* m_swatchPixels = nullptr;

    COLORREF m_cachedPlayCol = 0xFFFFFFFFu;
    COLORREF m_cachedSelCol = 0xFFFFFFFFu;
    COLORREF m_cachedScrubCol = 0xFFFFFFFFu;
    uint8_t m_cachedPlayAlpha = 0;
    uint8_t m_cachedSelAlpha = 0;
    uint8_t m_cachedScrubAlpha = 0;

    // Reusable per-key 32-bit BGRA scratch DIB for 9-slice theme sprite compositing
    HDC m_keyDC = nullptr;
    HBITMAP m_keyBmp = nullptr;
    HBITMAP m_oldKeyBmp = nullptr;
    PixelBGRA* m_keyPixels = nullptr;
    int m_keyBufW = 0;
    int m_keyBufH = 0;

    // Reusable full-pane offscreen backbuffer for atomic zero-flicker BitBlt presentation
    HDC m_frameDC = nullptr;
    HBITMAP m_frameBmp = nullptr;
    HBITMAP m_oldFrameBmp = nullptr;
    int m_frameBufW = 0;
    int m_frameBufH = 0;
};

} // namespace rpk
