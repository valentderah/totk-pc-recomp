// Linux, SDL 3 virtual controllers, no game or physical input needed.
// Build from the repository root on Linux with the SDL 3 development package and VMA header:
/*
mkdir -p build
clang -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Iruntime -Itoolchain/vma \
    tests/motion_enable_check.c $(pkg-config --cflags --libs sdl3) -lm -o build/motion-enable
build/motion-enable
*/
#include "input.c"
#include <assert.h>

static uint64_t now;
static int attempts, failures, restarts, selections, logs;
uint64_t plat_now_ns(void) { return now; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) { (void)fmt; logs++; }
MotionFusion *motion_global(void) { return NULL; }
void motion_bias_reset(MotionFusion *m) { (void)m; selections++; }
void motion_bias_load(MotionFusion *m) { (void)m; }
void motion_restart(MotionFusion *m) { (void)m; restarts++; }
const char *cfg_get(const char *name) { (void)name; return NULL; }

static bool SDLCALL enable(void *data, bool on) {
    (void)data;
    if (!on) return true;
    attempts++;
    return attempts > failures || SDL_SetError("simulated sensor startup failure");
}

static SDL_Gamepad *attach(int sensors) {
    static const SDL_VirtualJoystickSensorDesc desc[] = {{SDL_SENSOR_GYRO, 250}, {SDL_SENSOR_ACCEL, 250}};
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nsensors = sensors ? 2 : 0;
    d.sensors = desc;
    d.SetSensorsEnabled = enable;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    assert(id);
    SDL_Gamepad *g = SDL_OpenGamepad(id);
    assert(g);
    return g;
}

int main(void) {
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    SDL_Gamepad *a = attach(1);
    failures = 1;
    assert(!sensors_ready(a) && attempts == 1);
    for (int i = 1; i < 250; i++) {
        now += 4000000;
        assert(!sensors_ready(a) && attempts == 1);
    }
    now += 4000000;
    assert(sensors_ready(a));
    assert(attempts == 2 && restarts == 1 && selections == 1);
    assert(SDL_GamepadSensorEnabled(a, SDL_SENSOR_GYRO) && SDL_GamepadSensorEnabled(a, SDL_SENSOR_ACCEL));
    const float sample[] = {0.25f, 0.5f, -1.0f};
    float got[3];
    assert(SDL_SendJoystickVirtualSensorData(SDL_GetGamepadJoystick(a), SDL_SENSOR_GYRO, now, sample, 3));
    SDL_UpdateGamepads();
    assert(SDL_GetGamepadSensorData(a, SDL_SENSOR_GYRO, got, 3));
    assert(!memcmp(sample, got, sizeof got));
    now += 10000000000ull;
    assert(sensors_ready(a) && attempts == 2 && restarts == 1);
    // A persistent failure is retried once per second and logged only on the first attempt.
    SDL_Gamepad *b = attach(1);
    failures = 100;
    logs = 0;
    assert(!sensors_ready(b));
    for (int i = 0; i < 750; i++) {
        now += 4000000;
        assert(!sensors_ready(b));
    }
    assert(attempts == 6 && logs == 1 && selections == 2 && restarts == 1);

    // A new controller starts immediately, even within the previous controller's retry interval.
    failures = 0;
    SDL_Gamepad *c = attach(1);
    assert(sensors_ready(c) && attempts == 7 && restarts == 2 && selections == 3);
    SDL_Gamepad *plain = attach(0);
    logs = 0;
    assert(!sensors_ready(plain));
    now += 10000000000ull;
    assert(!sensors_ready(plain) && attempts == 7 && selections == 4 && logs == 1);
    SDL_CloseGamepad(plain);
    SDL_CloseGamepad(c);
    SDL_CloseGamepad(b);
    SDL_CloseGamepad(a);
    SDL_Quit();
    puts("motion enable passed");
}
