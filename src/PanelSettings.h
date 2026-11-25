#pragma once
#include <cstdint>
#include <filesystem>
#include "DialogueRange.h"
#include "Gaze.h"

namespace dg {
// The panel's layout. Pip-Boy: separate rows, the NPC's line on a plate above the choices
// and the soft highlight. Minimal: flat translucent rows and a solid highlight, nothing else.
enum class PanelStyle : std::uint8_t {PipBoy=1,Minimal=2};
// The panel's colours and finish, DragonGlass's own (src/DialogueTheme.h).
enum class PanelTheme : std::uint8_t {NewVegas=1,Obsidian=2};
// Where the panel lives. Npc: beside the NPC, placed once per conversation. Player: at
// arm's reach in front of the player, catching up with turning and movement after a lag;
// looking away never fades it.
enum class PanelAnchorMode : std::uint8_t {Npc=1,Player=2};
struct PanelSettings {
    float sideOffsetMeters{1.f};
    float forwardOffsetMeters{};
    float heightOffsetMeters{1.57f};
    float widthMeters{1.14f};
    float yawOffsetDegrees{};
    float pitchDegrees{10.f};
    float leaveDistanceMeters{defaultLeaveDistanceMeters};
    float gazeAngleDegrees{defaultGazeAngleDegrees};
    // Player anchor: offsets from the eyes along the panel's facing, its width and how it follows.
    float followDistanceMeters{.55f};
    float followSideOffsetMeters{};
    float followHeightOffsetMeters{-.25f};
    float followWidthMeters{.6f};
    float followTurnDeadzoneDegrees{25.f};
    float followCatchUpSeconds{.4f};
    PanelStyle style{PanelStyle::PipBoy};
    PanelTheme theme{PanelTheme::NewVegas};
    PanelAnchorMode anchor{PanelAnchorMode::Npc};
    [[nodiscard]] float panelWidthMeters() const noexcept {
        return anchor==PanelAnchorMode::Player?followWidthMeters:widthMeters;
    }
};
// Startup-only I/O: DragonGlass.toml at path through RPS Framework's settings
// store, created when missing and organized. A value outside its range uses its default.
PanelSettings loadPanelSettings(const std::filesystem::path& path);
}
