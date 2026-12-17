// The motion sensors of Valve's own controllers, read from the controller's HID node past Steam Input and SDL
// (deck_gyro, Linux): the Steam Deck's controller and the Steam Controller (28de:1302-1305). No SDL, no threads and no
// blocking reads; looking for the node reads sysfs, so deck_imu_poll belongs to the gamepad thread, outside input.c's
// lock. Adapted from Savage Wind Recomp (MIT); the copyright lines are in deck_imu.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DECK_IMU_PERIOD_NS 4000000ull      // the Deck: one state report every 4 ms (250 Hz)
#define DECK_IMU_SC_PERIOD_NS 7500000ull   // the Steam Controller over Bluetooth: about 133 state reports a second
#define DECK_IMU_BATCH 64                  // the reports the kernel queues for one reader
#define DECK_IMU_PROBES 8                  // the Steam Controller's nodes tried at once (a dongle has several)
#define DECK_IMU_SC_FEATURE_BYTES 64       // the Steam Controller's feature report, report id included

// The controller a DeckImu reads. Each kind opens only nodes with its own ids, never the other controller's.
enum { DECK_IMU_NONE = 0, DECK_IMU_DECK = 1, DECK_IMU_STEAM_CONTROLLER = 2 };

// What deck_imu_decode_kind made of a report: one of another kind or too short; the controller's state report without
// motion (the sensors are off: not even gravity); a sample.
enum { DECK_IMU_OTHER = -1, DECK_IMU_NO_MOTION = 0, DECK_IMU_SAMPLE = 1 };

typedef struct {
    double acc[3], gyro[3];   // G as gravity reads, rad/s, in the axes motion_feed takes
} DeckImuSample;

typedef struct {
    int fd;                 // -1 closed
    int kind;               // DECK_IMU_*: the controller whose node is open or looked for
    bool failed;            // "no node" is logged
    bool have_num;          // num holds the last sample's packet number
    bool quiet_logged;      // the Steam Controller: "no motion data" is logged for this opening
    bool probe_logged;      // the Steam Controller: "no state reports on its nodes" is logged
    bool wake_logged;       // the Steam Controller: its first request for motion data this opening is logged
    bool wake_failed;       // ... a failed request is logged
    uint32_t num;
    uint64_t received;      // time of the last sample; of the opening before the first one
    uint64_t retry;         // the next look for the node
    uint64_t next_wake;     // the Deck: the next request for motion data may go out
    uint64_t last_wake;     // the Steam Controller: its last request for motion data
    uint64_t probe_until;   // the Steam Controller: the nodes in probe are given up at this time
    unsigned gaps;          // pauses logged since the node was opened
    int nprobe;             // the Steam Controller: its nodes open and being tried, none chosen yet
    int probe[DECK_IMU_PROBES];
    int probe_node[DECK_IMU_PROBES];   // their hidraw numbers
} DeckImu;

// 1 on the systems deck_imu_poll can read on.
int deck_imu_supported(void);
// One report of kind's controller to a sample and its packet number (the Deck's packet counter, the Steam
// Controller's sensor timestamp: a number seen again is the same sample). A pure function, built on every system.
int deck_imu_decode_kind(int kind, const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num);
// The Steam Deck's state report: deck_imu_decode_kind(DECK_IMU_DECK, ...) == DECK_IMU_SAMPLE.
bool deck_imu_decode(const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num);
// The Steam Controller's request for motion data into buf: the feature report that sets its IMU mode to raw
// accelerometer and gyroscope, and no other setting. Returns its size. A pure function, built on every system.
size_t deck_imu_sc_motion_request(uint8_t buf[DECK_IMU_SC_FEATURE_BYTES]);
void deck_imu_close(DeckImu *d);
// Opens kind's node when needed (closing the other kind's first), reads up to max queued reports and returns how many
// samples went to out, oldest first.
int deck_imu_poll(DeckImu *d, int kind, uint64_t now, DeckImuSample *out, int max);
