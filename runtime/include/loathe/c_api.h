/* Plain C functions exported from the proxy DLL. Anything can call these: other
   DLLs, C# through DllImport, Lua through FFI. Strings are UTF-8 and are copied
   into your buffer; the return value is the full length needed. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "config.hpp"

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

LOATHE_C_API uint64_t Loathe_FeaturesRevision(void);
LOATHE_C_API int Loathe_FeatureCount(void);
LOATHE_C_API int Loathe_GetFeature(int index, LoatheFeature* out);
LOATHE_C_API int Loathe_ToggleFeature(const char* id);
LOATHE_C_API int Loathe_SetFeatureEnabled(const char* id, int on);
LOATHE_C_API int Loathe_SetFeatureValue(const char* id, double value);
LOATHE_C_API int Loathe_SetFeatureHotkey(const char* id, const char* hotkey);
LOATHE_C_API int Loathe_TriggerFeature(const char* id);
