#pragma once
#include <filesystem>
#include "DialogueRange.h"
#include "Gaze.h"

namespace dg {
struct PanelSettings {
    float sideOffsetMeters{1.f};
    float forwardOffsetMeters{};
    float heightOffsetMeters{1.57f};
    float widthMeters{1.14f};
    float yawOffsetDegrees{};
    float pitchDegrees{10.f};
    float leaveDistanceMeters{defaultLeaveDistanceMeters};
    float gazeAngleDegrees{defaultGazeAngleDegrees};
};
// Startup-only I/O. Existing files are read without rewriting user settings.
PanelSettings loadPanelSettings(const std::filesystem::path& path);
}
