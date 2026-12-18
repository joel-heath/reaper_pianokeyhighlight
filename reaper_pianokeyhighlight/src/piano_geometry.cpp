#include "piano_geometry.h"
#include "reaper_api.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rpk
{

namespace
{

int QueryWindowDpi(HWND hwnd)
{
    using GetDpiForWindow_t = UINT(WINAPI*)(HWND);
    static GetDpiForWindow_t fnGetDpiForWindow = []() -> GetDpiForWindow_t
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindow_t>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
    }();

    if (fnGetDpiForWindow && hwnd)
    {
        const UINT d = fnGetDpiForWindow(hwnd);
        if (d >= 48 && d <= 576) return static_cast<int>(d);
    }

    int dpi = 96;
    if (hwnd)
    {
        HDC hdc = GetDC(hwnd);
        if (hdc)
        {
            dpi = GetDeviceCaps(hdc, LOGPIXELSY);
            ReleaseDC(hwnd, hdc);
        }
    }
    return dpi > 0 ? dpi : 96;
}

int ColorManhattanDist(COLORREF a, COLORREF b)
{
    return std::abs(static_cast<int>(GetRValue(a)) - static_cast<int>(GetRValue(b))) +
           std::abs(static_cast<int>(GetGValue(a)) - static_cast<int>(GetGValue(b))) +
           std::abs(static_cast<int>(GetBValue(a)) - static_cast<int>(GetBValue(b)));
}

BOOL TryVertScrollInfo(HWND hwnd, SCROLLINFO& si)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    si = {};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    if (g_api.CoolSB_GetScrollInfo && g_api.CoolSB_GetScrollInfo(hwnd, SB_VERT, &si))
    {
        if (si.nMax > si.nMin) return TRUE;
    }
    si = {};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    if (::GetScrollInfo(hwnd, SB_VERT, &si))
    {
        if (si.nMax > si.nMin) return TRUE;
    }
    return FALSE;
}

BOOL GetVertScrollInfo(HWND editorHwnd, HWND midiviewHwnd, HWND pianoHwnd, SCROLLINFO& si)
{
    if (TryVertScrollInfo(midiviewHwnd, si)) return TRUE;
    if (TryVertScrollInfo(pianoHwnd, si)) return TRUE;
    if (TryVertScrollInfo(editorHwnd, si)) return TRUE;
    si = {};
    return FALSE;
}

