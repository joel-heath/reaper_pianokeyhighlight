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
        if (m_oldSwatchBmp)
        {
            SelectObject(m_swatchDC, m_oldSwatchBmp);
            m_oldSwatchBmp = nullptr;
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

    if (m_keyDC)
    {
        if (m_oldKeyBmp)
        {
            SelectObject(m_keyDC, m_oldKeyBmp);
            m_oldKeyBmp = nullptr;
        }
        DeleteDC(m_keyDC);
        m_keyDC = nullptr;
    }
    if (m_keyBmp)
    {
        DeleteObject(m_keyBmp);
        m_keyBmp = nullptr;
    }
    m_keyPixels = nullptr;
    m_keyBufW = 0;
    m_keyBufH = 0;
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
        bmi.bmiHeader.biHeight = -1;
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

        m_oldSwatchBmp = static_cast<HBITMAP>(SelectObject(m_swatchDC, m_swatchBmp));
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

bool OverlayRenderer::EnsureKeyBuffer(HDC refDC, int minW, int minH)
{
    if (minW <= 0 || minH <= 0) return false;
    if (m_keyDC && m_keyPixels && m_keyBufW >= minW && m_keyBufH >= minH)
    {
        return true;
    }

    const int newW = std::max(minW, std::max(m_keyBufW, 256));
    const int newH = std::max(minH, std::max(m_keyBufH, 64));

    if (!m_keyDC)
    {
        m_keyDC = CreateCompatibleDC(refDC);
        if (!m_keyDC) return false;
    }
    if (m_oldKeyBmp)
    {
        SelectObject(m_keyDC, m_oldKeyBmp);
        m_oldKeyBmp = nullptr;
    }
    if (m_keyBmp)
    {
        DeleteObject(m_keyBmp);
        m_keyBmp = nullptr;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = newW;
    bmi.bmiHeader.biHeight = -newH; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    m_keyBmp = CreateDIBSection(m_keyDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_keyBmp || !bits)
    {
        m_keyPixels = nullptr;
        m_keyBufW = 0;
        m_keyBufH = 0;
        return false;
    }

    m_oldKeyBmp = static_cast<HBITMAP>(SelectObject(m_keyDC, m_keyBmp));
    m_keyPixels = static_cast<PixelBGRA*>(bits);
    m_keyBufW = newW;
    m_keyBufH = newH;
    return true;
}

void OverlayRenderer::DrawWhiteKeySprite(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx, const ThemeSprites& sprites)
{
    RECT fullRc{};
    KeyVisualRects drawRects{};
    if (!geom.GetWhiteKeySpriteLayout(pitch, fullRc, drawRects))
    {
        return;
    }

    const int fullW = fullRc.right - fullRc.left;
    const int fullH = fullRc.bottom - fullRc.top;
    if (fullW <= 0 || fullH <= 0) return;

    const NineSliceSprite& sprSel = sprites.WhiteSelected(modeIdx);
    if (!sprSel.Valid()) return;
    const bool hasNorm = sprites.HasNormalWhiteSprite();
    const NineSliceSprite& sprNorm = sprites.WhiteNormal();

    for (int ri = 0; ri < drawRects.count; ++ri)
    {
        const RECT& r = drawRects.rects[ri];
        const int w = r.right - r.left;
        const int h = r.bottom - r.top;
        if (w <= 0 || h <= 0 || !EnsureKeyBuffer(hdc, w, h)) continue;

        // Read REAPER's freshly painted key pixels so we preserve C3/C4/C5 text & black-key drop shadows
        BitBlt(m_keyDC, 0, 0, w, h, hdc, r.left, r.top, SRCCOPY);

        const int offX = r.left - fullRc.left;
        const int offY = r.top - fullRc.top;

        for (int ly = 0; ly < h; ++ly)
        {
            PixelBGRA* row = &m_keyPixels[static_cast<size_t>(ly) * static_cast<size_t>(m_keyBufW)];
            const int fy = offY + ly;
            for (int lx = 0; lx < w; ++lx)
            {
                const int fx = offX + lx;
                const PixelBGRA s = sprSel.Sample9Slice(fx, fy, fullW, fullH);
                if (s.a == 0) continue;

                const PixelBGRA d = row[lx];

                uint8_t outR = s.r;
                uint8_t outG = s.g;
                uint8_t outB = s.b;

                // Preserve neutral-gray darkening (octave labels like "C4" and soft 3D black-key shadows)
                // without double-darkening if the key is already hovered/colored by REAPER.
                if (hasNorm)
                {
                    const int maxD = std::max({ d.r, d.g, d.b });
                    const int minD = std::min({ d.r, d.g, d.b });
                    if (maxD - minD < 24)
                    {
                        const PixelBGRA wn = sprNorm.Sample9Slice(fx, fy, fullW, fullH);
                        const int lumaD = (d.r * 77 + d.g * 150 + d.b * 29) >> 8;
                        const int lumaW = (wn.r * 77 + wn.g * 150 + wn.b * 29) >> 8;
                        if (lumaW > 24 && lumaD + 6 < lumaW)
                        {
                            const int scale = std::clamp((lumaD * 256) / lumaW, 0, 256);
                            outR = static_cast<uint8_t>((s.r * scale) >> 8);
                            outG = static_cast<uint8_t>((s.g * scale) >> 8);
                            outB = static_cast<uint8_t>((s.b * scale) >> 8);
                        }
                    }
                }

                if (s.a == 255)
                {
                    row[lx] = PixelBGRA{ outB, outG, outR, 255 };
                }
                else
                {
                    const uint32_t a = s.a;
                    const uint32_t inv = 255u - a;
                    row[lx].r = static_cast<uint8_t>((outR * a + d.r * inv + 127u) / 255u);
                    row[lx].g = static_cast<uint8_t>((outG * a + d.g * inv + 127u) / 255u);
                    row[lx].b = static_cast<uint8_t>((outB * a + d.b * inv + 127u) / 255u);
                    row[lx].a = 255;
                }
            }
        }

        BitBlt(hdc, r.left, r.top, w, h, m_keyDC, 0, 0, SRCCOPY);
    }
}

void OverlayRenderer::DrawBlackKeySprite(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx, const ThemeSprites& sprites)
{
    int rowTop = 0, rowBot = 0;
    if (!geom.GetPitchRowY(pitch, rowTop, rowBot)) return;

    const NineSliceSprite& spr = sprites.BlackSelected(modeIdx);
    if (!spr.Valid()) return;

    const int fullTop = rowTop - geom.blackKeyTopOverhangPx;
    const int fullBot = rowBot + geom.blackKeyBottomOverhangPx;
    const int fullW = std::clamp(geom.blackKeyRightX, 0, geom.clientWidth);
    const int fullH = fullBot - fullTop;
    if (fullW <= 0 || fullH <= 0) return;

    const int clipTop = std::clamp(fullTop, geom.rulerTopPx, geom.pianoBottomPx);
    const int clipBot = std::clamp(fullBot, geom.rulerTopPx, geom.pianoBottomPx);
    const int h = clipBot - clipTop;
    const int w = fullW;
    if (w <= 0 || h <= 0 || !EnsureKeyBuffer(hdc, w, h)) return;

    BitBlt(m_keyDC, 0, 0, w, h, hdc, 0, clipTop, SRCCOPY);

    const int offY = clipTop - fullTop;
    for (int ly = 0; ly < h; ++ly)
    {
        PixelBGRA* row = &m_keyPixels[static_cast<size_t>(ly) * static_cast<size_t>(m_keyBufW)];
        const int fy = offY + ly;
        for (int lx = 0; lx < w; ++lx)
        {
            const PixelBGRA s = spr.Sample9Slice(lx, fy, fullW, fullH);
            if (s.a == 0) continue;
            if (s.a == 255)
            {
                row[lx] = s;
            }
            else
            {
                const PixelBGRA d = row[lx];
                const uint32_t a = s.a;
                const uint32_t inv = 255u - a;
                row[lx].r = static_cast<uint8_t>((s.r * a + d.r * inv + 127u) / 255u);
                row[lx].g = static_cast<uint8_t>((s.g * a + d.g * inv + 127u) / 255u);
                row[lx].b = static_cast<uint8_t>((s.b * a + d.b * inv + 127u) / 255u);
                row[lx].a = 255;
            }
        }
    }

    BitBlt(hdc, 0, clipTop, w, h, m_keyDC, 0, 0, SRCCOPY);
}

void OverlayRenderer::DrawFlatKey(HDC hdc, const PianoGeometry& geom, int pitch, int modeIdx, bool usePianoShape)
{
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    const KeyVisualRects kr = geom.GetKeyRects(pitch, usePianoShape);
    for (int i = 0; i < kr.count; ++i)
    {
        const RECT& r = kr.rects[i];
        const int w = r.right - r.left;
        const int h = r.bottom - r.top;
        if (w > 0 && h > 0)
        {
            AlphaBlend(hdc, r.left, r.top, w, h, m_swatchDC, modeIdx, 0, 1, 1, bf);
        }
    }
}

void OverlayRenderer::Render(HDC hdc, HRGN updateRgn, const PianoGeometry& geom, const HighlightState& state,
                             const Settings& cfg, const ThemeSprites* themeSprites)
{
    if (!hdc || !geom.valid || !geom.supported || !state.Any())
    {
        return;
    }

    const bool useWhiteSprites = cfg.useThemeSprites && cfg.usePianoKeyShape && !geom.isNamedNotes &&
                                 themeSprites && themeSprites->HasWhiteSprites();
    const bool useBlackSprites = cfg.useThemeSprites && cfg.usePianoKeyShape && !geom.isNamedNotes &&
                                 themeSprites && themeSprites->HasBlackSprites();

    if ((!useWhiteSprites || !useBlackSprites) && !EnsureSwatches(hdc, cfg))
    {
        return;
    }

    const int saved = SaveDC(hdc);

    // Clip to exact update region so partial native paints (e.g., key hover) never double-blend untouched keys
    if (updateRgn)
    {
        SelectClipRgn(hdc, updateRgn);
    }
    IntersectClipRect(hdc, 0, geom.rulerTopPx, geom.clientWidth, geom.pianoBottomPx);

    const PitchMask combined = state.playback | state.scrub | state.selection;

    auto modeForPitch = [&](int pitch) -> int
    {
        if (state.playback.Test(pitch)) return 0;
        if (state.scrub.Test(pitch)) return 1;
        return 2;
    };

    // Pass 1: White keys (or all keys in strip/named-notes mode)
    auto runPass = [&](bool drawBlackPass)
    {
        auto processWord = [&](uint64_t bits, int basePitch)
        {
            while (bits != 0)
            {
                const int bitIdx = std::countr_zero(bits);
                bits &= (bits - 1);
                const int pitch = basePitch + bitIdx;
                const bool isBlack = PianoGeometry::IsBlackKey(pitch);
                if (isBlack != drawBlackPass) continue;

                const int modeIdx = modeForPitch(pitch);
                if (!isBlack)
                {
                    if (useWhiteSprites) DrawWhiteKeySprite(hdc, geom, pitch, modeIdx, *themeSprites);
                    else DrawFlatKey(hdc, geom, pitch, modeIdx, cfg.usePianoKeyShape);
                }
                else
                {
                    if (useBlackSprites) DrawBlackKeySprite(hdc, geom, pitch, modeIdx, *themeSprites);
                    else DrawFlatKey(hdc, geom, pitch, modeIdx, cfg.usePianoKeyShape);
                }
            }
        };
        processWord(combined.lo, 0);
        processWord(combined.hi, 64);
    };

    runPass(false); // white keys first
    runPass(true);  // black keys on top (clean 3D rounded corners over adjacent white keys)

    if (saved != 0)
    {
        RestoreDC(hdc, saved);
    }
}

} // namespace rpk
