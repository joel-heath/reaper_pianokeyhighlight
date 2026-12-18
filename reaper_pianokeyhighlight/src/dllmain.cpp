#include "reaper_api.h"
#include "settings.h"
#include "note_cache.h"
#include "piano_geometry.h"
#include "theme_sprites.h"
#include "overlay_renderer.h"
#include "vblank_pacer.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace rpk
{

namespace
{

constexpr UINT WM_APP_VBLANK = WM_APP + 0x41;

constexpr UINT_PTR SUBCLASS_ID_PIANO = 0x52504B50;    // "RPKP"
constexpr UINT_PTR SUBCLASS_ID_MIDIVIEW = 0x52504B56; // "RPKV"
constexpr UINT_PTR SUBCLASS_ID_EDITOR = 0x52504B45;   // "RPKE"

constexpr int CTRL_ID_MIDIVIEW = 1001;
constexpr int CTRL_ID_PIANOVIEW = 1003;

HWND FindMidiViewHwnd(HWND editorHwnd)
{
    if (!editorHwnd || !IsWindow(editorHwnd)) return nullptr;

    HWND h = GetDlgItem(editorHwnd, CTRL_ID_MIDIVIEW);
    if (h && IsWindow(h))
    {
        wchar_t title[64]{};
        GetWindowTextW(h, title, 64);
        if (_wcsicmp(title, L"midiview") == 0)
        {
            return h;
        }
    }

    HWND found = nullptr;
    EnumChildWindows(editorHwnd, [](HWND child, LPARAM lp) -> BOOL
    {
        wchar_t title[64]{};
        GetWindowTextW(child, title, 64);
        if (_wcsicmp(title, L"midiview") == 0)
        {
            *reinterpret_cast<HWND*>(lp) = child;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));

    return found ? found : h;
}

struct EditorContext
{
    HWND editorHwnd = nullptr;
    HWND midiviewHwnd = nullptr;
    HWND pianoHwnd = nullptr;

    bool editorSubclassed = false;
    bool midiviewSubclassed = false;
    bool pianoSubclassed = false;

    PianoGeometry geom;
    HighlightState activeState;
    std::vector<void*> takesScratch;

    uint64_t paintCount = 0;
    uint64_t transitionRepaints = 0;
    uint64_t bitBltComposited = 0;
    RECT lastBlitRect{};
    bool compositedThisPaint = false;
};

// IAT Hook for GDI32!BitBlt (eliminates 100% of 240 Hz DWM flicker by compositing off-screen
// into our own DIB backbuffer before REAPER's BitBlt ever touches the visible window DC!).
// Uses per-slot trampolines so chaining with other plugins (e.g. reaper_smoothscroll) never
// bypasses hooks or recurses regardless of DLL load order.
using BitBlt_t = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, DWORD);

constexpr size_t MAX_IAT_HOOK_SLOTS = 4;
struct PatchedIatSlot
{
    HMODULE module = nullptr;
    void** slot = nullptr;
    BitBlt_t origFn = nullptr;
    BitBlt_t hookFn = nullptr;
};
PatchedIatSlot g_iatSlots[MAX_IAT_HOOK_SLOTS]{};
size_t g_iatSlotCount = 0;
thread_local bool g_inBitBltHook = false;

HINSTANCE g_hInst = nullptr;
HWND g_msgHwnd = nullptr;
bool g_initialized = false;

NoteCache g_noteCache;
ThemeSprites g_themeSprites;
OverlayRenderer g_renderer;
VBlankPacer g_pacer;

std::unordered_map<HWND, std::unique_ptr<EditorContext>> g_editors;

// Scrub / cursor tracking state
LARGE_INTEGER g_qpcFreq{};
LARGE_INTEGER g_lastCursorMoveQpc{};
double g_lastObservedCursorPos = -1e30;
bool g_wasPaused = false;
bool g_cursorMovedSincePause = false;
bool g_mouseDragInMidiView = false;
int g_lastProjectStateCount = -1;
uint32_t g_housekeepingCounter = 0;

// Registered command IDs
int g_cmdToggleMain = 0;
int g_cmdSettingsMain = 0;
int g_cmdDiagMain = 0;
int g_cmdToggleMidi = 0;
int g_cmdSettingsMidi = 0;
int g_cmdDiagMidi = 0;

double QpcElapsedMs(const LARGE_INTEGER& since)
{
    if (since.QuadPart == 0 || g_qpcFreq.QuadPart == 0) return 1e9;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - since.QuadPart) * 1000.0 / static_cast<double>(g_qpcFreq.QuadPart);
}

void MarkCursorMovedNow()
{
    QueryPerformanceCounter(&g_lastCursorMoveQpc);
}

bool IsScrubActiveNow()
{
    if (!g_settings.highlightScrub) return false;
    if (!g_settings.scrubOnlyWhileDragging) return true;
    return g_mouseDragInMidiView || (QpcElapsedMs(g_lastCursorMoveQpc) <= 220.0);
}

void UpdatePacerMonitorForActiveEditor()
{
    HWND activeEd = g_api.MIDIEditor_GetActive ? g_api.MIDIEditor_GetActive() : nullptr;
    if (activeEd && IsWindow(activeEd))
    {
        HMONITOR hmon = MonitorFromWindow(activeEd, MONITOR_DEFAULTTONEAREST);
        if (hmon)
        {
            g_pacer.SetTargetMonitor(hmon);
        }
    }
}

bool HasAnyVisibleEditor()
{
    for (const auto& [hwnd, ctx] : g_editors)
    {
        if (ctx && ctx->pianoHwnd && IsWindow(ctx->pianoHwnd) && IsWindowVisible(ctx->pianoHwnd))
        {
            return true;
        }
    }
    return false;
}

void UpdatePacerActiveState()
{
    if (!g_settings.enabled || !HasAnyVisibleEditor())
    {
        g_pacer.SetActive(false);
        return;
    }

    const int playState = g_api.GetPlayState ? g_api.GetPlayState() : 0;
    const bool isPlaying = (playState & 1) != 0;

    if (isPlaying && g_settings.highlightPlayback)
    {
        g_pacer.SetActive(true);
        return;
    }

    // While stopped, only wake the VBlank pacer during active cursor dragging / scrubbing!
    if (!isPlaying && g_settings.highlightScrub &&
        (g_mouseDragInMidiView || QpcElapsedMs(g_lastCursorMoveQpc) <= 220.0))
    {
        g_pacer.SetActive(true);
        return;
    }

    g_pacer.SetActive(false);
}

void ApplyHighlightState(EditorContext& ctx, const HighlightState& newState, bool immediateRedraw)
{
    if (newState == ctx.activeState)
    {
        return;
    }

    const PitchMask diff = ctx.activeState.DiffMask(newState);
    ctx.activeState = newState;

    if (!ctx.pianoHwnd || !IsWindow(ctx.pianoHwnd) || !IsWindowVisible(ctx.pianoHwnd))
    {
        return;
    }

    RECT dirtyRc{};
    const bool hasDirtyRect = ctx.geom.ComputeDirtyRect(diff.lo, diff.hi, g_settings.usePianoKeyShape, dirtyRc);
    const RECT* invRect = hasDirtyRect ? &dirtyRc : nullptr;

    ++ctx.transitionRepaints;
    if (immediateRedraw)
    {
        RedrawWindow(ctx.pianoHwnd, invRect, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    }
    else
    {
        InvalidateRect(ctx.pianoHwnd, invRect, FALSE);
    }
}

void EvaluateEditor(EditorContext& ctx, bool isPlaying, double playTimeSec, double cursorTimeSec, bool scrubActive, bool immediateRedraw)
{
    if (!ctx.pianoHwnd || !IsWindow(ctx.pianoHwnd) || !IsWindowVisible(ctx.pianoHwnd))
    {
        return;
    }

    HighlightState next{};
    if (g_settings.enabled && ctx.geom.valid && ctx.geom.supported)
    {
        g_noteCache.CollectEditorTakes(ctx.editorHwnd, g_settings.includeSecondaryTakes, ctx.takesScratch);
        if (!ctx.takesScratch.empty())
        {
            if (isPlaying)
            {
                if (g_settings.highlightPlayback)
                {
                    next.playback = g_noteCache.EvaluateAtProjTime(ctx.takesScratch, playTimeSec);
                }
            }
            else
            {
                if (g_settings.highlightSelection)
                {
                    next.selection = g_noteCache.EvaluateSelected(ctx.takesScratch);
                }
                if (scrubActive)
                {
                    next.scrub = g_noteCache.EvaluateAtProjTime(ctx.takesScratch, cursorTimeSec);
                }
            }
        }
    }

    ApplyHighlightState(ctx, next, immediateRedraw);
}

void EvaluateAllEditors(bool immediateRedraw)
{
    const int playState = g_api.GetPlayState ? g_api.GetPlayState() : 0;
    const bool isPlaying = (playState & 1) != 0;
    const bool isPaused = (!isPlaying) && ((playState & 2) != 0);

    const double playTimeSec = (isPlaying || isPaused) && g_api.GetPlayPosition
        ? (g_api.GetPlayPosition() + (isPlaying ? g_settings.playbackOffsetMs * 0.001 : 0.0))
        : 0.0;

    double cursorTimeSec = (!isPlaying && g_api.GetCursorPosition)
        ? g_api.GetCursorPosition()
        : 0.0;

    if (!isPlaying && g_api.GetCursorPosition)
    {
        if (std::abs(cursorTimeSec - g_lastObservedCursorPos) > 1e-9)
        {
            if (g_lastObservedCursorPos > -1e29)
            {
                MarkCursorMovedNow();
                if (isPaused)
                {
                    g_cursorMovedSincePause = true;
                }
            }
            g_lastObservedCursorPos = cursorTimeSec;
        }
    }

    if (isPaused)
    {
        if (!g_wasPaused)
        {
            g_wasPaused = true;
            g_cursorMovedSincePause = false;
        }
        // When paused, highlight notes at the paused playhead unless the user moved the edit cursor after pausing
        if (!g_cursorMovedSincePause && g_api.GetPlayPosition)
        {
            cursorTimeSec = playTimeSec;
        }
    }
    else
    {
        g_wasPaused = false;
        g_cursorMovedSincePause = false;
    }

    const bool scrubActive = !isPlaying && IsScrubActiveNow();

    for (auto& [hwnd, ctx] : g_editors)
    {
        if (ctx)
        {
            EvaluateEditor(*ctx, isPlaying, playTimeSec, cursorTimeSec, scrubActive, immediateRedraw);
        }
    }
}

COLORREF QueryThemeFlashColor()
{
    if (g_api.GetThemeColor)
    {
        const int col = g_api.GetThemeColor("midi_noteon_flash", 0);
        if (col >= 0)
        {
            return static_cast<COLORREF>(col & 0x00FFFFFFu);
        }
    }
    return RGB(254, 193, 58);
}

bool IsClientOriginAligned(HDC hdc, HWND hwnd)
{
    POINT dcOrg{};
    POINT clientOrg{ 0, 0 };
    if (!GetDCOrgEx(hdc, &dcOrg) || !ClientToScreen(hwnd, &clientOrg))
    {
        return false;
    }
    return dcOrg.x == clientOrg.x && dcOrg.y == clientOrg.y;
}

EditorContext* FindEditorByPianoHwnd(HWND pianoHwnd)
{
    if (!pianoHwnd) return nullptr;
    for (auto& [edHwnd, ctx] : g_editors)
    {
        if (ctx && ctx->pianoHwnd == pianoHwnd)
        {
            return ctx.get();
        }
    }
    return nullptr;
}

BOOL HandleHookedBitBlt(size_t slotIdx, HDC hdcDest, int x, int y, int cx, int cy, HDC hdcSrc, int xSrc, int ySrc, DWORD rop)
{
    BitBlt_t nextFn = (slotIdx < g_iatSlotCount && g_iatSlots[slotIdx].origFn)
        ? g_iatSlots[slotIdx].origFn
        : &BitBlt;

    if (!g_inBitBltHook && g_initialized && g_settings.enabled &&
        hdcDest && hdcSrc && rop == SRCCOPY && cx > 0 && cy > 0 &&
        GetObjectType(hdcSrc) == OBJ_MEMDC)
    {
        HWND dstWnd = WindowFromDC(hdcDest);
        EditorContext* ctx = FindEditorByPianoHwnd(dstWnd);
        if (ctx && IsClientOriginAligned(hdcDest, dstWnd))
        {
            g_inBitBltHook = true;
            ctx->geom.RefreshScrollFast(ctx->editorHwnd, ctx->midiviewHwnd, dstWnd);

            const int reqW = std::max(ctx->geom.clientWidth, x + cx);
            const int reqH = std::max(ctx->geom.clientHeight, y + cy);
            HDC frameDC = (ctx->geom.valid && ctx->geom.supported)
                ? g_renderer.EnsureFrameBuffer(hdcSrc, reqW, reqH)
                : nullptr;

            if (frameDC)
            {
                // 1. Copy REAPER's freshly rendered offscreen keys into our private backbuffer
                //    at exact client coordinates (never mutating REAPER's own hdcSrc LICE bitmap!)
                ::BitBlt(frameDC, x, y, cx, cy, hdcSrc, xSrc, ySrc, SRCCOPY);

                // 2. One-shot unobstructed visual scan strictly within the blitted [x,y,x+cx,y+cy) rect
                ctx->lastBlitRect = RECT{ x, y, x + cx, y + cy };
                if (ctx->geom.needsVisualScan && cx >= 48 && cy >= 64)
                {
                    ctx->geom.ScanVisualMetricsFromDC(frameDC, x, y, x + cx, y + cy);
                }

                // 3. Detect any flat midi_noteon_flash & native hover keys, then composite 3D sprites OFF-SCREEN
                HRGN blitRgn = CreateRectRgn(x, y, x + cx, y + cy);
                const COLORREF flashCol = QueryThemeFlashColor();
                PitchMask flashMask{};
                PitchMask hoverMask{};
                const bool hasSprites = g_settings.useThemeSprites &&
                    (g_themeSprites.HasWhiteSprites() || g_themeSprites.HasBlackSprites());
                if (hasSprites && (g_settings.replaceClickFlash || g_settings.recolorHoverKey))
                {
                    g_renderer.DetectNativeKeys(frameDC, blitRgn, ctx->geom,
                                                flashCol, g_settings.replaceClickFlash,
                                                &g_themeSprites, g_settings.recolorHoverKey,
                                                flashMask, hoverMask);
                }

                if (ctx->activeState.Any() || flashMask.Any() || hoverMask.Any())
                {
                    g_renderer.Render(frameDC, blitRgn, ctx->geom, ctx->activeState,
                                      flashMask, hoverMask, flashCol, g_settings, &g_themeSprites);
                }

                if (blitRgn) DeleteObject(blitRgn);

                // 4. Present the finished highlighted piano pane in ONE SINGLE ATOMIC BitBlt!
                ctx->compositedThisPaint = true;
                ++ctx->bitBltComposited;
                const BOOL ret = nextFn(hdcDest, x, y, cx, cy, frameDC, x, y, SRCCOPY);
                g_inBitBltHook = false;
                return ret;
            }
            g_inBitBltHook = false;
        }
    }

    return nextFn(hdcDest, x, y, cx, cy, hdcSrc, xSrc, ySrc, rop);
}

BOOL WINAPI Hooked_BitBlt_0(HDC d, int x, int y, int cx, int cy, HDC s, int xs, int ys, DWORD r) { return HandleHookedBitBlt(0, d, x, y, cx, cy, s, xs, ys, r); }
BOOL WINAPI Hooked_BitBlt_1(HDC d, int x, int y, int cx, int cy, HDC s, int xs, int ys, DWORD r) { return HandleHookedBitBlt(1, d, x, y, cx, cy, s, xs, ys, r); }
BOOL WINAPI Hooked_BitBlt_2(HDC d, int x, int y, int cx, int cy, HDC s, int xs, int ys, DWORD r) { return HandleHookedBitBlt(2, d, x, y, cx, cy, s, xs, ys, r); }
BOOL WINAPI Hooked_BitBlt_3(HDC d, int x, int y, int cx, int cy, HDC s, int xs, int ys, DWORD r) { return HandleHookedBitBlt(3, d, x, y, cx, cy, s, xs, ys, r); }

BitBlt_t HookTrampolineForSlot(size_t idx)
{
    switch (idx)
    {
    case 0: return &Hooked_BitBlt_0;
    case 1: return &Hooked_BitBlt_1;
    case 2: return &Hooked_BitBlt_2;
    case 3: return &Hooked_BitBlt_3;
    default: return nullptr;
    }
}

bool InstallBitBltHookForModule(HMODULE hMod)
{
    if (!hMod || g_iatSlotCount >= MAX_IAT_HOOK_SLOTS) return false;
    for (size_t i = 0; i < g_iatSlotCount; ++i)
    {
        if (g_iatSlots[i].module == hMod) return true;
    }

    auto* base = reinterpret_cast<uint8_t*>(hMod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const IMAGE_DATA_DIRECTORY& impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress == 0 || impDir.Size == 0) return false;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + impDir.VirtualAddress);
    for (; imp->Name != 0; ++imp)
    {
        const char* dllName = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(dllName, "gdi32.dll") != 0) continue;

        auto* origThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iatThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);

        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk)
        {
            if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) continue;
            auto* importByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(importByName->Name), "BitBlt") != 0) continue;

            void** slot = reinterpret_cast<void**>(&iatThunk->u1.Function);
            BitBlt_t origFn = reinterpret_cast<BitBlt_t>(*slot);
            BitBlt_t hookFn = HookTrampolineForSlot(g_iatSlotCount);
            if (!hookFn) return false;

            DWORD oldProt = 0;
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt))
            {
                g_iatSlots[g_iatSlotCount] = { hMod, slot, origFn, hookFn };
                ++g_iatSlotCount;
                *slot = reinterpret_cast<void*>(hookFn);
                DWORD dummy = 0;
                VirtualProtect(slot, sizeof(void*), oldProt, &dummy);
                return true;
            }
        }
    }
    return false;
}

