#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace rpk
{

struct PacerStats
{
    bool active = false;
    bool usingDxgi = false;
    uint64_t vblankTicks = 0;
    uint64_t dxgiFallbacks = 0;
    std::string outputName;
};

// Monitor-synced VBlank pacer worker thread.
// Uses IDXGIOutput::WaitForVBlank() for the exact HMONITOR hosting the active MIDI Editor,
// with automatic DwmFlush() fallback on device loss / display sleep / virtual displays,
// idle parking via std::condition_variable (0% idle CPU), and atomic tick coalescing.
class VBlankPacer
{
public:
    VBlankPacer() = default;
    ~VBlankPacer();

    VBlankPacer(const VBlankPacer&) = delete;
    VBlankPacer& operator=(const VBlankPacer&) = delete;

    void Start(HWND msgHwnd, UINT tickMsg);
    void Stop();

    // Parks or wakes the worker thread (0% CPU when false).
    void SetActive(bool active);

    // Updates which monitor's VBlank to synchronize with (mixed-refresh multi-monitor safe).
    void SetTargetMonitor(HMONITOR hmon);

    // Forces DXGI output re-acquisition (e.g. on WM_DISPLAYCHANGE).
    void NotifyDisplayChange();

    // Called by the main thread after handling tickMsg to allow the next VBlank notification.
    void AcknowledgeTick() noexcept
    {
        m_pendingTick.store(false, std::memory_order_release);
    }

    PacerStats GetStats() const;

private:
    void ThreadProc();

    HWND m_msgHwnd = nullptr;
    UINT m_tickMsg = 0;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_running = false;
    bool m_active = false;

    std::atomic<HMONITOR> m_targetMonitor{ nullptr };
    std::atomic<uint32_t> m_displayGen{ 0 };
    std::atomic<bool> m_pendingTick{ false };

    // Telemetry
    std::atomic<bool> m_usingDxgi{ false };
    std::atomic<uint64_t> m_vblankTicks{ 0 };
    std::atomic<uint64_t> m_dxgiFallbacks{ 0 };
    std::string m_outputName;

    std::thread m_thread;
};

} // namespace rpk
