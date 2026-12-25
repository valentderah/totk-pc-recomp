// Minimal ZIP reader (runtime/mod_zip.c): Central Directory enumeration (including ZIP64), Stored and Deflate
// (RFC 1951) extraction with CRC-32 verification and path-safety checks. Zero external dependencies.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char name[1024];       // normalized UTF-8 path with '/' separators, no leading '/'
    uint64_t comp_size;
    uint64_t uncomp_size;
    uint64_t local_off;
    uint32_t crc32;
    uint16_t method;       // 0 = store, 8 = deflate
    int is_dir;
} ModZipEntry;

typedef enum {
    MOD_ZIP_OK = 0,
    MOD_ZIP_IO,
    MOD_ZIP_CORRUPT,
    MOD_ZIP_UNSAFE,        // absolute path, drive letter, '..', symlink, zip bomb limits
    MOD_ZIP_UNSUPPORTED,   // encrypted or unsupported compression method
    MOD_ZIP_CRC,
} ModZipStatus;

typedef struct ModZip ModZip;

ModZipStatus mod_zip_open(const char *path, ModZip **out);
void mod_zip_close(ModZip *z);
uint64_t mod_zip_count(const ModZip *z);
const ModZipEntry *mod_zip_entry(const ModZip *z, uint64_t i);
// Stream-extracts entry i into dest_path (parent directories must already exist).
ModZipStatus mod_zip_extract_file(ModZip *z, uint64_t i, const char *dest_path);

#ifdef __cplusplus
}
#endif