bool ParseTakeVerticalChunk(void* take, int& outTopPitch, double& outPixelsPerPitch, int& outVellaneTotalPx, std::string& outRawLine)
{
    if (!take || !g_api.GetMediaItemTake_Item || !g_api.GetItemStateChunk)
    {
        return false;
    }

    void* item = g_api.GetMediaItemTake_Item(take);
    if (!item) return false;

    int activeTakeIdx = 0;
    if (g_api.CountTakes && g_api.GetTake)
    {
        const int nTakes = g_api.CountTakes(item);
        for (int i = 0; i < nTakes; ++i)
        {
            if (g_api.GetTake(item, i) == take)
            {
                activeTakeIdx = i;
                break;
            }
        }
    }

    static std::string chunkBuf;
    if (chunkBuf.size() < 262144) chunkBuf.resize(262144);

    bool gotChunk = false;
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        chunkBuf[0] = '\0';
        if (!g_api.GetItemStateChunk(item, &chunkBuf[0], static_cast<int>(chunkBuf.size()), false))
        {
            return false;
        }
        const size_t len = std::strlen(chunkBuf.c_str());
        if (len + 4 < chunkBuf.size() || chunkBuf.size() >= (8u * 1024u * 1024u))
        {
            gotChunk = true;
            break;
        }
        chunkBuf.resize(chunkBuf.size() * 2);
    }
    if (!gotChunk) return false;

    int currentTake = 0;
    const char* matchedLine = nullptr;
    size_t matchedLen = 0;
    const char* fallbackLine = nullptr;
    size_t fallbackLen = 0;
    int vellaneActiveSum = 0;
    int vellaneFallbackSum = 0;

    const char* p = chunkBuf.c_str();
    while (*p)
    {
        const char* lineStart = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        const char* lineEnd = p;
        while (*p == '\n' || *p == '\r') ++p;

        while (lineStart < lineEnd && (*lineStart == ' ' || *lineStart == '\t')) ++lineStart;
        const size_t len = static_cast<size_t>(lineEnd - lineStart);

        if (len >= 4 && std::strncmp(lineStart, "TAKE", 4) == 0 && (len == 4 || lineStart[4] == ' '))
        {
            ++currentTake;
        }
        else if (len > 12 && std::strncmp(lineStart, "CFGEDITVIEW ", 12) == 0)
        {
            if (!fallbackLine)
            {
                fallbackLine = lineStart;
                fallbackLen = len;
            }
            if (currentTake == activeTakeIdx && !matchedLine)
            {
                matchedLine = lineStart;
                matchedLen = len;
            }
        }
        else if (len > 8 && std::strncmp(lineStart, "VELLANE ", 8) == 0)
        {
            // VELLANE <type> <me_height> <inline_height>
            std::string vl(lineStart + 8, len - 8);
            char* e1 = nullptr;
            std::strtol(vl.c_str(), &e1, 10);
            if (e1 && e1 != vl.c_str())
            {
                char* e2 = nullptr;
                const long h = std::strtol(e1, &e2, 10);
                if (e2 != e1 && h > 0 && h < 4000)
                {
                    if (currentTake == activeTakeIdx) vellaneActiveSum += static_cast<int>(h);
                    else if (currentTake == 0) vellaneFallbackSum += static_cast<int>(h);
                }
            }
        }
    }

    const char* useLine = matchedLine ? matchedLine : fallbackLine;
    const size_t useLen = matchedLine ? matchedLen : fallbackLen;
    if (!useLine) return false;

    outRawLine.assign(useLine, useLen);
    outVellaneTotalPx = matchedLine ? vellaneActiveSum : vellaneFallbackSum;

    // CFGEDITVIEW <leftTick> <hZoom> <topPitchOffset> <pixelsPerPitch> ...
    const char* ptr = outRawLine.c_str() + 12;
    char* e1 = nullptr;
    (void)std::strtod(ptr, &e1);
    if (e1 == ptr) return false;

    char* e2 = nullptr;
    (void)std::strtod(e1, &e2);
    if (e2 == e1) return false;

    char* e3 = nullptr;
    const double topPitchOffs = std::strtod(e2, &e3);
    if (e3 == e2) return false;

    char* e4 = nullptr;
    const double pxPerPitch = std::strtod(e3, &e4);
    if (e4 == e3 || pxPerPitch <= 0.5 || pxPerPitch > 512.0) return false;

    outTopPitch = std::clamp(static_cast<int>(std::round(127.0 - topPitchOffs)), 0, 127);
    outPixelsPerPitch = pxPerPitch;
    return true;
}

int DetectRulerTopFromDC(HDC hdc, int validMaxX, int h)
{
    if (!hdc || validMaxX < 24 || h < 100) return -1;

    const int xs[3] = { std::max(2, validMaxX - 4), std::max(2, validMaxX - 8), std::max(2, validMaxX - 16) };
    COLORREF hdr[3]{};
    for (int k = 0; k < 3; ++k)
    {
        hdr[k] = GetPixel(hdc, xs[k], 6);
        if (hdr[k] == CLR_INVALID) return -1;
    }

    auto rowDiffers = [&](int y) -> bool
    {
        int hits = 0;
        for (int k = 0; k < 3; ++k)
        {
            const COLORREF c = GetPixel(hdc, xs[k], y);
            if (c != CLR_INVALID && ColorManhattanDist(c, hdr[k]) >= 40)
            {
                ++hits;
            }
        }
        return hits >= 2;
    };

    const int maxY = std::min(240, h - 12);
    for (int y = 20; y <= maxY; ++y)
    {
        if (!rowDiffers(y)) continue;
        int sustained = 1;
        for (int dy = 1; dy < 8; ++dy)
        {
            if (rowDiffers(y + dy)) ++sustained;
        }
        if (sustained >= 6)
        {
            return y;
        }
    }
    return -1;
}

struct BlackKeyVisualMetrics
{
    int rightX = -1;
    int topOverhangPx = 0;
    int bottomOverhangPx = 0;
};

bool IsDarkNeutral(COLORREF c)
{
    const int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    return std::max({ r, g, b }) <= 95 && (std::max({ r, g, b }) - std::min({ r, g, b })) <= 35;
}

bool IsBrightNeutral(COLORREF c)
{
    const int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    return std::min({ r, g, b }) >= 120 && (std::max({ r, g, b }) - std::min({ r, g, b })) <= 35;
}

