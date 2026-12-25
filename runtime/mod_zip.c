// Self-contained ZIP reader and RFC 1951 Deflate inflater (mod_zip.h).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_zip.h"
#include "platform/platform.h"

#define MAX_ZIP_ENTRIES 200000u
#define MAX_ZIP_CD_BYTES (256ull * 1024ull * 1024ull)
#define MAX_ZIP_TOTAL_BYTES (16ull * 1024ull * 1024ull * 1024ull)
#define EOCD_SEARCH_MAX (65536u + 22u)

struct ModZip {
    PlatFile *f;
    uint64_t file_size;
    ModZipEntry *entries;
    uint64_t count;
};

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static uint32_t crc_table[256];
static int crc_ready;
static int crc_lock;

static void crc_init(void) {
    if (__atomic_load_n(&crc_ready, __ATOMIC_ACQUIRE)) return;
    while (__atomic_exchange_n(&crc_lock, 1, __ATOMIC_ACQUIRE)) {}
    if (!crc_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int b = 0; b < 8; b++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            crc_table[i] = c;
        }
        __atomic_store_n(&crc_ready, 1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&crc_lock, 0, __ATOMIC_RELEASE);
}

static uint32_t crc_update(uint32_t crc, const uint8_t *buf, size_t n) {
    uint32_t c = ~crc;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

static FILE *utf8_fopen_wb(const char *path) {
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (wn <= 0) return NULL;
    wchar_t *wpath = malloc((size_t)wn * sizeof(wchar_t));
    if (!wpath) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wn);
    FILE *fp = _wfopen(wpath, L"wb");
    free(wpath);
    return fp;
#else
    return fopen(path, "wb");
#endif
}

static int read_exact(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    uint8_t *dst = buf;
    while (n > 0) {
        int64_t got = plat_file_pread(f, dst, n, off);
        if (got <= 0) return 0;
        dst += got;
        off += (uint64_t)got;
        n -= (uint32_t)got;
    }
    return 1;
}

