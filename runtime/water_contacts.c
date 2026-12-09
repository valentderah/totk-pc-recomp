// Ordinary water in retail 1.4.3. The host observes active Phive bodies only during their native
// contact callbacks. Identity keys retained between calls are compared, never dereferenced.
#include "host.h"
#include "water_field.h"
#include "platform/platform.h"
#include <math.h>
#include <string.h>
#if __has_include("patches.h")
#include "patches.h"
#endif
#if defined(RT_PATCH_PAGE)
#define BASE UINT64_C(0x7000000000)
#define PTR(p) ((uint64_t)(uintptr_t)(p))

struct Pair {uint64_t body, record, source; int64_t time,exact,character;};
static struct Pair bindings[256];
static PlatMutex bindings_lock=PLAT_MUTEX_INIT;
static _Thread_local struct Pair current;
static int noticed_rigid, noticed_character;
static float flt(uint64_t a) {float v; memcpy(&v,(const void *)(uintptr_t)a,sizeof v); return v;}
static uint32_t u32(uint64_t a) {uint32_t v; memcpy(&v,(const void *)(uintptr_t)a,sizeof v); return v;}
static WaterVec origin(uint64_t b) {return (WaterVec){flt(b+0xa4),flt(b+0xb4),flt(b+0xc4)};}
static unsigned bucket(uint64_t body) {return (unsigned)((body>>5)^(body>>16))&255;}

// EquipmentUser holds generation-checked handles to the gear carried by Player. Compare
// rigid-body identities so a loose weapon, projectile or other actor can still disturb water.
static uint64_t ptr_at(uint64_t owner,size_t offset) {
    uint64_t p=0;
    return owner && plat_mem_read(owner+offset,&p,sizeof p) ? p : 0;
}
static uint64_t primary_body(uint64_t actor) {
    uint64_t physics=ptr_at(ptr_at(actor,0x228),0x50);
    uint64_t primary=ptr_at(ptr_at(ptr_at(physics,0x20),0x10),8);
    return ptr_at(primary,0x18);
}
static uint64_t equipment_body(uint64_t entry) {
    uint64_t holder=ptr_at(entry,8), actor=ptr_at(holder,0x40);
    uint32_t id, generation, state;
    if(!actor || !plat_mem_read(entry+0x10,&id,4) || id==UINT32_MAX ||
       !plat_mem_read(holder+0x48,&generation,4) || generation!=id ||
       !plat_mem_read(actor+0x24,&state,4) || state<2 || (state>=7 && state<12)) return 0;
    uint64_t body=primary_body(actor);
    return ptr_at(holder,0x40)==actor && plat_mem_read(holder+0x48,&generation,4) &&
           generation==id && ptr_at(entry,8)==holder && plat_mem_read(entry+0x10,&generation,4) &&
           generation==id ? body : 0;
}
static int carried_equipment(uint64_t body,int64_t us) {
    static _Thread_local uint64_t carried[8];
    static _Thread_local int64_t sampled=-1;
    if(sampled<0 || us<sampled || us-sampled>=16000) {
        uint64_t equipment=ptr_at(ptr_at(frame_player_actor(),0x228),0x230);
        for(unsigned i=0;i<8;i++)
            carried[i]=equipment ? equipment_body(equipment+0x20+0x18*i) : 0;
        sampled=us;
    }
    for(unsigned i=0;i<8;i++) if(carried[i]==body) return 1;
    return 0;
}

// The controller can cancel its vertical velocity before publishing a water contact.
// Keep a short approach measurement for the player's own body, including airborne frames.
static struct { uint64_t actor,body; int64_t time,fall,last_native; WaterVec p; float speed,from_y; } player;
static void observe(WaterContact in,int64_t t,float down,int native);

static void player_clip(uint64_t body,WaterVec feet,int64_t t) {
    // This is the controller's current Phive clip, also used by the native swim update.
    // The render thread only copies checked data. It never calls into guest physics.
    uint64_t record=ptr_at(body,0x208);
    unsigned char data[0xc8];
    if(!record || !plat_mem_read(record,data,sizeof data) || ptr_at(body,0x208)!=record) return;
    uint64_t source,owner,r=PTR(data);
    memcpy(&source,data+0xb0,sizeof source);
    memcpy(&owner,data+0xc0,sizeof owner);
    float level=flt(r+0x40), wet=flt(r+0x1c), total=flt(r+0x30);
    if(owner!=body || u32(r+0x98)!=38 || !(flt(r+0x4c)>.5f && flt(r+0x34)>0 && wet>0 && total>0) ||
       !(feet.y<level+.55f && feet.y>level-2.2f)) return;
    if(!source) {
        plat_mutex_lock(&bindings_lock);
        struct Pair pair=bindings[bucket(body)];
        plat_mutex_unlock(&bindings_lock);
        if(pair.body!=body || pair.record!=record || t<pair.time || t-pair.time>250000) return;
        source=pair.source;
    }
    float vy=0;
    if(!plat_mem_read(body+0xfc,&vy,sizeof vy)) return;
    WaterContact in={source,body,38,feet,level,wet,total};
    in.top=NAN;
    observe(in,t,-vy,0);
}

