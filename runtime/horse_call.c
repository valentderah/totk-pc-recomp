// Off-screen whistle retrieval for game update 1.4.3. Uses the stable system's registered horse.
// Physics query ABI: totk-mods/ultimate-ascend/src/engine/Game.cpp (MIT).
// Navigation ABI reference: totk-mods/botw-abilities/src/wolf/NativeNavigation.cpp
// SPDX-License-Identifier: MIT
// Copyright (c) HanSoloBlaster, afiaka87
// Copyright (c) 2026 Clay Mullis
// See third_party/totk-horse/LICENSE.txt for the reference's MIT notice.
// All 1.4.3 call sites and layouts below were checked against the local executable.
#include "horse_call_placement.h"
#include "host.h"
#include "cfg.h"
#include "input.h"
#include "platform/platform.h"
#include "ui/menu.h"
#if __has_include("patches.h")
#include "patches.h"
#endif
#include <stddef.h>
#include <string.h>

#ifndef HC_MAIN
#define HC_MAIN 0x7000000000ull
#endif
#define HP(p) ((uint64_t)(uintptr_t)(p))
#define HC_NS 1000000000ull

typedef struct {
    HcVec start,end; int32_t character; uint32_t pad;
    uint64_t filter,cost_filter; uint16_t details; uint8_t tail[6];
} HcSurfaceRequest;
typedef struct {
    HcVec start,end,direction; float distance;
    int32_t character; float radius,search; uint32_t pad;
    uint64_t filter,cost_filter; uint8_t details,tail[7];
} HcRouteRequest;
typedef struct { HcVec points[4]; _Alignas(8) unsigned char face[88]; } HcNavResult;
_Static_assert(sizeof(HcSurfaceRequest)==56 && offsetof(HcSurfaceRequest,filter)==32,"surface ABI");
_Static_assert(sizeof(HcRouteRequest)==80 && offsetof(HcRouteRequest,filter)==56,"route ABI");
_Static_assert(sizeof(HcNavResult)==136 && offsetof(HcNavResult,face)==48,"result ABI");
typedef struct {
    HcSurfaceRequest surface;
    HcRouteRequest route;
    HcNavResult nav;
    unsigned char ref[16],info[160];
    float matrix[12]; int32_t value;
    _Alignas(16) unsigned char ray[0x200],group[8];
    HcVec ray_from,ray_to,layer_pos;
} HcScratch;

enum { HC_IDLE,HC_SEARCH,HC_CREATE,HC_APPEAR,HC_APPROACH };
static volatile int32_t hc_busy,hc_phase;

static PlatMutex hc_camera_lock=PLAT_MUTEX_INIT;
static HcCamera hc_camera;
static HcScratch *hc_scratch;
static volatile int32_t hc_camera_seen;
static int hc_handle_exists; // protected by hc_busy, including the reference operations
static struct {
    uint64_t manager,root,player; uint32_t player_id;
    int32_t index; uint64_t request,horse; uint32_t horse_id;
    HcVec goal,spawn; uint64_t started,next,cooldown,close_since;
    uint32_t seed; unsigned tries,checks; int wait_logged;
    unsigned rejected[11],last_material,rays; int last_surface,last_route,last_layer;
    int activation_rejected;
    uint64_t source_actor; uint32_t source_id; HcVec source_pos;
} hc;

