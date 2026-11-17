#include "PanelSettings.h"
#include <RPS/Settings/Store.h>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <vector>

namespace dg {
namespace {
namespace settings=RPS::Settings;
struct Option {
    const char* table;
    const char* key;
    float PanelSettings::* value;
    float low,high;
    const char* help;
};
const char* category(std::string_view table) {
    if (table=="Dialogue") return "01. Conversation";
    return table=="Follow"?"04. Panel Following You":"02. Panel Placement";
}
// File order. Dialogue and Panel values keep their INI names, tables and ranges;
// Follow is newer than the INI.
constexpr std::array kOptions{
    Option{"Dialogue","LeaveDistanceMeters",&PanelSettings::leaveDistanceMeters,.5f,50.f,
        "Full leave beyond this NPC distance. Looking or pointing away inside only pauses.\nActivation never exceeds this radius."},
    Option{"Dialogue","GazeAngleDegrees",&PanelSettings::gazeAngleDegrees,5.f,60.f,
        "One conversation at a time: the closest NPC within this many degrees of where you look."},
    Option{"Panel","SideOffsetMeters",&PanelSettings::sideOffsetMeters,-3.f,3.f,
        "Positive side is right of the NPC as seen when the conversation opens."},
    Option{"Panel","ForwardOffsetMeters",&PanelSettings::forwardOffsetMeters,-3.f,3.f,
        "Positive forward brings the panel toward your initial position."},
    Option{"Panel","HeightOffsetMeters",&PanelSettings::heightOffsetMeters,0.f,3.f,"Height of the panel's center above the NPC's feet."},
    Option{"Panel","WidthMeters",&PanelSettings::widthMeters,.3f,3.f,"Width of the panel; its height follows its shape."},
    Option{"Panel","YawOffsetDegrees",&PanelSettings::yawOffsetDegrees,-180.f,180.f,
        "Added to the initial facing from the panel center toward you. Positive yaw turns the front toward the panel's right."},
    Option{"Panel","PitchDegrees",&PanelSettings::pitchDegrees,-80.f,80.f,
        "Positive pitch tilts the top away, aiming the front upward."},
    Option{"Follow","DistanceMeters",&PanelSettings::followDistanceMeters,.2f,1.5f,
        "With Panel Anchor 2: how far in front of your eyes the panel sits."},
    Option{"Follow","SideOffsetMeters",&PanelSettings::followSideOffsetMeters,-1.f,1.f,"Positive moves the panel to your right."},
    Option{"Follow","HeightOffsetMeters",&PanelSettings::followHeightOffsetMeters,-1.f,.5f,
        "Height of the panel's center relative to your eyes; negative is below.\n"
        "Below eye level keeps your view free; aiming your head at the panel gives it gaze control."},
    Option{"Follow","WidthMeters",&PanelSettings::followWidthMeters,.2f,1.5f,"Width of the panel; its height follows its shape."},
    Option{"Follow","TurnDeadzoneDegrees",&PanelSettings::followTurnDeadzoneDegrees,0.f,90.f,
        "How far you can turn away from the panel before it starts to follow."},
    Option{"Follow","CatchUpSeconds",&PanelSettings::followCatchUpSeconds,.05f,3.f,
        "How long the panel takes to catch up once it follows; larger is slower and smoother."},
};
std::string text(float value) {
    std::array<char,32> buffer{};
    const auto written=std::to_chars(buffer.data(),buffer.data()+buffer.size(),value);
    return std::string(buffer.data(),static_cast<std::size_t>(written.ptr-buffer.data()));
}
std::string canonical(float value) {
    return settings::normalizeValue(settings::ValueType::Float,text(value)).value_or("0.0");
}
}

PanelSettings loadPanelSettings(const std::filesystem::path& path) {
    const PanelSettings defaults;
    const auto directory=path.parent_path();
    std::filesystem::create_directories(directory);
    std::vector<settings::Definition> definitions;
    std::vector<std::string> oldDefaults; // Owns the text the old keys view.
    std::vector<settings::LegacyKey> legacy;
    oldDefaults.reserve(kOptions.size());
    for (const auto& option:kOptions) {
        const auto value=defaults.*option.value;
        definitions.push_back({option.table,option.key,category(option.table),
            std::format("{}\nRange: {} to {}.",option.help,text(option.low),text(option.high)),
            settings::Group::Player,settings::ValueType::Float,canonical(value)});
        if (std::string_view(option.table)=="Follow") continue;
        // The INI used the same names in the same sections, with these defaults.
        settings::LegacyKey key{};
        key.oldKey=option.key;key.table=option.table;key.key=option.key;key.oldSection=option.table;
        key.oldDefault=oldDefaults.emplace_back(canonical(value));
        legacy.push_back(key);
    }
    definitions.push_back({"Panel","Anchor","02. Panel Placement",
        "1 = NPC: the panel stands beside the NPC, placed once per conversation (the offsets above).\n"
        "2 = Player: the panel stays at arm's reach in front of you ([Follow]). It catches up after a lag\n"
        "when you turn or move, and looking away never hides it.",
        settings::Group::Player,settings::ValueType::Integer,"1"});
    definitions.push_back({"Panel","Style","03. Panel Look",
        "1 = Pip-Boy: rounded rows in the RPS UI theme's colours, the NPC's line above your choices.\n"
        "2 = Minimal: flat translucent rows with a solid highlight, nothing else.",
        settings::Group::Player,settings::ValueType::Integer,"1"});
    settings::Store store({directory,"DG Dialogue",path.filename().string(),{},
        "## DG_dialogue.toml - DG Dialogue settings\n"
        "## Restart the game after editing. Offsets and width are in game-world meters; angles are in degrees.\n"
        "## Panel Anchor chooses whether the panel stands beside the NPC or follows you.\n"
        "## Each option has its help above it. When the mod starts it adds new options with their defaults and\n"
        "## rewrites its help lines (##). Your own notes are kept when they start with a single # above an option.\n",{}},
        std::move(definitions),{{directory/"DG_dialogue.ini"},legacy});
    store.load(true);
    for (const auto& notice:store.notices()) spdlog::info("{}",notice);
    for (const auto& message:store.messages()) spdlog::warn("{}",message);
    PanelSettings result;
    for (const auto& option:kOptions) {
        const auto& value=store.find(option.table,option.key)->value;
        float parsed{};
        const auto read=std::from_chars(value.data(),value.data()+value.size(),parsed);
        if (read.ec!=std::errc{} || !std::isfinite(parsed) || parsed<option.low || parsed>option.high) {
            spdlog::warn("Invalid {}.{}={}; using {} (range {} to {})",option.table,option.key,value,
                defaults.*option.value,option.low,option.high);
            continue;
        }
        result.*option.value=parsed;
    }
    const auto& style=store.find("Panel","Style")->value;
    if (style=="1" || style=="2") result.style=static_cast<PanelStyle>(style[0]-'0');
    else spdlog::warn("Invalid Panel.Style={}; using 1 (Pip-Boy)",style);
    const auto& anchor=store.find("Panel","Anchor")->value;
    if (anchor=="1" || anchor=="2") result.anchor=static_cast<PanelAnchorMode>(anchor[0]-'0');
    else spdlog::warn("Invalid Panel.Anchor={}; using 1 (NPC)",anchor);
    return result;
}
}