void water_player_frame(int enabled) {
    static int64_t last=-1;
    int64_t t=frame_step_world_us();
    if(enabled && last>=0 && t>=last && t-last<25000) return;
    if(!enabled && last<0) return;
    last=enabled ? t : -1;
    uint64_t actor=enabled && t>=0 ? frame_player_actor() : 0;
    WaterVec p={0};
    uint64_t body=actor && plat_mem_read(actor+0x2b4,&p,sizeof p) ? primary_body(actor) : 0;
    plat_mutex_lock(&bindings_lock);
    float dt=(t-player.time)*1.e-6f;
    if(!body || body!=player.body || actor!=player.actor || !isfinite(p.x+p.y+p.z) ||
       dt<=0 || dt>.15f || hypotf(p.x-player.p.x,p.z-player.p.z)>1.f+70.f*dt ||
       fabsf(p.y-player.p.y)>.35f+90.f*dt) {
        player.speed=0;
        player.last_native=-1000000;
    } else {
        float down=(player.p.y-p.y)/dt;
        if(down>=1.5f) {
            player.fall=t;
            player.from_y=player.p.y;
            player.speed=fminf(down,75.f);
        } else if(t-player.fall>150000 || down < -1.5f) player.speed=0;
    }
    player.body=body; player.actor=actor; player.p=p; player.time=t;
    int sample=body && t-player.last_native>80000;
    plat_mutex_unlock(&bindings_lock);
    if(sample) player_clip(body,p,t);
}

static void observe(WaterContact input,int64_t t,float speed,int native) {
    plat_mutex_lock(&bindings_lock);
    int is_player=input.body==player.body;
    if(is_player && native) player.last_native=t;
    if(is_player && player.speed>0 && t>=player.fall && t-player.fall<=150000 &&
       player.from_y>=input.level-.5f && fabsf(player.p.y-input.level)<3.f)
        speed=fmaxf(speed,player.speed);
    plat_mutex_unlock(&bindings_lock);
    input.entry_speed=speed;
    if(water_observe(input,t)) {
        static int logged[2];
        if(!__atomic_exchange_n(&logged[is_player],1,__ATOMIC_RELAXED))
            rt_log("water physics: first %s surface entry, %.2f m/s down, %.3f cubic metres",
                   is_player ? "player" : "body",speed,input.total_volume);
    }
}

static _Thread_local WaterBox shape;
static _Thread_local int have_shape;
static void capture_shape(Cpu *c) {
    if(current.body!=c->x[21] || !current.source) return;
    memcpy(&shape,(void *)(uintptr_t)(c->sp+0x38),sizeof shape);
    have_shape=1;
}
static void extent(WaterContact *input,WaterBox box,uint64_t body) {
    float matrix[12],centre[3]={0},size[3];
    memcpy(matrix,(void *)(uintptr_t)(body+0x98),sizeof matrix);
    for(int k=0;k<3;k++) {
        size[k]=.5f*(box.max[k]-box.min[k]);
        if(!isfinite(size[k]) || size[k]<=0 || size[k]>250.f) return;
    }
    float vertical=0;
    for(int row=0;row<3;row++) {
        centre[row]=matrix[4*row+3];
        for(int k=0;k<3;k++) centre[row]+=.5f*(box.max[k]+box.min[k])*matrix[4*row+k];
    }
    for(int k=0;k<3;k++) {
        float a=matrix[k]*size[k],b=matrix[8+k]*size[k];
        input->xx+=a*a; input->xz+=a*b; input->zz+=b*b;
        vertical+=fabsf(matrix[4+k])*size[k];
    }
    input->position=(WaterVec){centre[0],centre[1],centre[2]};
    input->top=centre[1]+vertical;
}
static void remember_exact(uint64_t body,int64_t t) {
    plat_mutex_lock(&bindings_lock);
    struct Pair *p=&bindings[bucket(body)];
    if(p->body==body) p->exact=t;
    plat_mutex_unlock(&bindings_lock);
}

