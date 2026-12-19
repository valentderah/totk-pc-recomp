// Arabic layout for the 1.4.3 NintendoWare text writer. Guest pointers are host addresses
// (cpu.h). Keep the game string and glyph records in logical order for typewriter effects.
extern "C" {
#include "cpu.h"
}
#include "arabic/rtl_core.h"

namespace {
using namespace rtl;

struct Writer {
    u8 pad0[0x0C];
    float scale_x, scale_y;   // 0x0C
    float cursor_x, cursor_y; // 0x14
    u8 pad1[0x0C];
    void* font;               // 0x28
    struct DispBuf* buf;      // 0x30
    u8 pad2[0x04];
    float width_limit;        // 0x3C  FLT_MAX: the engine never breaks lines itself
    float char_space;         // 0x40
};
static_assert(__builtin_offsetof(Writer, cursor_x) == 0x14, "Writer::cursor_x");
static_assert(__builtin_offsetof(Writer, font) == 0x28, "Writer::font");
static_assert(__builtin_offsetof(Writer, buf) == 0x30, "Writer::buf");
static_assert(__builtin_offsetof(Writer, width_limit) == 0x3C, "Writer::width_limit");
static_assert(__builtin_offsetof(Writer, char_space) == 0x40, "Writer::char_space");
static const u32 kWriterSize = 0x68;          // TextWriter::Print hands PrintImpl a copy this size
static const float kNoLimit = 1.0e30f;

struct CharAttr {             // 0x38 bytes
    float w, h, x, y;         // 0x00
    u32 color0, color1;       // 0x10
    float u0, v0, u1, v1;     // 0x18
    u8 rest[0x10];
};
static_assert(sizeof(CharAttr) == 0x38, "CharAttribute size");

struct DispBuf {
    u8 pad[0x98];
    s32 max_chars;            // 0x98
    s32 count;                // 0x9C
    CharAttr* attrs;          // 0xA0
};
static_assert(__builtin_offsetof(DispBuf, count) == 0x9C, "DispBuf::count");
static_assert(__builtin_offsetof(DispBuf, attrs) == 0xA0, "DispBuf::attrs");

struct TextBox {
    u8 pad0[0x50];
    float width, height;      // 0x50 pane size
    u8 pad1[0xD8 - 0x58];
    const u16* text;          // 0xD8
    u8 pad2[0x112 - 0xE0];
    u16 text_len;             // 0x112
    u16 flags;                // 0x114
    u8 flags2;                // 0x116 text position (bits 0-1: 0 centre, 1 left, 2 right)
    u8 pad3[0x148 - 0x117];
    DispBuf* disp;            // 0x148 string buffer the TextBox prints into
};
static_assert(__builtin_offsetof(TextBox, width) == 0x50, "TextBox::width");
static_assert(__builtin_offsetof(TextBox, height) == 0x54, "TextBox::height");
static_assert(__builtin_offsetof(TextBox, text) == 0xD8, "TextBox::text");
static_assert(__builtin_offsetof(TextBox, text_len) == 0x112, "TextBox::text_len");
static_assert(__builtin_offsetof(TextBox, flags2) == 0x116, "TextBox::flags2");
static_assert(__builtin_offsetof(TextBox, disp) == 0x148, "TextBox::disp");
static_assert(__builtin_offsetof(CharAttr, x) == 0x08 && __builtin_offsetof(CharAttr, u0) == 0x18 &&
              __builtin_offsetof(CharAttr, u1) == 0x20, "CharAttribute fields");

struct Glyph { u32 rec; u16 code; u16 line; float x0, x1, y; const u16* at; };
struct Line { u32 first, count; float left, right; u8 rtl; u8 pad[3]; };
static_assert(sizeof(Glyph) == 32, "Glyph");

static const int kMaxGlyphs = 2048;
static const int kMaxLines = 128;
static const int kMaxBreaks = 256;
static const u32 kMaxText = 4096;

struct ThreadLog {
    s32 depth;
    s32 n;
    s32 nlines;
    u8 has_rtl;
    u8 pad[3];
    const TextBox* tb;        // the TextBox printing between StartPrint and EndPrint
    const u16* plan_str;      // word wrap of the second layout pass:
    u32 plan_len;             //   string it applies to,
    u32 plan_n;               //   and the ascending offsets of the spaces
    u32 plan_at[kMaxBreaks];  //   the reader returns as line breaks
    Glyph g[kMaxGlyphs];
    Line lines[kMaxLines];
    // scratch for reorder() / plan_wrap(), per thread
    u16 codes[kMaxGlyphs];
    u16 order[kMaxGlyphs];
    u8 types[kMaxGlyphs];
    u8 levels[kMaxGlyphs];
    float width[kMaxGlyphs];
    float gap[kMaxGlyphs];
    float x0[kMaxGlyphs];
    float x1[kMaxGlyphs];
    float nx0[kMaxGlyphs];
    float run[kMaxGlyphs];    // pen position along the unwrapped line
    u8 flip[kMaxGlyphs];
};

// A print can recursively draw a substituted value. Its glyphs belong to the outer line.
static thread_local ThreadLog layout;

static bool planned_break(const u16* p) {
    const ThreadLog& l = layout;
    if (!l.plan_n || p < l.plan_str || p >= l.plan_str + l.plan_len) return false;
    u32 off = (u32)(p - l.plan_str);
    u32 lo = 0, hi = l.plan_n;
    while (lo < hi) {
        u32 mid = (lo + hi) >> 1;
        if (l.plan_at[mid] < off) lo = mid + 1; else hi = mid;
    }
    return lo < l.plan_n && l.plan_at[lo] == off;
}

struct Reader { const u16* p; };

static const int kReaderSlots = 1024;
static thread_local ReaderState g_readers[kReaderSlots];
static constexpr ShapeOptions g_opt = {1};

static inline u32 slot_of(const void* key) {
    u64 k = (u64)key;
    return (u32)((k >> 3) ^ (k >> 13)) & (kReaderSlots - 1);
}

static u32 rtl_read_char(Reader* r) {
    const u16* p = r->p;
    u32 c = *p;
    r->p = p + 1;

    // One state per reader object; a pass continues while reads are
    // sequential or separated only by complete MSBT tags.
    ReaderState& st = g_readers[slot_of(r)];
    bool continues = st.key == r && st.next == p;
    if (!continues) { st.key = r; st.prev_joins = 0; st.skip_alef = 0; }

    if (c == 0x0E || c == 0x0F) {   // the tag processor will skip the tag body
        st.next = p + (c == 0x0E ? 4 + (p[3] >> 1) : 3);
        return c;
    }
    st.next = p + 1;

    if (c < 0x0600 || (c > 0x06FF && c < 0xFB50) || c > 0xFEFC) {
        st.prev_joins = 0;
        st.skip_alef = 0;
        if (c == ' ' && planned_break(p)) return '\n';
        return c;
    }
    return shape_at(st, p, c, g_opt);
}

static const float kMargin = 1.0f;  // keeps wrapped lines clear of the engine's own width limit

static inline bool in_string(const u16* p, const u16* s, s32 len) { return p && p >= s && p < s + len; }

// Text between two glyphs of the string: the last space after any newline,
// and whether a newline or tag lies there.
static const u16* gap_scan(const u16* a, const u16* b, bool* marked) {
    const u16* space = 0;
    for (const u16* p = a + 1; p < b; ++p) {
        u32 c = *p;
        if (c == ' ') space = p;
        else if (c == '\n') { *marked = true; space = 0; }
        else if (c == 0x0E) { *marked = true; if (p + 3 >= b) break; p += 3 + (p[3] >> 1); }
        else if (c == 0x0F) { *marked = true; p += 2; }
    }
    return space;
}

static float glyph_height(const ThreadLog* L, const DispBuf* b) {
    float h = 0.0f;
    if (!b || !b->attrs) return h;
    for (int i = 0; i < L->n; ++i) {
        u32 rec = L->g[i].rec;
        if (rec != 0xFFFFFFFFu && (s32)rec < b->count && (s32)rec < b->max_chars && b->attrs[rec].h > h) h = b->attrs[rec].h;
    }
    return h;
}

static bool is_sticky(const TextBox* tb);
static bool looks_like_prose(const u16* s, u32 len);

// PaBalloonMessage_00 fits its background to the original text advance. Both T_TextCapture_00 and T_Text_00 use
// the same left-anchored maximum span, unique in Common 1.4.3. These are layout units, not screen pixels.
static bool is_npc_balloon(const TextBox* tb) {
    return tb && (tb->flags2 & 3) == 1 && tb->width == 336.0f && tb->height == 33.0f;
}

// Width to wrap at: Arabic prose in a TextBox wraps at the pane width, other
// Arabic text at the writer's own width limit. Latin text, labels, boxes with
// room for a single line and anchor panes narrower than a few glyphs keep the
// engine layout. *rows: how many lines the TextBox can hold (0: unknown).
static float wrap_limit(const ThreadLog* L, const Writer* w, int* rows) {
    *rows = 0;
    int n = L->n;
    if (n < 2 || n >= kMaxGlyphs) return 0.0f;
    bool rtl = false;
    for (int i = 0; i < n && !rtl; ++i) rtl = is_rtl_char(L->g[i].code);
    if (!rtl) return 0.0f;
    float limit = w->width_limit;
    const TextBox* tb = L->tb;
    if (tb && tb->disp == w->buf) {
        if (is_npc_balloon(tb)) return 0.0f;
        float h = glyph_height(L, w->buf);
        bool one_line = true;
        for (int i = 1; i < n && one_line; ++i) one_line = L->g[i].y == L->g[0].y;
        if (one_line) {
            if (!looks_like_prose(tb->text, tb->text_len) && !is_sticky(tb)) return 0.0f;
            if (h > 0.0f && tb->height < 1.8f * h) return 0.0f;
        }
        if (h > 0.0f) {
            if (tb->width < 4.0f * h) return 0.0f;
            *rows = (int)(tb->height / h);
            if (*rows < 1) *rows = 1;
        }
        if (tb->width > 0.0f && tb->width < limit) limit = tb->width;
    }
    return limit < kNoLimit ? limit : 0.0f;
}

// Greedy word wrap over the logged first pass: a glyph that ends past the
// width breaks the line at the last space before it. Lines the engine broke
// itself (width limit, no newline in the text) are joined again first.
static bool plan_wrap(ThreadLog* L, const Writer* w, const u16* str, s32 len, s32 nwidths, const float* widths, float limit,
                      int* lines_out) {
    int n = L->n;
    bool engine_breaks = w->width_limit < kNoLimit;
    float* run = L->run;
    u32 nb = 0;
    int line = 0;               // output line, for per-line width offsets
    float start = 0.0f;         // run position where the output line starts
    s32 cand = -1;              // offset of the last space that can end the line
    int resume = 0;             // first glyph after that space
    const u16* prev_at = 0;     // previous glyph of this string (not of an inserted value)
    for (int k = 0; k < n; ++k) {
        const Glyph& g = L->g[k];
        bool own = in_string(g.at, str, len);
        bool marked = false;
        const u16* space = (own && prev_at && g.at > prev_at) ? gap_scan(prev_at, g.at, &marked) : 0;
        if (k == 0) {
            run[k] = 0.0f;
        } else {
            const Glyph& p = L->g[k - 1];
            if (g.y == p.y) {
                run[k] = run[k - 1] + (g.x0 - p.x0);
            } else if (engine_breaks && own && prev_at && !marked) {
                run[k] = run[k - 1] + (p.x1 - p.x0) + w->char_space;
            } else {                    // the text's own line break
                run[k] = 0.0f;
                start = 0.0f;
                cand = -1;
                space = 0;
                ++line;
            }
        }
        if (space && run[k] > start) { cand = (s32)(space - str); resume = k; }
        if (own && g.code == ' ') {
            if (run[k] > start) { cand = (s32)(g.at - str); resume = k + 1; }
        } else {
            float lim = limit - kMargin + ((widths && line < nwidths) ? widths[line] : 0.0f);
            if (run[k] + (g.x1 - g.x0) - start > lim && cand >= 0 && resume <= k) {
                if (nb < (u32)kMaxBreaks && (nb == 0 || L->plan_at[nb - 1] < (u32)cand)) L->plan_at[nb++] = (u32)cand;
                start = run[resume];
                cand = -1;
                ++line;
            }
        }
        if (own) prev_at = g.at;
    }
    L->plan_n = nb;
    *lines_out = line + 1;
    return nb > 0;
}

// ------------------------------------------------------------- reordering

static void move_record(DispBuf* b, u32 rec, float dx, bool flip) {
    if (!b || !b->attrs || rec == 0xFFFFFFFFu || (s32)rec >= b->count || (s32)rec >= b->max_chars) return;
    CharAttr& a = b->attrs[rec];
    a.x += dx;
    if (flip) { float t = a.u0; a.u0 = a.u1; a.u1 = t; }
}

static void reorder(ThreadLog* L, DispBuf* buf) {
    L->nlines = 0;
    L->has_rtl = 0;
    int n = L->n;
    if (n <= 0 || n == kMaxGlyphs || !buf || !buf->attrs) return;

    u16* codes = L->codes;
    for (int i = 0; i < n; ++i) codes[i] = L->g[i].code;
    for (int i = 0; i < n; ++i) if (is_rtl_char(codes[i])) { L->has_rtl = 1; break; }
    if (!L->has_rtl) return;
    int para = first_strong(codes, n) == 0 ? 0 : 1;

    u8* types = L->types;
    u8* levels = L->levels;
    u16* order = L->order;
    int i = 0;
    while (i < n && L->nlines < kMaxLines) {
        int j = i + 1;
        while (j < n && L->g[j].y == L->g[i].y) ++j;
        Line& ln = L->lines[L->nlines++];
        ln.first = (u32)i;
        ln.count = (u32)(j - i);
        ln.left = L->g[i].x0;
        ln.right = L->g[j - 1].x1;
        ln.rtl = 0;
        for (int k = i; k < j; ++k) {
            L->g[k].line = (u16)(L->nlines - 1);
            if (L->g[k].x0 < ln.left) ln.left = L->g[k].x0;
            if (L->g[k].x1 > ln.right) ln.right = L->g[k].x1;
        }

        int m = j - i;
        for (int k = 0; k < m; ++k) { L->x0[k] = L->g[i + k].x0; L->x1[k] = L->g[i + k].x1; }
        LineScratch s = {types, levels, order, L->width, L->gap};
        if (reorder_line(codes + i, L->x0, L->x1, m, para, s, L->nx0, L->flip)) {
            ln.rtl = 1;
            for (int k = 0; k < m; ++k) {
                Glyph& g = L->g[i + k];
                move_record(buf, g.rec, L->nx0[k] - g.x0, L->flip[k]);
                g.x1 = L->nx0[k] + (g.x1 - g.x0);
                g.x0 = L->nx0[k];
            }
        }
        i = j;
    }
}

static const int kStickySlots = 512;
static thread_local const TextBox* g_sticky[kStickySlots];

static bool is_sticky(const TextBox* tb) {
    u32 h = (u32)(((u64)tb >> 4) ^ ((u64)tb >> 14)) & (kStickySlots - 1);
    for (int i = 0; i < 8; ++i) {
        const TextBox* v = g_sticky[(h + i) & (kStickySlots - 1)];
        if (v == tb) return true;
        if (!v) return false;
    }
    return false;
}

static void make_sticky(const TextBox* tb) {
    u32 h = (u32)(((u64)tb >> 4) ^ ((u64)tb >> 14)) & (kStickySlots - 1);
    for (int i = 0; i < 8; ++i) {
        const TextBox*& v = g_sticky[(h + i) & (kStickySlots - 1)];
        if (v == tb) return;
        if (!v) { v = tb; return; }
    }
    g_sticky[h] = tb;
}

// Sentence-like text: ends with . ! ? ؟ (not an ellipsis) or has five words.
static bool looks_like_prose(const u16* s, u32 len) {
    if (!s) return false;
    u32 words = 0;
    bool in_word = false;
    u32 last = 0, before_last = 0, third = 0;
    for (u32 i = 0; i < len && s[i]; ++i) {
        u32 c = s[i];
        if (c == 0x0E) { if (i + 3 >= len) break; i += 3 + (s[i + 3] >> 1); continue; }
        if (c == 0x0F) { i += 2; continue; }
        bool space = c == ' ' || c == '\n' || c == 0x3000;
        if (!space && c >= 0x20) {
            if (!in_word) ++words;
            third = before_last; before_last = last; last = c;
        }
        in_word = !space;
    }
    if (words >= 5) return true;
    if (last == 0x00BB || last == 0x00AB || last == '"' || last == ')') { last = before_last; before_last = third; }
    if (last == '.') return !(before_last == '.');
    return last == '!' || last == '?' || last == 0x061F;
}

static void align_prose(Writer* w, const TextBox* tb) {
    ThreadLog* L = &layout;
    L->tb = nullptr;
    if (!tb || tb->disp != w->buf) return;
    if (L->depth != 0 || !L->has_rtl || L->nlines <= 0 || !w->buf) return;
    // Reused balloon panes must neither inherit nor seed a sticky offset.
    if (is_npc_balloon(tb)) {
        L->nlines = 0;
        return;
    }

    bool prose = L->nlines > 1 || looks_like_prose(tb->text, tb->text_len) || is_sticky(tb);
    if (!prose) return;
    make_sticky(tb);

    float width = tb->width;
    float sum;  // pane left + pane right in writer coordinates
    switch (tb->flags2 & 3) {
    case 1: sum = width; break;    // text position left: pane spans [0, W]
    case 2: sum = -width; break;   // right: [-W, 0]
    default: sum = 0.0f; break;    // centre: [-W/2, W/2]
    }
    for (int li = 0; li < L->nlines; ++li) {
        Line& ln = L->lines[li];
        float dx = sum - (ln.left + ln.right);
        for (u32 k = ln.first; k < ln.first + ln.count; ++k)
            move_record(w->buf, L->g[k].rec, dx, false);
    }
    L->nlines = 0;
}

// The lifted bl would have written LR. Dispatch to the same entry through the port's function table.
static void invoke(Cpu* c, u64 base, unsigned site, unsigned target) {
    c->x[30] = base + site + 4;
    c->pc = base + target;
    rt_dispatch(c);
}

static void print_glyph(Cpu* c, u64 base, unsigned site, Writer* w) {
    DispBuf* b = w->buf;
    s32 before = b ? b->count : -1;
    float x0 = w->cursor_x;
    // PrintImpl keeps the code in w26 and the reader at sp+0x90 across CharWriter::Print.
    u16 code = (u16)c->x[26];
    auto next = (const u16*)LD64(c->sp + 0x90);
    invoke(c, base, site, 0x10b7538);
    if (layout.depth && layout.n < kMaxGlyphs) {
        u32 rec = b && before >= 0 && b->count > before ? (u32)before : 0xFFFFFFFFu;
        layout.g[layout.n++] = {rec, code, 0, x0, w->cursor_x, w->cursor_y, next ? next - 1 : nullptr};
    }
}

static void print_text(Cpu* c, u64 base, unsigned site, Writer* w) {
    ThreadLog* l = &layout;
    if (l->depth) {
        invoke(c, base, site, 0x10ba970);
        return;
    }
    // A second pass may need the original six arguments and the writer state before the first glyph.
    u64 args[6];
    memcpy(args, c->x, sizeof args);
    auto str = (const u16*)args[1];
    s32 len = (s32)args[2];
    u8 saved[kWriterSize];
    memcpy(saved, w, sizeof saved);
    s32 count = w->buf ? w->buf->count : 0;
    l->n = l->nlines = l->has_rtl = 0;
    l->depth++;
    invoke(c, base, site, 0x10ba970);
    int rows = 0, lines = 0;
    float limit = wrap_limit(l, w, &rows);
    if (limit > 0 && str && len > 0 &&
        plan_wrap(l, w, str, len, (s32)args[3], (const float*)args[5], limit, &lines) &&
        (!rows || lines <= 2 * rows + 1)) {
        memcpy(w, saved, sizeof saved);
        memcpy(c->x, args, sizeof args);
        if (w->buf) w->buf->count = count;
        l->n = 0;
        l->plan_str = str;
        l->plan_len = (u32)len;
        invoke(c, base, site, 0x10ba970);
    }
    l->plan_n = 0;
    l->plan_str = nullptr;
    l->depth--;
    reorder(l, w->buf);
}

// The font cache must register the same presentation forms that the reader will request.
// RegisterGlyphs consumes the string synchronously. Keep scratch private to this call.
static void register_text(Cpu* c, u64 base, unsigned site) {
    auto str = (const u16*)c->x[1];
    u32 len = (u32)c->x[2];
    u16 shaped[kMaxText + 1];
    if (str && len && len <= kMaxText) {
        shape_string(str, len, shaped, g_opt);
        shaped[len] = 0;
        if (memcmp(str, shaped, len * sizeof(u16))) c->x[1] = (uintptr_t)shaped;
    }
    invoke(c, base, site, 0x1d8b54);
}

}  // namespace

extern "C" void rt_arabic(Cpu* c, uint64_t base, unsigned site) {
    auto w = (Writer*)c->x[0];
    switch (site) {
    case 0x10bbaec:
        c->x[8] = rtl_read_char((Reader*)c->x[0]);
        c->x[9] = (uintptr_t)((Reader*)c->x[0])->p;
        c->x[0] = c->x[8];
        break;
    case 0x1d89a4:
        layout.tb = (const TextBox*)c->x[19];
        layout.nlines = 0;
        invoke(c, base, site, 0x10b77fc);
        break;
    case 0x1d89f4:
        align_prose(w, (const TextBox*)c->x[19]);
        invoke(c, base, site, 0x10b7808);
        break;
    case 0x10baf50:
        print_glyph(c, base, site, w);
        break;
    case 0x9a0d4c:
    case 0x10ba930:
        print_text(c, base, site, w);
        break;
    case 0x1d8ab0:
    case 0x2d9f5c:
    case 0xcf56dc:
        register_text(c, base, site);
        break;
    }
}
