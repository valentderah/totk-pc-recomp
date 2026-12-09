#include "water_field.h"
#include "platform/platform.h"
#include <math.h>
#include <string.h>

enum { NW = WATER_N, NC = WATER_CELLS, NP = WATER_PATCHES, BODIES = 192 };
#define STEP_US 12500
#define DT (STEP_US * .000001f)
#define CELL WATER_DX

static float limit(float x,float low,float high);
// The projected collider is an ellipse. For a rotated box its horizontal covariance
// is R * diag(half_extent^2) * transpose(R); eigenvectors orient the bow and stern.
typedef struct { float x,z,level,volume,major,minor,ux,uz; } Footprint;
static Footprint footprint(WaterContact c) {
    float xx=c.xx, xz=c.xz, zz=c.zz;
    if(!(xx>0 && zz>0 && isfinite(xx+xz+zz))) {
        float r=.62f*cbrtf(c.total_volume);
        xx=zz=r*r; xz=0;
    }
    float d=hypotf(xx-zz,2*xz);
    float major=sqrtf(fmaxf(.045f,(xx+zz+d)*.5f)),minor=sqrtf(fmaxf(.045f,(xx+zz-d)*.5f));
    float angle=.5f*atan2f(2*xz,xx-zz);
    major=limit(major,.27f,24.f); minor=limit(minor,.27f,24.f);
    float v=fminf(c.wet_volume,c.total_volume);
    // Displacement at depth excites progressively less short-wave surface motion.
    float clearance=fmaxf(0,c.level-(isfinite(c.top)?c.top:c.position.y+.62f*cbrtf(c.total_volume)));
    float attenuation=expf(-clearance/fmaxf(.40f,.80f*sqrtf(major*minor)));
    // Spread displacement across the cells just outside the hull as well. A narrow swimmer
    // otherwise puts almost all the volume into the single cell inside its own collider.
    return (Footprint){c.position.x,c.position.z,c.level,v*attenuation,major+CELL*.65f,minor+CELL*.65f,cosf(angle),sinf(angle)};
}

typedef struct {
    uint64_t source;
    int64_t touched, energized;
    uint32_t id;
    float x, z, y, cell, max_height;
    float h[NC], v[NC], future[NC];
    int8_t dry[NC];
} Field;
typedef struct { uint64_t source, body; int64_t seen, moved, entry_until; Footprint prev; } Body;
typedef struct { uint64_t source; int64_t time; WaterBox box; int valid; } Boundary;
static struct {
    Field f[NP];
    Body b[BODIES];
    Boundary bounds[64];
    struct Impact {uint64_t source,body; int64_t seen; WaterVec p; int sweep, paired;} impacts[128];
    int64_t time;
} sim;
static PlatMutex lock = PLAT_MUTEX_INIT;
static uint32_t serial;
static float limit(float x,float low,float high) { return fminf(high,fmaxf(low,x)); }
static int sane(float x) { return isfinite(x) && fabsf(x)<100000.0f; }

