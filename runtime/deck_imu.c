// Steam Input takes the Steam Deck's controller and hands the game a virtual gamepad. The controller (28de:1205,
// interface 2) still sends its state report, motion included, to every reader of its hidraw node, 250 times a second.
// Steam turns the motion off while its layout binds nothing to the gyro; deck_imu_wake asks for it again.
//
// The Steam Controller (28de:1302 wired, 1303 over Bluetooth, 1304 and 1305 its wireless dongles) does the same under
// Steam Input: its hidraw node carries state reports with motion to every reader (about 133 a second over Bluetooth).
// Steam turns its motion off too while the layout binds nothing to the gyro; deck_imu_sc_wake asks for it again with
// the IMU setting alone. Its other settings (lizard mode among them) stay Steam's.
//
// Finding the node, the report decoding and the reading loop are adapted from SavageWindRecomp's runtime/deck_imu.c
// and deck_imu.h (https://github.com/Revivedx/SavageWindRecomp @ 5b758304eef05882f8d1c6caf5ccecdea72a2a4a, MIT,
// Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors, Copyright (c) 2026 Peiikai), which cross-checked
// the report layout with SDL's HIDAPI Steam Deck driver (zlib) and kmicki/SteamDeckGyroDSU (MIT). The request for
// motion data, the pause log and the Steam Controller are this port's.
#include "deck_imu.h"

#include <string.h>

#include "host.h"
#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/hidraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