void EnsureWindowModuleBitBltHooked(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    HMODULE hMod = nullptr;
    const LONG_PTR proc = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    if (proc && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(proc), &hMod) && hMod)
    {
        InstallBitBltHookForModule(hMod);
    }
    InstallBitBltHookForModule(GetModuleHandleW(L"reaper_midi.dll"));
}

void InstallBitBltHook()
{
    InstallBitBltHookForModule(GetModuleHandleW(nullptr));
    InstallBitBltHookForModule(GetModuleHandleW(L"reaper_midi.dll"));
}

void RemoveBitBltHook()
{
    for (size_t i = 0; i < g_iatSlotCount; ++i)
    {
        auto& entry = g_iatSlots[i];
        if (!entry.slot) continue;
        DWORD oldProt = 0;
        if (VirtualProtect(entry.slot, sizeof(void*), PAGE_READWRITE, &oldProt))
        {
            if (*entry.slot == reinterpret_cast<void*>(entry.hookFn))
            {
                *entry.slot = reinterpret_cast<void*>(entry.origFn);
            }
            DWORD dummy = 0;
            VirtualProtect(entry.slot, sizeof(void*), oldProt, &dummy);
        }
    }
    g_iatSlotCount = 0;
}

void RefreshThemeSpritesIfNeeded(int dpi)
{
    if (!g_settings.useThemeSprites) return;
    const char* themeFile = g_api.GetLastColorThemeFile ? g_api.GetLastColorThemeFile() : nullptr;
    const char* resPath = g_api.GetResourcePath ? g_api.GetResourcePath() : nullptr;
    g_themeSprites.EnsureLoaded(themeFile, resPath, dpi);
    g_themeSprites.EnsureColorVariants(g_settings.useNativePlaybackColor,
                                       g_settings.playbackColor,
                                       g_settings.scrubColor,
                                       g_settings.selectionColor,
                                       g_settings.clickColor,
                                       g_settings.hoverColor);
}

