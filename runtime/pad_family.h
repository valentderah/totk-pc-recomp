// The kind of controller whose buttons the live prompts show (PAD_FAMILY_*), from what SDL reports of the real
// controller (behind Steam Input that is the controller behind Steam's virtual pad). Pure, no SDL: runtime/input.c
// passes SDL's type, ids and name in, tests/pad_family_check.py checks the table.
//
// - PlayStation and Nintendo pads by the type SDL reports (pad_kind, PAD_KIND_*).
// - Valve's own controls by vendor 0x28de and product:
//   - the Steam Deck's built-in controls, 0x1205; 0x12f0..0x12ff, the ids handhelds managed by InputPlumber (MSI Claw,
//     Legion Go and Go S, ROG Ally, Zotac Zone) give the built-in controls they present as a Steam Deck (#1720);
//     or a Valve pad named "Steam Deck": the Steam Deck's prompts.
//   - the Steam Controllers, 0x1102 (wired), 0x1142 (its wireless dongle), 0x1106 (Bluetooth), 0x1302 (the 2026
//     controller); or a Valve pad named "Steam Controller": the Steam Controller's prompts.
//   - 0x11ff is Steam's virtual gamepad itself (and the virtual Xbox 360 pad a controller streamed with Steam Link
//     reaches the host as): it names no controller, so it keeps the Xbox prompts whatever its name says. Any other
//     Valve id keeps them too.
// - Everything else names its buttons as an Xbox pad does.
#pragma once
#include <string.h>

#include "input_map.h"

enum { PAD_FAMILY_NONE, PAD_FAMILY_XBOX, PAD_FAMILY_PLAYSTATION, PAD_FAMILY_NINTENDO, PAD_FAMILY_DECK, PAD_FAMILY_STEAM };

static inline int pad_family_valve_deck(unsigned product) {
    return product == 0x1205 || (product >= 0x12f0 && product <= 0x12ff);
}

static inline int pad_family_valve_steam_controller(unsigned product) {
    return product == 0x1102 || product == 0x1142 || product == 0x1106 || product == 0x1302;
}

// pad_kind: PAD_KIND_* (input_map.h) of the type SDL reports.
static inline int pad_family_for(int pad_kind, unsigned vendor, unsigned product, const char *name) {
    if (pad_kind == PAD_KIND_PLAYSTATION) return PAD_FAMILY_PLAYSTATION;
    if (pad_kind == PAD_KIND_NINTENDO) return PAD_FAMILY_NINTENDO;
    if (vendor == 0x28de && product != 0x11ff) {
        if (pad_family_valve_deck(product) || (name && strstr(name, "Steam Deck"))) return PAD_FAMILY_DECK;
        if (pad_family_valve_steam_controller(product) || (name && strstr(name, "Steam Controller")))
            return PAD_FAMILY_STEAM;
    }
    return PAD_FAMILY_XBOX;
}