BlackKeyVisualMetrics DetectBlackKeyMetricsFromDC(HDC hdc, int w, int rulerTop, int pianoBottom,
                                                  int validMinX, int validMinY, int validMaxX, int validMaxY,
                                                  double rowH, double scrollY)
{
    BlackKeyVisualMetrics out{};
    if (!hdc || w < 24 || rowH < 3.0) return out;
    if (validMinX > w / 4 || validMaxX < (w * 3) / 4) return out;

    const int sampleLeftX = std::clamp(w / 8, validMinX + 2, std::max(validMinX + 2, validMaxX - 10));
    const int sampleRightX = std::min(w - 6, validMaxX - 4);
    if (sampleRightX <= sampleLeftX + 8) return out;

    const int maxOverhang = std::min(4, std::max(0, static_cast<int>(std::floor(rowH * 0.35))));
    const int scanLoY = std::max(rulerTop + 6, validMinY + 6);
    const int scanHiY = std::min(pianoBottom - 6, validMaxY - 6);
    if (scanHiY <= scanLoY) return out;

    int foundCount = 0;
    int rightXs[3]{};
    int topOvers[3]{};
    int botOvers[3]{};

    // Sample up to 3 pristine dark black keys bordered by bright neutral white keys on right, above, and below
    for (int pitch = 126; pitch >= 1 && foundCount < 3; --pitch)
    {
        if (!PianoGeometry::IsBlackKey(pitch)) continue;

        const double yTopF = static_cast<double>(rulerTop) + (127 - pitch) * rowH - scrollY;
        const double yBotF = static_cast<double>(rulerTop) + (128 - pitch) * rowH - scrollY;
        const int rowTop = static_cast<int>(std::floor(yTopF + 0.5));
        const int rowBot = static_cast<int>(std::floor(yBotF + 0.5));
        const int yMid = static_cast<int>(std::floor((yTopF + yBotF) * 0.5));
        const int whiteAboveY = rowTop - std::max(4, static_cast<int>(rowH * 0.55));
        const int whiteBelowY = rowBot + std::max(4, static_cast<int>(rowH * 0.55));

        if (whiteAboveY < scanLoY || whiteBelowY > scanHiY) continue;

        const COLORREF leftCol = GetPixel(hdc, sampleLeftX, yMid);
        const COLORREF rightCol = GetPixel(hdc, sampleRightX, yMid);
        const COLORREF whiteAboveCol = GetPixel(hdc, sampleLeftX, whiteAboveY);
        const COLORREF whiteBelowCol = GetPixel(hdc, sampleLeftX, whiteBelowY);
        if (leftCol == CLR_INVALID || rightCol == CLR_INVALID ||
            whiteAboveCol == CLR_INVALID || whiteBelowCol == CLR_INVALID)
        {
            continue;
        }

        // Strict sanity check: black key is dark neutral, surrounding white keys are bright neutral
        // (eliminates any chance of reading uninitialized black buffer pixels or highlighted/hovered keys)
        if (!IsDarkNeutral(leftCol) || !IsBrightNeutral(rightCol) ||
            !IsBrightNeutral(whiteAboveCol) || !IsBrightNeutral(whiteBelowCol))
        {
            continue;
        }

        // Scan leftward from rightCol until pixels match leftCol (black key right border)
        int edgeX = -1;
        for (int x = sampleRightX - 2; x > sampleLeftX + 4; --x)
        {
            const COLORREF c = GetPixel(hdc, x, yMid);
            if (c == CLR_INVALID) continue;
            if (ColorManhattanDist(c, leftCol) < ColorManhattanDist(c, rightCol))
            {
                int hits = 1;
                for (int dx = 1; dx <= 3 && (x - dx) > sampleLeftX; ++dx)
                {
                    const COLORREF c2 = GetPixel(hdc, x - dx, yMid);
                    if (c2 != CLR_INVALID && ColorManhattanDist(c2, leftCol) < ColorManhattanDist(c2, rightCol))
                    {
                        ++hits;
                    }
                }
                if (hits >= 3)
                {
                    const int cand = x + 1;
                    if (cand >= (w * 35) / 100 && cand <= (w * 85) / 100)
                    {
                        edgeX = cand;
                        break;
                    }
                }
            }
        }
        if (edgeX <= 0) continue;

        // Measure exact bottom overhang (black-key pixels extending below rowBot into white notch below)
        int botOver = 0;
        for (int dy = 0; dy < maxOverhang; ++dy)
        {
            const int py = rowBot + dy;
            if (py >= scanHiY) break;
            const COLORREF c = GetPixel(hdc, sampleLeftX, py);
            if (c != CLR_INVALID && ColorManhattanDist(c, leftCol) < ColorManhattanDist(c, whiteBelowCol))
            {
                ++botOver;
            }
            else
            {
                break;
            }
        }

        // Measure exact top overhang (usually 0px)
        int topOver = 0;
        for (int dy = 1; dy <= maxOverhang; ++dy)
        {
            const int py = rowTop - dy;
            if (py < scanLoY) break;
            const COLORREF c = GetPixel(hdc, sampleLeftX, py);
            if (c != CLR_INVALID && ColorManhattanDist(c, leftCol) < ColorManhattanDist(c, whiteAboveCol))
            {
                ++topOver;
            }
            else
            {
                break;
            }
        }

        rightXs[foundCount] = edgeX;
        topOvers[foundCount] = topOver;
        botOvers[foundCount] = botOver;
        ++foundCount;
    }

    if (foundCount == 0) return out;
    if (foundCount == 3)
    {
        std::sort(rightXs, rightXs + 3);
        std::sort(topOvers, topOvers + 3);
        std::sort(botOvers, botOvers + 3);
        out.rightX = rightXs[1];
        out.topOverhangPx = topOvers[1];
        out.bottomOverhangPx = botOvers[1];
    }
    else
    {
        out.rightX = rightXs[0];
        out.topOverhangPx = topOvers[0];
        out.bottomOverhangPx = botOvers[0];
    }
    return out;
}

} // namespace