void ForceRepaintAllPianos()
{
    int dpi = 96;
    for (auto& [hwnd, ctx] : g_editors)
    {
        if (ctx && ctx->geom.dpi > 0) { dpi = ctx->geom.dpi; break; }
    }
    RefreshThemeSpritesIfNeeded(dpi);

    for (auto& [hwnd, ctx] : g_editors)
    {
        if (!ctx) continue;
        ctx->geom.Refresh(ctx->editorHwnd, ctx->midiviewHwnd, ctx->pianoHwnd, false);
        if (ctx->pianoHwnd && IsWindow(ctx->pianoHwnd))
        {
            InvalidateRect(ctx->pianoHwnd, nullptr, FALSE);
        }
    }
    EvaluateAllEditors(false);
    UpdatePacerActiveState();
}

// Forward declarations for subclass procs
LRESULT CALLBACK PianoSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
LRESULT CALLBACK MidiViewSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
LRESULT CALLBACK EditorSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

void DetachEditorContext(EditorContext& ctx)
{
    if (ctx.pianoSubclassed && ctx.pianoHwnd && IsWindow(ctx.pianoHwnd))
    {
        RemoveWindowSubclass(ctx.pianoHwnd, PianoSubclassProc, SUBCLASS_ID_PIANO);
        InvalidateRect(ctx.pianoHwnd, nullptr, FALSE);
    }
    ctx.pianoSubclassed = false;
    ctx.pianoHwnd = nullptr;

    if (ctx.midiviewSubclassed && ctx.midiviewHwnd && IsWindow(ctx.midiviewHwnd))
    {
        RemoveWindowSubclass(ctx.midiviewHwnd, MidiViewSubclassProc, SUBCLASS_ID_MIDIVIEW);
    }
    ctx.midiviewSubclassed = false;
    ctx.midiviewHwnd = nullptr;

    if (ctx.editorSubclassed && ctx.editorHwnd && IsWindow(ctx.editorHwnd))
    {
        RemoveWindowSubclass(ctx.editorHwnd, EditorSubclassProc, SUBCLASS_ID_EDITOR);
    }
    ctx.editorSubclassed = false;
}

