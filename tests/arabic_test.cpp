// Standalone host test. Only synthetic records reach the fake dispatcher.
// clang++ -std=c++17 -O2 tests/arabic_test.cpp -o build/arabic_test.exe
#include <initializer_list>
#include <cassert>
#include <chrono>
#include <cstdio>
#include "../runtime/arabic.cpp"

static bool reference_writer;
static int passes, registrations, starts, ends;
static const u16 joined[] = {0xfe91, 0xfe90};
alignas(16) static unsigned char stack_bytes[0xa0];
static constexpr u64 base = 0x100000;

static u16 read_unit(Reader* r) {
    Cpu cpu = {};
    cpu.x[0] = (uintptr_t)r;
    rt_arabic(&cpu, base, 0x10bbaec);
    return (u16)cpu.x[0];
}

// Model a fixed-width writer. Keep the record order so a visual reversal alone can't pass.
extern "C" void rt_dispatch(Cpu* c) {
    auto w = (Writer*)c->x[0];
    switch (c->pc - base) {
    case 0x1d8b54:
        assert(!memcmp((void*)c->x[1], joined, sizeof joined));
        registrations++;
        c->x[0] = 42;
        return;
    case 0x10b77fc:
        starts++;
        w->buf->count = 0;
        return;
    case 0x10b7808:
        ends++;
        return;
    case 0x10b7538: {
        assert(c->x[30] == base + 0x10baf54);
        CharAttr& a = w->buf->attrs[w->buf->count++];
        a = {10, 10, w->cursor_x, w->cursor_y, 0, 0, 1, 0, 2, 0, {}};
        w->cursor_x += 10;
        return;
    }
    case 0x10ba970: {
        passes++;
        Reader r = {(const u16*)c->x[1]};
        u32 n = (u32)c->x[2];
        for (u32 i = 0; i < n; ++i) {
            u16 code = reference_writer ? *r.p++ : read_unit(&r);
            if (code == 14 || code == 15) {
                unsigned extra = code == 14 ? 3 + r.p[2] / 2 : 2;
                assert(i + extra < n);
                r.p += extra;
                i += extra;
                continue;
            }
            if (code == 10) {
                w->cursor_x = 0;
                w->cursor_y += 12;
                continue;
            }
            c->x[26] = code;
            ST64(c->sp + 0x90, (uintptr_t)r.p);
            if (reference_writer) {
                c->pc = base + 0x10b7538;
                c->x[30] = base + 0x10baf54;
                rt_dispatch(c);
            } else {
                rt_arabic(c, base, 0x10baf50);
            }
            w->buf->attrs[w->buf->count - 1].color0 = code;  // track glyph identity too
        }
        c->x[1] = 0;
        c->v[0] = 99;
        return;
    }
    default: assert(false);
    }
}

