#pragma once

// DragonGlass's client of Mods Config FO4 VR's native API, under "DragonGlass", the modName of its
// page (data/mod/ModsConfigFO4/Config/DragonGlass/spec.json). Each change on the page is a live
// value over DragonGlass.toml (PanelSettings.h) that open panels take at once; a Save reads the file
// again, and a Discard or the menu closing ends the live values. Without Mods Config, DragonGlass
// reads its file at startup only.
// Threads: Mods Config calls on the game's main thread, where DragonGlass's runtime runs too.
namespace dg::mods_config_client {
// F4SE kPostLoad: registers the callbacks and connects.
void connect() noexcept;
}
