// Exercise the real SDL mapping and gamepad thread's sample with virtual pads, without a game or window.
// clang -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Iruntime -I<deps>/include/vma \
//     tests/pad_follow_check.c $(pkg-config --cflags --libs sdl3) -lm -o /tmp/pad-follow
#include "input.c"
#include <assert.h>

static uint64_t now;
uint64_t plat_now_ns(void) { return now; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) { (void)fmt; }
MotionFusion *motion_global(void) { return NULL; }
void motion_bias_reset(MotionFusion *m) { (void)m; }

static SDL_Joystick *attach(const char *name, uint16_t product) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.name = name;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.vendor_id = 0x1234;
    d.product_id = product;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    assert(id);
    SDL_Joystick *joy = SDL_OpenJoystick(id);
    assert(joy);
    return joy;
}

static PadState sample(SDL_Joystick *expected) {
    PadState s = {0};
    assert(pad_sample(&s));
    assert(SDL_GetGamepadID(pad) == SDL_GetJoystickID(expected));
    return s;
}

int main(int argc, char **argv) {
    assert(argc == 1 || (argc == 2 && !strcmp(argv[1], "--late")));
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    int n = 0;
    SDL_free(SDL_GetGamepads(&n));
    if (n) { puts("Skip with physical controllers connected"); SDL_Quit(); return 0; }
    static uint16_t hidden[][2] = {{0x1234, 3}};
    steam_hidden = hidden;
    steam_hidden_n = 1;
    SDL_Joystick *a = attach("receiver", 1), *b = attach("external", 2), *raw = attach("hidden", 3);
    assert(steam_hidden_id(SDL_GetJoystickID(raw)));
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, true));
    sample(a);   // already held when connected
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, false));
    sample(a);
    assert(SDL_SetJoystickVirtualButton(raw, SDL_GAMEPAD_BUTTON_SOUTH, true));
    assert(SDL_SetJoystickVirtualAxis(b, SDL_GAMEPAD_AXIS_LEFTX, 4000));
    sample(a);
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, true));
    assert(sample(b).pd[PAD_SOUTH]);
    // A second pad cannot interrupt an active press. Release both, then switch back.
    assert(SDL_SetJoystickVirtualAxis(a, SDL_GAMEPAD_AXIS_RIGHTX, 28000));
    sample(b);
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, false));
    sample(b);
    assert(SDL_SetJoystickVirtualAxis(a, SDL_GAMEPAD_AXIS_RIGHTX, 0));
    sample(b);
    assert(SDL_SetJoystickVirtualAxis(a, SDL_GAMEPAD_AXIS_RIGHTX, 28000));
    assert(sample(a).axis[SDL_GAMEPAD_AXIS_RIGHTX] == 28000);
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, true));
    sample(a);   // b is already held when a disconnects
    assert(SDL_DetachVirtualJoystick(SDL_GetJoystickID(a)));
    // Exercise the next poll and, with --late, a disconnect when discovery is already due.
    now += argc == 2 ? 1100000000ull : 2000000ull;
    assert(sample(b).pd[PAD_SOUTH]);
    assert(n_other_pads == 0);
    assert(SDL_SetJoystickVirtualButton(b, SDL_GAMEPAD_BUTTON_SOUTH, false));
    SDL_Joystick *c = attach("new controller", 4);
    now += 2000000000ull;
    sample(b);
    assert(SDL_SetJoystickVirtualAxis(c, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767));
    assert(sample(c).pd[PAD_ZR]);
    assert(SDL_DetachVirtualJoystick(SDL_GetJoystickID(b)));
    now += 2000000000ull;
    sample(c);
    assert(n_other_pads == 0);
    SDL_Quit();
    puts("gamepad follow passed");
}
