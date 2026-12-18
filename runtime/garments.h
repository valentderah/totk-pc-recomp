#pragma once
#include <stdatomic.h>
#include <stdint.h>

void garment_init(_Atomic uint64_t *step);
void garment_toggle(int enabled);
uint64_t frame_player_actor(void);
int frame_cloth_ready(void);
int frame_cloth_draw(uint64_t batch, const uint8_t *v, unsigned count, const uint8_t *bones, unsigned matrices,
                     const uint8_t *normal, unsigned stride, uint8_t *(*reserve)(void *, unsigned), void *context);