static int16_t le16s(const uint8_t *p) { return (int16_t)(p[0] | (uint16_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// The accelerometer and gyroscope (x, y, z, signed 16-bit little-endian: 2 G and 2000 degrees per second at full scale,
// on both controllers) to a sample. SDL hands both controllers' readings on in its axes (x, z, -y) (SDL's HIDAPI Steam
// Deck driver and SDL_hidapi_steam_triton.c, HIDAPI_DriverSteamTriton_HandleState); input_motion_axes turns those into
// acceleration (-x, -y, -z) and rotation (x, y, z). Flat on a table either controller reads +1 G on z, so the result is
// (0, 0, -1), as for any other controller.
static int imu_sample(const uint8_t *acc, const uint8_t *gyro, uint32_t stamp, DeckImuSample *out, uint32_t *num) {
    double a[3], w[3];
    for (int i = 0; i < 3; i++) a[i] = le16s(acc + 2 * i) / 16384.0, w[i] = le16s(gyro + 2 * i);
    if (a[0] * a[0] + a[1] * a[1] + a[2] * a[2] < 0.01) return DECK_IMU_NO_MOTION;
    const double rad = 2000.0 / 32768 * 3.14159265358979323846 / 180;
    for (int i = 0; i < 3; i++) out->acc[i] = -a[i], out->gyro[i] = w[i] * rad;
    *num = stamp;
    return DECK_IMU_SAMPLE;
}

int deck_imu_decode_kind(int kind, const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num) {
    if (kind == DECK_IMU_DECK) {
        // Header: report 1, type 9 (the Deck's state), 64 bytes. Then the packet number, buttons and pads; the
        // accelerometer at 24 and the gyroscope at 30.
        if (n < 36 || p[0] != 1 || p[2] != 9 || p[3] != 64) return DECK_IMU_OTHER;
        return imu_sample(p + 24, p + 30, le32(p + 4), out, num);
    }
    if (kind == DECK_IMU_STEAM_CONTROLLER) {
        // The state reports, 46 bytes with the report id (SDL's controller_structs.h, TritonMTUNoQuat_t and
        // TritonMTUNoQuat32TS_t): 0x42 (USB) and 0x45 (Bluetooth LE) have the packet number, buttons, triggers,
        // sticks and pads, then the sensors' timestamp (32 bits, microseconds) at 30; 0x47 adds a pad timestamp and
        // shortens the sensors' one to 16 bits (32 microseconds a unit) at 32. All three have the accelerometer at 34
        // and the gyroscope at 40. The battery report (0x43) and the others give no sample.
        if (n < 46) return DECK_IMU_OTHER;
        uint32_t stamp;
        if (p[0] == 0x42 || p[0] == 0x45) stamp = le32(p + 30);
        else if (p[0] == 0x47) stamp = (uint32_t)(p[32] | p[33] << 8);
        else return DECK_IMU_OTHER;
        return imu_sample(p + 34, p + 40, stamp, out, num);
    }
    return DECK_IMU_OTHER;
}

bool deck_imu_decode(const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num) {
    return deck_imu_decode_kind(DECK_IMU_DECK, p, n, out, num) == DECK_IMU_SAMPLE;
}

// SDL's SDL_hidapi_steam_triton.c, HIDAPI_DriverSteamTriton_SetSensorsEnabled, and controller_structs.h (packed):
// report id 1, header {type 0x87 ID_SET_SETTINGS_VALUES, length 3}, one setting {48 SETTING_IMU_MODE, 0x0018
// little-endian: SETTING_GYRO_MODE_SEND_RAW_ACCEL 0x08 | SETTING_GYRO_MODE_SEND_RAW_GYRO 0x10}, zeros to 64 bytes. SDL
// also turns lizard mode off in its report; this one carries the IMU setting alone. The Deck's request (deck_imu_wake)
// sets the same setting to the same value.
size_t deck_imu_sc_motion_request(uint8_t buf[DECK_IMU_SC_FEATURE_BYTES]) {
    memset(buf, 0, DECK_IMU_SC_FEATURE_BYTES);
    buf[0] = 1;
    buf[1] = 0x87;
    buf[2] = 3;
    buf[3] = 48;
    buf[4] = 0x18;
    buf[5] = 0x00;
    return DECK_IMU_SC_FEATURE_BYTES;
}

#ifdef __linux__
#define RETRY_NS 4000000000ull   // between two looks for the node; how long the Steam Controller's nodes are tried
#define STALE_NS 200000000ull    // without a sample this long the motion counts as off
#define WAKE_NS 500000000ull     // between two requests
#define GAP_LOGS 8               // pauses logged for one opening of the node
#define SC_WAKE_NS 1000000000ull   // the Steam Controller: between two requests while no sample comes
#define SC_KEEP_NS 3000000000ull   // ... and while samples come

static const char *who(int kind) { return kind == DECK_IMU_STEAM_CONTROLLER ? "Steam Controller" : "Steam Deck"; }

// A uevent line HID_ID=<bus>:000028DE:0000<pid> of the Deck's controller (USB 0003, Bluetooth 0006) or of a virtual
// pad that carries its state report: 1205, 12fe, and 12f0-12ff, where InputPlumber's targets on other handhelds
// (28de:12fa on the MSI Claw A8) are. Whether those send the Deck's report is checked by deck_imu_decode, not here.
static bool deck_hid_id(const char *line) {
    unsigned bus, pid;
    if (sscanf(line, "HID_ID=%4x:000028DE:%8x", &bus, &pid) != 2) return false;
    if (bus != 0x0003 && bus != 0x0006) return false;
    return pid == 0x1205 || pid == 0x12fe || (pid >= 0x12f0 && pid <= 0x12ff);
}

// A uevent line of the Steam Controller: 1302 (USB cable), 1303 (Bluetooth LE: the bus is 0005), 1304 and 1305 (its
// wireless dongles, USB). No id the Deck's controller uses.
static bool sc_hid_id(const char *line) {
    unsigned bus, pid;
    if (sscanf(line, "HID_ID=%4x:000028DE:%8x", &bus, &pid) != 2) return false;
    if (bus != 0x0003 && bus != 0x0005) return false;
    return pid >= 0x1302 && pid <= 0x1305;
}

int deck_imu_supported(void) { return 1; }

// Closes the nodes in probe but keep (the one chosen, or -1).
static void close_probes(DeckImu *d, int keep) {
    for (int i = 0; i < d->nprobe; i++)
        if (d->probe[i] != keep) close(d->probe[i]);
    d->nprobe = 0;
}

void deck_imu_close(DeckImu *d) {
    if (d->fd >= 0) close(d->fd);
    d->fd = -1;
    d->have_num = false;
    close_probes(d, -1);
}

// Whether the uevent of hidraw node `node` has an HID_ID line that match takes.
static bool node_matches(const char *node, bool (*match)(const char *)) {
    char path[512], line[256];
    snprintf(path, sizeof path, "/sys/class/hidraw/%s/device/uevent", node);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool hit = false;
    while (fgets(line, sizeof line, f)) hit |= match(line);
    fclose(f);
    return hit;
}

// The hidraw node of the controller's interface 2 (the one with the state reports), or -1. Also a virtual Deck
// controller (InputPlumber's deck-uhid target on other handhelds under Steam Input: 28de:12fe or 28de:1205 made
// through uhid, so no USB interface): the same state reports (deck_imu_decode checks them).
static int open_deck(char *name, size_t size) {
    DIR *dir = opendir("/sys/class/hidraw");
    if (!dir) return -1;
    int fd = -1;
    for (struct dirent *e; fd < 0 && (e = readdir(dir));) {
        if (strncmp(e->d_name, "hidraw", 6)) continue;
        char path[512], link[PATH_MAX];
        bool deck = node_matches(e->d_name, deck_hid_id);
        snprintf(path, sizeof path, "/sys/class/hidraw/%s/device", e->d_name);
        if (!deck || !realpath(path, link)) continue;   // the link itself is relative: "../../../0003:28DE:1205.0005"
        char *dev = strrchr(link, '/');                 // ".../3-3:1.2/0003:28DE:1205.0005": the interface before it
        bool uhid = strstr(link, "/uhid/") != NULL;     // ".../virtual/misc/uhid/0003:28DE:12FE.0007"
        if (!uhid && (!dev || dev - link < 4 || memcmp(dev - 4, ":1.2", 4))) continue;
        snprintf(path, sizeof path, "/dev/%s", e->d_name);
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) snprintf(name, size, "%s", path);
        else if (errno != ENOENT) rt_log("input: Steam Deck: cannot open %s: %s", path, strerror(errno));
    }
    closedir(dir);
    return fd;
}

// Opens every hidraw node with the Steam Controller's ids, read-only, into d->probe; returns how many. No interface
// is required: over Bluetooth there is one node, a cable or a dongle has several (a dongle one per controller slot),
// and the one with the state reports is the first that delivers one (probe_nodes).
static int open_steam_controller(DeckImu *d) {
    DIR *dir = opendir("/sys/class/hidraw");
    if (!dir) return 0;
    d->nprobe = 0;
    for (struct dirent *e; d->nprobe < DECK_IMU_PROBES && (e = readdir(dir));) {
        int node;
        if (sscanf(e->d_name, "hidraw%d", &node) != 1 || !node_matches(e->d_name, sc_hid_id)) continue;
        char path[64];
        snprintf(path, sizeof path, "/dev/hidraw%d", node);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            if (errno != ENOENT) rt_log("input: Steam Controller: cannot open %s: %s", path, strerror(errno));
            continue;
        }
        d->probe[d->nprobe] = fd;
        d->probe_node[d->nprobe++] = node;
    }
    closedir(dir);
    return d->nprobe;
}

// Reads the nodes in probe; the first that delivers a state report (with motion or not) becomes d->fd and the others
// are closed. True when one was chosen.
static bool probe_nodes(DeckImu *d, char *name, size_t size) {
    for (int i = 0; i < d->nprobe; i++) {
        for (int k = 0; k < DECK_IMU_BATCH; k++) {
            uint8_t p[64];
            ssize_t n = read(d->probe[i], p, sizeof p);
            if (n <= 0) break;   // nothing queued, or the node failed: it goes with the others when the probe ends
            DeckImuSample s;
            uint32_t num;
            if (deck_imu_decode_kind(DECK_IMU_STEAM_CONTROLLER, p, (size_t)n, &s, &num) == DECK_IMU_OTHER) continue;
            d->fd = d->probe[i];
            snprintf(name, size, "/dev/hidraw%d", d->probe_node[i]);
            close_probes(d, d->fd);
            return true;
        }
    }
    return false;
}

// Feature report 0x87 (set settings), 3 bytes: setting 48 (IMU mode) = 0x18, raw accelerometer and raw gyroscope (SDL's
// HIDAPI Steam drivers, zlib). The Deck only.
static void deck_imu_wake(int fd) {
    unsigned char buf[65] = {0, 0x87, 3, 48, 0x18, 0x00};
    ioctl(fd, HIDIOCSFEATURE(sizeof buf), buf);
}

// The Steam Controller's request (deck_imu_sc_motion_request) through the read-only node, the same ioctl as the
// Deck's. Logs the first request of an opening and the first failure.
static void deck_imu_sc_wake(DeckImu *d, uint64_t now) {
    uint8_t buf[DECK_IMU_SC_FEATURE_BYTES];
    size_t n = deck_imu_sc_motion_request(buf);
    d->last_wake = now;
    if (ioctl(d->fd, HIDIOCSFEATURE(n), buf) < 0) {
        if (!d->wake_failed) rt_log("input: Steam Controller: asking it for motion failed (%s)", strerror(errno));
        d->wake_failed = true;
    } else if (!d->wake_logged) {
        rt_log("input: Steam Controller: asked it for motion data (its IMU setting only)");
        d->wake_logged = true;
    }
}

int deck_imu_poll(DeckImu *d, int kind, uint64_t now, DeckImuSample *out, int max) {
    if (kind != d->kind) {   // another controller in use: its own node, looked for now
        deck_imu_close(d);
        d->kind = kind;
        d->failed = d->probe_logged = false;
        d->retry = 0;
    }
    const char *w = who(kind);
    char name[64];
    bool opened = false;
    if (d->fd < 0 && !d->nprobe) {
        if (d->retry && now < d->retry) return 0;
        d->retry = now + RETRY_NS;
        if (kind == DECK_IMU_DECK) d->fd = open_deck(name, sizeof name);
        else if (open_steam_controller(d)) d->probe_until = now + RETRY_NS;
        if (d->fd < 0 && !d->nprobe) {
            if (!d->failed) rt_log("input: %s: no controller HID node to read its gyroscope from", w);
            d->failed = true;
            return 0;
        }
        opened = d->fd >= 0;
    }
    if (d->fd < 0) {   // the Steam Controller's nodes are being tried
        if (!probe_nodes(d, name, sizeof name)) {
            if (now >= d->probe_until) {
                if (!d->probe_logged)
                    rt_log("input: Steam Controller: no state report on its %d HID node(s); looking again every 4 s",
                           d->nprobe);
                d->probe_logged = true;
                close_probes(d, -1);
            }
            return 0;
        }
        opened = true;
    }
    if (opened) {
        rt_log("input: %s: reading the gyroscope and accelerometer from %s", w, name);
        d->failed = d->have_num = d->quiet_logged = d->wake_logged = d->wake_failed = false;
        d->last_wake = 0;
        d->received = now;
        d->next_wake = 0;
        d->gaps = 0;
    }
    if (kind == DECK_IMU_DECK && now >= d->next_wake && (!d->next_wake || now - d->received >= STALE_NS)) {
        d->next_wake = now + WAKE_NS;
        deck_imu_wake(d->fd);
    }
    // The Steam Controller: when the node opens, after STALE_NS without a sample at most once a SC_WAKE_NS, and every
    // SC_KEEP_NS while samples flow (Steam can turn the motion off again at any time; SDL's Steam Controller driver
    // renews the setting every 3 s for the same reason)
    if (kind == DECK_IMU_STEAM_CONTROLLER &&
        (opened || now - d->last_wake >= (now - d->received >= STALE_NS ? SC_WAKE_NS : SC_KEEP_NS)))
        deck_imu_sc_wake(d, now);
    int count = 0, still = 0;
    for (int i = 0; i < max; i++) {
        uint8_t p[64];
        ssize_t n = read(d->fd, p, sizeof p);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
            rt_log("input: %s: reading the controller failed (%s)", w, n ? strerror(errno) : "end of file");
            deck_imu_close(d);
            break;
        }
        uint32_t num;
        int r = deck_imu_decode_kind(kind, p, (size_t)n, &out[count], &num);
        still |= r == DECK_IMU_NO_MOTION;
        if (r != DECK_IMU_SAMPLE) continue;
        if (d->have_num && num == d->num) continue;
        if (now - d->received >= STALE_NS && d->gaps < GAP_LOGS) {
            d->gaps++;
            rt_log("input: %s: motion data %s after %.0f ms%s", w, d->have_num ? "is back" : "arrived",
                   (double)(now - d->received) / 1e6, d->gaps == GAP_LOGS ? " (further pauses are not logged)" : "");
        }
        d->num = num;
        d->have_num = true;
        d->received = now;
        count++;
    }
    // The Steam Controller: a pause is logged once for this opening; the requests above go on
    if (kind == DECK_IMU_STEAM_CONTROLLER && !count && d->fd >= 0 && !d->quiet_logged &&
        now - d->received >= STALE_NS) {
        d->quiet_logged = true;
        rt_log("input: Steam Controller: %s; asking it for motion again at most once a second",
               still ? "its reports carry no motion data (all zero)" : "no motion data for 200 ms");
    }
    return count;
}
#else
int deck_imu_supported(void) { return 0; }
void deck_imu_close(DeckImu *d) { d->fd = -1; }
int deck_imu_poll(DeckImu *d, int kind, uint64_t now, DeckImuSample *out, int max) {
    (void)d, (void)kind, (void)now, (void)out, (void)max;
    return 0;
}
#endif
