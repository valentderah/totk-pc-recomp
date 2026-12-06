// DualSense adaptive trigger effects, as the payload of SDL_SendGamepadEffect (runtime/input.c). Pure: no SDL, no I/O.
#pragma once
#include <stdint.h>

// The size of the output state SDL's PS5 driver wraps into the controller's output report.
enum { DS5_EFFECTS_SIZE = 47 };

// Fills out with the output state that sets the right trigger (R2, the Switch's ZR) and nothing else: bow 1 gives it
// the resistance of a drawn bowstring, bow 0 the controller's own (off). The state's enable bits name the right
// trigger alone, so the rumble motors, the lights, the audio and the left trigger keep what they have.
void ds5_trigger_effects(int bow, uint8_t out[DS5_EFFECTS_SIZE]);
