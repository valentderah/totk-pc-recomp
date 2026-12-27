// Self-contained STORE-method ZIP writer and redactor for 1-click bug reports (bug_report.h).
#include "bug_report.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "sysinfo.h"

#define LOG_HEAD_CAP (512u * 1024u)
#define LOG_TAIL_CAP (1536u * 1024u)
#define LOG_TOTAL_CAP (LOG_HEAD_CAP + LOG_TAIL_CAP)
#define INI_CAP (256u * 1024u)
#define MAX_ZIP_FILES 8

// ---- CRC-32 (IEEE 802.3)
static uint32_t g_crc_tab[256];
static int g_crc_ready;
static int g_crc_lock;

static void crc_init(void) {
    if (__atomic_load_n(&g_crc_ready, __ATOMIC_ACQUIRE)) return;
    while (__atomic_exchange_n(&g_crc_lock, 1, __ATOMIC_ACQUIRE)) {}
    if (!g_crc_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int b = 0; b < 8; b++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            g_crc_tab[i] = c;
        }
        __atomic_store_n(&g_crc_ready, 1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_crc_lock, 0, __ATOMIC_RELEASE);
}

static uint32_t crc32_buf(const uint8_t *buf, size_t n) {
    crc_init();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = g_crc_tab[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

// ---- Growable byte buffer
typedef struct {
    uint8_t *data;
    size_t len, cap;
    int oom;
} ByteBuf;

static int buf_reserve(ByteBuf *b, size_t add) {
    if (b->oom) return 0;
    if (add > SIZE_MAX - b->len) { b->oom = 1; return 0; }
    size_t need = b->len + add;
    if (need <= b->cap) return 1;
    size_t ncap = b->cap ? b->cap : 4096;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2) { ncap = need; break; }
        ncap *= 2;
    }
    uint8_t *p = realloc(b->data, ncap);
    if (!p) { b->oom = 1; return 0; }
    b->data = p;
    b->cap = ncap;
    return 1;
}

static void buf_bytes(ByteBuf *b, const void *src, size_t n) {
    if (!n || !buf_reserve(b, n)) return;
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void buf_u16(ByteBuf *b, uint16_t v) {
    uint8_t t[2] = {(uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu)};
    buf_bytes(b, t, 2);
}

static void buf_u32(ByteBuf *b, uint32_t v) {
    uint8_t t[4] = {(uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu),
                    (uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 24) & 0xFFu)};
    buf_bytes(b, t, 4);
}

static void buf_free(ByteBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

// ---- Redaction
static int is_hex(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int is_word(unsigned char c) {
    return isalnum(c) || c == '_';
}

static int kw_match_nocase(const char *p, size_t rem, const char *kw) {
    size_t klen = strlen(kw);
    if (rem < klen) return 0;
    for (size_t i = 0; i < klen; i++)
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)kw[i])) return 0;
    return 1;
}

static int is_sep(unsigned char c) {
    return c == ' ' || c == '\t' || c == '=' || c == ':' || c == '"' || c == '\'' ||
           c == '[' || c == ']' || c == ',' || c == '\r' || c == '\n';
}

// Matches key/title/master/prod/common/aes/kek/rights followed by optional word chars/spaces/separators and >=32 hex.
static int line_looks_like_key(const char *line, size_t len) {
    static const char *const kws[] = {"key", "title", "master", "prod", "common", "aes", "kek", "rights"};
    for (size_t i = 0; i < len; i++) {
        // Check keyword boundary only when starting a word (avoid matching arbitrary substrings mid-word like "turkey")
        if (i > 0 && is_word((unsigned char)line[i - 1])) continue;
        int hit = 0;
        for (size_t k = 0; k < sizeof kws / sizeof *kws; k++) {
            if (kw_match_nocase(line + i, len - i, kws[k])) { hit = 1; break; }
        }
        if (!hit) continue;
        size_t j = i;
        while (j < len && is_word((unsigned char)line[j])) j++;
        while (j < len && (line[j] == ' ' || line[j] == '\t')) j++;
        // Allow optional second word for labels like "title key" / "master key"
        if (j < len && is_sep((unsigned char)line[j])) {
            while (j < len && is_sep((unsigned char)line[j])) j++;
        } else {
            size_t j2 = j;
            while (j2 < len && is_word((unsigned char)line[j2])) j2++;
            while (j2 < len && is_sep((unsigned char)line[j2])) j2++;
            j = j2;
        }
        size_t hex_run = 0;
        while (j < len && is_hex((unsigned char)line[j])) { hex_run++; j++; }
        if (hex_run >= 32) return 1;
    }
    return 0;
}