static Boundary *bounds_for(uint64_t source) {
    for(unsigned i=0;i<64;i++) if(sim.bounds[i].source==source) return &sim.bounds[i];
    return NULL;
}
int water_needs_bounds(uint64_t source,int64_t us) {
    plat_mutex_lock(&lock);
    Boundary *b=bounds_for(source);
    // Keep an invalid result briefly as well. Loading new collision must never spin on bounds.
    int needed=!b || us<b->time || us-b->time>1200000;
    plat_mutex_unlock(&lock); return needed;
}
void water_boundary(uint64_t source,WaterBox box,int64_t us) {
    if(!source || us<0) return;
    plat_mutex_lock(&lock);
    Boundary *b=bounds_for(source);
    if(!b) {
        b=&sim.bounds[0];
        for(unsigned i=0;i<64;i++) if(!sim.bounds[i].source || sim.bounds[i].time<b->time) {
            b=&sim.bounds[i]; if(!b->source) break;
        }
    }
    int valid=isfinite(box.min[0]) && isfinite(box.max[0]) && isfinite(box.min[2]) && isfinite(box.max[2]) &&
              box.min[0]<box.max[0] && box.min[2]<box.max[2];
    *b=(Boundary){source,us,box,valid};
    plat_mutex_unlock(&lock);
}
static int inside(const WaterBox *b,float x,float z) {
    return x>=b->min[0] && z>=b->min[2] && x<=b->max[0] && z<=b->max[2];
}
static int wet(const Field *f,int i) { return f->dry[i]<=0; }
static void advance(Field *f) {
    // At a solid shore the missing neighbour contributes zero flux. At the outer
    // edge of a local field the damping band absorbs waves coming from its interior.
    const float acceleration=3.2f*3.2f/(f->cell*f->cell);
    for(int z=0;z<NW;z++) for(int x=0;x<NW;x++) {
        int i=z*NW+x;
        if(!wet(f,i)) { f->future[i]=0; f->v[i]=0; continue; }
        float h=f->h[i], sum=0;
        if(x>0 && wet(f,i-1)) sum+=f->h[i-1]-h;
        if(x<NW-1 && wet(f,i+1)) sum+=f->h[i+1]-h;
        if(z>0 && wet(f,i-NW)) sum+=f->h[i-NW]-h;
        if(z<NW-1 && wet(f,i+NW)) sum+=f->h[i+NW]-h;
        int edge=x<NW-1-x?x:NW-1-x;
        if(z<edge) edge=z;
        if(NW-1-z<edge) edge=NW-1-z;
        float damping=.984f-(edge<5 ? .028f*(5-edge) : 0);
        f->v[i]=damping*(f->v[i]+DT*acceleration*sum);
        f->future[i]=limit(.998f*h+DT*f->v[i],-f->max_height,f->max_height);
    }
    memcpy(f->h,f->future,sizeof f->h);
}
static float ellipse(float x,float z,const Footprint *p,float major,float minor,int rim) {
    float u=(x*p->ux+z*p->uz)/major, v=(z*p->ux-x*p->uz)/minor;
    float r2=u*u+v*v;
    float a=1.f-r2;
    if(rim) {
        float offset=(r2-.64f)/.30f;
        a=1.f-offset*offset;
    }
    return a>0?a*a:0;
}
static void displace(Field *f,const Footprint *p,float volume,int rim,float kick) {
    if(fabsf(volume)<.000001f) return;
    float cell=f->cell, major=fmaxf(p->major,1.10f*cell),minor=fmaxf(p->minor,1.10f*cell);
    float gx=(p->x-f->x)/cell, gz=(p->z-f->z)/cell, spread=major/cell;
    if(gx < -spread || gx>NW+spread || gz < -spread || gz>NW+spread) return;
    int l=(int)limit(floorf(gx-spread),0,NW-1), rr=(int)limit(ceilf(gx+spread),0,NW-1);
    int top=(int)limit(floorf(gz-spread),0,NW-1), bot=(int)limit(ceilf(gz+spread),0,NW-1);
    float norm=0;
    // Include dry cells in the denominator only by excluding them in both passes.
    for(int j=top;j<=bot;j++) for(int i=l;i<=rr;i++) if(wet(f,j*NW+i))
        norm+=ellipse((i-gx)*cell,(j-gz)*cell,p,major,minor,rim);
    if(norm<=0) return;
    float scale=volume/(norm*cell*cell);
    for(int j=top;j<=bot;j++) for(int i=l;i<=rr;i++) {
        int k=j*NW+i;
        if(wet(f,k)) {
            float dh=scale*ellipse((i-gx)*cell,(j-gz)*cell,p,major,minor,rim);
            f->h[k]+=dh;
            f->v[k]+=kick*dh;
        }
    }
}
static Field *at(uint64_t src,float level,float x,float z,float margin,float min_cell) {
    Field *best=NULL;
    float bestd=1e20f;
    for(int i=0;i<NP;i++) {
        Field *f=&sim.f[i];
        if(f->source!=src || f->cell<min_cell || fabsf(f->y-level)>.55f) continue;
        float gx=(x-f->x)/f->cell, gz=(z-f->z)/f->cell;
        if(gx<margin || gz<margin || gx>NW-1-margin || gz>NW-1-margin) continue;
        float dist=fmaxf(fabsf(gx-NW/2),fabsf(gz-NW/2));
        if(dist<bestd) {best=f;bestd=dist;}
    }
    return best;
}
static float cell_for(float radius) { return radius>11.f ? 1.6f : radius>5.5f ? .8f : radius>2.8f ? .40f : CELL; }
static Field *new_field(uint64_t src,float y,float x,float z,float cell,int64_t us) {
    Field *f=&sim.f[0];
    for(int i=0;i<NP;i++) {
        if(!sim.f[i].source) { f=&sim.f[i]; break; }
        if(sim.f[i].touched<f->touched) f=&sim.f[i];
    }
    // A dense cluster of unrelated resting bodies must not evict four live wakes.
    if(f->source && us-f->touched<350000) return NULL;
    float left=floorf(x/cell-NW/2)*cell, top=floorf(z/cell-NW/2)*cell;
    memset(f,0,sizeof *f);
    f->source=src; f->id=++serial; f->x=left; f->z=top; f->y=y; f->cell=cell; f->max_height=WATER_LIMIT;
    f->touched=us; f->energized=us;
    Boundary *b=bounds_for(src);
    for(int j=0;j<NW;j++) for(int i=0;i<NW;i++) {
        int k=j*NW+i;
        if(b && b->valid && !inside(&b->box,left+i*cell,top+j*cell)) f->dry[k]=100;
        // Transfer the overlap when the next tile becomes active along a moving wake.
        for(int p=0;p<NP;p++) {
            Field *old=&sim.f[p];
            if(old==f || old->cell!=cell || old->source!=src || fabsf(old->y-y)>.2f || f->dry[k]) continue;
            int ox=(int)lroundf((left-old->x)/cell)+i, oz=(int)lroundf((top-old->z)/cell)+j;
            if(ox<0 || oz<0 || ox>=NW || oz>=NW) continue;
            f->max_height=fmaxf(old->max_height,f->max_height);
            f->h[k]=old->h[oz*NW+ox]; f->v[k]=old->v[oz*NW+ox]; f->dry[k]=old->dry[oz*NW+ox];
        }
    }
    return f;
}
static void deposit(uint64_t source,const Footprint *p,float volume,int rim,float kick,int64_t us) {
    for(int i=0;i<NP;i++) {
        Field *f=&sim.f[i];
        if(f->source!=source || fabsf(f->y-p->level)>.55f || p->x<f->x-p->major || p->z<f->z-p->major ||
            p->x>f->x+(NW-1)*f->cell+p->major || p->z>f->z+(NW-1)*f->cell+p->major) continue;
        displace(f,p,volume,rim,kick); f->energized=us;
    }
}
static void clock_to(int64_t us) {
    // Rendering may replay an older submission. Never wind the physics clock backwards.
    if(us<=sim.time) return;
    if(us-sim.time>350000) {
        memset(sim.f,0,sizeof sim.f); memset(sim.b,0,sizeof sim.b); memset(sim.impacts,0,sizeof sim.impacts); sim.time=us; return;
    }
    while(sim.time+STEP_US<=us) {
        sim.time+=STEP_US;
        for(int i=0;i<NP;i++) {
            Field *f=&sim.f[i];
            if(!f->source) continue;
            if(sim.time-f->touched>8000000) {f->source=0;continue;}
            if(sim.time-f->energized<7500000) advance(f);
        }
    }
}
static float sample(const Field *f,float x,float z) {
    float gx=limit((x-f->x)/f->cell,0,NW-1.0001f), gz=limit((z-f->z)/f->cell,0,NW-1.0001f);
    int i=(int)gx, j=(int)gz, k=j*NW+i;
    gx-=i; gz-=j;
    return (1-gz)*((1-gx)*f->h[k]+gx*f->h[k+1])+gz*((1-gx)*f->h[k+NW]+gx*f->h[k+NW+1]);
}
void water_reset(void) {
    plat_mutex_lock(&lock); memset(&sim,0,sizeof sim); plat_mutex_unlock(&lock);
}
float water_sample(uint64_t source,WaterVec p,float level,int64_t us) {
    if(!source || us<0 || !sane(p.x) || !sane(p.z) || !sane(level)) return 0;
    plat_mutex_lock(&lock); clock_to(us);
    Field *f=at(source,level,p.x,p.z,0,0);
    float h=f?limit(sample(f,p.x,p.z),-f->max_height,f->max_height):0;
    plat_mutex_unlock(&lock); return h;
}
static int impact_locked(uint64_t source,uint64_t body,WaterVec pos,float speed,float volume,int64_t us);