void EnsureEditorSubclassed(HWND editorHwnd)
{
    if (!editorHwnd || !IsWindow(editorHwnd)) return;

    auto it = g_editors.find(editorHwnd);
    if (it == g_editors.end())
    {
        auto ctx = std::make_unique<EditorContext>();
        ctx->editorHwnd = editorHwnd;
        it = g_editors.emplace(editorHwnd, std::move(ctx)).first;
    }

    EditorContext& ctx = *it->second;

    if (!ctx.editorSubclassed)
    {
        if (SetWindowSubclass(editorHwnd, EditorSubclassProc, SUBCLASS_ID_EDITOR, reinterpret_cast<DWORD_PTR>(&ctx)))
        {
            ctx.editorSubclassed = true;
        }
    }

    HWND midiview = FindMidiViewHwnd(editorHwnd);
    if (midiview != ctx.midiviewHwnd)
    {
        if (ctx.midiviewSubclassed && ctx.midiviewHwnd && IsWindow(ctx.midiviewHwnd))
        {
            RemoveWindowSubclass(ctx.midiviewHwnd, MidiViewSubclassProc, SUBCLASS_ID_MIDIVIEW);
        }
        ctx.midiviewSubclassed = false;
        ctx.midiviewHwnd = midiview;
    }
    if (ctx.midiviewHwnd && IsWindow(ctx.midiviewHwnd) && !ctx.midiviewSubclassed)
    {
        if (SetWindowSubclass(ctx.midiviewHwnd, MidiViewSubclassProc, SUBCLASS_ID_MIDIVIEW, reinterpret_cast<DWORD_PTR>(&ctx)))
        {
            ctx.midiviewSubclassed = true;
        }
    }

    HWND piano = GetDlgItem(editorHwnd, CTRL_ID_PIANOVIEW);
    if (piano != ctx.pianoHwnd)
    {
        if (ctx.pianoSubclassed && ctx.pianoHwnd && IsWindow(ctx.pianoHwnd))
        {
            RemoveWindowSubclass(ctx.pianoHwnd, PianoSubclassProc, SUBCLASS_ID_PIANO);
        }
        ctx.pianoSubclassed = false;
        ctx.pianoHwnd = piano;
        ctx.geom.MarkFullDirty();
    }
    if (ctx.pianoHwnd && IsWindow(ctx.pianoHwnd) && !ctx.pianoSubclassed)
    {
        if (SetWindowSubclass(ctx.pianoHwnd, PianoSubclassProc, SUBCLASS_ID_PIANO, reinterpret_cast<DWORD_PTR>(&ctx)))
        {
            ctx.pianoSubclassed = true;
            EnsureWindowModuleBitBltHooked(ctx.pianoHwnd);
            ctx.geom.Refresh(ctx.editorHwnd, ctx.midiviewHwnd, ctx.pianoHwnd, true);
            InvalidateRect(ctx.pianoHwnd, nullptr, FALSE);
        }
    }
}