static void capture(Cpu *c,uint64_t record,uint64_t body,uint64_t source) {
    int64_t t=frame_step_world_us();
    current=(struct Pair){0}; have_shape=0;
    if(t<0 || !source || !body || !record || u32(record+0x98)!=38 || carried_equipment(body,t)) return;
    current=(struct Pair){body,record,source,t};
    plat_mutex_lock(&bindings_lock);
    struct Pair previous=bindings[bucket(body)];
    int same=previous.body==body && previous.record==record && previous.source==source && t>=previous.time;
    current.exact=same ? previous.exact : -1000000;
    current.character=same ? previous.character : -1;
    bindings[bucket(body)]=current;
    plat_mutex_unlock(&bindings_lock);
    if(water_needs_bounds(source,t)) {
        // World AABB from the native water-surface path. The particle clip uses its
        // local-space sibling. The source collider is still owned by Phive here.
        // rt_call can change volatile registers: isolate them from the interrupted function.
        Cpu local=*c;
        WaterBox box={{INFINITY,INFINITY,INFINITY},{-INFINITY,-INFINITY,-INFINITY}};
        rt_call(&local,BASE+0x29a99bc,2,source,PTR(&box));
        water_boundary(source,box,t);
    }
}
static void rigid_source(Cpu *c) {capture(c,c->x[24],c->x[20],c->x[21]);}

static int rigid_match(Cpu *c) {
    return current.source && current.record+0x10==c->x[21] && current.body==c->x[19] &&
           u32(c->x[21]+0x88)==38 && flt(c->x[21]+0x3c)>.50f;
}
static void report_volume(Cpu *c) {
    if(!rigid_match(c)) return;
    uint64_t r=c->x[21];
    WaterContact input={current.source,current.body,38,origin(current.body),flt(r+0x30),flt(r+0xc),flt(r+0x20)};
    int64_t t=frame_step_world_us();
    input.top=NAN;
    if(have_shape) extent(&input,shape,current.body);
    // The native clip measured the undisturbed volume. Only free rigid bodies receive
    // wave buoyancy. The character controller and the next observation retain the stock waterline.
    float h=water_sample(current.source,input.position,input.level,t);
    observe(input,t,-flt(current.body+0xfc),1); remember_exact(current.body,t);
    float ratio=flt(r+0x24), volume=input.total_volume;
    if(!c->x[26] && isfinite(h) && volume>.0001f && ratio>0 && ratio<1) {
        float depth=2.f*(input.top-input.position.y);
        if(!isfinite(depth) || depth<.06f) depth=fmaxf(.10f,cbrtf(volume));
        float adjustment=fminf(.065f,fmaxf(-.065f,h)) / depth;
        float displaced=fminf(1.f,fmaxf(0,ratio+adjustment));
        memcpy((void *)(uintptr_t)(r+0x24),&displaced,sizeof displaced);
    }
    if(!__atomic_exchange_n(&noticed_rigid,1,__ATOMIC_RELAXED))
        rt_log("water physics: first native rigid-body displacement, submerged %.4f of %.4f cubic metres",input.wet_volume,input.total_volume);
}
static void observe_character(Cpu *c,struct Pair pair,int64_t t) {
    uint64_t record=pair.record, body=pair.body;
    if(!pair.source || !(flt(record+0x4c)>.5f) || pair.character==t || t-pair.exact<=80000) return;
    // Shape and surface are already valid in the producer. Some controller paths
    // skip the later copy entirely; others only expose the current water record there.
    Cpu local=*c;
    WaterBox bounds={{0}};
    rt_call(&local,BASE+0x72aadc,2,body,PTR(&bounds));
    WaterContact in={pair.source,body,38,origin(body),flt(record+0x40)};
    in.top=NAN;
    extent(&in,bounds,body);
    float half=in.top-in.position.y;
    if(!(half>.01f && half<12.f)) return;
    float fraction=fminf(1.f,fmaxf(0,(in.level-in.position.y+half)/(2.f*half)));
    float volume=(bounds.max[0]-bounds.min[0])*(bounds.max[1]-bounds.min[1])*(bounds.max[2]-bounds.min[2]);
    in.total_volume=.52f*volume;
    in.wet_volume=in.total_volume*fraction;
    observe(in,t,-flt(body+0xfc),1);
    plat_mutex_lock(&bindings_lock);
    struct Pair *p=&bindings[bucket(body)];
    if(p->body==body && p->source==pair.source && p->record==record) p->character=t;
    plat_mutex_unlock(&bindings_lock);
    if(!__atomic_exchange_n(&noticed_character,1,__ATOMIC_RELAXED))
        rt_log("water physics: first character controller on an ordinary-water surface");
}
static void character_source(Cpu *c) {
    capture(c,c->x[23],c->x[20],c->x[21]);
    if(current.source) observe_character(c,current,current.time);
}
static void character_contact(Cpu *c) {
    uint64_t record=c->x[23], body=c->x[22];
    int64_t t=frame_step_world_us();
    if(t<0 || !body || !record || u32(record+0x98)!=38 || carried_equipment(body,t)) return;
    plat_mutex_lock(&bindings_lock);
    struct Pair pair=bindings[bucket(body)];
    plat_mutex_unlock(&bindings_lock);
    if(pair.body!=body || pair.record!=record || t<pair.time || t-pair.time>250000) {
        // The native collision writer stores the selected water body in this field.
        // Its value is an identity only and can already have been cleared by the next step.
        uint64_t source=ptr_at(record,0xb0);
        if(!source) return;
        pair=(struct Pair){body,record,source,t,-1000000,-1};
    }
    observe_character(c,pair,t);
}
static int logged_arrow, logged_impact;
static void contact_impact(Cpu *c) {
    uint64_t r=c->x[13],water=c->x[21],body=c->x[23];
    if(!water || !body || u32(r+0x98)!=38) return;
    WaterVec p; memcpy(&p,(void *)(uintptr_t)(r+0x3c),sizeof p);
    WaterVec n; memcpy(&n,(void *)(uintptr_t)(r+0x48),sizeof n);
    float speed=fabsf(n.x*flt(body+0xf8)+n.y*flt(body+0xfc)+n.z*flt(body+0x100));
    if(fabsf(n.y)<.45f || !isfinite(speed) || speed<1.25f) return;
    // Query a still-owned body directly. Keep separate storage for native volatile registers.
    int64_t t=frame_step_world_us();
    if(t<0 || carried_equipment(body,t) || !water_new_collision(body,water,t)) return;
    WaterBox box={{0}};
    Cpu local=*c;
    rt_call(&local,BASE+0x72aadc,2,body,PTR(&box));
    float size=(box.max[0]-box.min[0])*(box.max[1]-box.min[1])*(box.max[2]-box.min[2]);
    water_impact(water,body,p,speed,size,t);
    if(!__atomic_exchange_n(&logged_impact,1,__ATOMIC_RELAXED))
        rt_log("water physics: first independent world collision, normal speed %.2f",speed);
}
static void arrow_hit(Cpu *c,WaterVec p) {
    uint64_t shot=c->x[19];
    float speed=fabsf(flt(shot+0x108)*flt(shot+0x118));
    // The sweep is the impact itself. Even an almost horizontal arrow transfers some energy
    // through the shaft. Its normal component sets the size of the disturbance above that floor.
    water_impact(UINT64_MAX,shot,p,fmaxf(2.0f,speed),.009f,frame_step_world_us());
    if(!__atomic_exchange_n(&logged_arrow,1,__ATOMIC_RELAXED))
        rt_log("water physics: first ordinary-water projectile hit at %.2f %.2f %.2f",p.x,p.y,p.z);
}
static void arrow_list(Cpu *c) {
    uint64_t h=c->x[2], offset=c->x[3]; // selected side of this contact
    if((offset!=0x18 && offset!=0x28) || u32(h+offset)!=38) return;
    WaterVec p; memcpy(&p,(void *)(uintptr_t)h,sizeof p); arrow_hit(c,p);
}
static void arrow_sweep(Cpu *c) {
    if((uint32_t)c->x[8]!=38) return;
    WaterVec p; memcpy(&p,(void *)(uintptr_t)(c->x[19]+0x120),sizeof p); arrow_hit(c,p);
}

