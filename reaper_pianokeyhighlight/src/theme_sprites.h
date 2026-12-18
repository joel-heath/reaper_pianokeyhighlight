#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace rpk
{

// Straight-alpha BGRA pixel (B=0, G=1, R=2, A=3 in little-endian memory)
struct PixelBGRA
{
    uint8_t b = 0;
    uint8_t g = 0;
    uint8_t r = 0;
    uint8_t a = 0;
};

struct NineSliceSprite
{
    int width = 0;
    int height = 0;
    int leftFixed = 0;
    int topFixed = 0;
    int rightFixed = 0;
    int bottomFixed = 0;
    std::vector<PixelBGRA> pixels; // width * height, straight alpha

    bool Valid() const noexcept { return width > 0 && height > 0 && pixels.size() == static_cast<size_t>(width) * static_cast<size_t>(height); }

    // Samples the 9-sliced sprite at destination pixel (dx, dy) inside a (dstW x dstH) rect.
    PixelBGRA Sample9Slice(int dx, int dy, int dstW, int dstH) const noexcept;
};

class ThemeSprites
{
public:
    // Checks active REAPER theme file, reaper.ini ui_img fallback, & DPI; reloads only on change.
    bool EnsureLoaded(const char* themeFilePathUtf8, const char* resourcePathUtf8, int dpi);

    // Rebuilds hue-shifted variants for playback/scrub/selection/click/hover when colors or toggles change.
    void EnsureColorVariants(bool useNativePlayback, COLORREF playCol, COLORREF scrubCol,
                             COLORREF selCol, COLORREF clickCol, COLORREF hoverCol);

    bool HasWhiteSprites() const noexcept { return m_whiteKeySel.Valid(); }
    bool HasBlackSprites() const noexcept { return m_blackKeySel.Valid(); }
    bool HasNormalWhiteSprite() const noexcept { return m_whiteKeyNorm.Valid(); }

    const NineSliceSprite& WhiteNormal() const noexcept { return m_whiteKeyNorm; }
    const NineSliceSprite& WhiteNativeSelected() const noexcept { return m_whiteKeySel; }
    const NineSliceSprite& BlackNativeSelected() const noexcept { return m_blackKeySel; }
    // modeIdx: 0 = playback, 1 = scrub/paused, 2 = selection, 3 = click/preview flash, 4 = mouse hover
    const NineSliceSprite& WhiteSelected(int modeIdx) const noexcept { return m_whiteVariants[modeIdx]; }
    const NineSliceSprite& BlackSelected(int modeIdx) const noexcept { return m_blackVariants[modeIdx]; }

    const std::string& LoadedThemePath() const noexcept { return m_loadedThemePath; }
    const std::string& ResolvedAssetSource() const noexcept { return m_resolvedAssetSource; }
    int LoadedDpiTier() const noexcept { return m_loadedDpiTier; }

    void Clear();

private:
    static NineSliceSprite MakeHueShifted(const NineSliceSprite& src, COLORREF targetColor);

    std::string m_loadedThemePath;
    std::string m_resolvedAssetSource;
    int m_loadedDpiTier = 0; // 100, 150, 200

    NineSliceSprite m_whiteKeyNorm;
    NineSliceSprite m_whiteKeySel;
    NineSliceSprite m_blackKeySel;

    // 0 = playback, 1 = scrub, 2 = selection, 3 = click/preview flash, 4 = mouse hover
    NineSliceSprite m_whiteVariants[5];
    NineSliceSprite m_blackVariants[5];

    bool m_variantsReady = false;
    bool m_cachedNativePlay = true;
    COLORREF m_cachedPlayCol = 0xFFFFFFFFu;
    COLORREF m_cachedScrubCol = 0xFFFFFFFFu;
    COLORREF m_cachedSelCol = 0xFFFFFFFFu;
    COLORREF m_cachedClickCol = 0xFFFFFFFFu;
    COLORREF m_cachedHoverCol = 0xFFFFFFFFu;
};

} // namespace rpk
