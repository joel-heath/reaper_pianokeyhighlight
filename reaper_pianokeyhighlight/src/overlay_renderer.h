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

namespace rpk
{

// Ultra-lightweight premultiplied-alpha GDI AlphaBlend renderer using a 4x1 32-bit DIB swatch.
class OverlayRenderer
{
public:
    OverlayRenderer() = default;
    ~OverlayRenderer();

    OverlayRenderer(const OverlayRenderer&) = delete;
    OverlayRenderer& operator=(const OverlayRenderer&) = delete;

    // Renders active key highlights onto `hdc`, strictly clipped to `updateRgn` (if non-null)
    // and the piano roll vertical bounds [rulerTopPx, pianoBottomPx].
    void Render(HDC hdc, HRGN updateRgn, const PianoGeometry& geom, const HighlightState& state, const Settings& cfg);

    void Cleanup();

private:
    bool EnsureSwatches(HDC refDC, const Settings& cfg);
    static uint32_t PackPremulBGRA(COLORREF color, uint8_t alpha) noexcept;

    HDC m_swatchDC = nullptr;
    HBITMAP m_swatchBmp = nullptr;
    HBITMAP m_oldBmp = nullptr;
    uint32_t* m_swatchPixels = nullptr;

    COLORREF m_cachedPlayCol = 0xFFFFFFFFu;
    COLORREF m_cachedSelCol = 0xFFFFFFFFu;
    COLORREF m_cachedScrubCol = 0xFFFFFFFFu;
    uint8_t m_cachedPlayAlpha = 0;
    uint8_t m_cachedSelAlpha = 0;
    uint8_t m_cachedScrubAlpha = 0;
};

} // namespace rpk
