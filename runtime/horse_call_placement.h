// Original conservative placement policy; all dimensions are game metres.
#pragma once
#include "horse_call_logic.h"
typedef struct { HcVec position,normal; } HcHit;
// -1 unavailable, 0 unobstructed, 1 physical collision. Unknown fails closed.
typedef int (*HcTrace)(void *,HcVec,HcVec,HcHit *);
enum { HC_SPACE_OK,HC_SPACE_FLOOR,HC_SPACE_ROOF,HC_SPACE_WALL,HC_SPACE_ROUTE };
static inline HcVec hc_lift(HcVec p,float y) {p.y+=y;return p;}
static inline int hc_floor(void *ctx,HcTrace trace,HcVec p,float tolerance,HcVec *out) {
    HcHit hit;
    if(trace(ctx,hc_lift(p,1.3f),hc_lift(p,-1.6f),&hit)!=1||
        !hc_height_ok(p,hit.position,tolerance)||!hc_finite(hit.normal)||hit.normal.y<.65f)return 0;
    *out=hit.position;return 1;
}
static inline int hc_open_arrival(void *ctx,HcTrace trace,HcVec p) {
    HcVec floor;HcHit hit;
    // A centre plus two rings protects the horse and an open turning area.
    if(!hc_floor(ctx,trace,p,.7f,&floor))return HC_SPACE_FLOOR;
    for(unsigned ring=1;ring<=2;ring++)for(unsigned i=0;i<8;i++) {
        float a=i*.7853981634f;HcVec q=p;
        q.x+=sinf(a)*2.25f*ring;q.z+=cosf(a)*2.25f*ring;
        if(!hc_floor(ctx,trace,q,1.1f,&floor))return HC_SPACE_FLOOR;
    }
    // Both triangle sides are queried: bridge undersides and cave roofs count.
    for(unsigned i=0;i<5;i++) {
        HcVec q=p;
        if(i){float a=(i-1)*1.5707963268f;q.x+=sinf(a)*1.8f;q.z+=cosf(a)*1.8f;}
        if(trace(ctx,hc_lift(q,.35f),hc_lift(q,60.f),&hit)!=0)return HC_SPACE_ROOF;
    }
    for(unsigned i=0;i<8;i++)for(unsigned j=0;j<3;j++) {
        float a=i*.7853981634f;HcVec a0=hc_lift(p,.65f+j*1.05f),b=a0;
        b.x+=sinf(a)*4.5f;b.z+=cosf(a)*4.5f;
        if(trace(ctx,a0,b,&hit)!=0)return HC_SPACE_WALL;
    }
    return HC_SPACE_OK;
}
static inline int hc_physical_corridor(void *ctx,HcTrace trace,HcVec from,HcVec goal) {
    float dx=goal.x-from.x,dz=goal.z-from.z,n=sqrtf(dx*dx+dz*dz);
    if(!isfinite(n)||n<.1f)return 0;
    HcVec side={-dz/n,0,dx/n};
    // Stop short of Link: arrival AI handles the last few metres, and the
    // physical query must not mistake Link for an obstruction.
    float end=n>3.f?(n-3.f)/n:1.f;
    unsigned steps=(unsigned)ceilf(n*end/4.f);if(steps<1)steps=1;if(steps>24)return 0;
    HcVec prev[3];
    for(unsigned i=0;i<=steps;i++)for(unsigned lane=0;lane<3;lane++) {
        float t=end*i/steps,lateral=((int)lane-1)*1.15f;
        HcVec p={from.x+dx*t+side.x*lateral,from.y+(goal.y-from.y)*t,from.z+dz*t+side.z*lateral},floor;
        if(!hc_floor(ctx,trace,p,1.15f,&floor))return 0;
        if(i)for(unsigned h=0;h<3;h++) {
            HcHit hit;float height=.55f+h*1.0f;
            if(trace(ctx,hc_lift(prev[lane],height),hc_lift(floor,height),&hit)!=0)return 0;
        }
        prev[lane]=floor;
    }
    return 1;
}