void PianoGeometry::Refresh(HWND editorHwnd, HWND midiviewHwnd, HWND pianoHwnd, bool forceChunkRefresh)
{
    valid = false;
    supported = false;
    isNamedNotes = false;

    if (!editorHwnd || !pianoHwnd || !IsWindow(editorHwnd) || !IsWindow(pianoHwnd))
    {
        return;
    }

    // Check MIDI Editor view mode: only Piano Roll (mode == 0) is chromatic/named-note vertically mapped
    if (g_api.MIDIEditor_GetMode)
    {
        const int mode = g_api.MIDIEditor_GetMode(editorHwnd);
        if (mode != 0)
        {
            return;
        }
    }

    // Check view toggle states (only reliable for active MIDI editor, but safe fallback)
    if (g_api.GetToggleCommandStateEx && g_api.MIDIEditor_GetActive && g_api.MIDIEditor_GetActive() == editorHwnd)
    {
        // Suspend highlighting cleanly when rows are folded/hidden (non-chromatic row mapping)
        const int hideUnused = g_api.GetToggleCommandStateEx(MIDI_EDITOR_SECTION_ID, MIDI_CMD_HIDE_UNUSED_NOTE_ROWS);
        const int hideUnusedUnnamed = g_api.GetToggleCommandStateEx(MIDI_EDITOR_SECTION_ID, MIDI_CMD_HIDE_UNUSED_AND_UNNAMED);
        if (hideUnused == 1 || hideUnusedUnnamed == 1)
        {
            return;
        }

        const int namedMode = g_api.GetToggleCommandStateEx(MIDI_EDITOR_SECTION_ID, MIDI_CMD_MODE_NAMED_NOTES);
        isNamedNotes = (namedMode == 1);
    }

    supported = true;

    void* take = g_api.MIDIEditor_GetTake ? g_api.MIDIEditor_GetTake(editorHwnd) : nullptr;
    if (take != lastTake)
    {
        lastTake = take;
        cfgEditViewOk = false;
    }

    if (take && (forceChunkRefresh || !cfgEditViewOk))
    {
        int topP = 127;
        double pxP = 16.0;
        int velSum = 0;
        std::string raw;
        if (ParseTakeVerticalChunk(take, topP, pxP, velSum, raw))
        {
            cfgEditViewOk = true;
            cfgTopPitch = topP;
            cfgPixelsPerPitch = pxP;
            vellaneTotalPx = velSum;
            lastCfgLine = std::move(raw);
        }
    }

    RefreshScrollFast(editorHwnd, midiviewHwnd, pianoHwnd);
}