int main() {
    const u16 word[] = {0x628, 0x628, 0};
    const u16 tagged[] = {0x628, 14, 1, 0, 2, 77, 0x628, 0};
    Reader r{tagged};
    assert(read_unit(&r) == joined[0]);
    assert(read_unit(&r) == 14);
    r.p = tagged + 6;
    assert(read_unit(&r) == joined[1]);
    const u16 lig[] = {0x644, 0x64e, 0x627, 0};
    r.p = lig;
    assert(read_unit(&r) == 0xfefb && read_unit(&r) == kZwsp && read_unit(&r) == kZwsp);
    u16 shaped[8];
    shape_string(tagged, 7, shaped, g_opt);
    assert(shaped[0] == joined[0] && shaped[6] == joined[1] && !memcmp(shaped + 1, tagged + 1, 10));
    shape_string(word, 1, shaped, g_opt);
    assert(shaped[0] == 0xfe8f);
    Cpu c = {};
    for (unsigned site : {0x1d8ab0u, 0x2d9f5cu, 0xcf56dcu}) {
        c.x[1] = (uintptr_t)word;
        c.x[2] = 2;
        rt_arabic(&c, base, site);
        assert(c.x[0] == 42 && c.x[30] == base + site + 4);
    }
    assert(registrations == 3 && word[0] == 0x628);

    CharAttr attrs[64] = {};
    DispBuf buf = {};
    buf.attrs = attrs;
    buf.max_chars = 64;
    struct { Writer w; u8 tail[kWriterSize - sizeof(Writer)]; } writer = {};
    TextBox tb = {};
    tb.disp = &buf;
    tb.width = 60;
    tb.height = 50;
    tb.flags2 = 1;
    auto draw = [&](const u16* text, int n, unsigned site) {
        writer.w = {};
        writer.w.buf = &buf;
        writer.w.width_limit = kNoLimit;
        tb.text = text;
        tb.text_len = (u16)n;
        c.sp = (uintptr_t)stack_bytes;
        c.x[0] = (uintptr_t)&writer;
        c.x[19] = (uintptr_t)&tb;
        auto call = [&](unsigned hook, unsigned target) {
            if (reference_writer) {
                c.pc = base + target;
                rt_dispatch(&c);
            } else {
                rt_arabic(&c, base, hook);
            }
        };
        call(0x1d89a4, 0x10b77fc);
        c.x[1] = (uintptr_t)text;
        c.x[2] = n;
        call(site, 0x10ba970);
        assert(c.v[0] == 99);
        call(0x1d89f4, 0x10b7808);
    };
    const u16 mixed[] = {0x628, ' ', '1', '2', ' ', 'A', 'B', 0};
    draw(mixed, 7, 0x9a0d4c);
    assert(buf.count == 7 && attrs[0].x == 60 && attrs[2].x < attrs[3].x && attrs[5].x < attrs[6].x);
    const u16 prose[] = {0x628, 0x628, ' ', 0x628, 0x628, ' ', 0x628, 0x628, '!', 0};
    draw(prose, 9, 0x10ba930);
    assert(passes == 3 && starts == 2 && ends == 2);
    assert(buf.count == 8 && attrs[0].x == 50 && attrs[5].x == 50 && attrs[5].y == 12);
    const u16 latin[] = {'a', 'b', 'c', 0};
    draw(latin, 3, 0x10ba930);
    assert(attrs[0].x == 0 && attrs[2].x == 20 && passes == 4);
    const u16 brackets[] = {0x628, '(', '3', '4', ')', 0};
    draw(brackets, 5, 0x10ba930);
    assert(attrs[1].u0 == 2 && attrs[4].u0 == 2 && attrs[2].x < attrs[3].x);
    assert(attrs[4].x < attrs[1].x);
    // Compare direct dispatch with the full wrapper on non-Arabic lines in a translated archive.
    const u16 english[] = {'P','l','a','y',' ',0xe001,10,'1','2',0};
    const u16 colour[] = {14,0,3,2,0x628,'C','a','f',0xe9,15,0,3,' ',0x65e5,0x672c,0xe002,0};
    auto unchanged = [&](const auto& sample) {
        constexpr int len = sizeof sample / sizeof(u16) - 1;
        u16 copy[len], output[len];
        memcpy(copy, sample, sizeof copy);
        shape_string(sample, len, output, g_opt);
        assert(!memcmp(output, copy, sizeof copy));
        CharAttr expected[32];
        reference_writer = true;
        draw(sample, len, 0x10ba930);
        int count = buf.count;
        memcpy(expected, attrs, count * sizeof *attrs);
        reference_writer = false;
        for (unsigned site : {0x9a0d4cu, 0x10ba930u}) {
            memset(attrs, 0, sizeof attrs);
            int before = passes;
            draw(sample, len, site);
            assert(passes == before + 1 && buf.count == count);
            assert(!memcmp(attrs, expected, count * sizeof *attrs));
            assert(!memcmp(sample, copy, sizeof copy));
        }
    };
    unchanged(english);
    unchanged(colour);
    // NPC balloons (PaBalloonMessage_00, left-anchored 336 x 33) keep the engine's origin: no wrap, no move, still
    // shaped and right to left. tb printed prose above, so the balloon reuses a sticky TextBox.
    assert(is_sticky(&tb));
    tb.width = 336;
    tb.height = 33;
    const u16 label[] = {0x628, 0x628, 0};
    draw(label, 2, 0x10ba930);
    assert(buf.count == 2 && attrs[0].x == 10 && attrs[1].x == 0 && attrs[0].color0 == joined[0]);
    u16 sentence[40] = {};
    for (int i = 0; i < 39; ++i) sentence[i] = i % 3 == 2 ? ' ' : 0x628;
    sentence[38] = '!';
    memset(g_sticky, 0, sizeof g_sticky);
    draw(sentence, 39, 0x9a0d4c);
    assert(buf.count == 39 && attrs[38].y == 0 && attrs[0].x == 380 && attrs[38].x == 0 && !is_sticky(&tb));
    tb.width = 60;
    tb.height = 50;
    draw(label, 2, 0x10ba930);
    assert(attrs[0].x == 10);   // the balloon left no sticky mark behind
    draw(prose, 9, 0x10ba930);
    assert(buf.count == 8 && attrs[0].x == 50 && attrs[5].y == 12);   // dialogue still wraps and aligns right
    constexpr int n = 100000;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) draw(prose, 9, 0x10ba930);
    auto elapsed = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start);
    printf("Arabic host checks passed, %.1f ns per synthetic wrapped draw, %zu bytes of layout scratch\n",
           elapsed.count() / n, sizeof(layout));
}