static int is_win_reserved_name(const char *s, size_t slen) {
    size_t stem = slen;
    for (size_t i = 0; i < slen; i++) {
        if (s[i] == '.') { stem = i; break; }
    }
    if (stem == 3) {
        char u[3];
        for (size_t i = 0; i < 3; i++) u[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
        if (!memcmp(u, "CON", 3) || !memcmp(u, "PRN", 3) || !memcmp(u, "AUX", 3) || !memcmp(u, "NUL", 3)) return 1;
    } else if (stem == 4) {
        char u[4];
        for (size_t i = 0; i < 4; i++) u[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
        if ((!memcmp(u, "COM", 3) || !memcmp(u, "LPT", 3)) && u[3] >= '1' && u[3] <= '9') return 1;
    }
    return 0;
}

// Normalizes separators to '/' and rejects unsafe archive paths (absolute, drive letter, '..', trailing '.'/' ',
// Windows reserved device names, embedded ':', NUL).
static int sanitize_entry_name(const char *raw, uint16_t len, char *out, size_t cap, int *is_dir) {
    if (!len || len >= cap) return 0;
    if (memchr(raw, '\0', len)) return 0;
    size_t k = 0;
    for (uint16_t i = 0; i < len; i++) {
        char c = raw[i];
        if (c == '\\') c = '/';
        if (c == '/' && k > 0 && out[k - 1] == '/') continue;   // collapse repeated slashes
        out[k++] = c;
    }
    out[k] = 0;
    if (out[0] == '/') return 0;                                // absolute path
    if (k >= 2 && out[1] == ':' &&
        ((out[0] >= 'A' && out[0] <= 'Z') || (out[0] >= 'a' && out[0] <= 'z')))
        return 0;                                               // Windows drive letter
    *is_dir = 0;
    if (k > 0 && out[k - 1] == '/') {
        *is_dir = 1;
        out[--k] = 0;
    }
    // Check every path segment for "..", trailing '.'/' ', Windows reserved device names, or embedded ':'.
    const char *s = out;
    while (*s) {
        const char *slash = strchr(s, '/');
        size_t slen = slash ? (size_t)(slash - s) : strlen(s);
        if (slen == 2 && s[0] == '.' && s[1] == '.') return 0;
        if (!(slen == 1 && s[0] == '.') && slen > 0 && (s[slen - 1] == '.' || s[slen - 1] == ' ')) return 0;
        if (is_win_reserved_name(s, slen)) return 0;
        if (memchr(s, ':', slen)) return 0;
        if (!slash) break;
        s = slash + 1;
    }
    // Strip leading "./"
    while (!strncmp(out, "./", 2)) {
        memmove(out, out + 2, strlen(out + 2) + 1);
    }
    if (!strcmp(out, ".")) out[0] = 0;
    return 1;
}

static void parse_zip64_extra(const uint8_t *extra, uint16_t extra_len, uint64_t *uncomp, uint64_t *comp, uint64_t *off) {
    uint16_t pos = 0;
    while (pos + 4 <= extra_len) {
        uint16_t id = rd16(extra + pos);
        uint16_t sz = rd16(extra + pos + 2);
        pos += 4;
        if (pos + sz > extra_len) break;
        if (id == 0x0001u) {
            uint16_t ep = 0;
            if (*uncomp == 0xFFFFFFFFull && ep + 8 <= sz) { *uncomp = rd64(extra + pos + ep); ep += 8; }
            if (*comp == 0xFFFFFFFFull && ep + 8 <= sz) { *comp = rd64(extra + pos + ep); ep += 8; }
            if (*off == 0xFFFFFFFFull && ep + 8 <= sz) { *off = rd64(extra + pos + ep); ep += 8; }
            break;
        }
        pos += sz;
    }
}

ModZipStatus mod_zip_open(const char *path, ModZip **out) {
    *out = NULL;
    crc_init();
    int64_t sz = plat_file_size(path);
    if (sz < 22) return MOD_ZIP_CORRUPT;
    PlatFile *f = plat_file_open(path);
    if (!f) return MOD_ZIP_IO;

    uint64_t fsize = (uint64_t)sz;
    uint32_t tail_len = fsize > EOCD_SEARCH_MAX ? EOCD_SEARCH_MAX : (uint32_t)fsize;
    uint64_t tail_off = fsize - tail_len;
    uint8_t *tail = malloc(tail_len);
    if (!tail || !read_exact(f, tail, tail_len, tail_off)) {
        free(tail);
        plat_file_close(f);
        return MOD_ZIP_IO;
    }
    int64_t eocd_pos = -1;
    for (int64_t i = (int64_t)tail_len - 22; i >= 0; i--) {
        if (rd32(tail + i) == 0x06054B50u) {
            uint16_t comment = rd16(tail + i + 20);
            if ((uint64_t)i + 22u + comment == tail_len) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos < 0) {
        free(tail);
        plat_file_close(f);
        return MOD_ZIP_CORRUPT;
    }
    uint64_t cd_entries = rd16(tail + eocd_pos + 10);
    uint64_t cd_size = rd32(tail + eocd_pos + 12);
    uint64_t cd_off = rd32(tail + eocd_pos + 16);
    uint64_t eocd_abs = tail_off + (uint64_t)eocd_pos;
    free(tail);

    // Check ZIP64 locator immediately before EOCD.
    if (eocd_abs >= 20 && (cd_entries == 0xFFFFu || cd_size == 0xFFFFFFFFull || cd_off == 0xFFFFFFFFull)) {
        uint8_t loc[20];
        if (!read_exact(f, loc, 20, eocd_abs - 20)) {
            plat_file_close(f);
            return MOD_ZIP_IO;
        }
        if (rd32(loc) == 0x07064B50u) {
            uint64_t z64_off = rd64(loc + 8);
            uint8_t z64[56];
            if (z64_off > fsize || fsize - z64_off < 56 || !read_exact(f, z64, 56, z64_off) || rd32(z64) != 0x06064B50u) {
                plat_file_close(f);
                return MOD_ZIP_CORRUPT;
            }
            cd_entries = rd64(z64 + 32);
            cd_size = rd64(z64 + 40);
            cd_off = rd64(z64 + 48);
        }
    }
    if (cd_entries > MAX_ZIP_ENTRIES || cd_size > MAX_ZIP_CD_BYTES) {
        plat_file_close(f);
        return MOD_ZIP_UNSAFE;
    }
    if (cd_off > fsize || cd_size > fsize - cd_off || cd_entries > cd_size / 46u) {
        plat_file_close(f);
        return MOD_ZIP_CORRUPT;
    }

    uint8_t *cd = cd_size ? malloc((size_t)cd_size) : NULL;
    if (cd_size && (!cd || !read_exact(f, cd, (uint32_t)cd_size, cd_off))) {
        free(cd);
        plat_file_close(f);
        return MOD_ZIP_IO;
    }
    ModZipEntry *entries = cd_entries ? calloc((size_t)cd_entries, sizeof *entries) : NULL;
    if (cd_entries && !entries) {
        free(cd);
        plat_file_close(f);
        return MOD_ZIP_IO;
    }

    uint64_t pos = 0, out_n = 0, total_uncomp = 0;
    ModZipStatus err = MOD_ZIP_OK;
    for (uint64_t i = 0; i < cd_entries; i++) {
        if (pos + 46 > cd_size || rd32(cd + pos) != 0x02014B50u) { err = MOD_ZIP_CORRUPT; break; }
        uint16_t flags = rd16(cd + pos + 8);
        uint16_t method = rd16(cd + pos + 10);
        uint32_t crc = rd32(cd + pos + 16);
        uint64_t comp = rd32(cd + pos + 20);
        uint64_t uncomp = rd32(cd + pos + 24);
        uint16_t name_len = rd16(cd + pos + 28);
        uint16_t extra_len = rd16(cd + pos + 30);
        uint16_t comm_len = rd16(cd + pos + 32);
        uint32_t ext_attr = rd32(cd + pos + 38);
        uint64_t local_off = rd32(cd + pos + 42);
        if (pos + 46 + name_len + extra_len + comm_len > cd_size) { err = MOD_ZIP_CORRUPT; break; }
        if (flags & 1u) { err = MOD_ZIP_UNSUPPORTED; break; }   // encrypted
        uint8_t ver_made = cd[pos + 5];
        if ((ver_made == 3 || ver_made == 19) && ((ext_attr >> 16) & 0xF000u) == 0xA000u) { err = MOD_ZIP_UNSAFE; break; }   // symlink
        if (extra_len) parse_zip64_extra(cd + pos + 46 + name_len, extra_len, &uncomp, &comp, &local_off);

        ModZipEntry *e = &entries[out_n];
        int is_dir = 0;
        if (!sanitize_entry_name((const char *)(cd + pos + 46), name_len, e->name, sizeof e->name, &is_dir)) {
            err = MOD_ZIP_UNSAFE;
            break;
        }
        pos += 46 + (uint64_t)name_len + extra_len + comm_len;
        if (!e->name[0]) continue;
        if (!is_dir && method != 0 && method != 8) { err = MOD_ZIP_UNSUPPORTED; break; }
        if (!is_dir) {
            if (uncomp > MAX_ZIP_TOTAL_BYTES - total_uncomp) { err = MOD_ZIP_UNSAFE; break; }
            total_uncomp += uncomp;
        }
        e->comp_size = comp;
        e->uncomp_size = uncomp;
        e->local_off = local_off;
        e->crc32 = crc;
        e->method = method;
        e->is_dir = is_dir;
        out_n++;
    }
    free(cd);
    if (err != MOD_ZIP_OK) {
        free(entries);
        plat_file_close(f);
        return err;
    }
    ModZip *z = calloc(1, sizeof *z);
    if (!z) {
        free(entries);
        plat_file_close(f);
        return MOD_ZIP_IO;
    }
    z->f = f;
    z->file_size = fsize;
    z->entries = entries;
    z->count = out_n;
    *out = z;
    return MOD_ZIP_OK;
}

void mod_zip_close(ModZip *z) {
    if (!z) return;
    if (z->f) plat_file_close(z->f);
    free(z->entries);
    free(z);
}

uint64_t mod_zip_count(const ModZip *z) { return z ? z->count : 0; }
const ModZipEntry *mod_zip_entry(const ModZip *z, uint64_t i) {
    return z && i < z->count ? &z->entries[i] : NULL;
}

// ---- RFC 1951 Deflate inflater with 32 KiB sliding window
#define IN_BUF_SIZE 65536u
#define WIN_SIZE 32768u
#define MAX_BITS 15
#define FAST_BITS 9

typedef struct {
    uint16_t fast[1u << FAST_BITS];
    uint16_t counts[MAX_BITS + 1];
    uint16_t syms[288];
    int max_len;
} Huff;

typedef struct {
    PlatFile *f;
    FILE *out;
    uint64_t cur_off, rem;
    uint8_t in_buf[IN_BUF_SIZE];
    uint32_t in_pos, in_len;
    uint64_t bit_buf;
    int bit_cnt;
    uint8_t win[WIN_SIZE];
    uint32_t win_pos;
    uint64_t written, limit;
    uint32_t crc;
    int error;
} Inflate;

static int in_byte(Inflate *s) {
    if (s->in_pos >= s->in_len) {
        if (!s->rem) return -1;
        uint32_t want = s->rem > IN_BUF_SIZE ? IN_BUF_SIZE : (uint32_t)s->rem;
        int64_t got = plat_file_pread(s->f, s->in_buf, want, s->cur_off);
        if (got <= 0) { s->error = MOD_ZIP_IO; return -1; }
        s->cur_off += (uint64_t)got;
        s->rem -= (uint64_t)got;
        s->in_pos = 0;
        s->in_len = (uint32_t)got;
    }
    return s->in_buf[s->in_pos++];
}

static void fill_bits(Inflate *s, int n) {
    while (s->bit_cnt < n) {
        int b = in_byte(s);
        if (b < 0) break;
        s->bit_buf |= (uint64_t)(unsigned)b << s->bit_cnt;
        s->bit_cnt += 8;
    }
}

static void drop_bits(Inflate *s, int n) {
    s->bit_buf >>= n;
    s->bit_cnt -= n;
}

static uint32_t get_bits(Inflate *s, int n) {
    if (!n) return 0;
    if (s->bit_cnt < n) fill_bits(s, n);
    if (s->bit_cnt < n) { s->error = MOD_ZIP_CORRUPT; return 0; }
    uint32_t v = (uint32_t)(s->bit_buf & ((1ull << n) - 1ull));
    s->bit_buf >>= n;
    s->bit_cnt -= n;
    return v;
}

static int out_flush(Inflate *s) {
    if (!s->win_pos) return 1;
    s->crc = crc_update(s->crc, s->win, s->win_pos);
    if (fwrite(s->win, 1, s->win_pos, s->out) != s->win_pos) {
        s->error = MOD_ZIP_IO;
        return 0;
    }
    s->win_pos = 0;
    return 1;
}

static int emit_byte(Inflate *s, uint8_t b) {
    if (s->written >= s->limit) { s->error = MOD_ZIP_CORRUPT; return 0; }
    s->win[s->win_pos++] = b;
    s->written++;
    if (s->win_pos == WIN_SIZE && !out_flush(s)) return 0;
    return 1;
}

static uint16_t bitrev(uint16_t x, int n) {
    uint16_t r = 0;
    for (int i = 0; i < n; i++) {
        r = (uint16_t)((r << 1) | (x & 1));
        x >>= 1;
    }
    return r;
}

static int huff_build(Huff *h, const uint8_t *lens, int nsyms) {
    memset(h->counts, 0, sizeof h->counts);
    memset(h->fast, 0, sizeof h->fast);
    h->max_len = 0;
    for (int i = 0; i < nsyms; i++) {
        if (lens[i] > MAX_BITS) return 0;
        if (lens[i]) {
            h->counts[lens[i]]++;
            if (lens[i] > h->max_len) h->max_len = lens[i];
        }
    }
    if (!h->max_len) return 1;   // empty tree allowed for unused distance table
    int left = 1;
    for (int len = 1; len <= MAX_BITS; len++) {
        left <<= 1;
        left -= h->counts[len];
        if (left < 0) return 0;   // oversubscribed
    }
    uint16_t offs[MAX_BITS + 1] = {0};
    for (int len = 1; len < MAX_BITS; len++) offs[len + 1] = (uint16_t)(offs[len] + h->counts[len]);
    uint16_t next_code[MAX_BITS + 1] = {0};
    uint16_t code = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        code = (uint16_t)((code + h->counts[len - 1]) << 1);
        next_code[len] = code;
    }
    for (int sym = 0; sym < nsyms; sym++) {
        int len = lens[sym];
        if (!len) continue;
        h->syms[offs[len]++] = (uint16_t)sym;
        if (len <= FAST_BITS) {
            uint16_t rev = bitrev(next_code[len]++, len);
            uint16_t val = (uint16_t)((len << 12) | sym);
            for (uint32_t k = rev; k < (1u << FAST_BITS); k += (1u << len)) h->fast[k] = val;
        }
    }
    return 1;
}

static int huff_decode(Inflate *s, const Huff *h) {
    if (!h->max_len) { s->error = MOD_ZIP_CORRUPT; return -1; }
    if (s->bit_cnt < FAST_BITS) fill_bits(s, FAST_BITS);
    if (s->bit_cnt > 0) {
        uint32_t p = (uint32_t)(s->bit_buf & ((1u << FAST_BITS) - 1u));
        uint16_t f = h->fast[p];
        if (f) {
            int len = f >> 12;
            if (len <= s->bit_cnt) {
                drop_bits(s, len);
                return f & 0x0FFFu;
            }
        }
    }
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        if (s->bit_cnt < 1) fill_bits(s, 1);
        if (s->bit_cnt < 1) { s->error = MOD_ZIP_CORRUPT; return -1; }
        code |= (int)(s->bit_buf & 1u);
        drop_bits(s, 1);
        int count = h->counts[len];
        if (code - count < first) return h->syms[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->error = MOD_ZIP_CORRUPT;
    return -1;
}

static int decode_codes(Inflate *s, const Huff *lit, const Huff *dist) {
    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_ext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const uint8_t dist_ext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    for (;;) {
        int sym = huff_decode(s, lit);
        if (sym < 0) return 0;
        if (sym < 256) {
            if (!emit_byte(s, (uint8_t)sym)) return 0;
        } else if (sym == 256) {
            return 1;
        } else {
            sym -= 257;
            if (sym >= 29) { s->error = MOD_ZIP_CORRUPT; return 0; }
            uint32_t length = len_base[sym] + get_bits(s, len_ext[sym]);
            if (s->error) return 0;
            int dsym = huff_decode(s, dist);
            if (dsym < 0 || dsym >= 30) { s->error = MOD_ZIP_CORRUPT; return 0; }
            uint32_t d = dist_base[dsym] + get_bits(s, dist_ext[dsym]);
            if (s->error || d == 0 || d > s->written || d > WIN_SIZE) { s->error = MOD_ZIP_CORRUPT; return 0; }
            for (uint32_t i = 0; i < length; i++) {
                uint8_t b = s->win[(s->win_pos + WIN_SIZE - d) & (WIN_SIZE - 1)];
                if (!emit_byte(s, b)) return 0;
            }
        }
    }
}

static int inflate_stream(Inflate *s) {
    static const uint8_t cl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    Huff lit, dist;
    int last = 0;
    while (!last) {
        last = (int)get_bits(s, 1);
        uint32_t type = get_bits(s, 2);
        if (s->error) return 0;
        if (type == 0) {
            int skip = s->bit_cnt & 7;
            if (skip) drop_bits(s, skip);
            uint32_t len = get_bits(s, 16);
            uint32_t nlen = get_bits(s, 16);
            if (s->error || (len ^ 0xFFFFu) != nlen) { s->error = MOD_ZIP_CORRUPT; return 0; }
            for (uint32_t i = 0; i < len; i++) {
                uint32_t b = get_bits(s, 8);
                if (s->error || !emit_byte(s, (uint8_t)b)) return 0;
            }
        } else if (type == 1) {
            uint8_t ll[288], dl[32];
            for (int i = 0; i <= 143; i++) ll[i] = 8;
            for (int i = 144; i <= 255; i++) ll[i] = 9;
            for (int i = 256; i <= 279; i++) ll[i] = 7;
            for (int i = 280; i <= 287; i++) ll[i] = 8;
            for (int i = 0; i < 32; i++) dl[i] = 5;
            if (!huff_build(&lit, ll, 288) || !huff_build(&dist, dl, 32) || !decode_codes(s, &lit, &dist))
                return 0;
        } else if (type == 2) {
            int hlit = (int)get_bits(s, 5) + 257;
            int hdist = (int)get_bits(s, 5) + 1;
            int hclen = (int)get_bits(s, 4) + 4;
            if (s->error || hlit > 286 || hdist > 30) { s->error = MOD_ZIP_CORRUPT; return 0; }
            uint8_t cl[19] = {0};
            for (int i = 0; i < hclen; i++) cl[cl_order[i]] = (uint8_t)get_bits(s, 3);
            if (s->error) return 0;
            Huff ch;
            if (!huff_build(&ch, cl, 19)) { s->error = MOD_ZIP_CORRUPT; return 0; }
            uint8_t lens[320] = {0};
            int total = hlit + hdist, idx = 0;
            while (idx < total) {
                int sym = huff_decode(s, &ch);
                if (sym < 0) return 0;
                if (sym < 16) {
                    lens[idx++] = (uint8_t)sym;
                } else {
                    uint8_t val = 0;
                    int rep = 0;
                    if (sym == 16) {
                        if (!idx) { s->error = MOD_ZIP_CORRUPT; return 0; }
                        val = lens[idx - 1];
                        rep = (int)get_bits(s, 2) + 3;
                    } else if (sym == 17) {
                        rep = (int)get_bits(s, 3) + 3;
                    } else {
                        rep = (int)get_bits(s, 7) + 11;
                    }
                    if (s->error || idx + rep > total) { s->error = MOD_ZIP_CORRUPT; return 0; }
                    while (rep--) lens[idx++] = val;
                }
            }
            if (!lens[256] || !huff_build(&lit, lens, hlit) || !huff_build(&dist, lens + hlit, hdist) ||
                !decode_codes(s, &lit, &dist))
                return 0;
        } else {
            s->error = MOD_ZIP_CORRUPT;
            return 0;
        }
    }
    return out_flush(s);
}

ModZipStatus mod_zip_extract_file(ModZip *z, uint64_t i, const char *dest_path) {
    if (!z || i >= z->count) return MOD_ZIP_IO;
    const ModZipEntry *e = &z->entries[i];
    if (e->is_dir) return MOD_ZIP_OK;
    uint8_t lfh[30];
    if (e->local_off > z->file_size || z->file_size - e->local_off < 30 ||
        !read_exact(z->f, lfh, 30, e->local_off) || rd32(lfh) != 0x04034B50u)
        return MOD_ZIP_CORRUPT;
    uint64_t skip = 30u + (uint64_t)rd16(lfh + 26) + (uint64_t)rd16(lfh + 28);
    if (skip > z->file_size - e->local_off) return MOD_ZIP_CORRUPT;
    uint64_t data_off = e->local_off + skip;
    if (e->comp_size > z->file_size - data_off) return MOD_ZIP_CORRUPT;

    FILE *out = utf8_fopen_wb(dest_path);
    if (!out) return MOD_ZIP_IO;
    uint32_t crc = 0;
    ModZipStatus st = MOD_ZIP_OK;
    if (e->method == 0) {
        if (e->comp_size != e->uncomp_size) {
            st = MOD_ZIP_CORRUPT;
        } else {
            uint8_t buf[65536];
            uint64_t rem = e->comp_size, off = data_off;
            while (rem > 0) {
                uint32_t chunk = rem > sizeof buf ? (uint32_t)sizeof buf : (uint32_t)rem;
                if (!read_exact(z->f, buf, chunk, off)) { st = MOD_ZIP_IO; break; }
                if (fwrite(buf, 1, chunk, out) != chunk) { st = MOD_ZIP_IO; break; }
                crc = crc_update(crc, buf, chunk);
                off += chunk;
                rem -= chunk;
            }
        }
    } else if (e->method == 8) {
        Inflate *s = calloc(1, sizeof *s);
        if (!s) {
            st = MOD_ZIP_IO;
        } else {
            s->f = z->f;
            s->out = out;
            s->cur_off = data_off;
            s->rem = e->comp_size;
            s->limit = e->uncomp_size;
            if (!inflate_stream(s)) st = s->error ? (ModZipStatus)s->error : MOD_ZIP_CORRUPT;
            else if (s->written != e->uncomp_size) st = MOD_ZIP_CORRUPT;
            crc = s->crc;
            free(s);
        }
    } else {
        st = MOD_ZIP_UNSUPPORTED;
    }
    if (fclose(out) != 0 && st == MOD_ZIP_OK) st = MOD_ZIP_IO;
    if (st == MOD_ZIP_OK && crc != e->crc32) st = MOD_ZIP_CRC;
    if (st != MOD_ZIP_OK) plat_file_delete(dest_path);
    return st;
}
