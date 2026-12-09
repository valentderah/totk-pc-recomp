// On the first enabled run the port reads SaveLoadIcon's dot positions and scale curves from the player's UI layout.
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

static float loading_dot_scale(const LoadingDot &dot, float frame) {
    // Hermite interpolation of the native (frame, value, slope) keys.
    const float *a = dot.keys + (frame < dot.keys[3] ? 0 : 3), *b = a + 3;
    float span = b[0] - a[0], t = (frame - a[0]) / span, t2 = t*t, t3 = t2*t;
    float value = (2*t3 - 3*t2 + 1)*a[1] + (t3 - 2*t2 + t)*span*a[2] +
                  (-2*t3 + 3*t2)*b[1] + (t3 - t2)*span*b[2];
    return fminf(4.f, fmaxf(0.f, value));
}

static std::atomic<const LoadingSymbol *> ready_symbol{nullptr};

extern "C" void menu_prepare_loading_symbol(const void *data, unsigned size) {
    static LoadingSymbol symbol;
    if (size != sizeof symbol) return;
    memcpy(&symbol, data, size);
    ready_symbol.store(&symbol, std::memory_order_release);
}

static bool draw_loading_symbol(ImDrawList *draw, ImVec2 size, uint64_t now) {
    const LoadingSymbol *symbol = ready_symbol.load(std::memory_order_acquire);
    if (!symbol) return false;
    draw->AddRectFilled(ImVec2(0,0), size, IM_COL32(0,0,0,255));
    float scale = fminf(size.x / 1920.f, size.y / 1080.f);
    float frame = (float)fmod((now / 1e9) * symbol->fps, symbol->period);
    for (const LoadingDot &d : symbol->dots) {
        ImVec2 at(size.x * symbol->x / 1920.f + d.x * scale, size.y * symbol->y / 1080.f - d.y * scale);
        draw->AddCircleFilled(at, d.radius * loading_dot_scale(d, frame) * scale, symbol->color, 16);
    }
    return true;
}
