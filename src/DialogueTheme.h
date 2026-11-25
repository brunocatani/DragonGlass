#pragma once
#include "PanelSettings.h"
#include <cstdint>

namespace dg::ui {
// One colour, from "#RRGGBBAA".
struct Rgba {
    float r{},g{},b{},a{};
    static constexpr Rgba hex(std::uint32_t rrggbbaa) noexcept {
        return {((rrggbbaa>>24)&0xff)/255.f,((rrggbbaa>>16)&0xff)/255.f,((rrggbbaa>>8)&0xff)/255.f,(rrggbbaa&0xff)/255.f};
    }
};
// DragonGlass's own look, chosen by Panel/Theme; the panel's faces and text size stay
// RPS UI's. A surface is filled top to bottom between its two colours. chamfer > 0
// cuts its corners into facets instead of rounding them, and a sheen with any opacity
// lays a gloss over its upper part and a lit line along its top edge.
struct Palette {
    Rgba plateTop,plateBottom,plateBorder;   // The plate under the NPC's name and line.
    Rgba rowTop,rowBottom,rowBorder;         // A choice and the Skip button.
    Rgba chosenTop,chosenBottom,chosenBorder;// The choice under the pointer or gaze.
    Rgba text,muted,disabled,name;
    Rgba flatRow,flatChosen,onFlatChosen;    // Minimal's flat rows.
    Rgba sheen,scrollTrack,scrollGrab;
    float rounding,borderWidth,chosenBorderWidth,chamfer;
};
// New Vegas: amber on dark brown, rounded, the soft accent highlight.
inline constexpr Palette newVegas{
    Rgba::hex(0x140D02B3),Rgba::hex(0x140D02B3),Rgba::hex(0x00000000),
    Rgba::hex(0x140D02A8),Rgba::hex(0x140D02A8),Rgba::hex(0xFFB64266),
    Rgba::hex(0xFFB64233),Rgba::hex(0xFFB64233),Rgba::hex(0xFFB642FF),
    Rgba::hex(0xFFB642FF),Rgba::hex(0xFFB642B8),Rgba::hex(0xFFB6425C),Rgba::hex(0xFFB642FF),
    Rgba::hex(0x140D0280),Rgba::hex(0xFFB642F5),Rgba::hex(0x140D02FF),
    Rgba::hex(0x00000000),Rgba::hex(0x140D025C),Rgba::hex(0xFFB64281),
    8.f,1.5f,3.f,0.f};
// Obsidian: black volcanic glass with a violet depth, knapped corners, a gloss on the
// upper face and light caught along its edges.
inline constexpr Palette obsidian{
    Rgba::hex(0x2A2734EB),Rgba::hex(0x040307F2),Rgba::hex(0xFFFFFF24),
    Rgba::hex(0x221F2BE0),Rgba::hex(0x030205EB),Rgba::hex(0xFFFFFF2E),
    Rgba::hex(0x44395EF0),Rgba::hex(0x0B0812F2),Rgba::hex(0xCBBDFFFF),
    Rgba::hex(0xEDEBF3FF),Rgba::hex(0xACA7BBC8),Rgba::hex(0x6E6A7BA0),Rgba::hex(0xD8CFFFFF),
    Rgba::hex(0x0A090ECC),Rgba::hex(0xD8CFFFF2),Rgba::hex(0x08070CFF),
    Rgba::hex(0xFFFFFF2B),Rgba::hex(0x0000005C),Rgba::hex(0xACA7BB80),
    0.f,1.25f,2.5f,11.f};
inline constexpr const Palette& palette(PanelTheme theme) noexcept {
    return theme==PanelTheme::Obsidian?obsidian:newVegas;
}
}
