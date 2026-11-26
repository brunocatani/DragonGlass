#include "PCH.h"
#include "ModsConfigClient.h"

#include "PanelSettings.h"
#include "Runtime.h"

#include <ModsConfigFO4Api.h>

#include <format>
#include <string>
#include <type_traits>
#include <variant>

namespace dg::mods_config_client {
namespace {
using ::mods_config::api::Change;
using ::mods_config::api::MenuEventType;
using ::mods_config::api::ModsConfigFO4Client;
using ::mods_config::api::Saved;
using ::mods_config::api::Value;

constexpr const char* kModName="DragonGlass";

// A value of the menu as the text DragonGlass's settings read.
std::string valueText(const Value& value) {
    return std::visit([](const auto& held) -> std::string {
        using Held=std::decay_t<decltype(held)>;
        if constexpr (std::is_same_v<Held,bool>) return held?"true":"false";
        else if constexpr (std::is_same_v<Held,std::string>) return held;
        else return std::format("{}",held);
    },value);
}

// A change on the page, or its Discard back to the file's value. Every option is [table] key.
void onChange(const Change& change) {
    if (change.filePath.empty() || change.path.size()!=2) return;
    const auto& table=change.path[0];
    const auto& key=change.path[1];
    if (change.discard) discardPanelSetting(table,key);
    else if (!previewPanelSetting(table,key,valueText(change.value))) {
        spdlog::warn("Mods Config change of [{}] {} ignored: DragonGlass.toml has no such option",table,key);
        return;
    }
    configurePanel(currentPanelSettings());
}

// A Save wrote DragonGlass.toml: the live values end and the file is read again.
void onSaved(const Saved& saved) {
    reloadPanelSettings();
    configurePanel(currentPanelSettings());
    spdlog::info("Mods Config saved {} DragonGlass setting(s); DragonGlass.toml read again",saved.settings.size());
}

// The menu closing ends every live value, should a Discard not have come for one.
void onMenuEvent(MenuEventType event,std::string_view) {
    if (event!=MenuEventType::MenuClosed) return;
    clearPanelPreviews();
    configurePanel(currentPanelSettings());
}

// Mods Config's F4SE message after a Save, sent to the page's f4sePluginRequirements. DragonGlass
// learns of Saves through onSaved; without a listener F4SE logs a failed dispatch.
void onModsConfigMessage(F4SE::MessagingInterface::Message*) {}
}

void connect() noexcept {
    try {
        auto& client=ModsConfigFO4Client::get();
        client.subscribeToChanges(&onChange);
        client.subscribeToSaves(&onSaved);
        client.subscribeToMenuEvents(&onMenuEvent);
        if (const auto* messaging=F4SE::GetMessagingInterface())
            (void)messaging->RegisterListener(&onModsConfigMessage,::mods_config::api::MODS_CONFIG_FO4_F4SE_NAME);
        if (const int error=client.connect(kModName);error!=0)
            spdlog::info("Mods Config FO4 VR not connected ({}); DragonGlass.toml is read at startup only",error);
        else spdlog::info("Connected to Mods Config FO4 VR (API {}) with live settings",client.apiVersion());
    } catch (const std::exception& error) {
        spdlog::warn("Connecting to Mods Config FO4 VR failed: {}",error.what());
    } catch (...) {
        spdlog::warn("Connecting to Mods Config FO4 VR failed");
    }
}
}
