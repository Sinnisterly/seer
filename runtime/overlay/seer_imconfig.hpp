// Included by imgui.h (IMGUI_USER_CONFIG). ImGui keeps its current context in one global, and the
// menu window draws on its own thread while the game's render thread uses that global, so a
// thread can point ImGui at a context of its own.
#pragma once
struct ImGuiContext;
inline ImGuiContext* loathe_imgui_shared = nullptr;
inline thread_local ImGuiContext** loathe_imgui_own = nullptr;
#define GImGui (*(loathe_imgui_own ? loathe_imgui_own : &loathe_imgui_shared))
