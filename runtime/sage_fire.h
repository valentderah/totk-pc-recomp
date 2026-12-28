#pragma once
#include <stdint.h>

// The second stage belongs only to an on-foot shot started through the wheel.
void sage_fire_begin(void *cpu, uint64_t receiver, uint64_t target);
void sage_fire_input(uint64_t *buttons, int enabled);
void sage_fire_poll(void *cpu);