static int path_match_at(const char *s, size_t rem, const char *pat, size_t pat_len) {
    if (!pat_len || rem < pat_len) return 0;
    for (size_t i = 0; i < pat_len; i++) {
        unsigned char a = (unsigned char)s[i];
        unsigned char b = (unsigned char)pat[i];
#ifdef _WIN32
        a = (unsigned char)tolower(a);
        b = (unsigned char)tolower(b);
#endif
        if (a != b) return 0;
    }
    return 1;
}

size_t bug_report_redact(const char *in, size_t in_len, const char *home_dir, char *out, size_t out_cap) {
    if (!out || !out_cap) return 0;
    out[0] = 0;
    if (!in || !in_len) return 0;

    char home_bs[512] = "", home_fs[512] = "";
    size_t hbs_len = 0, hfs_len = 0;
    if (home_dir && home_dir[0]) {
        snprintf(home_bs, sizeof home_bs, "%s", home_dir);
        snprintf(home_fs, sizeof home_fs, "%s", home_dir);
        for (char *p = home_bs; *p; p++) if (*p == '/') *p = '\\';
        for (char *p = home_fs; *p; p++) if (*p == '\\') *p = '/';
        hbs_len = strlen(home_bs);
        hfs_len = strlen(home_fs);
        // Strip trailing slash so both C:\Users\foo and C:\Users\foo\ normalize cleanly
        while (hbs_len > 1 && home_bs[hbs_len - 1] == '\\') home_bs[--hbs_len] = 0;
        while (hfs_len > 1 && home_fs[hfs_len - 1] == '/') home_fs[--hfs_len] = 0;
        // Skip trivial root paths ("/", "C:")
        if (hbs_len <= 2 && (home_bs[0] == '\\' || (hbs_len == 2 && home_bs[1] == ':'))) hbs_len = 0;
        if (hfs_len <= 2 && (home_fs[0] == '/' || (hfs_len == 2 && home_fs[1] == ':'))) hfs_len = 0;
    }

    size_t dst = 0, dropped = 0, pos = 0;
    while (pos < in_len) {
        size_t end = pos;
        while (end < in_len && in[end] != '\n') end++;
        size_t line_end = (end < in_len && in[end] == '\n') ? end + 1 : end;
        size_t line_len = line_end - pos;
        if (line_looks_like_key(in + pos, line_len)) {
            dropped++;
        } else {
            size_t i = pos;
            while (i < line_end && dst + 1 < out_cap) {
                size_t rem = line_end - i;
                if (hbs_len && path_match_at(in + i, rem, home_bs, hbs_len)) {
                    out[dst++] = '~';
                    i += hbs_len;
                } else if (hfs_len && path_match_at(in + i, rem, home_fs, hfs_len)) {
                    out[dst++] = '~';
                    i += hfs_len;
                } else {
                    out[dst++] = in[i++];
                }
            }
        }
        pos = line_end;
    }

    if (dropped && dst + 1 < out_cap) {
        int n = snprintf(out + dst, out_cap - dst, "[bug_report: %zu line(s) removed]\n", dropped);
        if (n > 0) dst += (size_t)n < out_cap - dst ? (size_t)n : (out_cap - dst - 1);
    }
    out[dst] = 0;
    return dst;
}

// ---- STORE-method ZIP builder
typedef struct {
    const char *name;
    const uint8_t *data;
    size_t size;
    uint32_t crc;
    uint32_t offset;
} ZipItem;

static void zip_dos_time(uint16_t *dos_time, uint16_t *dos_date) {
    struct tm t = {0};
    plat_local_time(&t);
    int yr = t.tm_year + 1900;
    if (yr < 1980) yr = 1980;
    if (yr > 2107) yr = 2107;
    *dos_time = (uint16_t)(((unsigned)t.tm_hour << 11) | ((unsigned)t.tm_min << 5) | ((unsigned)t.tm_sec / 2));
    *dos_date = (uint16_t)(((unsigned)(yr - 1980) << 9) | ((unsigned)(t.tm_mon + 1) << 5) | (unsigned)t.tm_mday);
}