void PianoGeometry::RefreshScrollFast(HWND editorHwnd, HWND midiviewHwnd, HWND pianoHwnd)
{
    if (!supported || !pianoHwnd || !IsWindow(pianoHwnd))
    {
        valid = false;
        return;
    }

    RECT rc{};
    if (!GetClientRect(pianoHwnd, &rc))
    {
        valid = false;
        return;
    }

    const int newW = rc.right - rc.left;
    const int newH = rc.bottom - rc.top;
    const int newDpi = QueryWindowDpi(pianoHwnd);

    if (newW != clientWidth || newH != clientHeight || newDpi != dpi)
    {
        clientWidth = newW;
        clientHeight = newH;
        dpi = newDpi;
        needsVisualScan = true;
    }

    if (clientWidth <= 4 || clientHeight <= 20)
    {
        valid = false;
        return;
    }

    if (rulerTopPx <= 0 || rulerTopPx >= clientHeight)
    {
        rulerTopPx = static_cast<int>(std::round(64.0 * static_cast<double>(dpi) / 96.0));
    }
    if (blackKeyRightX <= 0 || blackKeyRightX >= clientWidth)
    {
        blackKeyRightX = static_cast<int>(std::round(static_cast<double>(clientWidth) * 0.62));
    }

    SCROLLINFO si{};
    scrollInfoOk = (GetVertScrollInfo(editorHwnd, midiviewHwnd, pianoHwnd, si) != FALSE);
    const UINT prevPage = lastScrollInfo.nPage;
    const int prevMax = lastScrollInfo.nMax;
    lastScrollInfo = si;
    scrollUnitsPerRow = 100.0;

    // If vertical zoom or viewport page changed, immediately refresh CFGEDITVIEW once to pick up new pxPerPitch.
    if (scrollInfoOk && (si.nPage != prevPage || si.nMax != prevMax || !cfgEditViewOk))
    {
        void* take = (editorHwnd && g_api.MIDIEditor_GetTake) ? g_api.MIDIEditor_GetTake(editorHwnd) : nullptr;
        if (take)
        {
            int topP = 127;
            double pxP = 16.0;
            int velSum = 0;
            std::string raw;
            if (ParseTakeVerticalChunk(take, topP, pxP, velSum, raw))
            {
                cfgEditViewOk = true;
                cfgTopPitch = topP;
                cfgPixelsPerPitch = pxP;
                vellaneTotalPx = velSum;
                lastCfgLine = std::move(raw);
                lastTake = take;
            }
        }
    }

    const int rangeSpan = si.nMax - si.nMin;

    if (scrollInfoOk && rangeSpan > 0)
    {
        // REAPER's midiview SB_VERT uses fixed-point hundredths of a note row:
        // nMin=0, nMax=12800 (128 * 100), nPos = topRowOffset * 100, nPage = visibleRows * 100.
        // Detect unitsPerRow cleanly (100.0 for 0..12800, 1.0 for 0..128).
        if (rangeSpan >= 10000 && rangeSpan <= 13500)
        {
            scrollUnitsPerRow = static_cast<double>(rangeSpan) / 128.0; // exact 100.0 for 0..12800
        }
        else if (rangeSpan >= 100 && rangeSpan <= 255)
        {
            scrollUnitsPerRow = static_cast<double>(rangeSpan) / 128.0; // ~1.0 for 0..128
        }
        else
        {
            scrollUnitsPerRow = static_cast<double>(rangeSpan) / 128.0;
        }

        const double dpiScale = static_cast<double>(dpi) / 96.0;
        rowHeightPx = cfgEditViewOk ? cfgPixelsPerPitch : (12.0 * dpiScale);

        const double topRowOffset = static_cast<double>(si.nPos - si.nMin) / scrollUnitsPerRow;
        scrollOffsetPx = topRowOffset * rowHeightPx;

        if (si.nPage > 0)
        {
            const double visibleRows = static_cast<double>(si.nPage) / scrollUnitsPerRow;
            const int visiblePianoH = static_cast<int>(std::ceil(visibleRows * rowHeightPx));
            // Allow up to 1 partial row if REAPER floors nPage, but never bleed into CC lanes
            const int maxBeforeCC = (vellaneTotalPx > 0)
                ? std::max(rulerTopPx, clientHeight - vellaneTotalPx)
                : clientHeight;
            pianoBottomPx = std::min({ clientHeight, maxBeforeCC, rulerTopPx + visiblePianoH + static_cast<int>(std::ceil(rowHeightPx)) });
        }
        else
        {
            pianoBottomPx = std::max(rulerTopPx, clientHeight - vellaneTotalPx);
        }
    }
    else if (cfgEditViewOk)
    {
        // Fallback purely to CFGEDITVIEW chunk data
        rowHeightPx = cfgPixelsPerPitch;
        scrollOffsetPx = static_cast<double>(127 - cfgTopPitch) * rowHeightPx;
        pianoBottomPx = std::max(rulerTopPx, clientHeight - vellaneTotalPx);
    }
    else
    {
        valid = false;
        return;
    }

    // Clamp pianoBottomPx to sensible client bounds
    pianoBottomPx = std::clamp(pianoBottomPx, rulerTopPx, clientHeight);
    valid = (rowHeightPx >= 1.0 && pianoBottomPx > rulerTopPx);
    if (valid && std::abs(rowHeightPx - lastScannedRowHeight) > 0.01)
    {
        needsVisualScan = true;
    }
}

