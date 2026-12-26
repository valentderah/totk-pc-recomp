#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "platform/platform.h"

// Most motion packets one dsu_process_incoming_packets call hands back; when more arrive, the oldest are dropped.
#define DSU_MAX_SAMPLES 16

typedef struct {
    uint64_t timestamp;   // microseconds, as the server sends it
    double acc[3];
    double gyro[3];
} DsuSample;

typedef struct {
    int slot;
    uint32_t server_id;
    uint8_t mac[6];
    uint64_t last_timestamp;
    uint64_t last_received_ns;
    double acc[3];
    double gyro[3];
    // Every new packet accepted by the last dsu_process_incoming_packets call, oldest first. A server may send
    // several packets at the same instant, so feeding only acc/gyro above would skip samples.
    DsuSample samples[DSU_MAX_SAMPLES];
    int sample_count;
} DsuClientState;

int dsu_open(PlatUdpSocket **sock);
void dsu_close(PlatUdpSocket **sock);
// Transform the DSU coordinate system to the one we use for motion fusion.
void dsu_axes(const double a[3], const double g[3], double acc[3], double gyro[3]);
// Request the DSU server to keep sending data back for slot 0.
void dsu_send_request(PlatUdpSocket *sock);
void dsu_process_incoming_packets(PlatUdpSocket *sock, DsuClientState *state);