static int zip_build(ZipItem *items, int count, ByteBuf *out) {
    if (count < 0 || count > MAX_ZIP_FILES) return 0;
    uint16_t dt = 0, dd = 0;
    zip_dos_time(&dt, &dd);

    for (int i = 0; i < count; i++) {
        ZipItem *it = &items[i];
        size_t nlen = strlen(it->name);
        it->crc = crc32_buf(it->data, it->size);
        it->offset = (uint32_t)out->len;

        buf_u32(out, 0x04034B50u);     // local file header signature
        buf_u16(out, 20);              // version needed to extract
        buf_u16(out, 0x0800u);         // UTF-8 filename flag
        buf_u16(out, 0);               // compression method: STORE
        buf_u16(out, dt);
        buf_u16(out, dd);
        buf_u32(out, it->crc);
        buf_u32(out, (uint32_t)it->size);
        buf_u32(out, (uint32_t)it->size);
        buf_u16(out, (uint16_t)nlen);
        buf_u16(out, 0);               // extra len
        buf_bytes(out, it->name, nlen);
        buf_bytes(out, it->data, it->size);
    }

    uint32_t cd_off = (uint32_t)out->len;
    for (int i = 0; i < count; i++) {
        ZipItem *it = &items[i];
        size_t nlen = strlen(it->name);

        buf_u32(out, 0x02014B50u);     // central directory file header signature
        buf_u16(out, 20);              // version made by
        buf_u16(out, 20);              // version needed
        buf_u16(out, 0x0800u);         // UTF-8 flag
        buf_u16(out, 0);               // STORE
        buf_u16(out, dt);
        buf_u16(out, dd);
        buf_u32(out, it->crc);
        buf_u32(out, (uint32_t)it->size);
        buf_u32(out, (uint32_t)it->size);
        buf_u16(out, (uint16_t)nlen);
        buf_u16(out, 0);               // extra len
        buf_u16(out, 0);               // comment len
        buf_u16(out, 0);               // disk number
        buf_u16(out, 0);               // internal attrs
        buf_u32(out, 0);               // external attrs
        buf_u32(out, it->offset);
        buf_bytes(out, it->name, nlen);
    }
    uint32_t cd_size = (uint32_t)(out->len - cd_off);

    buf_u32(out, 0x06054B50u);         // end of central directory signature
    buf_u16(out, 0);
    buf_u16(out, 0);
    buf_u16(out, (uint16_t)count);
    buf_u16(out, (uint16_t)count);
    buf_u32(out, cd_size);
    buf_u32(out, cd_off);
    buf_u16(out, 0);                   // comment len

    return !out->oom;
}

static const char *get_home_dir(void) {
#ifdef _WIN32
    const char *h = getenv("USERPROFILE");
    if (h && h[0]) return h;
#endif
    return getenv("HOME");
}

static char *read_capped_redacted(const char *path, size_t head_cap, size_t tail_cap, size_t *out_len) {
    *out_len = 0;
    if (!path || !path[0]) return NULL;
    uint64_t fsz = 0;
    uint8_t *raw = plat_file_read(path, &fsz);
    if (!raw) return NULL;

    size_t max_total = head_cap + tail_cap;
    char *trimmed = NULL;
    size_t tlen = 0;
    if (fsz <= max_total) {
        trimmed = (char *)raw;
        tlen = (size_t)fsz;
        raw = NULL;
    } else {
        static const char marker[] = "\n[bug_report: middle truncated]\n";
        size_t mlen = sizeof marker - 1;
        trimmed = malloc(head_cap + mlen + tail_cap + 1);
        if (!trimmed) { free(raw); return NULL; }
        memcpy(trimmed, raw, head_cap);
        memcpy(trimmed + head_cap, marker, mlen);
        memcpy(trimmed + head_cap + mlen, raw + (size_t)(fsz - tail_cap), tail_cap);
        tlen = head_cap + mlen + tail_cap;
        trimmed[tlen] = 0;
        free(raw);
    }

    size_t out_cap = tlen + 256;
    char *red = malloc(out_cap);
    if (!red) { free(trimmed); return NULL; }
    *out_len = bug_report_redact(trimmed, tlen, get_home_dir(), red, out_cap);
    free(trimmed);
    return red;
}

static void buf_line(ByteBuf *dst, const char *line, size_t cap, int n) {
    if (n <= 0 || !cap) return;
    size_t len = (size_t)n < cap ? (size_t)n : cap - 1;
    buf_bytes(dst, line, len);
}