LRESULT CALLBACK PianoSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    auto* ctx = reinterpret_cast<EditorContext*>(dwRefData);

    switch (uMsg)
    {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, PianoSubclassProc, uIdSubclass);
        if (ctx && ctx->pianoHwnd == hwnd)
        {
            ctx->pianoSubclassed = false;
            ctx->pianoHwnd = nullptr;
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);

    case WM_SIZE:
    case WM_THEMECHANGED:
    case WM_DISPLAYCHANGE:
    case 0x02E3: // WM_DPICHANGED_AFTERPARENT
        if (ctx)
        {
            ctx->geom.MarkFullDirty();
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);

    case WM_VSCROLL:
    case WM_MOUSEWHEEL:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if ((uMsg == WM_MOUSEWHEEL && ctrlDown) || !ctx->geom.scrollInfoOk)
            {
                ctx->geom.Refresh(ctx->editorHwnd, ctx->midiviewHwnd, hwnd, true);
            }
            else
            {
                ctx->geom.RefreshScrollFast(ctx->editorHwnd, ctx->midiviewHwnd, hwnd);
            }
        }
        return res;
    }

    case WM_PAINT:
    {
        // Capture exact update region BEFORE REAPER's BeginPaint validates it (fallback if BitBlt didn't fire).
        HRGN updateRgn = CreateRectRgn(0, 0, 0, 0);
        const int rgnType = updateRgn ? GetUpdateRgn(hwnd, updateRgn, FALSE) : ERROR;
        if (ctx) ctx->compositedThisPaint = false;

        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);

        // Primary path: Hooked_BitBlt ALREADY composited off-screen and blitted atomically (zero flicker!).
        // Only run the post-DefSubclassProc fallback if REAPER painted without calling BitBlt.
        if (ctx && g_settings.enabled && rgnType != NULLREGION)
        {
            if (!ctx->compositedThisPaint)
            {
                ctx->geom.RefreshScrollFast(ctx->editorHwnd, ctx->midiviewHwnd, hwnd);

                HDC hdc = GetDC(hwnd);
                if (hdc)
                {
                    if (ctx->geom.needsVisualScan && ctx->geom.valid)
                    {
                        RECT box{ 0, 0, ctx->geom.clientWidth, ctx->geom.clientHeight };
                        if (rgnType != ERROR && updateRgn) GetRgnBox(updateRgn, &box);
                        if ((box.right - box.left) >= 48 && (box.bottom - box.top) >= 64)
                        {
                            ctx->geom.ScanVisualMetricsFromDC(hdc, box.left, box.top, box.right, box.bottom);
                        }
                    }

                    if (ctx->geom.valid && ctx->geom.supported)
                    {
                        HRGN clipRgn = (rgnType != ERROR) ? updateRgn : nullptr;
                        const COLORREF flashCol = QueryThemeFlashColor();
                        PitchMask flashMask{};
                        PitchMask hoverMask{};
                        const bool hasSprites = g_settings.useThemeSprites &&
                            (g_themeSprites.HasWhiteSprites() || g_themeSprites.HasBlackSprites());
                        if (hasSprites && (g_settings.replaceClickFlash || g_settings.recolorHoverKey))
                        {
                            g_renderer.DetectNativeKeys(hdc, clipRgn, ctx->geom,
                                                        flashCol, g_settings.replaceClickFlash,
                                                        &g_themeSprites, g_settings.recolorHoverKey,
                                                        flashMask, hoverMask);
                        }
                        if (ctx->activeState.Any() || flashMask.Any() || hoverMask.Any())
                        {
                            g_renderer.Render(hdc, clipRgn, ctx->geom, ctx->activeState,
                                              flashMask, hoverMask, flashCol, g_settings, &g_themeSprites);
                        }
                    }

                    ReleaseDC(hwnd, hdc);
                }
            }
            ++ctx->paintCount;
        }

        if (updateRgn)
        {
            DeleteObject(updateRgn);
        }
        return res;
    }

    default:
        break;
    }

    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK MidiViewSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    auto* ctx = reinterpret_cast<EditorContext*>(dwRefData);

    switch (uMsg)
    {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, MidiViewSubclassProc, uIdSubclass);
        if (ctx && ctx->midiviewHwnd == hwnd)
        {
            ctx->midiviewSubclassed = false;
            ctx->midiviewHwnd = nullptr;
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);

    case WM_SIZE:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            ctx->geom.MarkFullDirty();
            ctx->geom.RefreshScrollFast(ctx->editorHwnd, hwnd, ctx->pianoHwnd);
        }
        return res;
    }

    case WM_VSCROLL:
    case WM_MOUSEWHEEL:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if ((uMsg == WM_MOUSEWHEEL && ctrlDown) || !ctx->geom.scrollInfoOk)
            {
                ctx->geom.Refresh(ctx->editorHwnd, hwnd, ctx->pianoHwnd, true);
            }
            else
            {
                ctx->geom.RefreshScrollFast(ctx->editorHwnd, hwnd, ctx->pianoHwnd);
            }
        }
        return res;
    }

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    {
        g_mouseDragInMidiView = true;
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            EvaluateAllEditors(false);
            UpdatePacerActiveState();
        }
        return res;
    }

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_CAPTURECHANGED:
    {
        g_mouseDragInMidiView = false;
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            EvaluateAllEditors(false);
            UpdatePacerActiveState();
        }
        return res;
    }

    case WM_MOUSEMOVE:
    {
        const bool btnDown = (wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) != 0;
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (btnDown && ctx)
        {
            g_mouseDragInMidiView = true;
            const int playState = g_api.GetPlayState ? g_api.GetPlayState() : 0;
            if ((playState & 1) == 0)
            {
                EvaluateAllEditors(false);
                UpdatePacerActiveState();
            }
        }
        return res;
    }

    case WM_KEYUP:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx)
        {
            EvaluateAllEditors(false);
        }
        return res;
    }

    default:
        break;
    }

    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK EditorSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    auto* ctx = reinterpret_cast<EditorContext*>(dwRefData);

    switch (uMsg)
    {
    case WM_NCDESTROY:
    {
        RemoveWindowSubclass(hwnd, EditorSubclassProc, uIdSubclass);
        if (ctx)
        {
            ctx->editorSubclassed = false;
            if (ctx->pianoSubclassed && ctx->pianoHwnd && IsWindow(ctx->pianoHwnd))
            {
                RemoveWindowSubclass(ctx->pianoHwnd, PianoSubclassProc, SUBCLASS_ID_PIANO);
            }
            if (ctx->midiviewSubclassed && ctx->midiviewHwnd && IsWindow(ctx->midiviewHwnd))
            {
                RemoveWindowSubclass(ctx->midiviewHwnd, MidiViewSubclassProc, SUBCLASS_ID_MIDIVIEW);
            }
            ctx->pianoSubclassed = false;
            ctx->midiviewSubclassed = false;
        }
        g_editors.erase(hwnd);
        UpdatePacerActiveState();
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);
    }

    case WM_WINDOWPOSCHANGED:
    case WM_MOVE:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        UpdatePacerMonitorForActiveEditor();
        return res;
    }

    case WM_SIZE:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (ctx) ctx->geom.MarkFullDirty();
        return res;
    }

    case WM_DISPLAYCHANGE:
    {
        const LRESULT res = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        g_pacer.NotifyDisplayChange();
        UpdatePacerMonitorForActiveEditor();
        if (ctx) ctx->geom.MarkFullDirty();
        return res;
    }

    default:
        break;
    }

    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

