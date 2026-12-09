// Metre-based, local shallow-water simulation. A field follows an active native water body.
#pragma once
#include <stdint.h>

enum { WATER_N = 49, WATER_CELLS = WATER_N * WATER_N, WATER_PATCHES = 4 };
#define WATER_DX 0.22f
#define WATER_LIMIT 0.10f  // normal small-object range
#define WATER_MAX_HEIGHT 0.34f
typedef struct { float x, y, z; } WaterVec;
typedef struct { float min[3], max[3]; } WaterBox;
typedef struct {
    uint64_t source, body;
    unsigned material;
    WaterVec position;
    float level, wet_volume, total_volume;
    float xx,xz,zz,top;   // collider footprint in world XZ, and highest occupied Y
    float entry_speed;    // pre-immersion downward speed in metres per second
} WaterContact;

typedef struct {
    float base[4];   // world X, world Z, rest level, positive grid spacing in metres
    float height[WATER_CELLS];
    float max_height, padding[2];    // std430 array-of-struct stride
} WaterTile;
typedef struct {
    WaterTile tiles[WATER_PATCHES];
    uint32_t ids[WATER_PATCHES];    // a shifted/recycled tile rejects feedback from an older frame
} WaterMap;

void water_reset(void);
void water_player_frame(int enabled);
void water_boundary(uint64_t source, WaterBox box, int64_t us);
int water_needs_bounds(uint64_t source, int64_t us);
int water_new_collision(uint64_t body,uint64_t source,int64_t us);
void water_impact(uint64_t source,uint64_t body,WaterVec at,float normal_speed,float body_volume,int64_t us);
int water_observe(WaterContact contact, int64_t us);
float water_sample(uint64_t source, WaterVec position, float level, int64_t us);
int water_active(int64_t us);
int water_snapshot(WaterMap *map, int64_t us);
void water_shores(const uint32_t ids[WATER_PATCHES], const int32_t *shore);
