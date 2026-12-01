// Steam Input takes the Steam Deck's controller and hands the game a virtual gamepad. The controller (28de:1205,
// interface 2) still sends its state report, motion included, to every reader of its hidraw node, 250 times a second.
// Steam turns the motion off while its layout binds nothing to the gyro; deck_imu_wake asks for it again.
//
// Finding the node, the report decoding and the reading loop are adapted from SavageWindRecomp's runtime/deck_imu.c
// and deck_imu.h (https://github.com/Revivedx/SavageWindRecomp @ 5b758304eef05882f8d1c6caf5ccecdea72a2a4a, MIT,
// Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors, Copyright (c) 2026 Peiikai), which cross-checked
// the report layout with SDL's HIDAPI Steam Deck driver (zlib) and kmicki/SteamDeckGyroDSU (MIT). The request for
// motion data and the pause log are this port's.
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

bool deck_imu_decode(const uint8_t *p, size_t n, DeckImuSample *out, uint32_t *num) {
    // Header: report 1, type 9 (the Deck's state), 64 bytes. Then the packet number, buttons and pads; the
    // accelerometer at 24 and the gyroscope at 30 (x, y, z, signed 16-bit: 2 G and 2000 degrees per second at full
    // scale).
    if (n < 36 || p[0] != 1 || p[2] != 9 || p[3] != 64) return false;
    double a[3], w[3];
    for (int i = 0; i < 3; i++) a[i] = le16s(p + 24 + 2 * i) / 16384.0, w[i] = le16s(p + 30 + 2 * i);
    if (a[0] * a[0] + a[1] * a[1] + a[2] * a[2] < 0.01) return false;   // no motion in the report
    // SDL's axes are (x, z, -y); input_motion_axes turns those into acceleration (-x, -y, -z) and rotation (x, y, z).
    // Flat on a table the Deck reads +1 G on z, so the result is (0, 0, -1), as for any other controller.
    const double rad = 2000.0 / 32768 * 3.14159265358979323846 / 180;
    for (int i = 0; i < 3; i++) out->acc[i] = -a[i], out->gyro[i] = w[i] * rad;
    *num = le32(p + 4);
    return true;
}

#ifdef __linux__
#define RETRY_NS 4000000000ull   // between two looks for the node
#define STALE_NS 200000000ull    // without a sample this long the motion counts as off
#define WAKE_NS 500000000ull     // between two requests
#define GAP_LOGS 8               // pauses logged for one opening of the node

int deck_imu_supported(void) { return 1; }

void deck_imu_close(DeckImu *d) {
    if (d->fd >= 0) close(d->fd);
    d->fd = -1;
    d->have_num = false;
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
        char path[512], link[PATH_MAX], line[256];
        snprintf(path, sizeof path, "/sys/class/hidraw/%s/device/uevent", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        bool deck = false;
        while (fgets(line, sizeof line, f))
            deck |= !strncmp(line, "HID_ID=0003:000028DE:00001205", 29) ||
                    !strncmp(line, "HID_ID=0003:000028DE:000012FE", 29) ||
                    !strncmp(line, "HID_ID=0006:000028DE:00001205", 29) ||
                    !strncmp(line, "HID_ID=0006:000028DE:000012FE", 29);
        fclose(f);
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

// Feature report 0x87 (set settings), 3 bytes: setting 48 (IMU mode) = 0x18, raw accelerometer and raw gyroscope (SDL's
// HIDAPI Steam drivers, zlib).
static void deck_imu_wake(int fd) {
    unsigned char buf[65] = {0, 0x87, 3, 48, 0x18, 0x00};
    ioctl(fd, HIDIOCSFEATURE(sizeof buf), buf);
}

int deck_imu_poll(DeckImu *d, uint64_t now, DeckImuSample *out, int max) {
    if (d->fd < 0) {
        if (d->retry && now < d->retry) return 0;
        d->retry = now + RETRY_NS;
        char name[64];
        d->fd = open_deck(name, sizeof name);
        if (d->fd < 0) {
            if (!d->failed) rt_log("input: Steam Deck: no controller HID node to read its gyroscope from");
            d->failed = true;
            return 0;
        }
        rt_log("input: Steam Deck: reading the gyroscope and accelerometer from %s", name);
        d->failed = d->have_num = false;
        d->received = now;
        d->next_wake = 0;
        d->gaps = 0;
    }
    if (now >= d->next_wake && (!d->next_wake || now - d->received >= STALE_NS)) {
        d->next_wake = now + WAKE_NS;
        deck_imu_wake(d->fd);
    }
    int count = 0;
    for (int i = 0; i < max; i++) {
        uint8_t p[64];
        ssize_t n = read(d->fd, p, sizeof p);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
            rt_log("input: Steam Deck: reading the controller failed (%s)", n ? strerror(errno) : "end of file");
            deck_imu_close(d);
            break;
        }
        uint32_t num;
        if (!deck_imu_decode(p, (size_t)n, &out[count], &num)) continue;
        if (d->have_num && num == d->num) continue;
        if (now - d->received >= STALE_NS && d->gaps < GAP_LOGS) {
            d->gaps++;
            rt_log("input: Steam Deck: motion data %s after %.0f ms%s", d->have_num ? "is back" : "arrived",
                   (double)(now - d->received) / 1e6, d->gaps == GAP_LOGS ? " (further pauses are not logged)" : "");
        }
        d->num = num;
        d->have_num = true;
        d->received = now;
        count++;
    }
    return count;
}
#else
int deck_imu_supported(void) { return 0; }
void deck_imu_close(DeckImu *d) { d->fd = -1; }
int deck_imu_poll(DeckImu *d, uint64_t now, DeckImuSample *out, int max) {
    (void)d, (void)now, (void)out, (void)max;
    return 0;
}
#endif
