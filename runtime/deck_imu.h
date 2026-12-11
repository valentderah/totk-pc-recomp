// The Steam Deck's own motion sensors, read from its controller's HID node (deck_gyro, Linux). No SDL, no threads and
// no blocking reads; looking for the node reads sysfs, so deck_imu_poll belongs to the gamepad thread, outside input.c's
// lock. Adapted from Savage Wind Recomp (MIT); the copyright lines are in deck_imu.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DECK_IMU_PERIOD_NS 4000000ull   // one state report every 4 ms (250 Hz)
#define DECK_IMU_BATCH 64               // the reports the kernel queues for one reader

typedef struct {
    double acc[3], gyro[3];   // G as gravity reads, rad/s, in the axes motion_feed takes
} DeckImuSample;

typedef struct {
    int fd;              // -1 closed
    bool failed;         // "no node" is logged
    bool have_num;       // num holds the last sample's packet number
    uint32_t num;
    uint64_t received;   // time of the last sample; of the opening before the first one
    uint64_t retry;      // the next look for the node
    uint64_t next_wake;  // the next request for motion data may go out
    unsigned gaps;       // pauses logged since the node was opened
} DeckImu;

// 1 on the systems deck_imu_poll can read on.
int deck_imu_supported(void);
// One state report to a sample and its packet number. False for another report, and for one without motion (the
// sensors are off: not even gravity).
bool deck_imu_decode(const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num);
void deck_imu_close(DeckImu *d);
// Opens the node when needed, reads up to max queued reports and returns how many samples went to out, oldest first.
int deck_imu_poll(DeckImu *d, uint64_t now, DeckImuSample *out, int max);
