// runtime/ov_font.c's rewrite of held button cells (show_all) on a texture and glyph nodes built here: no game files,
// no font engine. A cell the game evicted can keep its node unchanged while another glyph is plotted in its place; the
// rewrite must leave that glyph alone and drop the cell, and still write every other cell.
#define RT_PATCH_PAGE 0x100000ull   // (the cache layer is built only with the patch page; its value is not used here)
#include "ov_font.c"

#include <stdarg.h>
#include <stdio.h>

const int rt_game_version = 110;   // the constructor registers nothing and starts no watcher
InputMap input_map;
const RtLayoutEntry rt_layout[1];
const int rt_layout_count = 0;
const InputMap *input_map_defaults(void) { return &input_map; }
int input_map_keys_of(const InputMap *m, int action, uint8_t *out, int max) { (void)m, (void)action, (void)out, (void)max; return 0; }
int input_map_pads_of(const InputMap *m, int action, int layout, uint8_t *out, int max) {
    (void)m, (void)action, (void)layout, (void)out, (void)max;
    return 0;
}
int input_pad_layout(void) { return 0; }
uint64_t rt_original(Cpu *c) { (void)c; return 0; }
static int logs;
static char last_log[256];
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    logs++;
}

enum { TW = 64, TH = 32 };
static uint8_t texture[TW * TH];
static _Alignas(16) uint8_t nodes[4][0x60];
static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

// A plotted glyph's node at (x, y) and its cell, captured as capture_cache does: each style's rows filled with a value
// of its own, and the cell's texture rows (the game's plotted glyph) as seen
static void add_cell(int i, uint32_t code, uint16_t x, uint16_t y, uint16_t w, int rows, uint8_t plotted_value) {
    uint8_t *n = nodes[i];
    memset(n, 0, sizeof nodes[i]);
    memcpy(n + N_CODE, &code, 4);
    uint16_t size = 24, face = 1;
    memcpy(n + N_SIZE, &size, 2), memcpy(n + N_FACE, &face, 2);
    memcpy(n + N_X, &x, 2), memcpy(n + N_Y, &y, 2), memcpy(n + N_W, &w, 2);
    Cell *e = &cells[i];
    *e = (Cell){.node = (uint64_t)(uintptr_t)n, .code = code, .x = x, .y = y, .w = w, .size = size, .face = face,
                .rows = rows, .texture = texture, .tw = TW, .th = TH};
    int stride = w + 2;
    uint8_t *pix = malloc((size_t)(STYLES + 1) * rows * stride);
    for (int st = 0; st < STYLES; st++) {
        e->px[st] = pix + (size_t)st * rows * stride;
        memset(e->px[st], 0x10 + 0x10 * st + i, (size_t)rows * stride);
    }
    e->seen = pix + (size_t)STYLES * rows * stride;
    for (int r = 0; r < rows; r++) memset(cell_row(e, r), plotted_value, (size_t)stride);   // the game's plot
    cell_read(e, e->seen);
    if (i >= cell_count) cell_count = i + 1;
}

// Every byte of cell i's rectangle in the texture is v
static int cell_is(int i, uint8_t v) {
    const Cell *e = &cells[i];
    for (int r = 0; r < e->rows; r++) {
        const uint8_t *row = cell_row(e, r);
        for (int x = 0; x < e->w + 2; x++)
            if (row[x] != v) return 0;
    }
    return 1;
}

int main(void) {
    add_cell(0, 0xe0e0, 2, 2, 10, 12, 0xa0);    // a button glyph
    add_cell(1, 0xe0e1, 20, 2, 10, 12, 0xa1);   // another, on the same shelf row
    add_cell(2, 0xe0e2, 2, 16, 10, 12, 0xa2);   // one the game moved: its node no longer matches the cell

    uint16_t moved = 40;
    memcpy(nodes[2] + N_X, &moved, 2);
    CHECK(show_all(3) == 2, "style 3: two cells written");
    CHECK(cell_is(0, 0x10 + 0x30) && cell_is(1, 0x10 + 0x30 + 1), "style 3: both cells hold style 3's rows");
    CHECK(cell_is(2, 0xa2), "a cell whose node moved is not written");

    // The game evicts cell 0's glyph and plots a G in its place; the old node keeps its code, place, size and face
    for (int r = 0; r < cells[0].rows; r++) memset(cell_row(&cells[0], r), 0x47, (size_t)cells[0].w + 2);
    CHECK(still_there(&cells[0]), "the evicted cell's node still looks plotted (the case this guards)");
    logs = 0;
    int n = show_all(6);
    CHECK(n == 1, "style 6: one cell written (%d)", n);
    CHECK(cell_is(0, 0x47), "the G plotted in an evicted cell is left as it is");
    CHECK(!cells[0].node, "that cell is dropped");
    CHECK(cell_is(1, 0x10 + 0x60 + 1), "the other cell is written in style 6");
    CHECK(logs == 1 && strstr(last_log, "1 button cell(s) hold another glyph"), "one log line names it: \"%s\"",
          last_log);

    // Later rewrites keep writing the cells still held, and never touch the dropped one again
    CHECK(show_all(5) == 1 && cell_is(1, 0x10 + 0x50 + 1) && cell_is(0, 0x47), "style 5: the held cell only");
    // Back to a style already written: the cell holds what was last written there, so it is written again
    CHECK(show_all(3) == 1 && cell_is(1, 0x10 + 0x30 + 1), "back to style 3");

    printf(failures ? "font cells: %d FAILED\n" : "font cells: all passed\n", failures);
    return failures != 0;
}
