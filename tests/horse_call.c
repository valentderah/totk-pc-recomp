// CPU-only integration fixtures. Includes the actual runtime implementation;
// guest calls are explicit bounded mocks, never a loaded game or renderer.
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
static unsigned char *test_main;
#define HC_MAIN ((uint64_t)(uintptr_t)test_main)
#define HC_TEST 1
#include "../runtime/horse_call.c"

const int rt_game_version=143;
static uint64_t now;
static int ui,enabled=1,loaded,record=2,record_count=5,valid_record=1;
static int creates,warps,calls,queries,cancels,face_refs,actor_refs,material,path_ok,cancel_ok;
static int cliff,foot_hole,select_during_query,ref_live=1;
static unsigned char manager_mem[0x500],root_mem[0x100],player_mem[0x500],horse_mem[0x500];
static unsigned char data_mem[0x1000],world_mem[0x200],request_mem[0x100],vtable_mem[0x30];
static unsigned char camera_mem[0x240];
static unsigned char player_node[0x100],player_ai[0x40],player_tree[0x220];
static unsigned char horse_node[0x100],horse_ai[0x40],horse_tree[0x220],horse_comps[0x600],target_comps[0x1200];
static unsigned char native_mem[0x10000],player_comps[0x600];
static int layer=1,spawn_layer=1,physical_block;
static float cave_rate,solid_y,open_radius;
static HcVec creation_pos;
static int slot=1;
static char actor_name[]="GameRomHorse";
static unsigned checks;
static int fov_on,aspect_on;
static unsigned char patch_page[64];
static char last_log[640];
static void put64(void *base,size_t off,uint64_t v) {memcpy((char *)base+off,&v,8);}
static void put32(void *base,size_t off,uint32_t v) {memcpy((char *)base+off,&v,4);}
static void putpos(void *base,size_t off,HcVec p) {memcpy((char *)base+off,&p,12);}
#define REQUIRE(x) do {checks++;if(!(x)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);exit(1);}}while(0)
uint64_t plat_now_ns(void) {return now;}
void plat_mutex_lock(PlatMutex *p) {(void)p;}
void plat_mutex_unlock(PlatMutex *p) {(void)p;}
int menu_is_open(void) {return ui;}
int menu_ui_open(const char *s) {(void)s;return 0;}
int menu_ui_focus(char *s,size_t n,uint64_t *p) {(void)s;(void)n;(void)p;return 0;}
int rt_patch_set(const char *s) {
    if(!strcmp(s,"fov"))return 2;if(!strcmp(s,"aspect"))return 3;
    REQUIRE(!strcmp(s,"horsecall"));return 1;
}
int cfg_bool(const char *key) { REQUIRE(!strcmp(key,"TOTK_HORSE_CALL")); return enabled; }
static int active_switch;
void rt_patch_switch(int set, int value) { REQUIRE(set==1); active_switch=value; }
int rt_patch_enabled(int s) {return s==2?fov_on:s==3?aspect_on:active_switch;}
void *rt_patch_page(void) {return patch_page;}
void rt_log(const char *fmt,...) {
    va_list ap;va_start(ap,fmt);vsnprintf(last_log,sizeof last_log,fmt,ap);va_end(ap);
}
int mem_guest_readable(uint64_t a,uint64_t n) {
    if(!a||a<0x10000||n>0x2000)return 0;
    struct {uint64_t p;size_t n;} regions[]={
        {HP(test_main),0x3ae0000},{HP(native_mem),sizeof native_mem},{HP(player_comps),sizeof player_comps},{HP(manager_mem),sizeof manager_mem},{HP(root_mem),sizeof root_mem},
        {HP(player_mem),sizeof player_mem},{HP(horse_mem),sizeof horse_mem},{HP(data_mem),sizeof data_mem},
        {HP(world_mem),sizeof world_mem},{HP(request_mem),sizeof request_mem},{HP(vtable_mem),sizeof vtable_mem},
        {HP(player_node),sizeof player_node},{HP(player_ai),sizeof player_ai},{HP(player_tree),sizeof player_tree},
        {HP(horse_node),sizeof horse_node},{HP(horse_ai),sizeof horse_ai},{HP(horse_tree),sizeof horse_tree},
        {HP(horse_comps),sizeof horse_comps},{HP(target_comps),sizeof target_comps},
        {HP(camera_mem),sizeof camera_mem},{HP(&slot),sizeof slot},{HP(actor_name),sizeof actor_name},{HP(hc_scratch),sizeof *hc_scratch}};
    for(unsigned i=0;i<sizeof regions/sizeof regions[0];i++)
        if(a>=regions[i].p&&a-regions[i].p<=regions[i].n&&n<=regions[i].n-(a-regions[i].p))return 1;
    return 0;
}
void *mem_kernel_alloc(uint64_t n,uint64_t align) {(void)align;return calloc(1,(size_t)n);}
static void release_face(void) {REQUIRE(face_refs>0);--face_refs;}
uint64_t rt_call(Cpu *c,uint64_t fn,int n,...) {
    uint64_t args[8]={0};va_list ap;va_start(ap,n);
    for(int i=0;i<n;i++)args[i]=va_arg(ap,uint64_t);va_end(ap);
    uint64_t ret=1;int floating=0;
    switch(fn-HC_MAIN) {
    case 0x401ad0: {
        REQUIRE(args[1]==1);HcVec *p=(void *)(uintptr_t)args[0];
        ret=hc_dist2(*p,(HcVec){0})<150.f?(uint32_t)layer:(uint32_t)spawn_layer;break;
    }
    case 0x72a940: floating=1;break;
    case 0x1cfb0d0:
        REQUIRE(args[0]==HP(player_mem)||args[0]==HP(horse_mem));
        put64((void *)(uintptr_t)c->x[8],0,7);break;
    case 0x2b6900: {
        HcVec a=*(HcVec *)(uintptr_t)args[0],b=*(HcVec *)(uintptr_t)args[1];
        unsigned char *q=(void *)(uintptr_t)args[2];
        REQUIRE(args[4]==0x20&&args[5]==0&&h32(args[2]+0x84)==0);
        REQUIRE(h64(args[2])==HC_MAIN+0x361da20&&h64(args[2]+0x60)==args[2]+0x128);
        REQUIRE(h64(args[2]+0x128)==HC_MAIN+0x39294a0);
        ret=0;HcVec at=b,normal={0,1,0};
        if(a.y>solid_y&&b.y<solid_y){float t=(a.y-solid_y)/(a.y-b.y);at=(HcVec){a.x+(b.x-a.x)*t,solid_y,a.z+(b.z-a.z)*t};ret=1;}
        if(physical_block==1&&a.y<3&&b.y>=3){at=a;at.y=3;normal=(HcVec){0,-1,0};ret=1;}
        if(physical_block==2&&fabsf(a.y-b.y)<.1f&&hc_dist2(a,b)>1){ret=1;}
        if(ret){memcpy(q+0x24,&at,12);memcpy(q+0x30,&normal,12);}break;
    }
    case 0x89f9b0:REQUIRE(args[0]==HP(root_mem)&&args[1]==21);ret=HP(manager_mem);break;
    case 0xc1eb70:ret=HC_MAIN+0x100;break;
    case 0x1000:REQUIRE(args[0]==HP(manager_mem));ret=args[0];break;
    case 0x1b2f20:REQUIRE(args[0]==HP(manager_mem)+0x68);ret=loaded;break;
    case 0x1afbe4:
        REQUIRE(args[0]==HP(manager_mem)+0x68);REQUIRE(c->x[8]==HP(hc_scratch->ref));
        put64(hc_scratch->ref,0,loaded?HP(horse_mem):0);hc_scratch->ref[8]=loaded;
        if(loaded){put32(horse_mem,0x1b0,h32(HP(horse_mem)+0x1b0)+1);actor_refs++;}break;
    case 0x2ae6b54:ret=loaded&&ref_live;break;
    case 0x61fdd0:
        REQUIRE(args[0]==HP(data_mem)&&args[2]==0x1234);
        *(int32_t *)(uintptr_t)args[1]=record;break;
    case 0x982b50:
        REQUIRE(args[0]==HP(data_mem)&&args[2]==0x5678);
        *(int32_t *)(uintptr_t)args[1]=record_count;break;
    case 0x982270: {
        REQUIRE(args[0]==HP(manager_mem)&&args[2]==(uint64_t)record);
        unsigned char *p=(void *)(uintptr_t)args[1];
        REQUIRE(h64(HP(p)+8)==HP(p)+20&&h32(HP(p)+16)==16);
        put64(p,0,HP(actor_name));p[20]='E';p[21]=0;put32(p,0x38,5);put32(p,0x3c,7);
        float f=.9f;memcpy(p+0x50,&f,4);put32(p,0x54,1);put32(p,0x58,1);ret=valid_record;break;
    }
    case 0xaecef4:face_refs++;break;
    case 0xaece1c:release_face();break;
    case 0xc67df8: {
        queries++;HcSurfaceRequest *q=(void *)(uintptr_t)args[1];
        REQUIRE(q->character==2&&q->filter==0&&q->start.y>q->end.y&&args[0]==HP(world_mem));
        HcVec p=q->start;p.y=cliff?12:0;
        memcpy((void *)(uintptr_t)args[2],&p,12);
        put32((void *)(uintptr_t)args[3],0x40,(unsigned)material<<26);
        if(select_during_query)record=3;
        if(foot_hole&&(queries%4)==0)ret=0;
        if(open_radius>0 && hypotf(p.x,p.z)>open_radius)ret=0;
        break;
    }
    case 0x3d77dc: {
        HcRouteRequest *q=(void *)(uintptr_t)args[1];HcNavResult *r=(void *)(uintptr_t)args[2];
        REQUIRE(q->character==2&&q->radius>=1.f&&q->filter==0&&q->search==1);
        r->points[2]=q->end;r->face[80]=(unsigned char)path_ok;ret=path_ok;break;
    }
    case 0x1fbdb90:
        REQUIRE(args[0]==HP(manager_mem)&&args[1]==(uint64_t)record);
        REQUIRE(args[3]==0&&args[4]==0&&args[5]==0);
        REQUIRE(!h64(HP(manager_mem)+0xc8));creates++;loaded=0;
        float *matrix=(void *)(uintptr_t)args[2];creation_pos=(HcVec){matrix[3],matrix[7],matrix[11]};
        put64(manager_mem,0xc8,HP(request_mem));put32(manager_mem,0x108,(uint32_t)record);
        put32(manager_mem,0x338,0x11);ret=0;break; // native void, return value deliberately zero
    case 0x1fc06a4: {
        REQUIRE(loaded&&args[0]==HP(manager_mem));warps++;
        float *m=(void *)(uintptr_t)args[1];putpos(horse_mem,0x2b4,(HcVec){m[3],m[7],m[11]});break;
    }
    case 0x1fc04c0: {
        float f;memcpy(&f,&c->v[0],4);
        REQUIRE(args[0]==HP(manager_mem)&&args[1]==HP(player_mem)&&f==500.f);calls++;break;
    }
    case 0x2bb7a60:case 0x2bb7a70:REQUIRE(args[0]==HP(manager_mem)+0x18);break;
    case 0x97df04:
        REQUIRE(args[0]==HP(manager_mem)+0xc8&&args[1]==1);cancels++;
        if(cancel_ok)put64(manager_mem,0xc8,0);ret=cancel_ok;break;
    default:fprintf(stderr,"Unmocked native call %llx\n",(unsigned long long)(fn-HC_MAIN));exit(1);
    }
    // Deliberately clobber volatile guest registers to verify hook isolation.
    for(unsigned i=0;i<=18;i++)c->x[i]=0xdead0000+i;
    c->nzcv=0x90000000;c->v[0]=0xeeee;if(floating)memcpy(&c->v[0],&cave_rate,4);c->x[0]=ret;return ret;
}
static void fresh_camera(void) {
    hc_camera=(HcCamera){{0,2,5},{0,0,-1},now,.872664626f,16.f/9.f};
}
static Cpu cpu(void) {
    Cpu c={0};for(int i=0;i<32;i++)c.x[i]=0x100+i;
    c.x[19]=HP(player_node);return c;
}
static void reset(void) {
    REQUIRE(face_refs==0);hc_set_phase(HC_IDLE);hc_busy=0;
    memset(&hc,0,sizeof hc);memset(manager_mem,0,sizeof manager_mem);
    memset(horse_mem,0,sizeof horse_mem);memset(target_comps,0,sizeof target_comps);
    memset(native_mem,0,sizeof native_mem);memset(player_comps,0,sizeof player_comps);
    layer=spawn_layer=1;physical_block=0;cave_rate=solid_y=0;creation_pos=(HcVec){NAN,NAN,NAN};
    put64(test_main,0x395dff0,HP(native_mem));put64(native_mem,0,HP(data_mem));
    put64(data_mem,0xc20,HP(native_mem)+0x7000);put32(data_mem,0xc2c,1);
    put64(test_main,0x395dc20,HP(native_mem)+0x1000);put64(native_mem,0x1000,HP(native_mem)+0x2000);
    put64(native_mem,0x20b8,HP(native_mem)+0x3000);put64(native_mem,0x3000,HP(native_mem)+0x4000);
    put64(native_mem,0x3218,HP(native_mem)+0x6000);put64(native_mem,0x3028,HP(native_mem)+0x5000);
    put64(native_mem,0x5150,HP(native_mem)+0x6000);put64(native_mem,0x4270,HC_MAIN+0x10020);
    put64(native_mem,0x4290,HC_MAIN+0x10028);put64(test_main,0x3a83968,HP(native_mem)+0x8000);
    put64(player_mem,0x228,HP(player_comps));put64(player_comps,0x518,HP(native_mem)+0x9000);
    put64(native_mem,0x9018,HP(player_mem));
    put64(test_main,0x395dac0,HP(native_mem)+0xa000);
    unsigned offsets[]={0,0x18,0x48,0xc8,0xc0,0xe0};
    for(unsigned j=0;j<6;j++)put64(native_mem,0xa000+offsets[j],HP(native_mem)+0xa000);
    put64(player_comps,0x50,HP(native_mem)+0xb000);put64(horse_comps,0x50,HP(native_mem)+0xb000);
    unsigned chain[]={0x20,0x10,8,0x18};for(unsigned j=0;j<4;j++)put64(native_mem,0xb000+chain[j],HP(native_mem)+0xb000);
    put64(native_mem,0xb000,HP(native_mem)+0xc000);put64(native_mem,0xc0a0,HC_MAIN+0x10030);
    put64(test_main,0x361da48,HC_MAIN+0x10040);
    now=100*HC_NS;ui=0;enabled=1;loaded=0;record=2;record_count=5;valid_record=1;
    fov_on=aspect_on=0;hc_camera_seen=0;last_log[0]=0;
    material=0;path_ok=1;cliff=foot_hole=select_during_query=0;cancel_ok=1;ref_live=1;
    creates=warps=calls=queries=cancels=actor_refs=0;
    put64(test_main,0x3add238,HP(root_mem));put64(test_main,0x3ad66b0,HP(data_mem));
    put64(test_main,0x3ad5fa0,HP(world_mem));put64(world_mem,0,HP(world_mem));
    put64(manager_mem,0,HP(vtable_mem));put64(vtable_mem,0,HC_MAIN+0x1000);
    put32(manager_mem,0x410,0x1234);put32(manager_mem,0x388,0x5678);
    putpos(player_mem,0x2b4,(HcVec){0,0,0});put32(player_mem,0x380,111);
    putpos(horse_mem,0x2b4,(HcVec){0,0,1000});put32(horse_mem,0x380,222);
    put32(horse_mem,0x1b0,4);
    put64(player_node,8,HP(player_ai));put64(player_ai,8,HP(player_tree));put64(player_tree,0x1f8,HP(player_mem));
    put64(horse_node,8,HP(horse_ai));put64(horse_ai,8,HP(horse_tree));put64(horse_tree,0x1f8,HP(horse_mem));
    put64(horse_mem,0x228,HP(horse_comps));put64(horse_comps,0x4b0,HP(target_comps));
    slot=1;put64(horse_node,0x20,HP(&slot));put64(horse_node,0x38,HP(&slot));
    target_comps[0x28+0xe8+0xe2]=2;fresh_camera();
}
static void whistle(void) {
    Cpu c=cpu();c.x[0]=HP(manager_mem);c.x[1]=HP(player_mem);
    float f=500.f;memcpy(&c.v[0],&f,4);hc_whistle(&c);
    REQUIRE(c.x[30]==HC_MAIN+0x241ba40);
}
static void tick(void) {
    now+=60000000;fresh_camera();Cpu c=cpu(),original=c;hc_tick(&c);
    REQUIRE(!memcmp(&c,&original,offsetof(Cpu,fp_th_s)));
    REQUIRE(!memcmp(c.v,original.v,sizeof c.v));
    REQUIRE(face_refs==0&&h32(HP(horse_mem)+0x1b0)==4);
}
static void activate(void) {
    Cpu c=cpu();c.x[20]=HP(manager_mem);c.x[8]=0x11;hc_gate(&c);
    REQUIRE((c.x[8]&0x810)==0x810&&hc_get_phase()==HC_APPEAR);
    loaded=1;put64(manager_mem,0xc8,0);put32(manager_mem,0x338,1);
    put32(horse_mem,0x380,333);putpos(horse_mem,0x2b4,hc.spawn);tick();REQUIRE(hc_get_phase()==HC_APPROACH&&calls==1);
}
int main(void) {
    test_main=calloc(1,0x3ae0000);REQUIRE(test_main!=NULL);
    reset(); enabled=0; horse_call_refresh(); REQUIRE(!active_switch);
    enabled=1; horse_call_refresh(); REQUIRE(active_switch); whistle();
    enabled=0; horse_call_refresh(); REQUIRE(active_switch);
    hc_set_phase(HC_IDLE); horse_call_refresh(); REQUIRE(!active_switch);
    // Regression: active off-screen horses must never enter the live-body warp
    // path, irrespective of the vertical displacement. No simulated gameplay
    // damage is used: this asserts the actual selected native API and identity.
    for(int height=-400;height<=1200;height+=100) {
        reset();loaded=1;putpos(horse_mem,0x2b4,(HcVec){0,(float)height,1000});
        whistle();tick();
        if(warps||creates!=1) {
            fprintf(stderr,"UNSAFE live-body relocation height=%d warps=%d creates=%d\n",height,warps,creates);return 3;
        }
        REQUIRE(record==2&&record_count==5&&hc_get_phase()==HC_CREATE);
        REQUIRE(fabsf(creation_pos.y-.15f)<.0001f);
        // Multiple whistles while loading do not create extra horses.
        whistle();whistle();REQUIRE(creates==1&&warps==0);activate();
        REQUIRE(hc.horse_id==333&&hc.horse_id!=222&&calls==1);
    }
    // Real terrain, not the approximate navmesh, determines the creation Y.
    for(int sign=-1;sign<=1;sign+=2) {
        reset();loaded=1;solid_y=sign*.55f;whistle();tick();
        REQUIRE(creates==1&&warps==0&&fabsf(creation_pos.y-(solid_y+.15f))<.0001f);
        REQUIRE(fabsf(hc.spawn.y-solid_y)<.0001f);activate();
    }
    // A floor that changes while assets load is refused before activation.
    reset();whistle();tick();solid_y=.5f;
    Cpu shifted=cpu();shifted.x[20]=HP(manager_mem);shifted.x[8]=0x11;hc_gate(&shifted);
    REQUIRE(shifted.x[8]==0x11);tick();REQUIRE(cancels==1&&hc_get_phase()==HC_IDLE);
    // A stale owned handle cannot start following with the previous physics instance.
    reset();loaded=1;whistle();tick();
    Cpu stale=cpu();stale.x[20]=HP(manager_mem);stale.x[8]=0x11;hc_gate(&stale);
    loaded=1;put64(manager_mem,0xc8,0);putpos(horse_mem,0x2b4,hc.spawn);tick();
    REQUIRE(hc_get_phase()==HC_APPEAR&&calls==0);
    now+=9*HC_NS;tick();REQUIRE(hc_get_phase()==HC_IDLE&&calls==0);
    // Existing layer, collision and lifecycle regressions.
    for(unsigned scenario=0;scenario<8;scenario++) {
        reset();
        if(scenario==0)layer=0;
        if(scenario==1)layer=2;
        if(scenario==2)spawn_layer=0;
        if(scenario==3)spawn_layer=2;
        if(scenario==4)cave_rate=1;
        if(scenario==5)put32(native_mem,0x9030,1u<<18);
        if(scenario==6)physical_block=1; // roof above a valid navmesh floor
        if(scenario==7)physical_block=2; // railings ignored by the navigation mock
        whistle();for(unsigned j=0;j<HC_CANDIDATES+2;j++)tick();
        if(creates||warps){fprintf(stderr,"UNSAFE regression scenario=%u created=%d warped=%d\n",scenario,creates,warps);return 2;}
    }
    reset();whistle();tick();layer=2;tick();REQUIRE(cancels==1&&hc_get_phase()==HC_IDLE);
    reset();whistle();tick();physical_block=1;
    Cpu reject_gate=cpu();reject_gate.x[20]=HP(manager_mem);reject_gate.x[8]=0x11;Cpu original_gate=reject_gate;
    hc_gate(&reject_gate);REQUIRE(!memcmp(&reject_gate,&original_gate,offsetof(Cpu,fp_th_s)));
    tick();REQUIRE(cancels==1&&hc_get_phase()==HC_IDLE);
    reset();loaded=1;putpos(horse_mem,0x2b4,(HcVec){0,0,20});path_ok=0;
    whistle();REQUIRE(hc_get_phase()==HC_SEARCH);path_ok=1;tick();REQUIRE(creates==1&&warps==0);
    reset();whistle();REQUIRE(hc_get_phase()==HC_SEARCH&&calls==0);tick();
    REQUIRE(creates==1&&hc_get_phase()==HC_CREATE);whistle();REQUIRE(creates==1&&calls==0);
    // Camera moved towards the proposed spawn while its assets were loading.
    hc_camera.forward=(HcVec){0,0,1};Cpu gate=cpu();gate.x[20]=HP(manager_mem);gate.x[8]=0x11;hc_gate(&gate);
    REQUIRE(gate.x[8]==0x11&&hc_get_phase()==HC_CREATE);fresh_camera();activate();
    HcVec goal=hc.goal;putpos(player_mem,0x2b4,(HcVec){5,0,5});
    putpos(target_comps,0x28+0xe8+0x20,(HcVec){5,0,5});
    Cpu q=cpu();q.x[0]=HP(horse_node);Cpu old=q;hc_target_info(&q);
    HcVec target;REQUIRE(read_vec(HP(target_comps)+0x28+0xe8+0x20,&target));
    REQUIRE(hc_dist2(target,goal)==0&&!memcmp(&q,&old,sizeof q));
    putpos(target_comps,0x28+0xe8+0x20,(HcVec){7,0,7});hc_follow_info(&q);
    REQUIRE(read_vec(HP(target_comps)+0x28+0xe8+0x20,&target)&&hc_dist2(target,goal)==0);
    slot=4;putpos(target_comps,0x28+0xe8+0x20,(HcVec){7,0,7});hc_target_info(&q);
    REQUIRE(read_vec(HP(target_comps)+0x28+0xe8+0x20,&target)&&target.x==7);
    putpos(horse_mem,0x2b4,goal);tick();now+=3*HC_NS;tick();REQUIRE(hc_get_phase()==HC_IDLE);
    reset();loaded=1;whistle();tick();REQUIRE(warps==0&&creates==1);activate();REQUIRE(calls==1&&hc_get_phase()==HC_APPROACH);
    reset();loaded=1;putpos(horse_mem,0x2b4,(HcVec){0,0,10});whistle();REQUIRE(calls==1&&hc_get_phase()==HC_IDLE);
    reset();loaded=1;putpos(horse_mem,0x2b4,(HcVec){0,0,-500});whistle();REQUIRE(calls==1&&hc_get_phase()==HC_IDLE);
    // Off-screen to the side is not the same as behind the camera.
    reset();loaded=1;putpos(horse_mem,0x2b4,(HcVec){500,0,-100});
    REQUIRE(!hc_hidden((HcVec){500,0,-100},hc_camera,now));
    whistle();tick();REQUIRE(warps==0&&creates==1);
    reset();record=-1;whistle();REQUIRE(calls==1&&creates==0);
    reset();record=record_count;whistle();REQUIRE(calls==1&&creates==0);
    reset();valid_record=0;whistle();REQUIRE(calls==1&&creates==0);
    reset();ui=1;whistle();REQUIRE(calls==1&&creates==0);
    reset();hc_camera.at=now-HC_NS;whistle();REQUIRE(calls==1&&creates==0);
    reset();put64(manager_mem,0xc8,HP(request_mem));whistle();REQUIRE(calls==1&&creates==0);
    for(unsigned hazard=0;hazard<4;hazard++) {
        reset();if(hazard==0)material=21;if(hazard==1)path_ok=0;if(hazard==2)cliff=1;if(hazard==3)foot_hole=1;
        whistle();for(unsigned i=0;i<HC_CANDIDATES+2;i++)tick();REQUIRE(creates==0&&warps==0&&calls==0&&hc_get_phase()==HC_IDLE);
    }
    reset();open_radius=22;whistle();
    for(unsigned i=0;i<HC_CANDIDATES && !creates;i++)tick();
    REQUIRE(creates==1 && hc.tries>1 && hypotf(hc.spawn.x,hc.spawn.z)<22);
    open_radius=0;
    reset();path_ok=0;whistle();for(unsigned i=0;i<HC_CANDIDATES+1;i++)tick();
    REQUIRE(hc_get_phase()==HC_IDLE && !hc.cooldown && hc.tries==HC_CANDIDATES);
    path_ok=1;whistle();tick();REQUIRE(creates==1 && hc_get_phase()==HC_CREATE);
    reset();whistle();record=3;tick();REQUIRE(creates==0&&hc_get_phase()==HC_IDLE);
    reset();select_during_query=1;whistle();tick();REQUIRE(creates==0&&hc_get_phase()==HC_IDLE);
    reset();whistle();put32(player_mem,0x380,222);tick();REQUIRE(creates==0&&hc_get_phase()==HC_IDLE);
    reset();whistle();tick();now+=21*HC_NS;tick();REQUIRE(cancels==1&&hc_get_phase()==HC_IDLE&&!h64(HP(manager_mem)+0xc8));
    reset();whistle();tick();now+=21*HC_NS;cancel_ok=0;tick();REQUIRE(hc_get_phase()==HC_CREATE);
    cancel_ok=1;now+=HC_NS;tick();REQUIRE(cancels==2&&hc_get_phase()==HC_IDLE);
    reset();whistle();tick();gate=cpu();gate.x[20]=HP(manager_mem);gate.x[8]=0x11;put64(manager_mem,0xc8,HP(request_mem)+8);hc_gate(&gate);
    REQUIRE(gate.x[8]==0x11);tick();REQUIRE(hc_get_phase()==HC_IDLE&&cancels==0);
    reset();enabled=0;whistle();REQUIRE(calls==1&&hc_get_phase()==HC_IDLE);
    reset();loaded=1;ref_live=0;whistle();REQUIRE(h32(HP(horse_mem)+0x1b0)==4);
    REQUIRE(hc_get_phase()==HC_SEARCH&&calls==0);
    tick();REQUIRE(creates==1&&warps==0&&hc_get_phase()==HC_CREATE);
    reset();Cpu camcpu=cpu();camcpu.x[19]=HP(camera_mem);
    double eye[3]={10,2,8},aim[3]={10,2,-2};
    memcpy(camera_mem+0xe8,eye,24);memcpy(camera_mem+0x110,aim,24);hc_capture(&camcpu);
    REQUIRE(hc_camera.eye.x==10&&hc_camera.forward.z==-1&&hc_camera.at==now);
    eye[0]=eye[1]=0;eye[2]=10;aim[0]=aim[1]=aim[2]=0;
    memcpy(camera_mem+0xe8,eye,24);memcpy(camera_mem+0x110,aim,24);hc_capture(&camcpu);
    REQUIRE(hc_camera.eye.x==10); // reject the auxiliary/default camera
    eye[0]=10;eye[1]=2;eye[2]=8;aim[0]=10;aim[1]=2;aim[2]=-2;
    memcpy(camera_mem+0xe8,eye,24);memcpy(camera_mem+0x110,aim,24);
    float fovy=.741764932f,aspect=16.f/9.f,factor=1.2f,wide=2.4f;
    memcpy(camera_mem+0x13c,&fovy,4);memcpy(camera_mem+0x140,&aspect,4);
    memcpy(patch_page+60,&factor,4);memcpy(patch_page+56,&wide,4);
    fov_on=aspect_on=1;hc_capture(&camcpu);
    REQUIRE(fabsf(hc_camera.fovy-fovy*factor)<.00001f&&hc_camera.aspect==wide);
    // Bounding sphere / FOV tests keep a visible horse in place.
    reset();REQUIRE(hc_outside_view((HcVec){100,0,-100},hc_camera,now));
    REQUIRE(!hc_outside_view((HcVec){0,0,-100},hc_camera,now));
    REQUIRE(!hc_outside_view((HcVec){87,0,-100},hc_camera,now));
    REQUIRE(!hc_outside_view((HcVec){100,0,-100},hc_camera,now+HC_NS));
    hc_camera.fovy=0;REQUIRE(!hc_outside_view((HcVec){100,0,-100},hc_camera,now));
    // The player's live log reported about 0.74 radians, not 50 degrees.
    reset();hc_camera.fovy=.741764932f;
    REQUIRE(hc_outside_view((HcVec){100,0,-100},hc_camera,now));
    REQUIRE(!hc_outside_view((HcVec){0,0,-100},hc_camera,now));
    REQUIRE(!hc_outside_view((HcVec){73,0,-100},hc_camera,now));
    hc_camera.fovy=50;REQUIRE(!hc_outside_view((HcVec){100,0,-100},hc_camera,now));
    // Geometry policy over many seeds; no fixed location, all distances bounded.
    reset();uint32_t seed=1;float smallest=100,largest=0;unsigned hidden=0;
    for(int i=0;i<10000;i++) {
        HcVec p=hc_candidate((HcVec){0},hc_camera,hc_random(&seed),i%HC_CANDIDATES);float d=sqrtf(hc_dist2(p,(HcVec){0}));
        REQUIRE(d>=17.99f&&d<=44.01f);if(d<smallest)smallest=d;if(d>largest)largest=d;
        hidden+=hc_hidden(p,hc_camera,now);
    }
    REQUIRE(hidden>9000&&smallest<19&&largest>43);
    REQUIRE(!hc_hidden((HcVec){0,0,-20},hc_camera,now));
    REQUIRE(!hc_hidden((HcVec){NAN,0,20},hc_camera,now));
    REQUIRE(!hc_hidden((HcVec){0,0,20},hc_camera,now+HC_NS));
    for(unsigned m=20;m<64;m++)if(m!=24)REQUIRE(!hc_dry_material(m));
    float matrix[12];hc_transform((HcVec){1,2,3},(HcVec){1,2,9},matrix);
    REQUIRE(matrix[0]==1&&matrix[2]==0&&matrix[3]==1&&matrix[7]>2&&matrix[11]==3);
    printf("PASS %u assertions; native API mocks, fresh retrieval/no live warp/physical-floor/camera/goal/cancellation and 10000 random candidates. No game or GPU used.\n",checks);
    free(hc_scratch);free(test_main);return 0;
}
