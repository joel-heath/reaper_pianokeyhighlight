#include "overlay_renderer.h"

#include <algorithm>
#include <bit>

namespace rpk
{

OverlayRenderer::~OverlayRenderer()
{
    Cleanup();
}

void OverlayRenderer::Cleanup()
{
    if (m_swatchDC)
    {
        if (m_oldBmp)
        {
            SelectObject(m_swatchDC, m_oldBmp);
            m_oldBmp = nullptr;
        }
        DeleteDC(m_swatchDC);
        m_swatchDC = nullptr;
    }
    if (m_swatchBmp)
    {
        DeleteObject(m_swatchBmp);
        m_swatchBmp = nullptr;
    }
    m_swatchPixels = nullptr;
    m_cachedPlayCol = 0xFFFFFFFFu;
    m_cachedSelCol = 0xFFFFFFFFu;
    m_cachedScrubCol = 0xFFFFFFFFu;
}

uint32_t OverlayRenderer::PackPremulBGRA(COLORREF color, uint8_t alpha) noexcept
{
    const uint32_t r = GetRValue(color);
    const uint32_t g = GetGValue(color);
    const uint32_t b = GetBValue(color);
    const uint32_t a = alpha;

    const uint32_t pr = (r * a + 127u) / 255u;
    const uint32_t pg = (g * a + 127u) / 255u;
    const uint32_t pb = (b * a + 127u) / 255u;

    // 32-bit BI_RGB DIB is little-endian BGRA (0xAARRGGBB)
    return (a << 24u) | (pr << 16u) | (pg << 8u) | pb;
}

bool OverlayRenderer::EnsureSwatches(HDC refDC, const Settings& cfg)
{
    if (!m_swatchDC)
    {
        m_swatchDC = CreateCompatibleDC(refDC);
        if (!m_swatchDC) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 4;
        bmi.bmiHeader.biHeight = -1; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        m_swatchBmp = CreateDIBSection(m_swatchDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!m_swatchBmp || !bits)
        {
            Cleanup();
            return false;
        }

        m_oldBmp = static_cast<HBITMAP>(SelectObject(m_swatchDC, m_swatchBmp));
        m_swatchPixels = static_cast<uint32_t*>(bits);
    }

    if (m_cachedPlayCol != cfg.playbackColor || m_cachedPlayAlpha != cfg.playbackAlpha ||
        m_cachedSelCol != cfg.selectionColor || m_cachedSelAlpha != cfg.selectionAlpha ||
        m_cachedScrubCol != cfg.scrubColor || m_cachedScrubAlpha != cfg.scrubAlpha)
    {
        m_swatchPixels[0] = PackPremulBGRA(cfg.playbackColor, cfg.playbackAlpha);
        m_swatchPixels[1] = PackPremulBGRA(cfg.scrubColor, cfg.scrubAlpha);
        m_swatchPixels[2] = PackPremulBGRA(cfg.selectionColor, cfg.selectionAlpha);
        m_swatchPixels[3] = 0;

        m_cachedPlayCol = cfg.playbackColor;
        m_cachedPlayAlpha = cfg.playbackAlpha;
        m_cachedSelCol = cfg.selectionColor;
        m_cachedSelAlpha = cfg.selectionAlpha;
        m_cachedScrubCol = cfg.scrubColor;
        m_cachedScrubAlpha = cfg.scrubAlpha;
    }

    return true;
}

void OverlayRenderer::Render(HDC hdc, HRGN updateRgn, const PianoGeometry& geom, const HighlightState& state, const Settings& cfg)
{
    if (!hdc || !geom.valid || !geom.supported || !state.Any())
    {
        return;
    }

    if (!EnsureSwatches(hdc, cfg))
    {
        return;
    }

    const int saved = SaveDC(hdc);

    // Clip to exact update region so partial native paints (e.g., key hover) never double-blend untouched keys!
    if (updateRgn)
    {
        SelectClipRgn(hdc, updateRgn);
    }
    // Always clip strictly to the piano keys vertical band (never touch ruler or CC lane selectors)
    IntersectClipRect(hdc, 0, geom.rulerTopPx, geom.clientWidth, geom.pianoBottomPx);

    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    const PitchMask combined = state.playback | state.scrub | state.selection;

    auto drawWord = [&](uint64_t bits, int basePitch)
    {
        while (bits != 0)
        {
            const int bitIdx = std::countr_zero(bits);
            bits &= (bits - 1);
            const int pitch = basePitch + bitIdx;

            // Priority: Playback (0) > Scrub (1) > Selection (2)
            int swatchIdx = 2;
            if (state.playback.Test(pitch)) swatchIdx = 0;
            else if (state.scrub.Test(pitch)) swatchIdx = 1;

            const KeyVisualRects kr = geom.GetKeyRects(pitch, cfg.usePianoKeyShape);
            for (int i = 0; i < kr.count; ++i)
            {
                const RECT& r = kr.rects[i];
                const int w = r.right - r.left;
                const int h = r.bottom - r.top;
                if (w > 0 && h > 0)
                {
                    AlphaBlend(hdc, r.left, r.top, w, h, m_swatchDC, swatchIdx, 0, 1, 1, bf);
                }
            }
        }
    };

    drawWord(combined.lo, 0);
    drawWord(combined.hi, 64);

    if (saved != 0)
    {
        RestoreDC(hdc, saved);
    }
}

} // namespace rpk
