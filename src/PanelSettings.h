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
// Startup-only I/O: DG_dialogue.toml at path through RPS Framework's settings
// store, created when missing and organized; DG_dialogue.ini beside it is
// migrated once and deleted. A value outside its range uses its default.
PanelSettings loadPanelSettings(const std::filesystem::path& path);
}
