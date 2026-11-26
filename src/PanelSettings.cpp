#include "PanelSettings.h"
#include <RPS/Settings/Store.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <memory>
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
// File order.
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
// DragonGlass.toml's store, kept open, and Mods Config's live values over it by "table.key".
struct Live {
    std::unique_ptr<settings::Store> store;
    std::map<std::string,std::string,std::less<>> previews;
};
Live& live() {static Live value;return value;}
std::string pathOf(std::string_view table,std::string_view key) {return std::format("{}.{}",table,key);}
bool knownOption(std::string_view table,std::string_view key) {
    if (table=="Panel" && (key=="Anchor" || key=="Style" || key=="Theme")) return true;
    return std::ranges::any_of(kOptions,[&](const Option& option){return option.table==table && option.key==key;});
}
// An option's text: Mods Config's live value, else the file's.
const std::string& valueText(std::string_view table,std::string_view key) {
    auto& state=live();
    if (const auto preview=state.previews.find(pathOf(table,key)); preview!=state.previews.end()) return preview->second;
    return state.store->find(table,key)->value;
}
PanelSettings resolve() {
    const PanelSettings defaults;
    PanelSettings result;
    if (!live().store) return result;
    for (const auto& option:kOptions) {
        const auto& value=valueText(option.table,option.key);
        float parsed{};
        const auto read=std::from_chars(value.data(),value.data()+value.size(),parsed);
        if (read.ec!=std::errc{} || !std::isfinite(parsed) || parsed<option.low || parsed>option.high) {
            spdlog::warn("Invalid {}.{}={}; using {} (range {} to {})",option.table,option.key,value,
                defaults.*option.value,option.low,option.high);
            continue;
        }
        result.*option.value=parsed;
    }
    const auto& style=valueText("Panel","Style");
    if (style=="1" || style=="2") result.style=static_cast<PanelStyle>(style[0]-'0');
    else spdlog::warn("Invalid Panel.Style={}; using 1 (Pip-Boy)",style);
    const auto& theme=valueText("Panel","Theme");
    if (theme=="1" || theme=="2") result.theme=static_cast<PanelTheme>(theme[0]-'0');
    else spdlog::warn("Invalid Panel.Theme={}; using 1 (New Vegas)",theme);
    const auto& anchor=valueText("Panel","Anchor");
    if (anchor=="1" || anchor=="2") result.anchor=static_cast<PanelAnchorMode>(anchor[0]-'0');
    else spdlog::warn("Invalid Panel.Anchor={}; using 1 (NPC)",anchor);
    return result;
}
void logStore(const settings::Store& store) {
    for (const auto& notice:store.notices()) spdlog::info("{}",notice);
    for (const auto& message:store.messages()) spdlog::warn("{}",message);
}
}

PanelSettings loadPanelSettings(const std::filesystem::path& path) {
    const PanelSettings defaults;
    const auto directory=path.parent_path();
    std::filesystem::create_directories(directory);
    std::vector<settings::Definition> definitions;
    for (const auto& option:kOptions) {
        const auto value=defaults.*option.value;
        definitions.push_back({option.table,option.key,category(option.table),
            std::format("{}\nRange: {} to {}.",option.help,text(option.low),text(option.high)),
            settings::Group::Player,settings::ValueType::Float,canonical(value)});
    }
    definitions.push_back({"Panel","Anchor","02. Panel Placement",
        "1 = NPC: the panel stands beside the NPC, placed once per conversation (the offsets above).\n"
        "2 = Player: the panel stays at arm's reach in front of you ([Follow]). It catches up after a lag\n"
        "when you turn or move, and looking away never hides it.",
        settings::Group::Player,settings::ValueType::Integer,"1"});
    definitions.push_back({"Panel","Style","03. Panel Look",
        "1 = Pip-Boy: separate rows, the NPC's line on a plate above your choices.\n"
        "2 = Minimal: flat translucent rows with a solid highlight, nothing else.",
        settings::Group::Player,settings::ValueType::Integer,"1"});
    definitions.push_back({"Panel","Theme","03. Panel Look",
        "1 = New Vegas: amber text on dark brown, rounded rows.\n"
        "2 = Obsidian: black volcanic glass with a violet depth, faceted corners and a gloss.\n"
        "The text faces and size stay those of RPS UI Framework's theme.",
        settings::Group::Player,settings::ValueType::Integer,"1"});
    auto store=std::make_unique<settings::Store>(settings::Files{directory,"DragonGlass",path.filename().string(),{},
        "## DragonGlass.toml - DragonGlass settings\n"
        "## Change them on DragonGlass's page in Mods Config FO4 VR, where each change shows at once, or edit\n"
        "## this file and restart. Offsets and width are in game-world meters; angles are in degrees.\n"
        "## Panel Anchor chooses whether the panel stands beside the NPC or follows you.\n"
        "## Each option has its help above it. When the mod starts it adds new options with their defaults and\n"
        "## rewrites its help lines (##). Your own notes are kept when they start with a single # above an option.\n",{}},
        std::move(definitions));
    store->load(true);
    logStore(*store);
    auto& state=live();
    state.store=std::move(store);
    state.previews.clear();
    return resolve();
}

PanelSettings currentPanelSettings() {return resolve();}

bool previewPanelSetting(std::string_view table,std::string_view key,std::string value) {
    if (!live().store || !knownOption(table,key)) return false;
    live().previews[pathOf(table,key)]=std::move(value);
    return true;
}

void discardPanelSetting(std::string_view table,std::string_view key) {
    if (const auto found=live().previews.find(pathOf(table,key)); found!=live().previews.end()) live().previews.erase(found);
}

void clearPanelPreviews() {live().previews.clear();}

void reloadPanelSettings() {
    auto& state=live();
    state.previews.clear();
    if (!state.store) return;
    state.store->load(false);
    logStore(*state.store);
}
}
