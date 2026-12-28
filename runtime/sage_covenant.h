// Sage Covenant: the hold-L ability wheel's Map wedge opens a four-sage selection screen instead of the map. The
// interface data here is read by the host overlay (ui/sage_wheel.cpp) through the menu present path.
#pragma once
#include <stdint.h>

// The four directions of the D-pad, clockwise from the top. The wheel and the four sage slots use the same order.
enum { SAGE_DIR_NONE = 0, SAGE_DIR_UP = 1, SAGE_DIR_RIGHT = 2, SAGE_DIR_DOWN = 3, SAGE_DIR_LEFT = 4 };
// Clockwise from the top in the wheel: Tulin (wind), Riju (lightning), Yunobo (fire), Sidon (water).
enum { SAGE_WIND = 0, SAGE_LIGHTNING = 1, SAGE_FIRE = 2, SAGE_WATER = 3, SAGE_COUNT = 4 };

typedef struct {
    int unlocked;   // the Sage's Vow is held
    int summoned;   // the avatar is out
    int ready;      // summoned and available for a new request
    float cooldown; // seconds remaining on the game's clock
    float remaining_fraction;
} SageSlotState;

// ov_input.c (npad_states): while the native hold-L wheel is open with the Map wedge highlighted, the release of L is
// taken back so the native map never opens; the wheel stays open under the host's sage screen. D-pad casts, B exits.
void sage_covenant_input(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
// 0 closed, 1 visible, 2 highlighted.
int sage_covenant_badge_visible(void);

// The overlay's read side (any thread; lock free).
int sage_covenant_ui_active(void);
int sage_covenant_ui_dir(void);      // SAGE_DIR_*: the direction whose sage is being cast (or was just pressed)
float sage_covenant_ui_seconds(void);   // time since the screen opened, for the opening fade and the summon pulse
void sage_covenant_slots(SageSlotState out[SAGE_COUNT]);

// Set by the input side when the D-pad picked a direction; ov_input.c calls the game with its Cpu on the same game
// thread after the wheel has closed and the game is stepping again.
void sage_covenant_guest(void *cpu);
