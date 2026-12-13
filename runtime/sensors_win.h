// Windows WinRT six-axis sensor fallback for handhelds whose built-in gamepad exposes no SDL motion sensors
// (ASUS ROG Ally RC71L, #1796). Pure helpers are exposed on all platforms for unit tests; the live WinRT reader
// runs only on Windows (runtime/sensors_win.c).
#pragma once
#include <stdint.h>

// Axis conversion from Windows.Devices.Sensors natural landscape frame (accel in G, gyro in deg/s) to SDL's
// gamepad sensor frame (accel in m/s^2, gyro in rad/s: +X right, +Y up, +Z toward player) for the RC71L.
void win_sensors_rc71l_accel(double wx, double wy, double wz, float out[3]);
void win_sensors_rc71l_gyro(double wx, double wy, double wz, float out[3]);
// 1 when a BIOS SystemProductName identifies the original ROG Ally (RC71L).
int win_sensors_product_is_rc71l(const char *product);
// 1 when a gyro sample timestamp is older than the rest-suppression window (250 ms) and must read as zero
// so Windows suppressing identical readings at rest does not cause drift.
int win_sensors_gyro_stale(uint64_t now_ms, uint64_t received_ms);
// 1 when the built-in gamepad vendor/product (045e:028e) has no live SDL sensor rate and should fall back
// to the Windows sensor reader on a matching handheld.
int win_sensors_pad_needs_fallback(uint16_t vendor, uint16_t product, float gyro_rate, float accel_rate);

#ifdef _WIN32
// 1 when this Windows host is an original ROG Ally (RC71L) and the gamepad should use Windows sensors.
int win_sensors_ally_fallback(uint16_t vendor, uint16_t product, float gyro_rate, float accel_rate);
// Read the latest accelerometer (m/s^2) and gyrometer (rad/s) samples in SDL's gamepad frame.
// Only enabled reads start the watcher or keep its subscriptions alive.
// Returns 1 once both sensors have delivered at least one reading, 0 otherwise.
int win_sensors_read(int enabled, float acc[3], float gyro[3]);
#else
static inline int win_sensors_ally_fallback(uint16_t vendor, uint16_t product, float gyro_rate, float accel_rate) {
    (void)vendor;
    (void)product;
    (void)gyro_rate;
    (void)accel_rate;
    return 0;
}
static inline int win_sensors_read(int enabled, float acc[3], float gyro[3]) {
    (void)enabled;
    (void)acc;
    (void)gyro;
    return 0;
}
#endif
