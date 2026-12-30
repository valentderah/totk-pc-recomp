#pragma once
#include <stddef.h>

// Index 0 is the shared layout, followed by the travel events. NULL ends the list.
const char *travel_path(unsigned index);
// A compressed replacement for travel_path(index), malloc'd. NULL for an unrecognized input or failure.
void *travel_build(unsigned index, const void *in, size_t n, size_t *out_n);