#define WATER_HOOK(slot,fn) void f_7003adf##slot(Cpu *c) {fn(c);}
WATER_HOOK(c70,capture_shape)
WATER_HOOK(c80,contact_impact)
WATER_HOOK(b60,arrow_list)
WATER_HOOK(b70,arrow_sweep)
WATER_HOOK(c20,rigid_source)
WATER_HOOK(c40,report_volume)
WATER_HOOK(c50,character_contact)
WATER_HOOK(c60,character_source)
__attribute__((constructor)) static void register_water(void) {
    if(rt_game_version!=143) return;
    rt_register_host(RT_PATCH_PAGE+0xc70,capture_shape);
    rt_register_host(RT_PATCH_PAGE+0xc80,contact_impact);
    rt_register_host(RT_PATCH_PAGE+0xb60,arrow_list);
    rt_register_host(RT_PATCH_PAGE+0xb70,arrow_sweep);
    rt_register_host(RT_PATCH_PAGE+0xc20,rigid_source);
    rt_register_host(RT_PATCH_PAGE+0xc40,report_volume);
    rt_register_host(RT_PATCH_PAGE+0xc50,character_contact);
    rt_register_host(RT_PATCH_PAGE+0xc60,character_source);
}
#else
void water_player_frame(int enabled) {(void)enabled;}
#endif