// Main-thread VBlank tick handler (invoked via WM_APP_VBLANK)
void OnMainThreadVBlank()
{
    if (!g_initialized) return;

    EvaluateAllEditors(true);
    UpdatePacerActiveState();
}

LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_APP_VBLANK)
    {
        OnMainThreadVBlank();
        g_pacer.AcknowledgeTick();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// REAPER ~30 Hz main-thread housekeeping timer
void OnReaperTimer()
{
    if (!g_initialized) return;

    ++g_housekeepingCounter;

    // 1. Discover active MIDI editor and ensure it + child panes are subclassed
    HWND activeEd = g_api.MIDIEditor_GetActive ? g_api.MIDIEditor_GetActive() : nullptr;
    if (activeEd && IsWindow(activeEd))
    {
        EnsureEditorSubclassed(activeEd);
        UpdatePacerMonitorForActiveEditor();
    }

    // 2. Clean up any closed editors and refresh geometry mode/take state
    int activeDpi = 96;
    for (auto it = g_editors.begin(); it != g_editors.end(); )
    {
        if (!IsWindow(it->first))
        {
            DetachEditorContext(*it->second);
            it = g_editors.erase(it);
        }
        else
        {
            EditorContext& ctx = *it->second;
            EnsureEditorSubclassed(it->first);
            ctx.geom.Refresh(ctx.editorHwnd, ctx.midiviewHwnd, ctx.pianoHwnd, false);
            if (ctx.geom.dpi > 0) activeDpi = ctx.geom.dpi;
            // If visual metrics haven't locked yet (e.g. editor opened partially offscreen), nudge a full repaint
            if (ctx.geom.needsVisualScan && ctx.geom.valid && ctx.pianoHwnd && IsWindowVisible(ctx.pianoHwnd) &&
                (g_housekeepingCounter % 6u) == 0u)
            {
                InvalidateRect(ctx.pianoHwnd, nullptr, FALSE);
            }
            ++it;
        }
    }

    // 2b. Lazily reload theme sprites if user switched REAPER color themes or DPI
    if (!g_editors.empty())
    {
        RefreshThemeSpritesIfNeeded(activeDpi);
    }

    // 3. Periodically prune deleted takes from the note cache (~every 2 seconds)
    if ((g_housekeepingCounter % 60u) == 0u)
    {
        g_noteCache.PruneInvalidTakes();
    }

    // 4. Keep mouse-drag flag honest even if focus was lost outside REAPER
    if (g_mouseDragInMidiView)
    {
        const bool anyBtn = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
        if (!anyBtn)
        {
            g_mouseDragInMidiView = false;
        }
    }

    // 5. Evaluate stopped state / cursor movement (keeps selection & arrange-view scrubbing responsive at 0% VBlank CPU)
    const int playState = g_api.GetPlayState ? g_api.GetPlayState() : 0;
    const bool isPlaying = (playState & 1) != 0;

    if (g_api.GetProjectStateChangeCount)
    {
        const int psc = g_api.GetProjectStateChangeCount(nullptr);
        if (psc != g_lastProjectStateCount)
        {
            g_lastProjectStateCount = psc;
            for (auto& [hwnd, ctx] : g_editors)
            {
                if (ctx) ctx->geom.Refresh(ctx->editorHwnd, ctx->midiviewHwnd, ctx->pianoHwnd, false);
            }
        }
    }

    if (!isPlaying)
    {
        EvaluateAllEditors(false);
    }

    UpdatePacerActiveState();
}

void DumpDiagnosticsToConsole()
{
    if (!g_api.ShowConsoleMsg) return;

    const PacerStats ps = g_pacer.GetStats();
    char buf[1024]{};
    std::snprintf(buf, sizeof(buf),
        "=== REAPER Piano Key Highlighter Diagnostics ===\n"
        "Enabled=%d Playback=%d Selection=%d Scrub=%d (DragOnly=%d) SecondaryTakes=%d PianoShape=%d ThemeSprites=%d (NativePlay=%d)\n"
        "Theme Sprites: whiteNorm=%d whiteSel=%d blackSel=%d dpiTier=%d file='%s' resolved='%s'\n"
        "VBlank Pacer: active=%d usingDxgi=%d output='%s' ticks=%llu dxgiFallbacks=%llu\n"
        "NoteCache: cachedTakes=%zu totalRebuilds=%llu\n"
        "Tracked MIDI Editors: %zu\n",
        g_settings.enabled ? 1 : 0,
        g_settings.highlightPlayback ? 1 : 0,
        g_settings.highlightSelection ? 1 : 0,
        g_settings.highlightScrub ? 1 : 0,
        g_settings.scrubOnlyWhileDragging ? 1 : 0,
        g_settings.includeSecondaryTakes ? 1 : 0,
        g_settings.usePianoKeyShape ? 1 : 0,
        g_settings.useThemeSprites ? 1 : 0,
        g_settings.useNativePlaybackColor ? 1 : 0,
        g_themeSprites.HasNormalWhiteSprite() ? 1 : 0,
        g_themeSprites.HasWhiteSprites() ? 1 : 0,
        g_themeSprites.HasBlackSprites() ? 1 : 0,
        g_themeSprites.LoadedDpiTier(),
        g_themeSprites.LoadedThemePath().c_str(),
        g_themeSprites.ResolvedAssetSource().c_str(),
        ps.active ? 1 : 0,
        ps.usingDxgi ? 1 : 0,
        ps.outputName.c_str(),
        static_cast<unsigned long long>(ps.vblankTicks),
        static_cast<unsigned long long>(ps.dxgiFallbacks),
        g_noteCache.CachedTakeCount(),
        static_cast<unsigned long long>(g_noteCache.TotalCacheRebuilds()),
        g_editors.size());
    g_api.ShowConsoleMsg(buf);

    int idx = 0;
    for (const auto& [hwnd, ctx] : g_editors)
    {
        if (!ctx) continue;
        const PianoGeometry& g = ctx->geom;
        std::snprintf(buf, sizeof(buf),
            "  [Editor #%d] hwnd=%p midiview=%p piano=%p visible=%d\n"
            "    valid=%d supported=%d namedNotes=%d dpi=%d client=%dx%d\n"
            "    rulerTop=%d pianoBottom=%d blackKeyRightX=%d bkOverhang=(%d,%d) rowHeight=%.3f scrollY=%.2f\n"
            "    SB_VERT: ok=%d unitsPerRow=%.2f nMin=%d nMax=%d nPage=%u nPos=%d\n"
            "    CFGEDITVIEW: ok=%d topPitch=%d pxPerPitch=%.2f vellaneSum=%d raw='%s'\n"
            "    paints=%llu bitBltAtomic=%llu lastBlit=(%ld,%ld,%ld,%ld) needsScan=%d transitionRepaints=%llu activeMask(play=%016llX:%016llX sel=%016llX:%016llX scrub=%016llX:%016llX)\n",
            idx++,
            ctx->editorHwnd, ctx->midiviewHwnd, ctx->pianoHwnd,
            (ctx->pianoHwnd && IsWindowVisible(ctx->pianoHwnd)) ? 1 : 0,
            g.valid ? 1 : 0, g.supported ? 1 : 0, g.isNamedNotes ? 1 : 0,
            g.dpi, g.clientWidth, g.clientHeight,
            g.rulerTopPx, g.pianoBottomPx, g.blackKeyRightX, g.blackKeyTopOverhangPx, g.blackKeyBottomOverhangPx, g.rowHeightPx, g.scrollOffsetPx,
            g.scrollInfoOk ? 1 : 0, g.scrollUnitsPerRow,
            g.lastScrollInfo.nMin, g.lastScrollInfo.nMax, g.lastScrollInfo.nPage, g.lastScrollInfo.nPos,
            g.cfgEditViewOk ? 1 : 0, g.cfgTopPitch, g.cfgPixelsPerPitch, g.vellaneTotalPx,
            g.lastCfgLine.c_str(),
            static_cast<unsigned long long>(ctx->paintCount),
            static_cast<unsigned long long>(ctx->bitBltComposited),
            ctx->lastBlitRect.left, ctx->lastBlitRect.top, ctx->lastBlitRect.right, ctx->lastBlitRect.bottom,
            g.needsVisualScan ? 1 : 0,
            static_cast<unsigned long long>(ctx->transitionRepaints),
            static_cast<unsigned long long>(ctx->activeState.playback.hi),
            static_cast<unsigned long long>(ctx->activeState.playback.lo),
            static_cast<unsigned long long>(ctx->activeState.selection.hi),
            static_cast<unsigned long long>(ctx->activeState.selection.lo),
            static_cast<unsigned long long>(ctx->activeState.scrub.hi),
            static_cast<unsigned long long>(ctx->activeState.scrub.lo));
        g_api.ShowConsoleMsg(buf);
    }
    g_api.ShowConsoleMsg("================================================\n");
}

bool HandleCommand(int commandId)
{
    if (commandId == 0) return false;

    if (commandId == g_cmdToggleMain || commandId == g_cmdToggleMidi)
    {
        g_settings.enabled = !g_settings.enabled;
        SaveSettings();
        ForceRepaintAllPianos();
        return true;
    }
    if (commandId == g_cmdSettingsMain || commandId == g_cmdSettingsMidi)
    {
        OpenSettingsWindow(g_hInst, g_api.hwndMain, []() { ForceRepaintAllPianos(); });
        return true;
    }
    if (commandId == g_cmdDiagMain || commandId == g_cmdDiagMidi)
    {
        DumpDiagnosticsToConsole();
        return true;
    }
    return false;
}

bool HookCommandProc(int command, int /*flag*/)
{
    return HandleCommand(command);
}

bool HookCommandProc2(KbdSectionInfo* /*sec*/, int command, int /*val*/, int /*valhw*/, int /*relmode*/, HWND /*hwnd*/)
{
    return HandleCommand(command);
}

int ToggleActionCallback(int commandId)
{
    if (commandId == g_cmdToggleMain || commandId == g_cmdToggleMidi)
    {
        return g_settings.enabled ? 1 : 0;
    }
    return -1;
}

void CustomMenuHook(const char* menuidstr, HMENU menu, int flag)
{
    if (!menuidstr || !menu || std::strcmp(menuidstr, "Main extensions") != 0)
    {
        return;
    }

    if (flag == 0)
    {
        HMENU sub = CreatePopupMenu();
        if (!sub) return;
        AppendMenuW(sub, MF_STRING | (g_settings.enabled ? MF_CHECKED : MF_UNCHECKED),
                    static_cast<UINT_PTR>(g_cmdToggleMain), L"Enable Piano Key Highlighting");
        AppendMenuW(sub, MF_STRING, static_cast<UINT_PTR>(g_cmdSettingsMain), L"Settings...");
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING, static_cast<UINT_PTR>(g_cmdDiagMain), L"Dump Diagnostics to Console");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"Piano Key Highlighter");
    }
    else if (flag == 1)
    {
        CheckMenuItem(menu, static_cast<UINT>(g_cmdToggleMain),
                      MF_BYCOMMAND | (g_settings.enabled ? MF_CHECKED : MF_UNCHECKED));
    }
}

