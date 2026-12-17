// Checks runtime/deck_imu.c's report decoder (deck_imu_decode_kind, deck_imu_decode) on fixed reports: a Steam
// Controller lying flat on a table (a state report read over Bluetooth), the same values in the 0x47 layout, a Steam
// Deck state report, and reports that must give no sample; and the Steam Controller's request for motion data. No
// device is opened. Build and run:
// python tests/deck_imu_decode_check.py --cc clang
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "deck_imu.h"

void rt_log(const char *fmt, ...) { (void)fmt; }   // deck_imu.c's Linux reader logs; the decoder does not

static int failures;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            failures++;                                                                                                \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static int near(double a, double b, double tol) { return fabs(a - b) <= tol; }

static size_t from_hex(const char *hex, uint8_t *out) {
    size_t n = 0;
    for (unsigned v; hex[2 * n] && sscanf(hex + 2 * n, "%2x", &v) == 1; n++) out[n] = (uint8_t)v;
    return n;
}

int main(void) {
    const double dps = 3.14159265358979323846 / 180;   // one degree per second in rad/s
    DeckImuSample s;
    uint32_t num;

    // A Steam Controller lying flat, report 0x45 (Bluetooth LE), 46 bytes. Raw accelerometer (334, -2907, 16352): with
    // 16384 a G that is (0.0204, -0.1774, 0.9980) G, +1 G on z; raw gyroscope (-2, 6, 9): (-0.122, 0.366, 0.549)
    // degrees per second (0.671 in all), at rest. The sample is in input_motion_axes' axes: acceleration negated, so
    // gravity reads (0, 0, -1) as on any other controller, rotation as read.
    uint8_t sc[64];
    size_t n = from_hex("459d00000000000000005502d0005301eb01000000000000000000000000002f35254e01a5f4e03ffeff06000900",
                        sc);
    CHECK(n == 46, "sample report is %zu bytes", n);
    int r = deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, sc, n, &s, &num);
    CHECK(r == DECK_IMU_SAMPLE, "0x45 report: %d", r);
    CHECK(num == 0x25352f00, "0x45 timestamp %#x", num);
    CHECK(near(s.acc[0], -334 / 16384.0, 1e-9) && near(s.acc[1], 2907 / 16384.0, 1e-9) &&
              near(s.acc[2], -16352 / 16384.0, 1e-9),
          "0x45 acc %.4f %.4f %.4f", s.acc[0], s.acc[1], s.acc[2]);
    CHECK(near(-s.acc[0], 0.0204, 1e-4) && near(-s.acc[1], -0.1774, 1e-4) && near(-s.acc[2], 0.998, 1e-3),
          "0x45 acc before mapping %.4f %.4f %.4f", -s.acc[0], -s.acc[1], -s.acc[2]);
    double g = sqrt(s.acc[0] * s.acc[0] + s.acc[1] * s.acc[1] + s.acc[2] * s.acc[2]);
    CHECK(near(g, 1.0, 0.02), "0x45 |acc| %.4f G, flat on a table", g);
    CHECK(near(s.gyro[0] / dps, -0.1221, 1e-3) && near(s.gyro[1] / dps, 0.3662, 1e-3) &&
              near(s.gyro[2] / dps, 0.5493, 1e-3),
          "0x45 gyro %.4f %.4f %.4f deg/s", s.gyro[0] / dps, s.gyro[1] / dps, s.gyro[2] / dps);
    double w = sqrt(s.gyro[0] * s.gyro[0] + s.gyro[1] * s.gyro[1] + s.gyro[2] * s.gyro[2]) / dps;
    CHECK(w < 1, "0x45 at rest turns at %.3f deg/s", w);
    printf("Steam Controller 0x45: acc %.4f %.4f %.4f G, gyro %.4f %.4f %.4f deg/s, timestamp %#x\n", s.acc[0],
           s.acc[1], s.acc[2], s.gyro[0] / dps, s.gyro[1] / dps, s.gyro[2] / dps, num);

    // The same in report 0x42 (USB): the same layout
    sc[0] = 0x42;
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, sc, n, &s, &num) == DECK_IMU_SAMPLE && num == 0x25352f00 &&
              near(s.acc[2], -16352 / 16384.0, 1e-9),
          "0x42 report");
    // A longer read (a 64-byte report over USB) decodes the same
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, sc, 64, &s, &num) == DECK_IMU_SAMPLE, "64-byte 0x42 report");

    // Report 0x47: a pad timestamp at 18 moves the pads by 2, and the sensors' timestamp is 16 bits at 32; the
    // accelerometer and gyroscope stay at 34 and 40
    uint8_t ts[64];
    memcpy(ts, sc, sizeof ts);
    ts[0] = 0x47;
    ts[30] = 0xaa, ts[31] = 0xbb;   // the right pad's pressure in this layout: not the timestamp
    ts[32] = 0x34, ts[33] = 0x12;
    r = deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, ts, 46, &s, &num);
    CHECK(r == DECK_IMU_SAMPLE && num == 0x1234, "0x47 report: %d, timestamp %#x", r, num);
    CHECK(near(s.acc[0], -334 / 16384.0, 1e-9) && near(s.acc[1], 2907 / 16384.0, 1e-9) &&
              near(s.acc[2], -16352 / 16384.0, 1e-9) && near(s.gyro[2] / dps, 0.5493, 1e-3),
          "0x47 acc %.4f %.4f %.4f", s.acc[0], s.acc[1], s.acc[2]);

    // Full-scale turn: raw 16384 on the gyroscope's x is 1000 degrees per second
    ts[40] = 0x00, ts[41] = 0x40;
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, ts, 46, &s, &num) == DECK_IMU_SAMPLE &&
              near(s.gyro[0], 1000 * dps, 1e-9),
          "0x47 turn %.4f rad/s", s.gyro[0]);

    // No sample: a short read, the battery report (0x43, 15 bytes), other report ids, the Deck's decoder on the Steam
    // Controller's report and the other way round
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, sc, 45, &s, &num) == DECK_IMU_OTHER, "45-byte report");
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, sc, 0, &s, &num) == DECK_IMU_OTHER, "empty read");
    uint8_t bat[64] = {0x43, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, bat, 15, &s, &num) == DECK_IMU_OTHER, "battery report");
    const uint8_t others[] = {0x01, 0x09, 0x41, 0x43, 0x44, 0x46, 0x48, 0x79};
    for (size_t i = 0; i < sizeof others; i++) {
        uint8_t o[64];
        memcpy(o, sc, sizeof o);
        o[0] = others[i];
        CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, o, 46, &s, &num) == DECK_IMU_OTHER,
              "report %#x gives a sample", others[i]);
    }
    CHECK(deck_imu_decode_kind(DECK_IMU_DECK, sc, 64, &s, &num) == DECK_IMU_OTHER, "the Deck's decoder takes 0x42");
    CHECK(!deck_imu_decode(sc, 64, &s, &num), "deck_imu_decode takes 0x42");
    CHECK(deck_imu_decode_kind(DECK_IMU_NONE, sc, 46, &s, &num) == DECK_IMU_OTHER, "kind none decodes");

    // A state report with the sensors off (all zero) is the controller's, without motion
    uint8_t off[64];
    memcpy(off, sc, sizeof off);
    off[0] = 0x45;
    memset(off + 30, 0, 16);
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, off, 46, &s, &num) == DECK_IMU_NO_MOTION,
          "0x45 report without motion");

    // The Steam Deck's state report: report 1, type 9, 64 bytes, packet number at 4, accelerometer at 24, gyroscope
    // at 30. Flat on a table with a turn of 1000 degrees per second on x: gravity (0, 0, -1) and that turn.
    uint8_t deck[64] = {1, 0, 9, 64, 0x78, 0x56, 0x34, 0x12};
    deck[28] = 0x00, deck[29] = 0x40;   // accelerometer z = 16384: 1 G
    deck[30] = 0x00, deck[31] = 0x40;   // gyroscope x = 16384: 1000 degrees per second
    r = deck_imu_decode_kind(DECK_IMU_DECK, deck, sizeof deck, &s, &num);
    CHECK(r == DECK_IMU_SAMPLE && num == 0x12345678 && s.acc[0] == 0 && s.acc[1] == 0 && s.acc[2] == -1 &&
              near(s.gyro[0], 17.453293, 1e-5) && s.gyro[1] == 0 && s.gyro[2] == 0,
          "Deck report: %d, packet %#x, acc %.3f %.3f %.3f, gyro %.3f %.3f %.3f", r, num, s.acc[0], s.acc[1], s.acc[2],
          s.gyro[0], s.gyro[1], s.gyro[2]);
    CHECK(deck_imu_decode(deck, sizeof deck, &s, &num), "deck_imu_decode on the Deck's report");
    CHECK(!deck_imu_decode(deck, 35, &s, &num), "a short Deck report gives a sample");
    CHECK(deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, deck, sizeof deck, &s, &num) == DECK_IMU_OTHER,
          "the Steam Controller's decoder takes the Deck's report");
    deck[29] = 0;
    CHECK(deck_imu_decode_kind(DECK_IMU_DECK, deck, sizeof deck, &s, &num) == DECK_IMU_NO_MOTION,
          "a Deck report without motion");
    deck[29] = 0x40, deck[2] = 4;
    CHECK(deck_imu_decode_kind(DECK_IMU_DECK, deck, sizeof deck, &s, &num) == DECK_IMU_OTHER, "another Deck report");

    // The Steam Controller's request for motion data: report id 1, set settings (0x87), 3 bytes, setting 48 (IMU mode)
    // = 0x0018 (raw accelerometer and gyroscope), then 58 zero bytes; no other setting (lizard mode untouched)
    uint8_t req[DECK_IMU_SC_FEATURE_BYTES + 8];
    memset(req, 0xee, sizeof req);
    size_t rn = deck_imu_sc_motion_request(req);
    const uint8_t want[6] = {0x01, 0x87, 0x03, 0x30, 0x18, 0x00};
    int rest_zero = 1;
    for (size_t i = 6; i < 64; i++) rest_zero &= req[i] == 0;
    CHECK(rn == 64 && !memcmp(req, want, sizeof want) && rest_zero && req[64] == 0xee,
          "motion request: %zu bytes, %02x %02x %02x %02x %02x %02x, rest zero %d, past the end %#x", rn, req[0],
          req[1], req[2], req[3], req[4], req[5], rest_zero, req[64]);

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("deck_imu decode: all checks passed\n");
    return 0;
}