void PianoGeometry::ScanVisualMetricsFromDC(HDC hdc, int validMinX, int validMinY, int validMaxX, int validMaxY)
{
    if (!needsVisualScan || !hdc || !valid)
    {
        return;
    }

    const int clampedMinX = std::clamp(validMinX, 0, clientWidth);
    const int clampedMaxX = std::clamp(validMaxX, clampedMinX, clientWidth);
    const int clampedMinY = std::clamp(validMinY, 0, clientHeight);
    const int clampedMaxY = std::clamp(validMaxY, clampedMinY, clientHeight);

    if (clampedMinY <= 6 && clampedMaxY >= std::min(clientHeight, 120) && clampedMaxX >= clientWidth - 16)
    {
        const int detectedRuler = DetectRulerTopFromDC(hdc, clampedMaxX, clampedMaxY);
        if (detectedRuler > 0 && detectedRuler < clientHeight - 20)
        {
            rulerTopPx = detectedRuler;
            if (scrollInfoOk && lastScrollInfo.nPage > 0 && scrollUnitsPerRow > 0.0)
            {
                const double visibleRows = static_cast<double>(lastScrollInfo.nPage) / scrollUnitsPerRow;
                const int visiblePianoH = static_cast<int>(std::ceil(visibleRows * rowHeightPx));
                const int maxBeforeCC = (vellaneTotalPx > 0)
                    ? std::max(rulerTopPx, clientHeight - vellaneTotalPx)
                    : clientHeight;
                pianoBottomPx = std::min({ clientHeight, maxBeforeCC, rulerTopPx + visiblePianoH + static_cast<int>(std::ceil(rowHeightPx)) });
            }
        }
    }

    bool gotKeyMetrics = isNamedNotes;
    if (!isNamedNotes)
    {
        const BlackKeyVisualMetrics bk = DetectBlackKeyMetricsFromDC(
            hdc, clientWidth, rulerTopPx, pianoBottomPx,
            clampedMinX, clampedMinY, clampedMaxX, clampedMaxY,
            rowHeightPx, scrollOffsetPx);
        if (bk.rightX > 0)
        {
            blackKeyRightX = bk.rightX;
            blackKeyTopOverhangPx = bk.topOverhangPx;
            blackKeyBottomOverhangPx = bk.bottomOverhangPx;
            gotKeyMetrics = true;
        }
    }

    if (gotKeyMetrics)
    {
        lastScannedRowHeight = rowHeightPx;
        needsVisualScan = false;
    }
}

bool PianoGeometry::GetPitchRowY(int pitch, int& outTop, int& outBottom) const noexcept
{
    if (!valid || pitch < 0 || pitch > 127) return false;

    const double topF = static_cast<double>(rulerTopPx) + static_cast<double>(127 - pitch) * rowHeightPx - scrollOffsetPx;
    const double botF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - pitch) * rowHeightPx - scrollOffsetPx;

    outTop = static_cast<int>(std::floor(topF + 0.5));
    outBottom = static_cast<int>(std::floor(botF + 0.5));
    return outBottom > rulerTopPx && outTop < pianoBottomPx;
}

