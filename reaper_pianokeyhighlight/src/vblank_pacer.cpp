#include "vblank_pacer.h"

#include <dwmapi.h>
#include <dxgi.h>
#include <mmsystem.h>

#include <chrono>

namespace rpk
{

namespace
{

std::string WideToUtf8(const wchar_t* ws)
{
    if (!ws || !ws[0]) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

bool AcquireDxgiOutputForMonitor(HMONITOR targetMon, IDXGIOutput** outOutput, std::string& outName)
{
    *outOutput = nullptr;
    outName.clear();

    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory)
    {
        return false;
    }

    IDXGIOutput* fallbackOutput = nullptr;
    std::string fallbackName;

    for (UINT ai = 0; ; ++ai)
    {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND)
        {
            break;
        }
        if (!adapter) continue;

        for (UINT oi = 0; ; ++oi)
        {
            IDXGIOutput* output = nullptr;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND)
            {
                break;
            }
            if (!output) continue;

            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)))
            {
                if (targetMon && desc.Monitor == targetMon)
                {
                    *outOutput = output;
                    outName = WideToUtf8(desc.DeviceName);
                    if (fallbackOutput) fallbackOutput->Release();
                    adapter->Release();
                    factory->Release();
                    return true;
                }
                if (!fallbackOutput && desc.AttachedToDesktop)
                {
                    fallbackOutput = output;
                    fallbackName = WideToUtf8(desc.DeviceName);
                    output = nullptr; // transferred ownership to fallbackOutput
                }
            }
            if (output) output->Release();
        }
        adapter->Release();
    }

    factory->Release();

    if (fallbackOutput)
    {
        *outOutput = fallbackOutput;
        outName = std::move(fallbackName);
        return true;
    }
    return false;
}

} // namespace

VBlankPacer::~VBlankPacer()
{
    Stop();
}

void VBlankPacer::Start(HWND msgHwnd, UINT tickMsg)
{
    Stop();
    m_msgHwnd = msgHwnd;
    m_tickMsg = tickMsg;
    m_pendingTick.store(false, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running = true;
        m_active = false;
    }

    m_thread = std::thread(&VBlankPacer::ThreadProc, this);
}

void VBlankPacer::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running = false;
        m_active = false;
    }
    m_cv.notify_all();

    if (m_thread.joinable())
    {
        m_thread.join();
    }
    m_msgHwnd = nullptr;
    m_pendingTick.store(false, std::memory_order_release);
}

void VBlankPacer::SetActive(bool active)
{
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_active != active)
        {
            m_active = active;
            changed = true;
        }
    }
    if (changed && active)
    {
        m_cv.notify_one();
    }
}

void VBlankPacer::SetTargetMonitor(HMONITOR hmon)
{
    if (!hmon) return;
    const HMONITOR prev = m_targetMonitor.exchange(hmon, std::memory_order_acq_rel);
    if (prev != hmon)
    {
        m_displayGen.fetch_add(1, std::memory_order_acq_rel);
    }
}

void VBlankPacer::NotifyDisplayChange()
{
    m_displayGen.fetch_add(1, std::memory_order_acq_rel);
}

PacerStats VBlankPacer::GetStats() const
{
    PacerStats st{};
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        st.active = m_active;
        st.outputName = m_outputName;
    }
    st.usingDxgi = m_usingDxgi.load(std::memory_order_relaxed);
    st.vblankTicks = m_vblankTicks.load(std::memory_order_relaxed);
    st.dxgiFallbacks = m_dxgiFallbacks.load(std::memory_order_relaxed);
    return st;
}

void VBlankPacer::ThreadProc()
{
    IDXGIOutput* dxgiOutput = nullptr;
    HMONITOR acquiredMon = nullptr;
    uint32_t acquiredGen = 0;
    auto lastRetryTime = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    bool timerPeriodActive = false;

    auto releaseDxgi = [&]()
    {
        if (dxgiOutput)
        {
            dxgiOutput->Release();
            dxgiOutput = nullptr;
        }
        m_usingDxgi.store(false, std::memory_order_relaxed);
    };

    for (;;)
    {
        // Park at 0% CPU while idle
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_active && timerPeriodActive)
            {
                timeEndPeriod(1);
                timerPeriodActive = false;
            }
            m_cv.wait(lock, [&]() { return !m_running || m_active; });
            if (!m_running)
            {
                break;
            }
            if (!timerPeriodActive)
            {
                timeBeginPeriod(1);
                timerPeriodActive = true;
            }
        }

        const HMONITOR wantedMon = m_targetMonitor.load(std::memory_order_acquire);
        const uint32_t wantedGen = m_displayGen.load(std::memory_order_acquire);

        if (!dxgiOutput || acquiredMon != wantedMon || acquiredGen != wantedGen)
        {
            const auto now = std::chrono::steady_clock::now();
            const bool urgent = (acquiredMon != wantedMon || acquiredGen != wantedGen);
            if (urgent || (now - lastRetryTime) >= std::chrono::seconds(1))
            {
                releaseDxgi();
                lastRetryTime = now;
                acquiredMon = wantedMon;
                acquiredGen = wantedGen;

                std::string name;
                if (AcquireDxgiOutputForMonitor(wantedMon, &dxgiOutput, name))
                {
                    m_usingDxgi.store(true, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_outputName = std::move(name);
                }
                else
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_outputName = "DwmFlush fallback";
                }
            }
        }

        bool waitedOk = false;
        if (dxgiOutput)
        {
            const HRESULT hr = dxgiOutput->WaitForVBlank();
            if (SUCCEEDED(hr))
            {
                waitedOk = true;
            }
            else
            {
                // Device removed, sleep/wake, mode change, or virtual desktop switch
                releaseDxgi();
                m_dxgiFallbacks.fetch_add(1, std::memory_order_relaxed);
                lastRetryTime = std::chrono::steady_clock::now();
            }
        }

        if (!waitedOk)
        {
            if (FAILED(DwmFlush()))
            {
                Sleep(4);
            }
        }

        m_vblankTicks.fetch_add(1, std::memory_order_relaxed);

        // Coalesce: never pile up WM_APP_VBLANK messages if the UI thread stalls
        if (!m_pendingTick.exchange(true, std::memory_order_acq_rel))
        {
            if (m_msgHwnd && IsWindow(m_msgHwnd))
            {
                if (!PostMessageW(m_msgHwnd, m_tickMsg, 0, 0))
                {
                    m_pendingTick.store(false, std::memory_order_release);
                }
            }
            else
            {
                m_pendingTick.store(false, std::memory_order_release);
            }
        }
    }

    if (timerPeriodActive)
    {
        timeEndPeriod(1);
    }
    releaseDxgi();
}

} // namespace rpk
