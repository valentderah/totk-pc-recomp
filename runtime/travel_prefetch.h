#pragma once

#include <stdint.h>

#ifdef _WIN32
struct PlatFile;
int travel_prefetch_init(struct PlatFile *image, const uint8_t *map);
void travel_prefetch_read(uint64_t index);
int travel_prefetch_active(void);
int travel_prefetch_available(void);
void travel_prefetch_map(float x, float z, uint32_t layer);
void travel_prefetch_confirm(void);
void travel_prefetch_player(float x, float y, float z);

// The immutable RomFS index, with overlays excluded from prefetch ranges.
uint64_t romfs_travel_lower(const char *prefix);
int romfs_travel_range(uint64_t index, uint64_t *offset, uint64_t *size);
#else
static inline int travel_prefetch_active(void) { return 0; }
static inline int travel_prefetch_available(void) { return 0; }
static inline void travel_prefetch_map(float x, float z, uint32_t layer) {
    (void)x;
    (void)z;
    (void)layer;
}
static inline void travel_prefetch_confirm(void) {}
static inline void travel_prefetch_player(float x, float y, float z) {
    (void)x;
    (void)y;
    (void)z;
}
#endif
