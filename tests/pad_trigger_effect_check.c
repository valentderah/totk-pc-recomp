// The DualSense output state of runtime/pad_trigger_effect.c: size, enable bits and the right trigger's bytes for the
// bow in hand and out of it, with every other field zero. No SDL, no controller.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pad_trigger_effect.h"

static int failures;

static void check(int ok, const char *what) {
    if (!ok) {
        failures++;
        printf("FAIL: %s\n", what);
    }
}

static void dump(const char *name, const uint8_t *fx) {
    printf("%s:", name);
    for (int i = 0; i < DS5_EFFECTS_SIZE; i++) printf(" %02x", fx[i]);
    printf("\n");
}

// Bytes outside [from, to) are zero: the rumble motors, audio, lights and the left trigger stay as they are.
static int zero_outside(const uint8_t *fx, int from, int to) {
    for (int i = 0; i < DS5_EFFECTS_SIZE; i++)
        if ((i < from || i >= to) && i != 0 && fx[i]) return 0;
    return 1;
}

int main(void) {
    uint8_t on[DS5_EFFECTS_SIZE], off[DS5_EFFECTS_SIZE];
    memset(on, 0xee, sizeof on);   // the builder writes every byte
    memset(off, 0xee, sizeof off);
    ds5_trigger_effects(1, on);
    ds5_trigger_effects(0, off);
    dump("bow on ", on);
    dump("bow off", off);

    check(DS5_EFFECTS_SIZE == 47, "the output state is 47 bytes");
    // enable bits: the right trigger (bit 2 of byte 0) alone; no rumble, audio, LED or left-trigger bit
    check(on[0] == 0x04 && off[0] == 0x04, "enable byte 0 is the right trigger bit alone");
    check(on[1] == 0 && off[1] == 0 && on[38] == 0 && off[38] == 0, "enable bytes 1 and 38 are clear");
    // right trigger at 10..20, left trigger at 21..31
    check(on[10] == 0x25, "bow on: weapon mode");
    int zones = on[11] | on[12] << 8, start = -1, end = -1;
    for (int z = 0; z < 16; z++)
        if (zones >> z & 1) {
            if (start < 0) start = z;
            else end = z;
        }
    check(start >= 2 && start <= 7 && end > start && end <= 8 && __builtin_popcount(zones) == 2,
          "bow on: start zone 2..7, end zone start+1..8");
    check(on[13] <= 7, "bow on: strength - 1 is 0..7");
    for (int i = 14; i <= 20; i++) check(on[i] == 0, "bow on: unused trigger parameters are zero");
    check(off[10] == 0x05, "bow off: off mode");
    for (int i = 11; i <= 20; i++) check(off[i] == 0, "bow off: trigger parameters are zero");
    check(zero_outside(on, 10, 21), "bow on: everything but the right trigger and its enable bit is zero");
    check(zero_outside(off, 10, 21), "bow off: everything but the right trigger and its enable bit is zero");
    printf("pad_trigger_effect: zones %d..%d, strength %d, %d failures\n", start, end, on[13] + 1, failures);
    return failures ? 1 : 0;
}
