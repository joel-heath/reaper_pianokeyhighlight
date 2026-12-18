#include "reaper_api.h"

namespace rpk
{

ReaperApi g_api{};

template <typename Fn>
static void LoadFunc(reaper_plugin_info_t* rec, Fn& dst, const char* name)
{
    dst = reinterpret_cast<Fn>(rec->GetFunc(name));
}

bool ReaperApi::Load(reaper_plugin_info_t* rec)
{
    if (!rec || rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc)
    {
        return false;
    }

    hwndMain = rec->hwnd_main;
    Register = rec->Register;

    LoadFunc(rec, GetPlayState, "GetPlayState");
    LoadFunc(rec, GetPlayPosition, "GetPlayPosition");
    LoadFunc(rec, GetCursorPosition, "GetCursorPosition");
    LoadFunc(rec, Master_GetPlayRate, "Master_GetPlayRate");

    LoadFunc(rec, MIDIEditor_GetActive, "MIDIEditor_GetActive");
    LoadFunc(rec, MIDIEditor_GetTake, "MIDIEditor_GetTake");
    LoadFunc(rec, MIDIEditor_EnumTakes, "MIDIEditor_EnumTakes");
    LoadFunc(rec, MIDIEditor_GetMode, "MIDIEditor_GetMode");
    LoadFunc(rec, MIDIEditor_GetSetting_int, "MIDIEditor_GetSetting_int");

    LoadFunc(rec, MIDI_GetAllEvts, "MIDI_GetAllEvts");
    LoadFunc(rec, MIDI_GetHash, "MIDI_GetHash");
    LoadFunc(rec, MIDI_GetPPQPosFromProjTime, "MIDI_GetPPQPosFromProjTime");
    LoadFunc(rec, MIDI_GetProjTimeFromPPQPos, "MIDI_GetProjTimeFromPPQPos");
    LoadFunc(rec, MIDI_EnumSelNotes, "MIDI_EnumSelNotes");
    LoadFunc(rec, MIDI_GetNote, "MIDI_GetNote");

    LoadFunc(rec, ValidatePtr2, "ValidatePtr2");
    LoadFunc(rec, GetMediaItemTake_Item, "GetMediaItemTake_Item");
    LoadFunc(rec, GetMediaItemTake_Source, "GetMediaItemTake_Source");
    LoadFunc(rec, GetMediaSourceLength, "GetMediaSourceLength");
    LoadFunc(rec, GetMediaItemInfo_Value, "GetMediaItemInfo_Value");
    LoadFunc(rec, GetMediaItemTakeInfo_Value, "GetMediaItemTakeInfo_Value");
    LoadFunc(rec, CountTakes, "CountTakes");
    LoadFunc(rec, GetTake, "GetTake");
    LoadFunc(rec, GetItemStateChunk, "GetItemStateChunk");
    LoadFunc(rec, GetProjectStateChangeCount, "GetProjectStateChangeCount");

    LoadFunc(rec, CoolSB_GetScrollInfo, "CoolSB_GetScrollInfo");
    LoadFunc(rec, GetToggleCommandStateEx, "GetToggleCommandStateEx");
    LoadFunc(rec, GetLastColorThemeFile, "GetLastColorThemeFile");
    LoadFunc(rec, GetThemeColor, "GetThemeColor");
    LoadFunc(rec, GR_SelectColor, "GR_SelectColor");
    LoadFunc(rec, GetResourcePath, "GetResourcePath");
    LoadFunc(rec, GetExtState, "GetExtState");
    LoadFunc(rec, SetExtState, "SetExtState");
    LoadFunc(rec, AddExtensionsMainMenu, "AddExtensionsMainMenu");
    LoadFunc(rec, ShowConsoleMsg, "ShowConsoleMsg");

    return GetPlayState != nullptr &&
           GetPlayPosition != nullptr &&
           MIDIEditor_GetActive != nullptr &&
           MIDIEditor_GetTake != nullptr &&
           MIDI_GetAllEvts != nullptr &&
           MIDI_GetPPQPosFromProjTime != nullptr;
}

void ReaperApi::Reset()
{
    *this = ReaperApi{};
}

} // namespace rpk
