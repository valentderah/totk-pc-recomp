#pragma once
#include "platform/platform.h"

#ifdef _WIN32
int romfs_prefetch_init(PlatFile *image, const uint8_t *map, const char *index_hash, uint64_t image_size);
// A one-based index ID identifies an original file. Overlay reads never enter the predictor.
uint32_t romfs_prefetch_lower(const char *prefix);
size_t romfs_prefetch_decoded(void *dst, size_t cap, const void *src, size_t size);
void romfs_prefetch_map(float x, float z, uint32_t layer);
void romfs_prefetch_read(uint32_t id, uint64_t offset, uint64_t size);
const char *romfs_prefetch_entry(uint32_t id, uint64_t *base, uint64_t *size);
#endif
