// The setup exports SaveLoadIcon's dot positions and scale curves from the player's UI layout.
#pragma once

struct LoadingDot {
    float x, y, radius, keys[9];
};
struct LoadingSymbol {
    char magic[8];
    uint32_t count;
    float period, fps, x, y;
    uint32_t color;
    LoadingDot dots[10];
};
static_assert(sizeof(LoadingSymbol) == 512 && offsetof(LoadingSymbol, dots) == 32);

static LoadingSymbol read_loading_symbol() {
    static const char suffix[] = "quick-loading/loading-symbol.bin";
    char path[PLAT_PATH_MAX];
    if (!plat_exe_path(path, sizeof path - sizeof suffix)) return {};
    char *sep = plat_last_sep(path);
    if (!sep) return {};
    memcpy(sep + 1, suffix, sizeof suffix);
    PlatFile *file = plat_file_open(path);
    if (!file) return {};
    LoadingSymbol s{};
    PlatFileId id;
    bool ok = plat_file_id(file, &id) && id.size == sizeof s &&
              plat_file_pread(file, &s, sizeof s, 0) == sizeof s;
    plat_file_close(file);
    if (!ok || memcmp(s.magic, "LDICON01", 8) || s.count != 10 ||
        !(s.period >= 1 && s.period <= 600 && s.fps >= 1 && s.fps <= 120 &&
          s.x >= 0 && s.x <= 1920 && s.y >= 0 && s.y <= 1080)) return {};
    for (const LoadingDot &d : s.dots) {
        if (!(fabsf(d.x) <= 100 && fabsf(d.y) <= 100 && d.radius > 0 && d.radius <= 32)) return {};
        for (float value : d.keys) if (!(fabsf(value) <= 10000)) return {};
        if (d.keys[0] != 0 || !(d.keys[3] > 0 && d.keys[3] < s.period) || d.keys[6] != s.period) return {};
    }
    return s;
}

static float loading_dot_scale(const LoadingDot &dot, float frame) {
    // Hermite interpolation of the native (frame, value, slope) keys.
    const float *a = dot.keys + (frame < dot.keys[3] ? 0 : 3), *b = a + 3;
    float span = b[0] - a[0], t = (frame - a[0]) / span, t2 = t*t, t3 = t2*t;
    float value = (2*t3 - 3*t2 + 1)*a[1] + (t3 - 2*t2 + t)*span*a[2] +
                  (-2*t3 + 3*t2)*b[1] + (t3 - t2)*span*b[2];
    return fminf(4.f, fmaxf(0.f, value));
}

static std::atomic<const LoadingSymbol *> ready_symbol{nullptr};

extern "C" void menu_prepare_loading_symbol(void) {
    static const LoadingSymbol data = read_loading_symbol();
    ready_symbol.store(&data, std::memory_order_release);
}

static bool draw_loading_symbol(ImDrawList *draw, ImVec2 size, uint64_t now) {
    const LoadingSymbol *symbol = ready_symbol.load(std::memory_order_acquire);
    if (!symbol || !symbol->count) return false;
    float scale = fminf(size.x / 1920.f, size.y / 1080.f);
    float frame = (float)fmod((now / 1e9) * symbol->fps, symbol->period);
    for (const LoadingDot &d : symbol->dots) {
        ImVec2 at(size.x * symbol->x / 1920.f + d.x * scale, size.y * symbol->y / 1080.f - d.y * scale);
        draw->AddCircleFilled(at, d.radius * loading_dot_scale(d, frame) * scale, symbol->color, 16);
    }
    return true;
}
