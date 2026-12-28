#pragma once
#include <stdint.h>

// Pass the current player actor from the attention receiver on the guest thread.
void sage_water_request(uint64_t player);
int sage_water_active(uint64_t player);
