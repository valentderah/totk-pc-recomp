// DualSense adaptive trigger effects (pad_trigger_effect.h). The layout of the output state is that of SDL's PS5 driver
// (SDL src/joystick/hidapi/SDL_hidapi_ps5.c, DS5EffectsState_t; SDL is zlib, THIRD_PARTY_NOTICES.md), re-typed here with
// names of our own. The trigger effect modes and the way the weapon effect packs its zones are those of John "Nielk1"
// Klein's DualSense trigger effect factories (MIT, the Weapon and Off generators of TriggerEffectGenerator, revision 6,
// https://gist.github.com/Nielk1/6d54cc2c00d2201ccb8c2720ad7538db); the code is our own.
#include <stddef.h>
#include <string.h>

#include "pad_trigger_effect.h"

typedef struct {
    uint8_t enable1, enable2;                          // 0, 1: which fields of the state the controller applies
    uint8_t rumble_right, rumble_left;                 // 2, 3
    uint8_t headphone_volume, speaker_volume, mic_volume, audio_enable, mic_light, audio_mute;   // 4..9
    uint8_t right_trigger[11];                         // 10: mode, then the mode's ten parameters
    uint8_t left_trigger[11];                          // 21
    uint8_t unknown1[6];                               // 32
    uint8_t enable3;                                   // 38
    uint8_t unknown2[2];                               // 39
    uint8_t led_animation, led_brightness, pad_lights, led_red, led_green, led_blue;   // 41..46
} Ds5Effects;
_Static_assert(sizeof(Ds5Effects) == DS5_EFFECTS_SIZE, "DualSense output state size");
_Static_assert(offsetof(Ds5Effects, right_trigger) == 10 && offsetof(Ds5Effects, left_trigger) == 21 &&
                   offsetof(Ds5Effects, enable3) == 38 && offsetof(Ds5Effects, led_blue) == 46,
               "DualSense output state layout");

enum { ENABLE1_RIGHT_TRIGGER = 0x04 };     // enable1: apply right_trigger (0x08 is the left one)
enum { MODE_OFF = 0x05, MODE_WEAPON = 0x25 };

// The weapon effect resists the pull from zone BOW_START to zone BOW_END of the ten the travel is split in (0..9), then
// gives way: the "click" of a trigger pulled through. A bowstring is the same shape: it pushes back while it is drawn and
// the pull goes slack past the point that lets go of the notch. ZR counts as pressed at half way (input.c TRIGGER_ON,
// 16384 of 32767, which is trigger byte 128, the start of zone 5), so the string gives way at zone 5 as the game starts
// the draw (if the zones split the 0..255 travel evenly; not measured on a controller, so the zone is the value to
// tune). Zones are 2..7 for the start and START+1..8 for the end; the strength is 1..8.
enum { BOW_START = 3, BOW_END = 5, BOW_STRENGTH = 5 };

void ds5_trigger_effects(int bow, uint8_t out[DS5_EFFECTS_SIZE]) {
    Ds5Effects e;
    memset(&e, 0, sizeof e);
    e.enable1 = ENABLE1_RIGHT_TRIGGER;
    if (bow) {
        uint16_t zones = (uint16_t)(1u << BOW_START | 1u << BOW_END);
        e.right_trigger[0] = MODE_WEAPON;
        e.right_trigger[1] = (uint8_t)(zones & 0xff);
        e.right_trigger[2] = (uint8_t)(zones >> 8);
        e.right_trigger[3] = BOW_STRENGTH - 1;   // stored as strength - 1 in three bits
    } else {
        e.right_trigger[0] = MODE_OFF;
    }
    memcpy(out, &e, sizeof e);
}
