#pragma once
#include "platform/platform.h"

#ifdef _WIN32
int romfs_prefetch_init(PlatFile *image, const uint8_t *map);
// Only successful reads from the original image. The name points into the immutable index, valid until exit.
void romfs_prefetch_read(const char *name, uint64_t offset, uint64_t size);
#endif