KeyVisualRects PianoGeometry::GetKeyRects(int pitch, bool usePianoShape) const noexcept
{
    KeyVisualRects out{};
    if (!valid || pitch < 0 || pitch > 127) return out;

    const double topF = static_cast<double>(rulerTopPx) + static_cast<double>(127 - pitch) * rowHeightPx - scrollOffsetPx;
    const double botF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - pitch) * rowHeightPx - scrollOffsetPx;

    auto clipRect = [&](int l, int t, int r, int b)
    {
        l = std::clamp(l, 0, clientWidth);
        r = std::clamp(r, 0, clientWidth);
        t = std::clamp(t, rulerTopPx, pianoBottomPx);
        b = std::clamp(b, rulerTopPx, pianoBottomPx);
        if (r > l && b > t && out.count < 2)
        {
            out.rects[out.count++] = RECT{ l, t, r, b };
        }
    };

    const int rowTop = static_cast<int>(std::floor(topF + 0.5));
    const int rowBot = static_cast<int>(std::floor(botF + 0.5));

    if (!usePianoShape || isNamedNotes)
    {
        clipRect(0, rowTop, clientWidth, rowBot);
        return out;
    }

    if (IsBlackKey(pitch))
    {
        const int bkTop = rowTop - blackKeyTopOverhangPx;
        const int bkBot = rowBot + blackKeyBottomOverhangPx;
        clipRect(0, bkTop, blackKeyRightX, bkBot);
        return out;
    }

    // White key: exact non-overlapping partition matching REAPER's piano keyboard layout.
    // REAPER divides C..E (5 semitone rows) into 3 equal white keys (5/3 * h each)
    // and F..B (7 semitone rows) into 4 equal white keys (7/4 * h each) on the right side,
    // preserving the 1px horizontal divider line at the top of each white key and respecting
    // any black-key bevel overhang into the left notch below a black key.
    const int octaveBase = (pitch / 12) * 12;
    const int semi = pitch % 12;

    double rightTopF = topF;
    double rightBotF = botF;

    if (semi <= 4)
    {
        // C (0), D (2), E (4) -> 3 equal keys spanning 5 semitones from bottom of C
        const double cBotF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - octaveBase) * rowHeightPx - scrollOffsetPx;
        const double whiteH = (5.0 / 3.0) * rowHeightPx;
        const int whiteIdx = semi / 2; // 0=C, 1=D, 2=E
        rightBotF = cBotF - static_cast<double>(whiteIdx) * whiteH;
        rightTopF = cBotF - static_cast<double>(whiteIdx + 1) * whiteH;
    }
    else
    {
        // F (5), G (7), A (9), B (11) -> 4 equal keys spanning 7 semitones from bottom of F
        const double fBotF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - (octaveBase + 5)) * rowHeightPx - scrollOffsetPx;
        const double whiteH = (7.0 / 4.0) * rowHeightPx;
        const int whiteIdx = (semi - 5) / 2; // 0=F, 1=G, 2=A, 3=B
        rightBotF = fBotF - static_cast<double>(whiteIdx) * whiteH;
        rightTopF = fBotF - static_cast<double>(whiteIdx + 1) * whiteH;
    }

    // Never extend above pitch 127 (G9 top of keyboard)
    const double topOfPitch127 = static_cast<double>(rulerTopPx) - scrollOffsetPx;
    if (rightTopF < topOfPitch127) rightTopF = topOfPitch127;

    const int rightTopRaw = static_cast<int>(std::floor(rightTopF + 0.5));
    const int rightBot = static_cast<int>(std::floor(rightBotF + 0.5));
    // Preserve the crisp 1px horizontal divider line at rightTopRaw (matches REAPER's native blue highlight)
    const int rightTop = (rightBot - rightTopRaw >= 3) ? (rightTopRaw + 1) : rightTopRaw;

    // Left segment (between black keys): respect adjacent black-key bevel overhang & E/F or B/C top divider
    const bool aboveIsBlack = (pitch < 127) && IsBlackKey(pitch + 1);
    const bool belowIsBlack = (pitch > 0) && IsBlackKey(pitch - 1);

    int leftTop = aboveIsBlack ? (rowTop + blackKeyBottomOverhangPx)
                               : ((rowBot - rowTop >= 3) ? (rowTop + 1) : rowTop);
    int leftBot = belowIsBlack ? (rowBot - blackKeyTopOverhangPx) : rowBot;
    if (leftTop >= leftBot)
    {
        leftTop = rowTop;
        leftBot = rowBot;
    }

    clipRect(0, leftTop, blackKeyRightX, leftBot);
    clipRect(blackKeyRightX, rightTop, clientWidth, rightBot);

    return out;
}