static int hc_take(void) {
    int32_t expected=0;
    return __atomic_compare_exchange_n(&hc_busy,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
}
static void hc_release(void) { __atomic_store_n(&hc_busy,0,__ATOMIC_RELEASE); }
static void hc_set_phase(int phase) { __atomic_store_n(&hc_phase,phase,__ATOMIC_RELEASE); }
static int hc_get_phase(void) { return __atomic_load_n(&hc_phase,__ATOMIC_ACQUIRE); }
static int hc_on(void) {
    return rt_game_version==143 && cfg_bool("TOTK_HORSE_CALL");
}
static uint64_t h64(uint64_t a) {
    uint64_t v=0;if(a&&mem_guest_readable(a,8))memcpy(&v,(void *)(uintptr_t)a,8);return v;
}
static uint32_t h32(uint64_t a) {
    uint32_t v=0;if(a&&mem_guest_readable(a,4))memcpy(&v,(void *)(uintptr_t)a,4);return v;
}
static int read_vec(uint64_t a,HcVec *p) {
    if(!a||!mem_guest_readable(a,sizeof *p))return 0;
    memcpy(p,(void *)(uintptr_t)a,sizeof *p);return hc_finite(*p);
}
static uint64_t node_actor(uint64_t node) { return h64(h64(h64(node+8)+8)+0x1f8); }
static int playing(void) {
    char focused[64];uint64_t node;
    return !menu_is_open()&&!menu_ui_focus(focused,sizeof focused,&node)&&
        !menu_ui_open("LoadingFade_00")&&!menu_ui_open("EventFade_00")&&
        !menu_ui_open("MessageDialog_00")&&!menu_ui_open("AppMenuBG_00");
}
static HcCamera camera_now(void) {
    plat_mutex_lock(&hc_camera_lock);HcCamera cam=hc_camera;plat_mutex_unlock(&hc_camera_lock);return cam;
}
static uint64_t native_manager(Cpu *c) {
    uint64_t root=h64(HC_MAIN+0x3add238);
    if(!root||!mem_guest_readable(root,0x60))return 0;
    uint64_t manager=rt_call(c,HC_MAIN+0x89f9b0,2,root,21ull);
    if(!manager||!mem_guest_readable(manager,0x430))return 0;
    uint64_t cast=h64(h64(manager));
    if(cast<HC_MAIN||cast>=HC_MAIN+0x2bc0000)return 0;
    uint64_t type=rt_call(c,HC_MAIN+0xc1eb70,0);
    return rt_call(c,cast,2,manager,type)?manager:0;
}
static uint64_t horse_ref(Cpu *c,uint64_t manager) {
    memset(hc_scratch->ref,0,sizeof hc_scratch->ref);
    hc_handle_exists=rt_call(c,HC_MAIN+0x1b2f20,1,manager+0x68)&1;
    if(!hc_handle_exists)return 0;
    c->x[8]=HP(hc_scratch->ref);
    rt_call(c,HC_MAIN+0x1afbe4,1,manager+0x68);
    uint64_t actor=h64(HP(hc_scratch->ref));
    if(!actor||!mem_guest_readable(actor,0x390)||
        !(rt_call(c,HC_MAIN+0x2ae6b54,1,HP(hc_scratch->ref))&1))return 0;
    return actor;
}
static void horse_unref(void) {
    // Same strong-reference release as the original whistle's epilogue.
    uint64_t actor=h64(HP(hc_scratch->ref));
    if(hc_scratch->ref[8]&&actor&&mem_guest_readable(actor+0x1b0,4)) {
        int32_t *p=(int32_t *)(uintptr_t)(actor+0x1b0);
        int32_t n=__atomic_load_n(p,__ATOMIC_RELAXED);
        while(n>0&&!__atomic_compare_exchange_n(p,&n,n-1,1,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)){}
    }
    memset(hc_scratch->ref,0,sizeof hc_scratch->ref);
}
static int32_t outside_index(Cpu *c,uint64_t manager) {
    uint64_t data=h64(HC_MAIN+0x3ad66b0);uint32_t key=h32(manager+0x410);
    if(!data||!key||!mem_guest_readable(data,0x180))return -1;
    hc_scratch->value=-1;
    if(!(rt_call(c,HC_MAIN+0x61fdd0,3,data,HP(&hc_scratch->value),(uint64_t)key)&1))return -1;
    int32_t index=hc_scratch->value;
    // Only the living registered list; never the separate dead-horse list or
    // the temporary unregistered horse (at index == count).
    if(index<0||index>=32)return -1;
    hc_scratch->value=0;
    if(!(rt_call(c,HC_MAIN+0x982b50,3,data,HP(&hc_scratch->value),(uint64_t)h32(manager+0x388))&1)||
        index>=hc_scratch->value)return -1;
    return index;
}
static int registered_info(Cpu *c,uint64_t manager,int32_t index) {
    unsigned char *p=hc_scratch->info;
    memset(p,0,160);
    uint64_t empty=HC_MAIN+0x2d027d8,name=HP(p+20),invalid64=~0ull;
    uint32_t capacity=16,invalid=0xb6eede09;float neg=-1.f;
    memcpy(p,&empty,8);memcpy(p+8,&name,8);memcpy(p+16,&capacity,4);
    for(unsigned o=0x38;o<=0x40;o+=4)memcpy(p+o,&invalid,4);
    memcpy(p+0x50,&neg,4);memset(p+0x54,0xff,0x14);
    memcpy(p+0x7c,&invalid64,8);memcpy(p+0x8c,&invalid64,8);
    memset(p+0x84,0xff,5);p[0x94]=0xff;
    if(!(rt_call(c,HC_MAIN+0x982270,3,manager,HP(p),(uint64_t)(uint32_t)index)&1))return 0;
    uint64_t actor_name=h64(HP(p));float bond;memcpy(&bond,p+0x50,4);
    return actor_name&&mem_guest_readable(actor_name,1)&&*(unsigned char *)(uintptr_t)actor_name&&
        h32(HP(p)+0x14)!=0&&h32(HP(p)+0x38)!=invalid&&h32(HP(p)+0x3c)!=invalid&&
        isfinite(bond)&&bond>=0&&bond<=1&&(int32_t)h32(HP(p)+0x54)>=0&&
        (int32_t)h32(HP(p)+0x58)>=0;
}
static void nav_init(Cpu *c) {
    memset(&hc_scratch->nav,0,sizeof hc_scratch->nav);
    for(unsigned i=0;i<4;i++)hc_scratch->nav.points[i].x=NAN;
    rt_call(c,HC_MAIN+0xaecef4,1,HP(hc_scratch->nav.face));
}
static void nav_finish(Cpu *c) { rt_call(c,HC_MAIN+0xaece1c,1,HP(hc_scratch->nav.face)); }
static int surface(Cpu *c,uint64_t world,HcVec at,float above,float below,HcVec *out) {
    HcSurfaceRequest *q=&hc_scratch->surface;memset(q,0,sizeof *q);
    q->start=q->end=at;q->start.y+=above;q->end.y-=below;q->character=2;
    nav_init(c);
    int ok=rt_call(c,HC_MAIN+0xc67df8,4,world,HP(q),HP(&hc_scratch->nav.points[0]),HP(hc_scratch->nav.face))&1;
    *out=hc_scratch->nav.points[0];
    unsigned material=h32(HP(hc_scratch->nav.face)+0x40)>>26;
    hc.last_surface=ok;hc.last_material=material;
    ok=ok&&hc_finite(*out)&&hc_dry_material(material);
    nav_finish(c);return ok;
}
static int clear_route(Cpu *c,uint64_t world,HcVec from,HcVec to) {
    HcRouteRequest *q=&hc_scratch->route;memset(q,0,sizeof *q);
    q->start=from;q->end=to;q->direction.x=NAN;q->distance=NAN;
    q->character=2;q->radius=1.1f;q->search=1.f;q->details=1;
    nav_init(c);
    int ok=rt_call(c,HC_MAIN+0x3d77dc,3,world,HP(q),HP(&hc_scratch->nav))&1;
    // This is the native navigation straight-corridor query, not a visual ray.
    // Reject partial paths even when a nearest reachable point was returned.
    ok=ok&&hc_scratch->nav.face[80]&&hc_finite(hc_scratch->nav.points[2])&&
        hc_dist2(hc_scratch->nav.points[2],to)<4.f;
    hc.last_route=ok;
    nav_finish(c);return ok;
}

static int native_layer(Cpu *c,HcVec pos) {
    // SeqQueryCalcMapLayer calls main+401ad0(position, true): true requests
    // the geometric layer even if a map tab has not been unlocked. Its own
    // world height maps/rates distinguish Sky=0, Surface=1, Depths=2.
    // Guard dependencies because its native fallback for missing data is Sky.
    uint64_t data=h64(h64(HC_MAIN+0x395dff0));
    uint64_t module=h64(h64(HC_MAIN+0x395dc20)),world=h64(module+0xb8);
    if(!hc_finite(pos)||!data||!mem_guest_readable(data,0xc30)||
        !h64(data+0xc20)||!h32(data+0xc2c)||!world||
        !mem_guest_readable(world,0x220)||!h64(world+0x218)||
        !h64(h64(world+0x28)+0x150)||!h64(h64(world)+0x270)||!h64(h64(world)+0x290))return -1;
    hc_scratch->layer_pos=pos;
    return (int32_t)rt_call(c,HC_MAIN+0x401ad0,2,HP(&hc_scratch->layer_pos),1ull);
}
static int player_outdoors(Cpu *c,uint64_t player,HcVec pos) {
    hc.last_layer=native_layer(c,pos);if(hc.last_layer!=1)return 0;
    // QueryWorldInfoGetIsIndoor and QueryWorldInfoGetIsInCave use this same
    // actor component and native cave-rate getter. No arbitrary altitude cap.
    uint64_t info=h64(h64(player+0x228)+0x518),env=h64(HC_MAIN+0x3a83968);
    if(!info||!mem_guest_readable(info,0x160)||h64(info+0x18)!=player||
        !env||!mem_guest_readable(env,0x62)||h32(info+0x30)&(1u<<18))return 0;
    rt_call(c,HC_MAIN+0x72a940,1,info);
    float cave;memcpy(&cave,&c->v[0],4);
    return isfinite(cave)&&cave==0.f;
}
static int ray_begin(Cpu *c,uint64_t actor) {
    // Validate the chains dereferenced by the native ray and actor-group APIs.
    // Each query owns its filter; no live physics worker's storage is borrowed.
    uint64_t system=h64(h64(HC_MAIN+0x395dac0));
    uint64_t masks=h64(h64(system+0x18)+0x48);
    uint64_t physics=h64(h64(h64(system+0xc8)+0xc0)+0xe0);
    uint64_t body=h64(h64(h64(h64(h64(h64(actor+0x228)+0x50)+0x20)+0x10)+8)+0x18);
    if(!system||!masks||!mem_guest_readable(masks+0x20*4,4)||!physics||
        !mem_guest_readable(physics,0xc0)||!body||!mem_guest_readable(body,0x150)||
        !h64(h64(body)+0xa0)||!h64(HC_MAIN+0x361da20+0x28))return 0;
    memset(hc_scratch->group,0,sizeof hc_scratch->group);
    c->x[8]=HP(hc_scratch->group);
    rt_call(c,HC_MAIN+0x1cfb0d0,1,actor);return 1;
}
static void ray_u64(unsigned offset,uint64_t v) {memcpy(hc_scratch->ray+offset,&v,8);}
static void ray_u32(unsigned offset,uint32_t v) {memcpy(hc_scratch->ray+offset,&v,4);}
static int physical_ray(void *ctx,HcVec from,HcVec to,HcHit *out) {
    Cpu *c=ctx;unsigned char *q=hc_scratch->ray;
    if(!hc_finite(from)||!hc_finite(to))return -1;
    memset(q,0,0x200);ray_u64(0,HC_MAIN+0x361da20);
    ray_u64(0x3c,0xbf800000u);ray_u64(0x60,HP(q+0x128));
    ray_u32(0x84,0); // All faces, including the back side of a bridge ceiling.
    ray_u32(0x90,1);ray_u32(0x114,1);
    ray_u64(0x128,HC_MAIN+0x39294a0);ray_u64(0x130,17);
    ray_u64(0x138,0xffffffffu);ray_u64(0x140,~0ull);ray_u64(0x150,1);
    hc_scratch->ray_from=from;hc_scratch->ray_to=to;hc.rays++;
    int hit=rt_call(c,HC_MAIN+0x2b6900,6,HP(&hc_scratch->ray_from),HP(&hc_scratch->ray_to),
        HP(q),HP(hc_scratch->group),0x20ull,0ull)&1;
    if(hit) {
        memcpy(&out->position,q+0x24,12);memcpy(&out->normal,q+0x30,12);
        if(!hc_finite(out->position)||!hc_finite(out->normal))return -1;
    }
    return hit;
}
static int arrival_physics(Cpu *c,HcVec spawn,HcVec goal) {
    if(!ray_begin(c,hc.player))return 7;
    HcVec floor;
    // The creation matrix uses the actual solid floor. A shifted or unloaded
    // floor at the delayed activation gate must cancel, not bury/drop a horse.
    if(!hc_floor(c,physical_ray,spawn,.20f,&floor))return 9;
    int space=hc_open_arrival(c,physical_ray,spawn);
    if(space!=HC_SPACE_OK)return space==HC_SPACE_ROOF?8:9;
    if(!hc_physical_corridor(c,physical_ray,spawn,goal))return 10;
    return 0;
}

static int rejected(unsigned reason) {hc.rejected[reason]++;return 0;}
static int safe_candidate(Cpu *c,HcCamera cam,uint64_t now,HcVec *at) {
    uint64_t world=h64(HC_MAIN+0x3ad5fa0);
    if(!world||!mem_guest_readable(world,0xc8)||!h64(world))return rejected(0);
    HcVec goal;
    if(!surface(c,world,hc.goal,1.0f,2.5f,&goal)||!hc_height_ok(hc.goal,goal,2.f))return rejected(1);
    HcVec p=hc_candidate(goal,cam,hc.seed,hc.tries-1),ground;
    if(!hc_hidden(p,cam,now)||!surface(c,world,p,3.f,3.f,&ground)||
        !hc_height_ok(goal,ground,3.f)||!hc_hidden(ground,cam,now)||native_layer(c,ground)!=1)return rejected(2);
    // Ground under the complete footprint, not just under its centre.
    for(unsigned i=0;i<8;i++) {
        float a=i*.7853981634f;HcVec q=ground,v;
        q.x+=sinf(a)*1.6f;q.z+=cosf(a)*1.6f;
        if(!surface(c,world,q,.9f,1.4f,&v)||!hc_height_ok(ground,v,.8f))return rejected(3);
    }
    if(!clear_route(c,world,ground,goal))return rejected(4);
    // Also sample the route for navigation surfaces marked as liquid/hazard.
    // A closed door or dynamic navigation obstacle rejects
    // the native corridor query above.
    for(unsigned i=1;i<=8;i++) {
        float t=i/9.f;HcVec q={ground.x+(goal.x-ground.x)*t,ground.y+(goal.y-ground.y)*t,ground.z+(goal.z-ground.z)*t},v;
        if(!surface(c,world,q,2.f,2.f,&v)||!hc_height_ok(q,v,1.7f))return rejected(5);
    }
    // Navmesh and solid terrain can differ vertically. Snap to the physical
    // surface before composing the native creation matrix, never to an
    // approximate navmesh height that can put the hooves inside the ground.
    HcVec solid;
    if(!ray_begin(c,hc.player))return rejected(7);
    if(!hc_floor(c,physical_ray,ground,.7f,&solid))return rejected(9);
    ground=solid;
    int physical=arrival_physics(c,ground,goal);if(physical)return rejected((unsigned)physical);
    *at=ground;return hc_hidden(ground,camera_now(),plat_now_ns())?1:rejected(6);
}
static void vanilla_whistle(Cpu *c,uint64_t manager,uint64_t player) {
    float range=500.f;memcpy(&c->v[0],&range,4);
    rt_call(c,HC_MAIN+0x1fc04c0,2,manager,player);
}
static void end_request(const char *why) {
    rt_log("horse call: %s; index=%d candidates=%u",why,hc.index,hc.tries);
    rt_log("horse call: physical rays=%u; layer=%d; physics-unavailable/roof/open-space/physical-route=%u/%u/%u/%u",hc.rays,hc.last_layer,hc.rejected[7],hc.rejected[8],hc.rejected[9],hc.rejected[10]);
    if(hc.tries)rt_log("horse call: rejection counts world/goal/arrival/footprint/route/hazard/camera=%u/%u/%u/%u/%u/%u/%u; last surface=%d material=%u route=%d",
        hc.rejected[0],hc.rejected[1],hc.rejected[2],hc.rejected[3],hc.rejected[4],
        hc.rejected[5],hc.rejected[6],hc.last_surface,hc.last_material,hc.last_route);
    hc.cooldown=hc_get_phase()==HC_SEARCH ? 0 : plat_now_ns()+6*HC_NS;
    hc_set_phase(HC_IDLE);
}
static int same_player(uint64_t player) {
    return player==hc.player&&h32(player+0x380)==hc.player_id&&
        h64(HC_MAIN+0x3add238)==hc.root;
}
static void cancel_pending(Cpu *c,const char *why) {
    // Native request cancellation, used only on our exact pending request.
    if(hc.request&&h64(hc.manager+0xc8)==hc.request&&
        (int32_t)h32(hc.manager+0x108)==hc.index) {
        rt_call(c,HC_MAIN+0x2bb7a60,1,hc.manager+0x18);
        if(h64(hc.manager+0xc8)==hc.request) {
            rt_call(c,HC_MAIN+0x97df04,2,hc.manager+0xc8,1ull);
            if(!h64(hc.manager+0xc8)) {
                uint16_t flags;memcpy(&flags,(void *)(uintptr_t)(hc.manager+0x338),2);
                flags&=(uint16_t)~0x810u;
                memcpy((void *)(uintptr_t)(hc.manager+0x338),&flags,2);
            }
        }
        rt_call(c,HC_MAIN+0x2bb7a70,1,hc.manager+0x18);
        if(h64(hc.manager+0xc8)==hc.request) {
            hc.next=plat_now_ns()+250000000ull;return;
        }
    }
    end_request(why);
}

static void hc_whistle(Cpu *c) {
    uint64_t manager=c->x[0],player=c->x[1];
    if(!hc_on()||!hc_take()) {
        rt_call(c,HC_MAIN+0x1fc04c0,2,manager,player);
        c->x[30]=HC_MAIN+0x241ba40;return;
    }
    Cpu saved=*c;int handled=0;
    uint64_t now=plat_now_ns();HcVec pos;
    if(hc_get_phase()!=HC_IDLE||now<hc.cooldown) {
        rt_log("horse call: request already active or cooldown; phase=%d remaining_ms=%.0f",hc_get_phase(),hc.cooldown>now?(hc.cooldown-now)/1000000.:0.);
        handled=1;goto done;
    }
    if(!playing()) {rt_log("horse call: rejected by menu/event guard");goto done;}
    if(!mem_guest_readable(manager,0x430)||!read_vec(player+0x2b4,&pos)) {
        rt_log("horse call: rejected invalid manager or player position");goto done;
    }
    if(!hc_scratch)hc_scratch=mem_kernel_alloc(sizeof *hc_scratch,16);
    if(!hc_scratch)goto done;
    if(!player_outdoors(c,player,pos)) {
        rt_log("horse call: summon rejected: layer=%d (0=Sky 1=Surface 2=Depths -1=unknown), or cave/indoor; native whistle retained",hc.last_layer);goto done;
    }
    int32_t index=outside_index(c,manager);
    if(index<0||!registered_info(c,manager,index)) {
        rt_log("horse call: no living registered horse currently out; native whistle");goto done;
    }
    // Do not intervene in an existing stable retrieval / scripted creation.
    if(h64(manager+0xc8)) {
        rt_log("horse call: native retrieval already pending; token=%llx index=%d",(unsigned long long)h64(manager+0xc8),(int32_t)h32(manager+0x108));goto done;
    }
    HcCamera cam=camera_now();
    if(now<cam.at||now-cam.at>350000000ull) {
        rt_log("horse call: camera not current; seen=%d age_ms=%.0f",hc_camera_seen,now>=cam.at?(now-cam.at)/1000000.:-1.);goto done;
    }
    uint64_t actor=horse_ref(c,manager);HcVec horse_pos;
    int nearby=0;
    if(actor&&read_vec(actor+0x2b4,&horse_pos)) {
        int visible=!hc_outside_view(horse_pos,cam,now);
        nearby=visible;
        if(!visible&&hc_dist2(pos,horse_pos)<45.f*45.f) {
            uint64_t nav=h64(HC_MAIN+0x3ad5fa0);
            // A nearby horse can still be trapped behind bars. Leave reachable
            // ones to vanilla AI; recover hidden ones only after a blocked route.
            if(!nav||!mem_guest_readable(nav,0xc8)||!ray_begin(c,actor))nearby=1;
            else nearby=clear_route(c,nav,horse_pos,pos)&&hc_physical_corridor(c,physical_ray,horse_pos,pos);
            if(!nearby)rt_log("horse call: nearby hidden horse has no clear corridor; searching a safe recovery point");
        }
    }
    if(nearby)rt_log("horse call: native whistle retained; active horse distance=%.1f outside_view=%d",sqrtf(hc_dist2(pos,horse_pos)),hc_outside_view(horse_pos,cam,now));
    if(hc_handle_exists&&!actor)rt_log("horse call: inactive retained horse handle; native stable retrieval allowed after terrain checks; actor=%llx state=%u",
        (unsigned long long)h64(HP(hc_scratch->ref)),h32(h64(HP(hc_scratch->ref))+0x24));
    horse_unref();if(nearby)goto done;
    memset(&hc,0,sizeof hc);
    hc.manager=manager;hc.player=player;hc.player_id=h32(player+0x380);
    hc.root=h64(HC_MAIN+0x3add238);hc.index=index;hc.goal=pos;
    hc.last_layer=1;hc.started=now;hc.seed=(uint32_t)(now^(now>>32)^player);hc_set_phase(HC_SEARCH);
    rt_log("horse call: whistle index=%d goal=(%.2f %.2f %.2f); searching Surface-only open arrival with physical clearance",index,pos.x,pos.y,pos.z);
    handled=1;
done:
    *c=saved;rt_fpcr_sync(c);hc_release();
    if(!handled)rt_call(c,HC_MAIN+0x1fc04c0,2,manager,player);else c->x[0]=1;
    c->x[30]=HC_MAIN+0x241ba40; // the BL replaced at this call site
}
static void hc_tick(Cpu *c) {
    if(hc_get_phase()==HC_IDLE||!hc_take())return;
    Cpu saved=*c;
    uint64_t now=plat_now_ns(),player=node_actor(c->x[19]);
    int phase=hc_get_phase();
    if(!same_player(player)) { end_request("scene/player changed; stopped");goto done; }
    if(hc.activation_rejected&&phase==HC_CREATE) {cancel_pending(c,"arrival became unsafe before activation");goto done;}
    if(!playing()) {
        if(phase==HC_SEARCH)end_request("menu/event interrupted search");
        goto done;
    }
    if(now<hc.next)goto done;hc.next=now+50000000ull;
    uint64_t manager=native_manager(c);
    if(manager!=hc.manager||outside_index(c,manager)!=hc.index) {end_request("horse selection changed");goto done;}
    HcVec player_pos;
    if(!read_vec(player+0x2b4,&player_pos)) {end_request("player position unavailable");goto done;}
    if(!player_outdoors(c,player,player_pos)) {
        if(phase==HC_CREATE)cancel_pending(c,"left open Surface; retrieval cancelled");
        else end_request("left open Surface; summon stopped");
        goto done;
    }
    if(phase==HC_SEARCH) {
        if(hc.tries>=HC_CANDIDATES||now-hc.started>6*HC_NS||hc_dist2(player_pos,hc.goal)>144.f) {
            end_request("no safe arrival; summon cancelled without sending the remote horse across unchecked terrain");goto done;
        }
        HcVec spawn;HcCamera cam=camera_now();
        ++hc.tries;
        if(!safe_candidate(c,cam,now,&spawn))goto done;
        if(outside_index(c,manager)!=hc.index||h64(manager+0xc8)) {
            end_request("horse selection/request changed during search");goto done;
        }
        hc.spawn=spawn;hc_transform(spawn,hc.goal,hc_scratch->matrix);
        uint64_t actor=horse_ref(c,manager);HcVec from;
        if(actor) {
            if(!read_vec(actor+0x2b4,&from)||!hc_outside_view(from,camera_now(),plat_now_ns())) {
                horse_unref();end_request("horse became visible; no retrieval");goto done;
            }
            hc.source_actor=actor;hc.source_id=h32(actor+0x380);hc.source_pos=from;
            rt_log("horse call: replacing active owned actor=%llx id=%u; source=(%.2f %.2f %.2f) destination=(%.2f %.2f %.2f) height_delta=%.2f; native stable retrieval, no live-body warp",
                (unsigned long long)actor,hc.source_id,from.x,from.y,from.z,spawn.x,spawn.y,spawn.z,spawn.y-from.y);
        }
        horse_unref();
        if(!registered_info(c,manager,hc.index)||h64(manager+0xc8)||outside_index(c,manager)!=hc.index) {
            end_request("record/request changed");goto done;
        }
        // Always use the game's stable retrieval, including a loaded horse.
        // main+1fbdbec..1fbdc20 clears and retires the old actor (reason 8),
        // then constructs the SAME registered horse from its record. Unlike
        // main+1fc06a4 / e298ec, it does not relocate the existing physics/AI
        // instance with its old fall state, velocity or queued contact damage.
        // Auto-ignition is false; hc_gate rechecks collision before reveal.
        rt_call(c,HC_MAIN+0x1fbdb90,6,manager,(uint64_t)(uint32_t)hc.index,HP(hc_scratch->matrix),0ull,0ull,0ull);
        hc.request=h64(manager+0xc8);
        if(!hc.request||(int32_t)h32(manager+0x108)!=hc.index) {end_request("native stable retrieval refused");goto done;}
        hc_set_phase(HC_CREATE);
        rt_log("horse call: retrieving registered horse index=%d; request=%llx; physical-ground arrival=(%.2f %.2f %.2f)",hc.index,(unsigned long long)hc.request,spawn.x,spawn.y,spawn.z);
        hc.started=now;goto done;
    }
    if(phase==HC_CREATE) {
        if(h64(manager+0xc8)!=hc.request) {end_request("pending retrieval changed");goto done;}
        if(now-hc.started>20*HC_NS||hc_dist2(player_pos,hc.goal)>144.f)
            cancel_pending(c,"retrieval timed out or player left; pending actor cancelled");
        goto done;
    }
    uint64_t actor=horse_ref(c,manager);HcVec at;
    if(!actor||!read_vec(actor+0x2b4,&at)) {
        horse_unref();if(now-hc.started>8*HC_NS)end_request("horse not ready within limit");goto done;
    }
    if(phase==HC_APPEAR) {
        if(hc.source_actor==actor&&hc.source_id==h32(actor+0x380)) {
            horse_unref();if(now-hc.started>8*HC_NS)end_request("old actor still owned; fresh arrival not confirmed");
            goto done;
        }
        if(hc_dist2(at,hc.spawn)<16.f) {
            rt_log("horse call: fresh actor arrived=%llx id=%u; position=(%.2f %.2f %.2f) spawn_error=%.3f previous_actor=%llx previous_id=%u",
                (unsigned long long)actor,h32(actor+0x380),at.x,at.y,at.z,sqrtf(hc_dist2(at,hc.spawn)),
                (unsigned long long)hc.source_actor,hc.source_id);
            hc.horse=actor;hc.horse_id=h32(actor+0x380);horse_unref();
            hc_set_phase(HC_APPROACH);hc.started=now;
            vanilla_whistle(c,manager,player);
            rt_log("horse call: native run-to-whistle started; actor=%llx; frozen destination=(%.2f %.2f %.2f)",(unsigned long long)actor,hc.goal.x,hc.goal.y,hc.goal.z);
        } else {horse_unref();if(now-hc.started>8*HC_NS)end_request("arrival did not complete");}
    } else {
        int same=actor==hc.horse&&h32(actor+0x380)==hc.horse_id;horse_unref();
        if(!same) {end_request("horse identity changed");goto done;}
        if(hc_dist2(at,hc.goal)<16.f) {
            if(!hc.close_since)hc.close_since=now;
            if(now-hc.close_since>2*HC_NS)end_request("horse arrived");
        }else hc.close_since=0;
        if(now-hc.started>35*HC_NS)end_request("approach ended; native AI retained");
    }
done:
    *c=saved;rt_fpcr_sync(c);hc_release();
}
static void hc_gate(Cpu *c) {
    if(hc_get_phase()!=HC_CREATE||!hc_take())return;
    uint64_t manager=c->x[20],now=plat_now_ns();
    if(manager==hc.manager&&h64(manager+0xc8)==hc.request&&
        (int32_t)h32(manager+0x108)==hc.index&&(c->x[8]&0x10)) {
        HcVec player_pos;Cpu saved=*c;
        int allowed=same_player(hc.player)&&read_vec(hc.player+0x2b4,&player_pos)&&player_outdoors(c,hc.player,player_pos)&&
            native_layer(c,hc.spawn)==1;
        if(!allowed)hc.activation_rejected=1;
        // Recheck real collision after asynchronous loading, just before reveal.
        if(allowed&&playing()&&hc_hidden(hc.spawn,camera_now(),now)&&arrival_physics(c,hc.spawn,hc.goal)) {
            allowed=0;hc.activation_rejected=1;
        }
        *c=saved;rt_fpcr_sync(c);
        if(allowed&&now-hc.started<20*HC_NS&&same_player(hc.player)&&
            read_vec(hc.player+0x2b4,&player_pos)&&hc_dist2(player_pos,hc.goal)<=144.f&&
            playing()&&hc_hidden(hc.spawn,camera_now(),now)) {
            // Only the local copy read by the native activation guard changes.
            // Original activation still moves the request to the owned handle.
            c->x[8]|=0x800;hc_set_phase(HC_APPEAR);hc.started=now;
            rt_log("horse call: assets ready; off-camera activation accepted");
        } else if(!hc.wait_logged) {
            hc.wait_logged=1;rt_log("horse call: assets ready; waiting for arrival point to leave camera");
        }
    }
    hc_release();
}
static void hc_capture(Cpu *c) {
    uint64_t component=c->x[19];
    if(!mem_guest_readable(component+0xe8,0x40))return;
    double eye[3],target[3];memcpy(eye,(void *)(uintptr_t)(component+0xe8),24);
    memcpy(target,(void *)(uintptr_t)(component+0x110),24);
    if(eye[0]==0&&eye[1]==0&&eye[2]==10&&target[0]==0&&target[1]==0&&target[2]==0)return;
    HcCamera cam={{(float)eye[0],(float)eye[1],(float)eye[2]},
        {(float)(target[0]-eye[0]),(float)(target[1]-eye[1]),(float)(target[2]-eye[2])},plat_now_ns(),0,0};
    if(mem_guest_readable(component+0x13c,8)) {
        memcpy(&cam.fovy,(void *)(uintptr_t)(component+0x13c),4);
        memcpy(&cam.aspect,(void *)(uintptr_t)(component+0x140),4);
    }
    const unsigned char *page=rt_patch_page();
    if(page&&rt_patch_enabled(rt_patch_set("fov"))) {
        float factor;memcpy(&factor,page+60,4);cam.fovy*=factor;
    }
    if(page&&rt_patch_enabled(rt_patch_set("aspect")))memcpy(&cam.aspect,page+56,4);
    if(!hc_finite(cam.eye)||!hc_finite(cam.forward))return;
    float n=sqrtf(hc_dist2(cam.forward,(HcVec){0}));if(n<.01f)return;
    cam.forward.x/=n;cam.forward.y/=n;cam.forward.z/=n;
    plat_mutex_lock(&hc_camera_lock);hc_camera=cam;plat_mutex_unlock(&hc_camera_lock);
    if(!__atomic_exchange_n(&hc_camera_seen,1,__ATOMIC_RELAXED))
        rt_log("horse call: camera captured; eye=(%.1f %.1f %.1f) fovy_rad=%.3f aspect=%.3f",cam.eye.x,cam.eye.y,cam.eye.z,cam.fovy,cam.aspect);
}
static void hc_target(Cpu *c,unsigned input_offset) {
    if(hc_get_phase()!=HC_APPROACH||!hc_take())return;
    uint64_t node=c->x[0],actor=node_actor(node);
    if(actor==hc.horse&&h32(actor+0x380)==hc.horse_id&&
        h32(h64(node+input_offset)&~3ull)==1) {
        uint64_t component=h64(h64(actor+0x228)+0x4b0),slot=component+0x28+0xe8;
        // Target slot 1 is the horse's follow-player target. Only its transient
        // cached position/velocity are overridden; identity, rotation and other
        // targets remain native. Both following queries see the same goal.
        if(component&&mem_guest_readable(slot,0xe8)&&*((unsigned char *)(uintptr_t)(slot+0xe2))==2) {
            memcpy((void *)(uintptr_t)(slot+0x20),&hc.goal,sizeof hc.goal);
            memset((void *)(uintptr_t)(slot+0x50),0,sizeof(HcVec));
        }
    }
    hc_release();
}
static void hc_target_info(Cpu *c) { hc_target(c,0x20); }
static void hc_follow_info(Cpu *c) { hc_target(c,0x38); }

#if defined(RT_PATCH_PAGE) && !defined(HC_TEST)
__attribute__((constructor)) static void register_horse_call(void) {
    if(rt_game_version!=143)return;
    rt_register_host(RT_PATCH_PAGE+0xd40,hc_whistle);
    rt_register_host(RT_PATCH_PAGE+0xd50,hc_capture);
    rt_register_host(RT_PATCH_PAGE+0xd60,hc_tick);
    rt_register_host(RT_PATCH_PAGE+0xd70,hc_gate);
    rt_register_host(RT_PATCH_PAGE+0xd80,hc_target_info);
    rt_register_host(RT_PATCH_PAGE+0xd90,hc_follow_info);
}
void f_7003adfd40(Cpu *c) { hc_whistle(c); }
void f_7003adfd50(Cpu *c) { hc_capture(c); }
void f_7003adfd60(Cpu *c) { hc_tick(c); }
void f_7003adfd70(Cpu *c) { hc_gate(c); }
void f_7003adfd80(Cpu *c) { hc_target_info(c); }
void f_7003adfd90(Cpu *c) { hc_follow_info(c); }
#endif

int horse_call_refresh(void) {
    if (rt_game_version != 143) return 0;
    static int set = -2;
    if (set == -2) set = rt_patch_set("horsecall");
    if (set >= 0) {
        int requested = hc_on();
        int pending = !requested && (__atomic_load_n(&hc_busy, __ATOMIC_ACQUIRE) || hc_get_phase() != HC_IDLE);
        if (rt_patch_enabled(set) != (requested || pending)) rt_patch_switch(set, requested || pending);
        return pending;
    }
    return 0;
}