void ShutdownPlugin()
{
    g_initialized = false;
    g_pacer.Stop();

    if (g_api.Register)
    {
        g_api.Register("-timer", reinterpret_cast<void*>(&OnReaperTimer));
        g_api.Register("-hookcommand", reinterpret_cast<void*>(&HookCommandProc));
        g_api.Register("-hookcommand2", reinterpret_cast<void*>(&HookCommandProc2));
        g_api.Register("-toggleaction", reinterpret_cast<void*>(&ToggleActionCallback));
        g_api.Register("-hookcustommenu", reinterpret_cast<void*>(&CustomMenuHook));
    }

    RemoveBitBltHook();

    for (auto& [hwnd, ctx] : g_editors)
    {
        if (ctx) DetachEditorContext(*ctx);
    }
    g_editors.clear();

    CloseSettingsWindow();
    g_renderer.Cleanup();
    g_themeSprites.Clear();
    g_noteCache.Clear();

    if (g_msgHwnd)
    {
        DestroyWindow(g_msgHwnd);
        g_msgHwnd = nullptr;
    }

    g_api.Reset();
}

} // namespace

} // namespace rpk

extern "C" __declspec(dllexport) int ReaperPluginEntry(HINSTANCE hInstance, reaper_plugin_info_t* rec)
{
    using namespace rpk;

    if (!rec)
    {
        ShutdownPlugin();
        return 0;
    }

    if (!g_api.Load(rec))
    {
        return 0;
    }

    g_hInst = hInstance;
    QueryPerformanceFrequency(&g_qpcFreq);
    LoadSettings();
    InstallBitBltHook();

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    if (g_api.Register)
    {
        static custom_action_register_t actToggleMain{ 0, "PIANOKEYHIGHLIGHT_TOGGLE", "PianoKeyHighlight: Toggle piano key highlighting", nullptr };
        static custom_action_register_t actSettingsMain{ 0, "PIANOKEYHIGHLIGHT_SETTINGS", "PianoKeyHighlight: Open settings window...", nullptr };
        static custom_action_register_t actDiagMain{ 0, "PIANOKEYHIGHLIGHT_DIAG", "PianoKeyHighlight: Dump diagnostics to console", nullptr };

        static custom_action_register_t actToggleMidi{ MIDI_EDITOR_SECTION_ID, "PIANOKEYHIGHLIGHT_MIDI_TOGGLE", "PianoKeyHighlight: Toggle piano key highlighting", nullptr };
        static custom_action_register_t actSettingsMidi{ MIDI_EDITOR_SECTION_ID, "PIANOKEYHIGHLIGHT_MIDI_SETTINGS", "PianoKeyHighlight: Open settings window...", nullptr };
        static custom_action_register_t actDiagMidi{ MIDI_EDITOR_SECTION_ID, "PIANOKEYHIGHLIGHT_MIDI_DIAG", "PianoKeyHighlight: Dump diagnostics to console", nullptr };

        g_cmdToggleMain = g_api.Register("custom_action", &actToggleMain);
        g_cmdSettingsMain = g_api.Register("custom_action", &actSettingsMain);
        g_cmdDiagMain = g_api.Register("custom_action", &actDiagMain);

        g_cmdToggleMidi = g_api.Register("custom_action", &actToggleMidi);
        g_cmdSettingsMidi = g_api.Register("custom_action", &actSettingsMidi);
        g_cmdDiagMidi = g_api.Register("custom_action", &actDiagMidi);

        g_api.Register("hookcommand", reinterpret_cast<void*>(&HookCommandProc));
        g_api.Register("hookcommand2", reinterpret_cast<void*>(&HookCommandProc2));
        g_api.Register("toggleaction", reinterpret_cast<void*>(&ToggleActionCallback));
        g_api.Register("hookcustommenu", reinterpret_cast<void*>(&CustomMenuHook));
        g_api.Register("timer", reinterpret_cast<void*>(&OnReaperTimer));
    }

    if (g_api.AddExtensionsMainMenu)
    {
        g_api.AddExtensionsMainMenu();
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = MsgWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"ReaperPianoKeyHighlightMsgWnd";
    RegisterClassW(&wc);

    g_msgHwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, nullptr);
    if (!g_msgHwnd)
    {
        ShutdownPlugin();
        return 0;
    }

    g_pacer.Start(g_msgHwnd, WM_APP_VBLANK);
    g_initialized = true;
    return 1;
}
