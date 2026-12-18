#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rpk
{

struct PitchMask
{
    uint64_t lo = 0; // MIDI pitches 0..63
    uint64_t hi = 0; // MIDI pitches 64..127

    void Clear() noexcept { lo = 0; hi = 0; }

    void Set(int pitch) noexcept
    {
        if (pitch < 0 || pitch > 127) return;
        if (pitch < 64) lo |= (uint64_t{ 1 } << pitch);
        else hi |= (uint64_t{ 1 } << (pitch - 64));
    }

    bool Test(int pitch) const noexcept
    {
        if (pitch < 0 || pitch > 127) return false;
        if (pitch < 64) return (lo & (uint64_t{ 1 } << pitch)) != 0;
        return (hi & (uint64_t{ 1 } << (pitch - 64))) != 0;
    }

    bool Any() const noexcept { return (lo | hi) != 0; }

    PitchMask operator|(const PitchMask& o) const noexcept { return { lo | o.lo, hi | o.hi }; }
    PitchMask operator^(const PitchMask& o) const noexcept { return { lo ^ o.lo, hi ^ o.hi }; }
    PitchMask& operator|=(const PitchMask& o) noexcept { lo |= o.lo; hi |= o.hi; return *this; }

    bool operator==(const PitchMask& o) const noexcept = default;
    bool operator!=(const PitchMask& o) const noexcept = default;
};

struct HighlightState
{
    PitchMask playback;
    PitchMask selection;
    PitchMask scrub;

    void Clear() noexcept
    {
        playback.Clear();
        selection.Clear();
        scrub.Clear();
    }

    bool Any() const noexcept
    {
        return playback.Any() || selection.Any() || scrub.Any();
    }

    PitchMask DiffMask(const HighlightState& other) const noexcept
    {
        return (playback ^ other.playback) |
               (selection ^ other.selection) |
               (scrub ^ other.scrub);
    }

    bool operator==(const HighlightState& o) const noexcept = default;
    bool operator!=(const HighlightState& o) const noexcept = default;
};

struct NoteSpan
{
    double startPPQ = 0.0;
    double endPPQ = 0.0;
    double maxEndPrefix = 0.0; // max(endPPQ) over spans[0..i] for O(log N + k) queries
    uint8_t pitch = 0;
    uint8_t channel = 0;
};

struct TakeNoteCacheEntry
{
    std::string notesHash;
    std::vector<NoteSpan> spans;
    double sourceEndPPQ = 0.0;
    uint64_t rebuildCount = 0;
};

class NoteCache
{
public:
    // Collects active take (and optional secondary visible takes) for a MIDI editor.
    void CollectEditorTakes(HWND editorHwnd, bool includeSecondary, std::vector<void*>& outTakes) const;

    // Evaluates sounding notes at a given project time (seconds) across takes.
    PitchMask EvaluateAtProjTime(const std::vector<void*>& takes, double projTimeSec);

    // Evaluates currently selected notes across takes (fast O(selected) via MIDI_EnumSelNotes).
    PitchMask EvaluateSelected(const std::vector<void*>& takes) const;

    // Periodic housekeeping: drops entries for deleted/invalid takes.
    void PruneInvalidTakes();

    // Clears all cached entries.
    void Clear();

    size_t CachedTakeCount() const noexcept { return m_entries.size(); }
    uint64_t TotalCacheRebuilds() const noexcept { return m_totalRebuilds; }

private:
    const TakeNoteCacheEntry* GetOrUpdateTake(void* take);
    void RebuildEntry(void* take, const std::string& hash, TakeNoteCacheEntry& entry);

    std::unordered_map<void*, TakeNoteCacheEntry> m_entries;
    std::vector<char> m_evtScratch;
    uint64_t m_totalRebuilds = 0;
};

} // namespace rpk
