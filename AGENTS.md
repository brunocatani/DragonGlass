# AGENTS.md — DragonGlass

DragonGlass is a new Fallout 4 VR dialogue interface built on RPS UI Framework.

- [PROJECT_PLAN.md](PROJECT_PLAN.md) is the authority for product requirements; read it before research or implementation. Link to findings rather than keeping competing copies of the requirements.
- Research lives in the UI workspace's `Docs/DragonGlass/docs/`, starting with `2026-10-11-engine-and-ui-investigation.md`. It establishes shared native dialogue state, not a production-safe concurrent scene implementation.
- Research and implementation are authorized, including the RPS UI Framework changes this project needs. A behaviour or compatibility tradeoff still needs the user's decision.

## Product requirements

- Place each conversation panel beside its NPC and anchor it to that NPC; with `Panel/Anchor` 2 it stands at arm's reach in front of the player instead (`src/PanelAnchor.h`), following stick movement at once and turning or head drift only past a dead zone, easing in over `Follow/CatchUpSeconds`. That panel goes wherever the player looks, so looking away never fades it, and turning to another NPC needs only the cursor and head gaze off it rather than a faded panel; everything else below applies unchanged.
- One conversation exists at a time, with the closest eligible NPC in activation range that the player keeps looking at (head gaze within `Dialogue/GazeAngleDegrees`, held briefly). Only its panel shows: looking or pointing away fades the panel and suspends the conversation without losing progress, and looking back shows and resumes it. Turning to another eligible NPC ends the retained conversation through the normal full exit, with a fade, and starts the new one; this waits until the old panel has faded, the cursor is off it and its NPC line has finished, and never happens for an NPC without a greeting. Save restores or game-started scenes that would leave a second conversation retire the older one the same way.
- Moving beyond `Dialogue/LeaveDistanceMeters` from the session's NPC ends the dialogue and retires its panel; gaze or cursor loss inside that radius only suspends. An NPC whose conversation ended is not greeted again until the player leaves its radius, unless the player turned away from it to another NPC.
- Player movement, turning and weapon state are preserved during dialogue: no dialogue-induced freezing, forced holstering, slowing or turning toward the NPC.
- Dialogue input is captured only while the RPS UI pointer is on that specific panel, or while the player's head aims at the panel itself (gaze control, `src/GazeControl.h`). Gaze control uses the physical right controller only: the stick's vertical axis moves one highlighted choice (the horizontal axis keeps turning), trigger chooses it or skips the NPC's line while it plays, and grip ends the conversation through the normal full exit. A press held when gaze control begins does nothing until released. Panel visibility or an active conversation alone never captures input.
- Game dialogue content, conditions, branch results, quest and scene progression and their consequences go through verified engine paths.
- Never silently reduce concurrency, text completeness, interaction quality or player freedom to accommodate a technical limitation; report the limitation and the decision needed.
- Look: `Panel/Theme` chooses DragonGlass's own colours and finish (`src/DialogueTheme.h`): New Vegas (default) is amber on dark brown with rounded rows; Obsidian is black volcanic glass with a violet depth, faceted corners, a gloss on each surface's upper face and lit edges. The faces and text size stay RPS UI's theme's. `Panel/Style` chooses the layout: Pip-Boy (default) draws separate rows with the soft highlight (tinted fill, thick outline, highlighted text) and the NPC's name and current line on one plate above the choices; Minimal draws flat translucent rows with a solid highlight and only the name. Neither has response numbers, badges, headings, status or footer text. A Skip button sits at the upper right while an NPC line plays. Preview controls live in the desktop window's View and Test menus, outside the dialogue.

## References and ownership

| Location | Role |
| --- | --- |
| XDI source (local path in the UI workspace instructions) | XDI: reference for text completeness, option presentation and navigation, and interception mechanisms. Read-only; not the renderer and not to be ported wholesale. |
| `../RPS_UI_Framework` | Shared UI, anchoring, input, focus and lifecycle contracts to reuse. |
| `../ROCK_Whell_Menu` | RobCo PALM: reference for established framework interaction. Read-only. |

Shared services stay in RPS UI Framework; dialogue content, engine integration, NPC session state and mod-specific behaviour belong here. Identify the exact gap before extending a shared API. XDI hook locations, engine layouts and concurrent engine sessions are unverified until checked against local source and FO4VR binary evidence.

## XDI framework

DragonGlass replaces XDI for mods built on it; XDI itself is not installed beside it. The contract those mods use:

- `XDI.esm` (`data/mod`, built from the Spriggit project `data/plugin-source/XDI_spriggit`): keyword `XDI` (000800), global `XDI_Result` (000801), keyword `XDI_AllowPlayerVoice` (000802). File name, master and form IDs must never change; dependent plugins reference them.
- `Data/XDI/*.ini` registrations, `[XDI] Plugin=`, `ActivationKeyword=` and `ResultGlobal=` (local hex IDs), read at game data ready (`src/XdiFramework.cpp`).
- A scene with any activation keyword lists every player INFO with content in its player dialogue action's response topics 0–3, in slot then array order; the row index is the XDI option ID. INFOs whose conditions fail (`TESTopicInfo::CheckCondition`) are not offered. Choosing one stores the option ID in every result global, then submits the INFO's own slot (0–3); call-site hooks substitute the chosen player INFO, its NPC answer (same-index INFOs of `npcResponse[slot]`) and the answer of a following NPC Response action (info groups take one option slot). XDI's option+5 encoding is not used: the engine indexes four-entry tables with the choice unchecked.
- Without `XDI_AllowPlayerVoice` the player line is not spoken; its said tracking and scene link run through the engine's own functions.
- Papyrus script `XDI` (`data/script-source/XDI.psc`, compiled to `data/mod/Scripts/XDI.pex`; clear the compile header's source path, user and machine before committing): `GetVersionCode` (19, XDI 1.3.5 VR), `GetSceneLink`/`SetSceneLink` through the engine's locked INFO scene-link table, `ResetSaid` on the game thread.
- XDI's Scaleform menu functions and MCM settings have no counterpart: DragonGlass draws its own panel.

## Runtime identity

- CMake project, target and F4SE registration: `DragonGlass`. DLL `DragonGlass.dll`, deployed to `F4SE/Plugins/` under the mod folder set by `COPY_PLUGIN_BASE_PATH` in `CMakeUserPresets.json`, together with `data/mod` (`XDI.esm`, `Scripts/XDI.pex`).
- Log: `Documents\My Games\Fallout4VR\F4SE\DragonGlass.log`.
- Config: `Documents\My Games\Fallout4VR\Mods_Config\DragonGlass\DragonGlass.toml`, read at startup through RPS Framework's settings store, which stays open for DragonGlass's Mods Config FO4 VR page (`data/mod/ModsConfigFO4/Config/DragonGlass/spec.json`, `applies: live`; a new option goes on it too). `src/ModsConfigClient.cpp` connects at F4SE kPostLoad under modName `DragonGlass`: each change is a live value over the file's (`previewPanelSetting`) that `configurePanel` gives open panels at once (look at once, placement and width at the next observation), a Save rereads the file, a Discard or the menu closing ends the live values; all on the game thread. `external/ModsConfigFO4/ModsConfigFO4Api.h` is Mods Config's client header, copied as is: refresh it, never edit it. A hand edit of the file applies after a restart. Through `RPS::Settings` (`src/PanelSettings.cpp`) the file is created with every option at its default when missing, organized at each start with each option's help, player notes on single-`#` lines kept. A value outside its range uses its default. `Panel/Style` is 1 (Pip-Boy) or 2 (Minimal); `Panel/Theme` is 1 (New Vegas) or 2 (Obsidian). The Panel section sets side, forward and height offsets and width in meters (defaults 1.0 / 0.0 / 1.57 / 1.14) plus yaw offset and pitch in degrees (defaults 0 and 10). Initial facing points the offset panel centre toward the player, then freezes per conversation; NPC translation moves the panel, player movement does not rotate it. `Panel/Anchor` is 1 (NPC, default) or 2 (Player); the Follow section sets the player-anchored panel's distance, side and height offsets from the eyes and width in meters (defaults 0.55 / 0.0 / -0.25 / 0.6), its turn dead zone in degrees (25) and catch-up time in seconds (0.4); it always faces the eyes and ignores the Panel offsets, yaw and pitch. `Dialogue/LeaveDistanceMeters` defaults to 3.0 and accepts 0.5–50. Activation is at most 3 m and capped by a smaller leave radius; exactly the configured distance counts as inside; game positions use 70 units per meter. The same radius governs active and suspended exits, pending greetings and discovery rearming. `Dialogue/GazeAngleDegrees` defaults to 20 and accepts 5–60; gaze uses the HMD node at `PlayerCharacter+0x7E0`, and a rejected HMD read keeps open panels visible and starts no conversation.
- Dependencies: CommonLibF4VR, the installed VR Address Library, Dear ImGui built with RPS UI Framework's shared configuration (`RPS_UI_Framework/ImGuiBuild.h`, set by `src/ImGuiConfig.h`), RPS UI Framework's focused panel interface plus its input and cooperation services, and RPS Framework's staged package (`RPSFramework_DIR`): `RPS::Settings` for the settings file and the header-only `RPS/Runtime/HookChain.h`, which lets the hooks chain behind another plugin's detour. Machine paths belong in the ignored `CMakeUserPresets.json`.
- RPS UI owns the panel's ImGui context and renders it; DragonGlass installs its font and style in the setup callback and draws in the draw callback. The shared panel texture is 1344 × 480 (RPS's minimum height is 480 px); the registration's 1120 × 400 layout keeps the logical layout, its physical aspect and text size. The panel is transparent outside response rows and the name; long choices wrap and scroll.
- The consumer implements native four-slot choices and XDI's extended choice lists with full response wording and scrolling.
- F4SE and framework callbacks are process-lifetime registrations; the provider is never dynamically unloaded. Renderer loss and loading use the established callback and safe-retirement paths. Native pointers never outlive a callback.

## Preview

`DragonGlassPreview.exe` in the repository root is produced by the normal Release build. It links the same engine-independent DGPanel library as the game DLL, runs it through RPS UI's own panel frame code (`support/RPS_UI_Framework/ImGuiPanelHost.h`), loads Segoe UI before rendering, and needs neither the game nor MO2. `View` selects one or both NPC panel slots, the style and optional test controls; `Test` chooses which NPC the player looks at, turns keyboard gaze control on (Up and Down for the stick, Enter for the trigger, Backspace for the grip), completes simulated replies, resets and changes NPC distance. It never reads or writes the production settings file, and simulated NPC execution is not game behaviour.

## Build and tests

```powershell
cmake --preset custom-fast
cmake --build build-fast --config Release
ctest --test-dir build-fast -C Release --output-on-failure
```

The preset and task tools use `local/temp`. The runtime test compiles RPS's `FrameworkRuntime.cpp` directly (real panel registration, pose validation and safe retirement) with engine and input acquisition isolated; its read-only header dependency is set by `F4VR_COMMON_FRAMEWORK_PATH` in the local preset. Never replace it with an always-successful registration fake.