int water_observe(WaterContact c,int64_t us) {
    if(c.material!=38 || !c.source || !c.body || us<0 || !sane(c.position.x) || !sane(c.position.y) ||
        !sane(c.position.z) || !sane(c.level) || !isfinite(c.total_volume) || c.total_volume<=0 ||
        !isfinite(c.wet_volume) || c.wet_volume<0) return 0;
    float x=c.position.x,z=c.position.z;
    Footprint p=footprint(c);
    plat_mutex_lock(&lock); clock_to(us);
    Body *b=NULL, *old=&sim.b[0];
    for(int i=0;i<BODIES;i++) {
        if(sim.b[i].body==c.body && sim.b[i].source==c.source) { b=&sim.b[i]; break; }
        if(!sim.b[i].body || sim.b[i].seen<old->seen) old=&sim.b[i];
    }
    if(b && us<b->seen) {
        plat_mutex_unlock(&lock);
        return 0;
    }
    int same_tick=b && us==b->seen;
    int fresh=!b || us-b->seen>400000 || fabsf(c.level-b->prev.level)>.55f || fabsf(x-b->prev.x)+fabsf(z-b->prev.z)>12.f;
    if(!b) b=old;
    int entry=0;
    if(fresh) *b=(Body){c.source,c.body,us,us,us+140000,p};
    // A first clip can already be deeply immersed. Only verified downward motion
    // turns a new wet contact into a landing. Stationary streamed bodies stay at rest.
    if(c.wet_volume<=0.f) b->entry_until=us+140000;
    else if(us<=b->entry_until && isfinite(c.entry_speed) && c.entry_speed>=1.5f &&
            (!isfinite(c.top) || c.top>=c.level-.25f)) {
        WaterVec hit={x,c.level,z};
        entry=impact_locked(c.source,c.body,hit,c.entry_speed,c.total_volume,us);
        b->entry_until=-1;
    }
    if(fresh || same_tick) {
        // Several native paths can describe the same pose in a single step.
        // Consume a late entry speed once and baseline any revised clip for the next step.
        b->prev=p;
        plat_mutex_unlock(&lock);
        return entry;
    }
    Footprint oldp=b->prev;
    float change=p.volume-oldp.volume;
    float travel=hypotf(x-oldp.x,z-oldp.z);
    float turn=fabsf(p.ux*oldp.uz-p.uz*oldp.ux)*(p.major-p.minor);
    float shape=fabsf(p.major-oldp.major)+fabsf(p.minor-oldp.minor);
    int moving=fabsf(change)>.003f*p.major*p.minor || (p.volume>0 && travel+turn+shape>.007f);
    if(moving) {
        float cell=cell_for(p.major);
        Field *f=at(c.source,c.level,x,z,4,cell);
        if(!f) {
            f=at(UINT64_MAX,c.level,x,z,4,cell);
            Boundary *b=bounds_for(c.source);
            if(f && b && b->valid && inside(&b->box,x,z)) f->source=c.source; else f=NULL;
        }
        if(!f) f=new_field(c.source,c.level,x,z,cell,us);
        if(f) {
            f->touched=us;
            f->max_height=fmaxf(f->max_height,limit(.095f*cbrtf(c.total_volume),WATER_LIMIT,WATER_MAX_HEIGHT));
            int k=(int)lroundf((z-f->z)/f->cell)*NW+(int)lroundf((x-f->x)/f->cell);
            if(k>=0 && k<NC && f->dry[k]!=100) f->dry[k]=-2;
            // Only part of a moving hull's displacement goes into surface waves.
            float seconds=(us-b->moved)*1.e-6f;
            float speed=seconds>0 ? travel/seconds : 0;
            float coupling=.105f+.096f*limit((speed-.25f)/1.65f,0.f,1.f);
            float transported=coupling*fminf(oldp.volume,p.volume);
            deposit(c.source,&oldp,-transported+.11f*fminf(change,0),0,0,us);
            deposit(c.source,&p,transported+.11f*fmaxf(change,0),0,0,us);
        }
    }
    if(moving) {b->prev=p;b->moved=us;}
    b->seen=us;
    plat_mutex_unlock(&lock);
    return entry;
}
int water_new_collision(uint64_t body,uint64_t source,int64_t us) {
    plat_mutex_lock(&lock);
    const struct Impact *i=&sim.impacts[((body>>4)^(body>>16))&127];
    int fresh=i->source!=source || i->body!=body || us<i->seen || us-i->seen>=220000;
    if(fresh) {
        for(int j=0;j<BODIES;j++) {
            const Body *b=&sim.b[j];
            if(b->body==body && b->source==source && b->entry_until<0 && b->prev.volume>0 &&
               us>=b->seen && us-b->seen<=400000) {fresh=0;break;}
        }
    }
    plat_mutex_unlock(&lock);return fresh;
}
static int impact_locked(uint64_t source,uint64_t body,WaterVec pos,float speed,float volume,int64_t us) {
    unsigned slot=(unsigned)((body>>4)^(body>>16))&127;
    // A projectile sweep supplies a verified water material and hit point even if the body
    // vanishes that frame. Bind it to a nearby collider field, or let its first real contact adopt it.
    int sweep=source==UINT64_MAX;
    if(sweep) for(int j=0;j<NP;j++) {
        Field *f=&sim.f[j];
        if(f->source && at(f->source,pos.y,pos.x,pos.z,0,0)) {source=f->source;break;}
    }
    struct Impact *i=&sim.impacts[slot];
    int repeated=i->body==body && i->source==source && us>=i->seen && us-i->seen<220000;
    for(int j=0;j<128 && !repeated;j++) {
        struct Impact *k=&sim.impacts[j];
        if(k->body && k->sweep!=sweep && !k->paired && us>=k->seen && us-k->seen<35000 && fabsf(pos.x-k->p.x)+fabsf(pos.y-k->p.y)+fabsf(pos.z-k->p.z)<.18f)
            {repeated=1;k->paired=1;}
    }
    *i=(struct Impact){source,body,us,pos,sweep,repeated};
    if(!repeated) {
        int hull=!sweep && volume>=.08f;
        float radius=hull ? limit(.87f*cbrtf(volume),.50f,4.f) : limit(.65f*cbrtf(volume),.34f,4.f);
        Field *f=at(source,pos.y,pos.x,pos.z,3,0);
        if(!f) f=new_field(source,pos.y,pos.x,pos.z,cell_for(radius),us);
        if(f) {
            f->energized=f->touched=us;
            f->max_height=fmaxf(f->max_height,limit(.095f*cbrtf(volume),WATER_LIMIT,WATER_MAX_HEIGHT));
            // A transient hit transfers momentum: equal-volume depression and outer crest.
            // Tangential speed is excluded; a grazing arrow has a weaker normal impulse.
            float impulse=fminf(.30f, .0080f*speed*sqrtf(fmaxf(1.f,radius)))*radius*radius;
            Footprint p={pos.x,pos.z,pos.y,0,radius,radius,1,0};
            if(hull) {
                impulse=fminf(.43f,.035f*speed)*radius*radius;
                p.minor=p.major=radius*1.14f;
                f->max_height=fmaxf(f->max_height,limit(.08f+.024f*speed,WATER_LIMIT,WATER_MAX_HEIGHT));
            }
            float kick=hull ? 4.5f : 0.f;
            deposit(source,&p,-impulse,0,kick,us);
            p.minor=p.major=radius*(hull ? 1.75f : 2.15f);
            deposit(source,&p,impulse,hull,kick,us);
            return 1;
        }
    }
    return 0;
}
void water_impact(uint64_t source,uint64_t body,WaterVec pos,float speed,float volume,int64_t us) {
    if(!source || !body || us<0 || !sane(pos.x) || !sane(pos.y) || !sane(pos.z) ||
       !isfinite(speed) || !isfinite(volume) || speed<1.25f || volume<=0) return;
    plat_mutex_lock(&lock); clock_to(us);
    impact_locked(source,body,pos,speed,volume,us);
    plat_mutex_unlock(&lock);
}
int water_active(int64_t us) {
    if(us<0) return 0;
    int live=0;
    plat_mutex_lock(&lock); clock_to(us);
    for(int i=0;i<NP;i++) if(sim.f[i].source && us-sim.f[i].energized<=7500000) {live=1;break;}
    plat_mutex_unlock(&lock); return live;
}
int water_snapshot(WaterMap *m,int64_t us) {
    memset(m,0,sizeof *m);
    int active=0;
    plat_mutex_lock(&lock); clock_to(us);
    for(int i=0;i<NP;i++) {
        Field *f=&sim.f[i];
        if(!f->source || us-f->energized>7500000) continue;
        WaterTile *t=&m->tiles[i]; t->base[0]=f->x; t->base[1]=f->z; t->base[2]=f->y; t->base[3]=f->cell;
        t->max_height=f->max_height;
        m->ids[i]=f->id; active++;
        for(int j=0;j<NC;j++) t->height[j]=wet(f,j)?limit(f->h[j],-f->max_height,f->max_height):-8.f;
    }
    plat_mutex_unlock(&lock); return active;
}
void water_shores(const uint32_t ids[NP],const int32_t *shore) {
    plat_mutex_lock(&lock);
    for(int i=0;i<NP;i++) {
        Field *f=&sim.f[i]; if(!ids[i] || ids[i]!=f->id) continue;
        for(int j=0;j<NC;j++) {
            if(f->dry[j]==100) continue;
            int s=shore[i*NC+j];
            if(s==1) f->dry[j]=-2;
            if(s==-1 && f->dry[j]<2) f->dry[j]++;
            if(!wet(f,j)) f->h[j]=f->v[j]=0;
        }
    }
    plat_mutex_unlock(&lock);
}
