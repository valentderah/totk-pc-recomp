// Horse call placement policy. Native ABI declarations are in horse_call.c.
#pragma once
#include <math.h>
#include <stdint.h>

typedef struct { float x,y,z; } HcVec;
typedef struct { HcVec eye,forward; uint64_t at; float fovy,aspect; /* vertical FOV in radians */ } HcCamera;
static inline int hc_finite(HcVec p) {
    return isfinite(p.x)&&isfinite(p.y)&&isfinite(p.z)&&
        fabsf(p.x)<100000.f&&fabsf(p.y)<100000.f&&fabsf(p.z)<100000.f;
}
static inline float hc_dist2(HcVec a,HcVec b) {
    float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z; return x*x+y*y+z*z;
}
static inline int hc_hidden(HcVec p,HcCamera cam,uint64_t now) {
    if (!hc_finite(p)||!hc_finite(cam.eye)||!hc_finite(cam.forward)||
        now<cam.at||now-cam.at>350000000ull) return 0;
    float n=hc_dist2(cam.forward,(HcVec){0});
    if(n<.95f||n>1.05f)return 0;
    // Entire horse (including its head) must be behind the camera plane.
    // Deliberately more conservative than merely outside the horizontal FOV.
    float d=(p.x-cam.eye.x)*cam.forward.x+(p.y+1.5f-cam.eye.y)*cam.forward.y+
        (p.z-cam.eye.z)*cam.forward.z;
    return d < -4.f;
}
static inline uint32_t hc_random(uint32_t *s) {
    uint32_t x=*s ? *s:0x6d2b79f5u;
    x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;
}
static inline int hc_outside_view(HcVec p,HcCamera cam,uint64_t now) {
    if(hc_hidden(p,cam,now))return 1;
    if(!hc_finite(p)||!hc_finite(cam.eye)||!hc_finite(cam.forward)||
        now<cam.at||now-cam.at>350000000ull||!isfinite(cam.fovy)||
        !isfinite(cam.aspect)||cam.fovy<.174532925f||cam.fovy>2.96705973f||cam.aspect<.5f||cam.aspect>5)return 0;
    float norm=hc_dist2(cam.forward,(HcVec){0});
    float flat=sqrtf(cam.forward.x*cam.forward.x+cam.forward.z*cam.forward.z);
    if(norm<.95f||norm>1.05f||flat<.01f)return 0;
    HcVec right={-cam.forward.z/flat,0,cam.forward.x/flat};
    HcVec up={-right.z*cam.forward.y,right.z*cam.forward.x-right.x*cam.forward.z,
        right.x*cam.forward.y};
    HcVec d={p.x-cam.eye.x,p.y+1.5f-cam.eye.y,p.z-cam.eye.z};
    float x=d.x*right.x+d.z*right.z;
    float y=d.x*up.x+d.y*up.y+d.z*up.z;
    float z=d.x*cam.forward.x+d.y*cam.forward.y+d.z*cam.forward.z;
    float tv=tanf(cam.fovy*.5f),th=tv*cam.aspect;
    // A four-metre bounding sphere must be entirely beyond a frustum plane.
    // Unlike the arrival test, an existing horse can be off-screen to the side
    // while still in the camera's forward half-space.
    return fabsf(x)-z*th>4.f*sqrtf(1+th*th)||fabsf(y)-z*tv>4.f*sqrtf(1+tv*tv);
}
enum { HC_SECTORS = 12, HC_BANDS = 4, HC_CANDIDATES = HC_SECTORS * HC_BANDS };
static inline HcVec hc_candidate(HcVec origin,HcCamera cam,uint32_t seed,unsigned attempt) {
    // Visit every radius in every sector once per whistle. Jitter stays inside its sector.
    static const float radii[HC_BANDS]={30.f,19.f,43.f,25.f};
    unsigned band=attempt%HC_BANDS;
    unsigned sector=(seed%HC_SECTORS + 5*(attempt/HC_BANDS) + 3*band)%HC_SECTORS;
    uint32_t jitter=seed ^ ((attempt+1)*0x9e3779b9u);
    float offset=.25f+.5f*((hc_random(&jitter)&65535)/65535.f);
    float angle=atan2f(-cam.forward.x,-cam.forward.z)+2.5f*((sector+offset)/HC_SECTORS-.5f);
    float distance=radii[band]+2.f*((hc_random(&jitter)&65535)/65535.f-.5f);
    return (HcVec){origin.x+sinf(angle)*distance,origin.y,origin.z+cosf(angle)*distance};
}
static inline int hc_dry_material(unsigned m) {
    // NavMeshMaterial (1.4.3), not visual textures or physics material IDs.
    // Excludes water/hot water, tar, quicksand, miasma, fire, damage and
    // restricted NPC/enemy/domestic-animal surfaces. Unknown IDs fail closed.
    return m==0||m==6||m==8||m==9||m==10||m==14||m==19||m==24;
}
static inline int hc_height_ok(HcVec reference,HcVec surface,float tolerance) {
    return hc_finite(surface)&&fabsf(reference.y-surface.y)<=tolerance;
}
static inline void hc_transform(HcVec at,HcVec goal,float m[12]) {
    float x=goal.x-at.x,z=goal.z-at.z,n=sqrtf(x*x+z*z);
    x=n>.01f?x/n:0;z=n>.01f?z/n:1;
    // sead::Matrix34f, row-major; the horse's forward axis is +Z.
    float v[12]={z,0,x,at.x,0,1,0,at.y+.15f,-x,0,z,at.z};
    for(unsigned i=0;i<12;i++)m[i]=v[i];
}
