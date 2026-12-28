"""Check msbt_names in runtime/stats.c bounds the TXT2 offset-table reads by idx.

idx is only compared against the file's declared entry count; a huge count lets idx
point past the section (and 4 * idx wraps in 32 bits), so the old code read the
offset table out of bounds. The malformed case below places the TXT2 section so its
offset-table read lands on a guard page: the old code faults there, the fixed code
rejects the entry before reading it.

    python tests/msbt_names_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define PAGE_SZ ((size_t)4096)
// n bytes of data ending exactly at a no-access page; *p points at the data.
static void *guard_map(size_t n, void **p) {
    void *base = VirtualAlloc(NULL, PAGE_SZ * 2, MEM_COMMIT, PAGE_READWRITE);
    assert(base);
    DWORD old;
    assert(VirtualProtect((char *)base + PAGE_SZ, PAGE_SZ, PAGE_NOACCESS, &old));
    *p = (char *)base + PAGE_SZ - n;
    return base;
}
#else
#include <sys/mman.h>
#include <unistd.h>
#define PAGE_SZ ((size_t)sysconf(_SC_PAGESIZE))
static void *guard_map(size_t n, void **p) {
    void *base = mmap(NULL, PAGE_SZ * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(base != MAP_FAILED);
    assert(mprotect((char *)base + PAGE_SZ, PAGE_SZ, PROT_NONE) == 0);
    *p = (char *)base + PAGE_SZ - n;
    return base;
}
#endif

static void cook_note(const char *actor) { (void)actor; }

PRODUCTION

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// MsgStdBn header with two sections: LBL1 (48 bytes) then TXT2 (size bytes).
static uint8_t *make_msbt(uint32_t txt_size, uint32_t count, uint32_t idx) {
    size_t n = 0x20 + 16 + 48 + 16 + txt_size;
    uint8_t *p = (uint8_t *)malloc(n);
    memset(p, 0, n);
    memcpy(p, "MsgStdBn", 8);
    p[8] = 0xff;
    put16(p + 0x0e, 2);
    // LBL1 at 0x20: buckets = 1, one bucket (k = 1) starting at offset 12.
    uint8_t *lbl = p + 0x30;
    memcpy(p + 0x20, "LBL1", 4);
    put32(p + 0x24, 48);
    put32(lbl, 1);
    put32(lbl + 4, 1);
    put32(lbl + 8, 12);
    lbl[12] = 19;
    memcpy(lbl + 13, "Enemy_Bokoblin_Name", 19);
    put32(lbl + 32, idx);
    // TXT2 at 0x60: the declared entry count, then the offset table.
    uint8_t *txt = p + 0x70;
    memcpy(p + 0x60, "TXT2", 4);
    put32(p + 0x64, txt_size);
    put32(txt, count);
    return p;
}

static void reset_names(void) {
    free(names);
    names = NULL;
    nnames = cap_names = 0;
}

int main(void) {
    // A valid file: one name, idx 0 into a one-entry offset table.
    {
        uint8_t *p = make_msbt(16, 1, 0);
        uint8_t *txt = p + 0x70;
        put32(txt + 4, 8);                       // from: the text starts at offset 8
        uint16_t *s = (uint16_t *)(txt + 8);      // "Test" in UTF-16LE, then a null
        for (int i = 0; i < 4; i++) s[i] = (uint16_t)"Test"[i];
        s[4] = 0;
        reset_names();
        msbt_names(p, 0x20 + 16 + 48 + 16 + 16);
        assert(nnames == 1 && names[0].text && !strcmp(names[0].text, "Test"));
        free(p);
        puts("valid msbt parsed");
    }
    // Malformed: count = 0xFFFFFFFF lets idx 27 pass the count check, but the offset
    // table read (txt + 4 + 4 * 27) lands past the section. The buffer ends at a
    // guard page, so the old code faults here; the fixed code skips the entry.
    {
        size_t n = 0x20 + 16 + 48 + 16 + 64;      // 0xE0
        void *base, *p;
        base = guard_map(n, &p);
        (void)base;
        uint8_t *buf = make_msbt(64, 0xFFFFFFFFu, 27);
        memcpy(p, buf, n);
        free(buf);
        reset_names();
        msbt_names((uint8_t *)p, n);
        assert(nnames == 0);
        puts("malformed idx rejected before the read");
    }
    puts("msbt names bounds passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/stats.c").read_text(encoding="utf-8")

    def extract(start, end="\n}\n"):
        i = source.index(start)
        return source[i:source.index(end, i) + len(end)]

    production = (
        extract("static uint32_t rotl(", "}\n")
        + "\n" + extract("static uint32_t mm3(")
        + "\ntypedef struct { uint32_t h; char *text; } Name;\nstatic Name *names;\nstatic size_t nnames, cap_names;"
        + "\n" + extract("static size_t utf8_put(")
        + "\n" + extract("static void msg_text(")
        + "\n" + extract("static uint32_t rd32(", "}\n")
        + "\n" + extract("static void msbt_names(")
    )
    harness = HARNESS.replace("PRODUCTION", production)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="msbt-names-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(harness)
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-declarations", "-O1",
                        str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
