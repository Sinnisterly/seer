/* Plain C functions exported from the proxy DLL. Anything can call these: other
   DLLs, C# through DllImport, Lua through FFI. Strings are UTF-8 and are copied
   into your buffer; the return value is the full length needed. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "config.hpp"

/* The layout is fixed: compiled callers pass this struct, so new fields need a new function. */
typedef struct LoatheFeature
{
    char id[64];
    char name[128];
    char kind[16];
    char hotkey[32];
    char reason[128];
    int enabled;
    int available;
    int has_value;
    int is_action;
    double value, min, max, step;
} LoatheFeature;

LOATHE_C_API const char* Loathe_Version(void);
LOATHE_C_API void Loathe_Log(int level, const char* tag, const char* text);

LOATHE_C_API int Loathe_OpenDashboard(void);
LOATHE_C_API int Loathe_IsDashboardRunning(void);
LOATHE_C_API size_t Loathe_DashboardUrl(char* out, size_t cap);

LOATHE_C_API uintptr_t Loathe_GetTarget(const char* name);
LOATHE_C_API int Loathe_TargetStatus(const char* name); /* 0 ok, 1 healed, 2 pending, 3 broken, -1 unknown */

/* These work from the game's own thread too, including from inside a method that a
   feature is calling. A switch of that same feature then happens when the call returns. */
LOATHE_C_API uint64_t Loathe_FeaturesRevision(void);
LOATHE_C_API int Loathe_FeatureCount(void);
LOATHE_C_API int Loathe_GetFeature(int index, LoatheFeature* out);
LOATHE_C_API int Loathe_ToggleFeature(const char* id);
LOATHE_C_API int Loathe_SetFeatureEnabled(const char* id, int on);
LOATHE_C_API int Loathe_SetFeatureValue(const char* id, double value);
LOATHE_C_API int Loathe_SetFeatureHotkey(const char* id, const char* hotkey);
LOATHE_C_API int Loathe_TriggerFeature(const char* id);

/* In-game menu from the dashboard's Menu Builder. For menus written in C or C#.
   Loathe_MenuClaim stops the built-in window: your menu draws the layout instead.
   Loathe_MenuJson fills out with the layout and live feature state (UTF-8 JSON) and
   returns the full length, so call it with cap 0 first to size the buffer.
   Loathe_MenuAct takes one click as JSON: {"op":"trigger"|"enabled"|"value","id":"...","on":true,"value":1.5},
   {"op":"input","id":"...","index":0,"value":"..."}, {"op":"reset"} or {"op":"typing","on":true} */
LOATHE_C_API uint64_t Loathe_MenuRevision(void);
LOATHE_C_API void Loathe_MenuClaim(const char* menu_name);
LOATHE_C_API size_t Loathe_MenuJson(char* out, size_t cap);
LOATHE_C_API int Loathe_MenuAct(const char* action_json);
