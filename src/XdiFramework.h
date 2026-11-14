#pragma once

namespace RE::BSScript {
class IVirtualMachine;
}

// XDI framework contract for mods built on XDI: XDI.esm's activation keyword,
// result global and player voice keyword, the activation keyword and result
// global each Data/XDI/*.ini registers, and the Papyrus script XDI.
namespace dg::xdi {
// Resolves those forms and hands them to the native layer (game data ready).
void loadForms();
// Binds XDI.GetVersionCode, GetSceneLink, SetSceneLink and ResetSaid.
bool bindPapyrus(RE::BSScript::IVirtualMachine* vm);
}
