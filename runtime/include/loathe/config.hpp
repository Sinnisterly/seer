#pragma once
// Build-wide settings and small macros shared by every SDK header.

#define LOATHE_VERSION "0.5.0-beta.1"

#if defined(_WIN64)
#define LOATHE_ARCH_NAME "x64"
#else
#define LOATHE_ARCH_NAME "x86"
#endif

#define LOATHE_CAT_(a, b) a##b
#define LOATHE_CAT(a, b) LOATHE_CAT_(a, b)

#ifdef __cplusplus
#define LOATHE_C_API extern "C" __declspec(dllexport)
#else
#define LOATHE_C_API __declspec(dllexport)
#endif
