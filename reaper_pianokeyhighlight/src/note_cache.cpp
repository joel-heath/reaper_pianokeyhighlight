#include "note_cache.h"
#include "reaper_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace rpk
{

void NoteCache::CollectEditorTakes(HWND editorHwnd, bool includeSecondary, std::vector<void*>& outTakes) const
{
    outTakes.clear();
    if (!editorHwnd || !g_api.MIDIEditor_GetTake)
    {
        return;
    }

    void* activeTake = g_api.MIDIEditor_GetTake(editorHwnd);
    if (activeTake)
    {
        outTakes.push_back(activeTake);
    }

    if (includeSecondary && g_api.MIDIEditor_EnumTakes)
    {
        // Enumerate all visible/open takes in this MIDI editor (editable_only = false includes visible secondary takes)
        for (int idx = 0; idx < 64; ++idx)
        {
            void* t = g_api.MIDIEditor_EnumTakes(editorHwnd, idx, false);
            if (!t) break;
            if (std::find(outTakes.begin(), outTakes.end(), t) == outTakes.end())
            {
                outTakes.push_back(t);
            }
        }
    }
}

const TakeNoteCacheEntry* NoteCache::GetOrUpdateTake(void* take)
{
    if (!take || !g_api.MIDI_GetAllEvts)
    {
        return nullptr;
    }

    if (g_api.ValidatePtr2 && !g_api.ValidatePtr2(nullptr, take, "MediaItem_Take*"))
    {
        m_entries.erase(take);
        return nullptr;
    }

    char hashBuf[128]{};
    bool hasHash = false;
    if (g_api.MIDI_GetHash)
    {
        hasHash = g_api.MIDI_GetHash(take, true, hashBuf, static_cast<int>(sizeof(hashBuf)));
    }

    auto& entry = m_entries[take];
    if (hasHash && !entry.notesHash.empty() && entry.notesHash == hashBuf)
    {
        return &entry;
    }

    RebuildEntry(take, hasHash ? std::string(hashBuf) : std::string(), entry);
    return &entry;
}

void NoteCache::RebuildEntry(void* take, const std::string& hash, TakeNoteCacheEntry& entry)
{
    entry.spans.clear();
    entry.sourceEndPPQ = 0.0;
    entry.notesHash = hash;
    ++entry.rebuildCount;
    ++m_totalRebuilds;

    if (m_evtScratch.size() < 65536)
    {
        m_evtScratch.resize(65536);
    }

    int bufSz = static_cast<int>(m_evtScratch.size());
    bool ok = g_api.MIDI_GetAllEvts(take, m_evtScratch.data(), &bufSz);
    if (!ok && bufSz > static_cast<int>(m_evtScratch.size()) && bufSz <= 64 * 1024 * 1024)
    {
        m_evtScratch.resize(static_cast<size_t>(bufSz) + 1024);
        bufSz = static_cast<int>(m_evtScratch.size());
        ok = g_api.MIDI_GetAllEvts(take, m_evtScratch.data(), &bufSz);
    }

    if (!ok || bufSz <= 0)
    {
        return;
    }

    struct OpenNote
    {
        double startPPQ = 0.0;
        bool muted = false;
    };

    // Per (channel * 128 + pitch) open note FIFO stack (supports overlapping same-pitch notes)
    std::array<std::vector<OpenNote>, 16 * 128> openNotes{};

    const char* data = m_evtScratch.data();
    int cursor = 0;
    double ppq = 0.0;

    while (cursor + 9 <= bufSz)
    {
        int32_t offset = 0;
        std::memcpy(&offset, data + cursor, sizeof(int32_t));
        cursor += sizeof(int32_t);

        const uint8_t flags = static_cast<uint8_t>(data[cursor]);
        cursor += 1;

        int32_t msgLen = 0;
        std::memcpy(&msgLen, data + cursor, sizeof(int32_t));
        cursor += sizeof(int32_t);

        ppq += static_cast<double>(offset);

        if (msgLen < 0 || cursor + msgLen > bufSz)
        {
            break;
        }

        const uint8_t* msg = reinterpret_cast<const uint8_t*>(data + cursor);
        cursor += msgLen;

        if (msgLen >= 3)
        {
            const uint8_t status = msg[0];
            const uint8_t type = status & 0xF0u;
            const uint8_t chan = status & 0x0Fu;

            if (type == 0x90u || type == 0x80u)
            {
                const uint8_t pitch = msg[1] & 0x7Fu;
                const uint8_t vel = msg[2] & 0x7Fu;
                const bool isNoteOn = (type == 0x90u && vel > 0);
                const bool isMuted = (flags & 0x02u) != 0;
                const size_t slot = static_cast<size_t>(chan) * 128u + pitch;

                if (isNoteOn)
                {
                    openNotes[slot].push_back({ ppq, isMuted });
                }
                else
                {
                    auto& q = openNotes[slot];
                    if (!q.empty())
                    {
                        const OpenNote on = q.front();
                        q.erase(q.begin());
                        if (!on.muted && ppq > on.startPPQ)
                        {
                            NoteSpan sp{};
                            sp.startPPQ = on.startPPQ;
                            sp.endPPQ = ppq;
                            sp.pitch = pitch;
                            sp.channel = chan;
                            entry.spans.push_back(sp);
                        }
                    }
                }
            }
            else if (type == 0xB0u && msg[1] == 0x7Bu && msg[2] == 0x00u)
            {
                // REAPER's All-Notes-Off sentinel marks the MIDI source end PPQ
                entry.sourceEndPPQ = ppq;
            }
        }
    }

    if (entry.sourceEndPPQ <= 0.0)
    {
        entry.sourceEndPPQ = ppq;
    }

    // Close any unclosed note-ons at sourceEndPPQ so stuck notes never go silently missing
    for (size_t slot = 0; slot < openNotes.size(); ++slot)
    {
        for (const auto& on : openNotes[slot])
        {
            if (!on.muted && entry.sourceEndPPQ > on.startPPQ)
            {
                NoteSpan sp{};
                sp.startPPQ = on.startPPQ;
                sp.endPPQ = entry.sourceEndPPQ;
                sp.pitch = static_cast<uint8_t>(slot & 127u);
                sp.channel = static_cast<uint8_t>(slot >> 7u);
                entry.spans.push_back(sp);
            }
        }
    }

    // Sort by startPPQ and compute prefix max endPPQ for O(log N + k) interval lookup
    std::sort(entry.spans.begin(), entry.spans.end(),
              [](const NoteSpan& a, const NoteSpan& b) { return a.startPPQ < b.startPPQ; });

    double runningMaxEnd = -1e30;
    for (auto& sp : entry.spans)
    {
        if (sp.endPPQ > runningMaxEnd)
        {
            runningMaxEnd = sp.endPPQ;
        }
        sp.maxEndPrefix = runningMaxEnd;
    }
}

PitchMask NoteCache::EvaluateAtProjTime(const std::vector<void*>& takes, double projTimeSec)
{
    PitchMask mask{};
    if (!g_api.MIDI_GetPPQPosFromProjTime)
    {
        return mask;
    }

    for (void* take : takes)
    {
        if (!take) continue;

        bool looped = false;
        if (g_api.GetMediaItemTake_Item && g_api.GetMediaItemInfo_Value)
        {
            void* item = g_api.GetMediaItemTake_Item(take);
            if (item)
            {
                // Skip muted items
                if (g_api.GetMediaItemInfo_Value(item, "B_MUTE_ACTUAL") > 0.5 ||
                    g_api.GetMediaItemInfo_Value(item, "B_MUTE") > 0.5)
                {
                    continue;
                }

                const double itemStart = g_api.GetMediaItemInfo_Value(item, "D_POSITION");
                const double itemLen = g_api.GetMediaItemInfo_Value(item, "D_LENGTH");
                if (projTimeSec < itemStart || projTimeSec >= itemStart + itemLen)
                {
                    continue;
                }

                looped = g_api.GetMediaItemInfo_Value(item, "B_LOOPSRC") > 0.5;
            }
        }

        const TakeNoteCacheEntry* entry = GetOrUpdateTake(take);
        if (!entry || entry->spans.empty())
        {
            continue;
        }

        double ppq = g_api.MIDI_GetPPQPosFromProjTime(take, projTimeSec);

        // Handle looped MIDI takes cleanly by wrapping into [0, sourceEndPPQ)
        if (looped && entry->sourceEndPPQ > 1e-6)
        {
            if (ppq >= entry->sourceEndPPQ || ppq < 0.0)
            {
                ppq = std::fmod(ppq, entry->sourceEndPPQ);
                if (ppq < 0.0) ppq += entry->sourceEndPPQ;
            }
        }

        // Binary search for the first span with startPPQ > ppq
        const auto& spans = entry->spans;
        auto it = std::upper_bound(spans.begin(), spans.end(), ppq,
                                   [](double val, const NoteSpan& sp) { return val < sp.startPPQ; });

        size_t idx = static_cast<size_t>(it - spans.begin());
        while (idx > 0)
        {
            --idx;
            const NoteSpan& sp = spans[idx];
            if (sp.maxEndPrefix <= ppq)
            {
                break; // No earlier span can possibly reach ppq
            }
            if (ppq >= sp.startPPQ && ppq < sp.endPPQ)
            {
                mask.Set(sp.pitch);
            }
        }
    }

    return mask;
}

PitchMask NoteCache::EvaluateSelected(const std::vector<void*>& takes) const
{
    PitchMask mask{};
    if (!g_api.MIDI_EnumSelNotes || !g_api.MIDI_GetNote)
    {
        return mask;
    }

    for (void* take : takes)
    {
        if (!take) continue;
        if (g_api.ValidatePtr2 && !g_api.ValidatePtr2(nullptr, take, "MediaItem_Take*"))
        {
            continue;
        }

        int idx = g_api.MIDI_EnumSelNotes(take, -1);
        int guard = 0;
        while (idx >= 0 && guard < 16384)
        {
            bool sel = false;
            bool muted = false;
            double s = 0.0, e = 0.0;
            int chan = 0, pitch = -1, vel = 0;
            if (g_api.MIDI_GetNote(take, idx, &sel, &muted, &s, &e, &chan, &pitch, &vel))
            {
                if (sel && pitch >= 0 && pitch <= 127)
                {
                    mask.Set(pitch);
                    // Short-circuit if all 128 pitches are already lit
                    if (mask.lo == ~uint64_t{ 0 } && mask.hi == ~uint64_t{ 0 })
                    {
                        return mask;
                    }
                }
            }
            idx = g_api.MIDI_EnumSelNotes(take, idx);
            ++guard;
        }
    }

    return mask;
}

void NoteCache::PruneInvalidTakes()
{
    if (!g_api.ValidatePtr2) return;
    for (auto it = m_entries.begin(); it != m_entries.end(); )
    {
        if (!g_api.ValidatePtr2(nullptr, it->first, "MediaItem_Take*"))
        {
            it = m_entries.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void NoteCache::Clear()
{
    m_entries.clear();
}

} // namespace rpk
