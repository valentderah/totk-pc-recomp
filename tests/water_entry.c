// Run with the host compiler and runtime/water_field.c. No game assets needed.
#include "../runtime/water_field.h"
#include "../runtime/platform/platform.h"
#include <assert.h>
#include <math.h>

void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }

static WaterContact swimmer(void) {
    return (WaterContact){.source=2,.body=3,.material=38,.position={0,-.1f,0},
                          .level=0,.wet_volume=.16f,.total_volume=.28f,.xx=.10f,.zz=.07f,.top=.7f};
}

static float entry(float down, int hz, int repeat) {
    WaterContact c=swimmer();
    c.entry_speed=down;
    water_reset();
    assert(water_observe(c,0)==1);
    float peak=0;
    for(int frame=0;frame<=hz/2;frame++) {
        int64_t t=(int64_t)frame*1000000/hz;
        if(repeat) assert(!water_observe(c,t));
        for(int i=0;i<12;i++)
            peak=fmaxf(peak,water_sample(c.source,(WaterVec){.55f+i*.05f,0,0},0,t));
    }
    return peak;
}

static void projectile_and_hull(void) {
    WaterMap map;
    WaterVec point = {73, 5, 39};
    water_reset();
    water_impact(101, 77, point, 6, .01f, 1000000);
    assert(water_snapshot(&map, 1000000) == 1);
    const WaterTile *tile = &map.tiles[0];
    float volume = 0, crest = 0, trough = 0;
    for (unsigned i = 0; i < WATER_CELLS; ++i) {
        float height = tile->height[i];
        volume += height * tile->base[3] * tile->base[3];
        crest = fmaxf(crest, height);
        trough = fminf(trough, height);
    }
    assert(fabsf(volume) < .000001f && crest > .001f && trough < -.002f);
    assert(water_sample(102, point, 5, 1000000) == 0);
    assert(water_sample(101, point, 15, 1000000) == 0);

    water_reset();
    WaterContact hull = swimmer();
    hull.total_volume = 2;
    hull.xx = 1.45f * 1.45f;
    hull.zz = 1.1f * 1.1f;
    for (int i = 0; i <= 20; ++i) {
        hull.wet_volume = .01f + .05f * i;
        water_observe(hull, 12500 * i);
    }
    float immersed = water_sample(hull.source, hull.position, 0, 250000);
    for (int i = 1; i <= 20; ++i) {
        hull.wet_volume = 1.01f - .05f * i;
        water_observe(hull, 250000 + 12500 * i);
    }
    float lifted = water_sample(hull.source, hull.position, 0, 500000);
    assert(immersed > .012f && lifted < immersed - .02f);
}

int main(void) {
    projectile_and_hull();
    WaterContact c=swimmer();
    water_reset();
    assert(!water_observe(c,0) && !water_active(0));
    // The volume and unbraked velocity may arrive in different callbacks on the same entry.
    c.entry_speed=6;
    assert(water_observe(c,25000) && !water_observe(c,50000));
    assert(!water_observe(c,10000)); // a delayed render sample cannot re-arm a fall
    assert(!water_new_collision(c.body,c.source,300000)); // the same immersed body is still settling
    c.wet_volume=0;
    assert(!water_observe(c,450000));
    c.wet_volume=.16f;
    assert(water_observe(c,475000));
    float low=entry(3,60,0), jump=entry(6,60,0), dive=entry(14,60,0);
    assert(low>.015f && jump>low*1.6f && dive>jump*1.5f);
    assert(fabsf(entry(6,30,1)-jump)<.006f && fabsf(entry(6,120,1)-jump)<.006f);
    water_reset();
    c.material=39;
    assert(!water_observe(c,0) && !water_active(0));
    return 0;
}