static void build_summary(const char *crash_head, const char *crash_why, ByteBuf *dst) {
    char line[1024];
    int n = snprintf(line, sizeof line, "TotK Recomp %s (game %d.%d.%d)\n",
                     rt_port_version, rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    buf_line(dst, line, sizeof line, n);

    if ((crash_head && crash_head[0]) || (crash_why && crash_why[0])) {
        buf_bytes(dst, "\nCrash:\n", 8);
        if (crash_head && crash_head[0]) {
            n = snprintf(line, sizeof line, "  Headline: %s\n", crash_head);
            buf_line(dst, line, sizeof line, n);
        }
        if (crash_why && crash_why[0]) {
            n = snprintf(line, sizeof line, "  Detail: %s\n", crash_why);
            buf_line(dst, line, sizeof line, n);
        }
    }

    char sys[16384];
    int sn = sysinfo_text(sys, sizeof sys);
    if (sn > 0) {
        buf_bytes(dst, "\n", 1);
        buf_line(dst, sys, sizeof sys, sn);
    }

    int mc = mods_count();
    n = snprintf(line, sizeof line, "\nMods (%d):\n", mc);
    buf_line(dst, line, sizeof line, n);
    if (!mc) {
        buf_bytes(dst, "  none\n", 7);
    } else {
        for (int i = 0; i < mc; i++) {
            const ModInfo *m = mods_at(i);
            if (!m) continue;
            n = snprintf(line, sizeof line, "  [%s] %s\n", m->enabled ? "on" : "off", m->name);
            buf_line(dst, line, sizeof line, n);
        }
    }
}

int bug_report_create(const char *crash_head, const char *crash_why, char *out_path, size_t out_cap) {
    if (out_path && out_cap) out_path[0] = 0;

    char log_dir[1024];
    if (!sysinfo_log_folder(log_dir, sizeof log_dir) || !log_dir[0]) return 0;
    plat_file_mkdir_p(log_dir);

    struct tm t = {0};
    plat_local_time(&t);
    char stamp[32];
    if (!strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &t)) snprintf(stamp, sizeof stamp, "unknown");

    char zip_path[1280];
    int pn = snprintf(zip_path, sizeof zip_path, "%s/totk-report-%s.zip", log_dir, stamp);
    if (pn < 0 || pn >= (int)sizeof zip_path) return 0;

    ZipItem items[3];
    int nitems = 0;

    // 1. summary.txt (redacted)
    ByteBuf sum_raw = {0};
    build_summary(crash_head, crash_why, &sum_raw);
    char *sum_red = NULL;
    if (!sum_raw.oom && sum_raw.len > 0) {
        size_t scap = sum_raw.len + 256;
        sum_red = malloc(scap);
        if (sum_red) {
            size_t slen = bug_report_redact((const char *)sum_raw.data, sum_raw.len, get_home_dir(), sum_red, scap);
            items[nitems++] = (ZipItem){.name = "summary.txt", .data = (const uint8_t *)sum_red, .size = slen};
        }
    }
    buf_free(&sum_raw);

    // 2. totk.log (if available, capped to 2 MiB: 512 KiB head + 1.5 MiB tail)
    size_t log_len = 0;
    char *log_red = read_capped_redacted(rt_log_path(), LOG_HEAD_CAP, LOG_TAIL_CAP, &log_len);
    if (log_red && log_len > 0)
        items[nitems++] = (ZipItem){.name = "totk.log", .data = (const uint8_t *)log_red, .size = log_len};

    // 3. totk.ini next to exe (if present, capped to 256 KiB)
    char exe[1024], ini_path[1100];
    size_t ini_len = 0;
    char *ini_red = NULL;
    if (plat_exe_path(exe, sizeof exe)) {
        char *s1 = strrchr(exe, '/'), *s2 = strrchr(exe, '\\');
        char *sep = s1 && s2 ? (s1 > s2 ? s1 : s2) : (s1 ? s1 : s2);
        if (sep) {
            *sep = 0;
            int in_n = snprintf(ini_path, sizeof ini_path, "%s/totk.ini", exe);
            if (in_n > 0 && in_n < (int)sizeof ini_path) {
                ini_red = read_capped_redacted(ini_path, INI_CAP, 0, &ini_len);
                if (ini_red && ini_len > 0)
                    items[nitems++] = (ZipItem){.name = "totk.ini", .data = (const uint8_t *)ini_red, .size = ini_len};
            }
        }
    }

    int ok = 0;
    if (nitems > 0) {
        ByteBuf z = {0};
        if (zip_build(items, nitems, &z))
            ok = plat_file_write_atomic(zip_path, z.data, z.len) != 0;
        buf_free(&z);
    }

    free(sum_red);
    free(log_red);
    free(ini_red);

    if (ok && out_path && out_cap) snprintf(out_path, out_cap, "%s", zip_path);
    return ok;
}