bool PianoGeometry::GetWhiteKeySpriteLayout(int pitch, RECT& outFullFrame, KeyVisualRects& outDrawRects) const noexcept
{
    outDrawRects = {};
    if (!valid || pitch < 0 || pitch > 127 || IsBlackKey(pitch) || isNamedNotes) return false;

    const double topF = static_cast<double>(rulerTopPx) + static_cast<double>(127 - pitch) * rowHeightPx - scrollOffsetPx;
    const double botF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - pitch) * rowHeightPx - scrollOffsetPx;
    const int rowTop = static_cast<int>(std::floor(topF + 0.5));
    const int rowBot = static_cast<int>(std::floor(botF + 0.5));

    const int octaveBase = (pitch / 12) * 12;
    const int semi = pitch % 12;

    double rightTopF = topF;
    double rightBotF = botF;
    if (semi <= 4)
    {
        const double cBotF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - octaveBase) * rowHeightPx - scrollOffsetPx;
        const double whiteH = (5.0 / 3.0) * rowHeightPx;
        const int whiteIdx = semi / 2;
        rightBotF = cBotF - static_cast<double>(whiteIdx) * whiteH;
        rightTopF = cBotF - static_cast<double>(whiteIdx + 1) * whiteH;
    }
    else
    {
        const double fBotF = static_cast<double>(rulerTopPx) + static_cast<double>(128 - (octaveBase + 5)) * rowHeightPx - scrollOffsetPx;
        const double whiteH = (7.0 / 4.0) * rowHeightPx;
        const int whiteIdx = (semi - 5) / 2;
        rightBotF = fBotF - static_cast<double>(whiteIdx) * whiteH;
        rightTopF = fBotF - static_cast<double>(whiteIdx + 1) * whiteH;
    }

    const double topOfPitch127 = static_cast<double>(rulerTopPx) - scrollOffsetPx;
    if (rightTopF < topOfPitch127) rightTopF = topOfPitch127;

    const int rightTopRaw = static_cast<int>(std::floor(rightTopF + 0.5));
    const int rightBot = static_cast<int>(std::floor(rightBotF + 0.5));

    outFullFrame = RECT{ 0, rightTopRaw, clientWidth, rightBot };
    if (rightBot <= rulerTopPx || rightTopRaw >= pianoBottomPx || rightBot <= rightTopRaw)
    {
        return false;
    }

    auto clipRect = [&](int l, int t, int r, int b)
    {
        l = std::clamp(l, 0, clientWidth);
        r = std::clamp(r, 0, clientWidth);
        t = std::clamp(t, rulerTopPx, pianoBottomPx);
        b = std::clamp(b, rulerTopPx, pianoBottomPx);
        if (r > l && b > t && outDrawRects.count < 2)
        {
            outDrawRects.rects[outDrawRects.count++] = RECT{ l, t, r, b };
        }
    };

    const bool aboveIsBlack = (pitch < 127) && IsBlackKey(pitch + 1);
    const bool belowIsBlack = (pitch > 0) && IsBlackKey(pitch - 1);

    // Left segment: exclude adjacent black keys, but include row 0 (top divider + bevel) on E/B
    int leftTop = aboveIsBlack ? (rowTop + blackKeyBottomOverhangPx) : rightTopRaw;
    int leftBot = belowIsBlack ? (rowBot - blackKeyTopOverhangPx) : rightBot;
    if (leftTop >= leftBot)
    {
        leftTop = rowTop;
        leftBot = rowBot;
    }

    clipRect(0, leftTop, blackKeyRightX, leftBot);
    clipRect(blackKeyRightX, rightTopRaw, clientWidth, rightBot);
    return outDrawRects.count > 0;
}

bool PianoGeometry::ComputeDirtyRect(uint64_t diffLo, uint64_t diffHi, bool usePianoShape, RECT& outRect) const noexcept
{
    if (!valid || (diffLo == 0 && diffHi == 0)) return false;

    bool any = false;
    RECT bounds{ clientWidth, pianoBottomPx, 0, rulerTopPx };

    auto processWord = [&](uint64_t bits, int basePitch)
    {
        while (bits != 0)
        {
            const int bitIdx = std::countr_zero(bits);
            bits &= (bits - 1);
            const int pitch = basePitch + bitIdx;
            const KeyVisualRects kr = GetKeyRects(pitch, usePianoShape);
            for (int i = 0; i < kr.count; ++i)
            {
                bounds.left = std::min(bounds.left, kr.rects[i].left);
                bounds.top = std::min(bounds.top, kr.rects[i].top);
                bounds.right = std::max(bounds.right, kr.rects[i].right);
                bounds.bottom = std::max(bounds.bottom, kr.rects[i].bottom);
                any = true;
            }
        }
    };

    processWord(diffLo, 0);
    processWord(diffHi, 64);

    if (!any || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
    {
        return false;
    }

    // Add 1px safety pad for rounding/subpixel borders
    outRect.left = std::max<LONG>(0, bounds.left - 1);
    outRect.top = std::max<LONG>(rulerTopPx, bounds.top - 1);
    outRect.right = std::min<LONG>(clientWidth, bounds.right + 1);
    outRect.bottom = std::min<LONG>(pianoBottomPx, bounds.bottom + 1);
    return outRect.right > outRect.left && outRect.bottom > outRect.top;
}

} // namespace rpk
