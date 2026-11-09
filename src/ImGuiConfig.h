#pragma once
// RPS UI's shared Dear ImGui configuration; the host refuses any other build.
#include <RPS_UI_Framework/ImGuiBuild.h>
// The render thread uses one context per panel. Safe-retirement can destroy a
// different, idle panel on the game thread; a process-global current context
// would race that render even though the retired panel itself is quiescent.
struct ImGuiContext;
extern thread_local ImGuiContext* dgImGuiContext;
#define GImGui dgImGuiContext
