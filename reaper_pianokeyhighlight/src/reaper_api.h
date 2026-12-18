#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

constexpr int REAPER_PLUGIN_VERSION = 0x20E;
constexpr int MIDI_EDITOR_SECTION_ID = 32060;

// Built-in REAPER MIDI Editor command IDs (section 32060)
constexpr int MIDI_CMD_MODE_PIANO_ROLL = 40042;
constexpr int MIDI_CMD_MODE_NAMED_NOTES = 40043;
constexpr int MIDI_CMD_MODE_EVENT_LIST = 40056;
constexpr int MIDI_CMD_MODE_NOTATION = 40954;
constexpr int MIDI_CMD_SHOW_ALL_NOTE_ROWS = 40452;
constexpr int MIDI_CMD_HIDE_UNUSED_AND_UNNAMED = 40453;
constexpr int MIDI_CMD_HIDE_UNUSED_NOTE_ROWS = 40454;

struct reaper_plugin_info_t
{
    int caller_version;
    HWND hwnd_main;
    int (*Register)(const char* name, void* infostruct);
    void* (*GetFunc)(const char* name);
};

struct custom_action_register_t
{
    int uniqueSectionId;
    const char* idStr;
    const char* name;
    void* extra;
};

struct KbdSectionInfo;

namespace rpk
{

struct ReaperApi
{
    HWND hwndMain = nullptr;
    int (*Register)(const char* name, void* infostruct) = nullptr;

    // Transport & cursor
    int (*GetPlayState)() = nullptr;
    double (*GetPlayPosition)() = nullptr;
    double (*GetCursorPosition)() = nullptr;
    double (*Master_GetPlayRate)(void* proj) = nullptr;

    // MIDI Editor
    HWND (*MIDIEditor_GetActive)() = nullptr;
    void* (*MIDIEditor_GetTake)(HWND midieditor) = nullptr;
    void* (*MIDIEditor_EnumTakes)(HWND midieditor, int takeindex, bool editable_only) = nullptr;
    int (*MIDIEditor_GetMode)(HWND midieditor) = nullptr;
    int (*MIDIEditor_GetSetting_int)(HWND midieditor, const char* setting_desc) = nullptr;

    // MIDI data
    bool (*MIDI_GetAllEvts)(void* take, char* bufNeedBig, int* bufNeedBig_sz) = nullptr;
    bool (*MIDI_GetHash)(void* take, bool notesonly, char* hash, int hash_sz) = nullptr;
    double (*MIDI_GetPPQPosFromProjTime)(void* take, double projtime) = nullptr;
    double (*MIDI_GetProjTimeFromPPQPos)(void* take, double ppqpos) = nullptr;
    int (*MIDI_EnumSelNotes)(void* take, int noteidx) = nullptr;
    bool (*MIDI_GetNote)(void* take, int noteidx, bool* selectedOut, bool* mutedOut,
                         double* startppqposOut, double* endppqposOut,
                         int* chanOut, int* pitchOut, int* velOut) = nullptr;

    // Items / Takes / Sources
    bool (*ValidatePtr2)(void* proj, void* pointer, const char* ctypename) = nullptr;
    void* (*GetMediaItemTake_Item)(void* take) = nullptr;
    void* (*GetMediaItemTake_Source)(void* take) = nullptr;
    double (*GetMediaSourceLength)(void* source, bool* lengthIsQNOut) = nullptr;
    double (*GetMediaItemInfo_Value)(void* item, const char* parmname) = nullptr;
    double (*GetMediaItemTakeInfo_Value)(void* take, const char* parmname) = nullptr;
    int (*CountTakes)(void* item) = nullptr;
    void* (*GetTake)(void* item, int takeidx) = nullptr;
    bool (*GetItemStateChunk)(void* item, char* strNeedBig, int strNeedBig_sz, bool isundoOptional) = nullptr;
    int (*GetProjectStateChangeCount)(void* proj) = nullptr;

    // UI / Scroll / ExtState / Menu / Console
    BOOL (*CoolSB_GetScrollInfo)(HWND hwnd, int nBar, LPSCROLLINFO lpsi) = nullptr;
    int (*GetToggleCommandStateEx)(int section_id, int command_id) = nullptr;
    const char* (*GetLastColorThemeFile)() = nullptr;
    int (*GetThemeColor)(const char* ini_key, int flags) = nullptr;
    int (*GR_SelectColor)(HWND hwnd, int* colorOut) = nullptr;
    const char* (*GetResourcePath)() = nullptr;
    const char* (*GetExtState)(const char* section, const char* key) = nullptr;
    void (*SetExtState)(const char* section, const char* key, const char* val, bool persist) = nullptr;
    bool (*AddExtensionsMainMenu)() = nullptr;
    void (*ShowConsoleMsg)(const char* msg) = nullptr;

    bool Load(reaper_plugin_info_t* rec);
    void Reset();
};

extern ReaperApi g_api;

} // namespace rpk
