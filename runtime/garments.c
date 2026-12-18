// Optional garment motion for 1.4.3. Only the standard contact path uses
// the private collision view. Range limits and pinned particles stay native.
#include "garments.h"
#include "cloth_step.h"
#include "host.h"
#include "platform/platform.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

static _Atomic uint64_t *step_word;

static int garment_mesh(uint64_t context) {
    uint64_t instance = LD64(context + 0x10);
    if (!instance) return 0;
    uint64_t data = LD64(instance + 0x18);
    if (!data) return 0;
    uint64_t name = LD64(data + 0x18) & ~UINT64_C(1);   // hkStringPtr ownership bit
    if (!name || !mem_guest_readable(name, 32)) return 0;
    const char *s = (const char *)(uintptr_t)name;
    return cloth_panel(s);
}

static _Atomic int garment_motion;

// Read the same 1.4.3 model dictionary and pose as the game's foot queries.
// Only cache indices. A model change or an incomplete skeleton is a normal case.
typedef float ClothVec __attribute__((vector_size(16), aligned(1), may_alias));
static float cloth_dot(ClothVec a, ClothVec b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
static float cloth_sq(ClothVec d) { return cloth_dot(d, d); }
static ClothVec cloth_local(const ClothVec *m, ClothVec v) {
    return (ClothVec){cloth_dot(v, m[0]), cloth_dot(v, m[1]), cloth_dot(v, m[2]), 0};
}
static ClothVec cloth_world(const ClothVec *m, ClothVec v) {
    return m[3] + m[0]*v[0] + m[1]*v[1] + m[2]*v[2];
}
static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}

enum { CLOTH_SPINE, CLOTH_KNEE_L, CLOTH_ANKLE_L, CLOTH_TOE_L, CLOTH_KNEE_R, CLOTH_ANKLE_R, CLOTH_TOE_R, CLOTH_ROOT, CLOTH_JOINTS };
static int cloth_bones(uint64_t unit, ClothVec *pose) {
    static const char *names[] = {"Spine_2","Leg_2_L","Ankle_L","Toe_L","Leg_2_R","Ankle_R","Toe_R","Root"};
    static _Thread_local struct { uint64_t dict; unsigned count, index[CLOTH_JOINTS]; } cache;
    uint64_t model = read_ptr(unit + 0xd8);
    if (!model) return 0;
    uint64_t res = read_ptr(model + 0x60);
    uint64_t resource = res ? read_ptr(res + 0x10) : 0;
    uint64_t skeleton = resource ? read_ptr(resource + 0x18) : 0;
    uint64_t dict = skeleton ? read_ptr(skeleton + 8) : 0;
    uint32_t count;
    if (!dict || !read_guest(dict + 4, &count, 4) || count < CLOTH_ROOT || count > 1024) return 0;
    if (cache.dict != dict || cache.count != count) {
        unsigned found = 0, index[CLOTH_JOINTS] = {0};
        if (!mem_guest_readable(dict + 32, count * 16u)) return 0;
        for (unsigned i = 0; i < count && found != (1u << CLOTH_JOINTS) - 1; i++) {
            uint64_t key = LD64(dict + 32 + 16*i);
            uint16_t len;
            if (!key || !mem_guest_readable(key, 10)) continue;
            len = LD16(key);
            if (len < 4 || len > 7) continue;
            for (unsigned j = 0; j < CLOTH_JOINTS; j++) {
                if (strlen(names[j]) == len && !memcmp((void *)(uintptr_t)(key+2), names[j], len)) {
                    index[j] = i;
                    found |= 1u << j;
                }
            }
        }
        unsigned required = (1u << CLOTH_ROOT) - 1;
        if ((found & required) != required) return 0;
        // A missing root disables the low-stance estimate without losing leg contact.
        if (!(found & (1u << CLOTH_ROOT))) index[CLOTH_ROOT] = index[CLOTH_SPINE];
        memcpy(cache.index, index, sizeof index);
        cache.dict = dict;
        cache.count = count;
    }
    uint64_t skel = read_ptr(unit + 0x110), matrices = skel ? read_ptr(skel + 0x20) : 0;
    if (!matrices) return 0;
    for (unsigned j = 0; j < CLOTH_JOINTS; j++) {
        unsigned i = cache.index[j];
        unsigned start = j ? 3 : 0;
        if (i >= count || !read_guest(matrices + 64*i + start*16, pose + j + start, (4-start)*16)) return 0;
    }
    return 1;
}

// Express the leg joints in the cloth's frame. Both transforms refer to the
// same spine bone, so a rebased world origin cancels without a guessed offset.
static int garment_legs(const ClothVec *spine, const ClothVec *offset, ClothVec leg[7]) {
    uint64_t actor = frame_player_actor();
    uint64_t components = actor ? read_ptr(actor + 0x228) : 0;
    uint64_t component = components ? read_ptr(components + 8) : 0;
    uint64_t model = component ? read_ptr(component + 0x28) : 0;
    uint32_t count;
    if (!model || !read_guest(model + 0x20, &count, 4) || !count || count > 128) return 0;
    uint64_t list = read_ptr(model + 0x28);
    if (!list) return 0;
    for (unsigned i = 0; i < count; i++) {
        uint64_t entry = read_ptr(list + 8*i), unit = entry ? read_ptr(entry) : 0;
        ClothVec pose[CLOTH_JOINTS + 3];
        if (!unit || !cloth_bones(unit, pose)) continue;
        for (int a = 0; a < 3; a++) {
            float s = cloth_sq(pose[a]);
            if (!(s > .25f && s < 2.25f)) return 0;
            pose[a] /= s;
        }
        for (int j = 0; j < 6; j++) {
            ClothVec local = cloth_local(pose, pose[4+j] - pose[3]);
            leg[j] = cloth_world(spine, cloth_local(offset, local - offset[3]));
            leg[j][3] = 0.f;
            if (!(cloth_sq(local) < 3.24f)) return 0;
        }
        for (int j = 0; j <= 3; j += 3) {
            float shin = cloth_sq(leg[j+1] - leg[j]), foot = cloth_sq(leg[j+2] - leg[j+1]);
            if (!(shin > .04f && shin < .49f && foot > .001f && foot < .16f)) return 0;
        }
        ClothVec root = cloth_local(pose, pose[CLOTH_ROOT+3]-pose[3]);
        leg[6] = cloth_world(spine, cloth_local(offset, root-offset[3]));
        return 1;
    }
    return 0;
}

// Closest point on a triangle, in barycentric coordinates. Test the interior
// and the edges as well as vertices, since a shoe fits between hem particles.
static ClothVec cloth_nearest(ClothVec a, ClothVec b, ClothVec c, ClothVec p) {
    ClothVec ab = b-a, ac = c-a, ap = p-a, bp = p-b, cp = p-c;
    float d1 = cloth_dot(ab,ap), d2 = cloth_dot(ac,ap);
    if (d1 <= 0 && d2 <= 0) return (ClothVec){1,0,0,0};
    float d3 = cloth_dot(ab,bp), d4 = cloth_dot(ac,bp);
    if (d3 >= 0 && d4 <= d3) return (ClothVec){0,1,0,0};
    float d5 = cloth_dot(ab,cp), d6 = cloth_dot(ac,cp);
    if (d6 >= 0 && d5 <= d6) return (ClothVec){0,0,1,0};
    float vc = d1*d4 - d3*d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0 && d1 > d3) {
        float t = d1/(d1-d3);
        return (ClothVec){1-t,t,0,0};
    }
    float vb = d5*d2 - d1*d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0 && d2 > d6) {
        float t = d2/(d2-d6);
        return (ClothVec){1-t,0,t,0};
    }
    float va = d3*d6 - d5*d4;
    float u = d4-d3, v = d5-d6;
    if (va <= 0 && u >= 0 && v >= 0 && u+v > 0) {
        float t = u/(u+v);
        return (ClothVec){0,1-t,t,0};
    }
    return (ClothVec){va,vb,vc,0} / fmaxf(va+vb+vc, 1.e-14f);
}

static void cloth_contact(ClothVec *x, const float (*p)[4], const uint16_t *tri, ClothVec center,
                          float radius, int other) {
    unsigned i = tri[0], j = tri[1], k = tri[2];
    ClothVec a = x[i], b = x[j], c = x[k];
    for (int axis = 0; axis < 3; axis++) {
        float lo = center[axis] - radius, hi = center[axis] + radius;
        if ((a[axis]<lo && b[axis]<lo && c[axis]<lo) || (a[axis]>hi && b[axis]>hi && c[axis]>hi)) return;
    }
    ClothVec w = cloth_nearest(a,b,c,center);
    ClothVec d = (a-center)*w[0] + (b-center)*w[1] + (c-center)*w[2];
    float q = cloth_sq(d);
    if (!(q < radius*radius && q > 1.e-12f)) return;
    float wi = p[i][1]*w[0], wj = p[j][1]*w[1], wk = p[k][1]*w[2];
    float wo = other >= 0 ? p[other][1] : 0.f;
    float total = wo + wi*w[0] + wj*w[1] + wk*w[2];
    if (!(total > 0.f)) return;
    ClothVec push = d*((radius/sqrtf(q)-1.f)/total);
    push[3] = 0.f;
    x[i] += push*wi;
    x[j] += push*wj;
    x[k] += push*wk;
    if (other >= 0) x[other] -= push*wo;
}

static const ClothVec *garment_panel_pose(uint64_t sim, uint64_t data, unsigned n) {
    if (!data || n < 3 || n > 256 || LD32(data+0x48) != n || !LD32(data+0x58) || LD32(data+0x58) >= n ||
        LD32(sim+0x178) != 1 || !LD32(data+0x80)) return NULL;
    uint64_t poses = LD64(data+0x78);
    if (!poses || !mem_guest_readable(poses, 8)) return NULL;
    uint64_t rest = LD64(poses);
    if (!rest || !mem_guest_readable(rest, 0x2c) || LD32(rest+0x28) != n) return NULL;
    uint64_t points = LD64(rest+0x20);
    return points && mem_guest_readable(points, n*16u) ? (const ClothVec *)(uintptr_t)points : NULL;
}

// Standard links push their ends apart under compression. On a coarse cloth
// panel a short chord can also mean a fold between the two sample points.
static int garment_tension(ClothVec *x, const float (*p)[4], unsigned n, uint64_t links, unsigned edges,
                           int reverse, float strength) {
    if (!links || !edges || edges > n*6 || !mem_guest_readable(links, edges*12u)) return 0;
    for (unsigned e = 0; e < edges; e++) {
        uint64_t edge = links + (reverse ? edges-1-e : e)*12;
        unsigned i = LD16(edge), j = LD16(edge+2);
        if (i >= n || j >= n) continue;
        float len;
        memcpy(&len, (const void *)(uintptr_t)(edge+4), 4);
        float sum = p[i][1] + p[j][1];
        ClothVec d = x[j]-x[i];
        float q = cloth_sq(d);
        len *= 1.001f;
        if (!(q > len*len && sum > 0.f && len > 0.f)) continue;
        ClothVec push = d*((1.f-len/sqrtf(q))*strength/sum);
        push[3] = 0.f;
        x[i] += push*p[i][1];
        x[j] -= push*p[j][1];
    }
    return 1;
}

// The renderer reads bone frames from these triangles. Protect their area
// from collapse without targeting a particular width, normal or bend angle.
static ClothVec cloth_cross(ClothVec a, ClothVec b) {
    return (ClothVec){a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0], 0};
}
static void cloth_area(ClothVec *x, const float (*p)[4], const uint16_t *f, float limit) {
    unsigned i = f[0], j = f[1], k = f[2];
    ClothVec ab = x[j]-x[i], ac = x[k]-x[i], normal = cloth_cross(ab,ac);
    float q = cloth_sq(normal);
    if (!(q < limit*limit && q > 1.e-14f)) return;
    ClothVec b = cloth_cross(ac,normal), c = cloth_cross(normal,ab), a = -b-c;
    float sum = p[i][1]*cloth_sq(a) + p[j][1]*cloth_sq(b) + p[k][1]*cloth_sq(c);
    if (!(sum > 1.e-16f)) return;
    float z = (limit*sqrtf(q)-q)/sum;
    x[i] += a*(z*p[i][1]);
    x[j] += b*(z*p[j][1]);
    x[k] += c*(z*p[k][1]);
}

// Sample the animated calf and boot once per step. The ankle is inside
// the shoe, so the sole continues behind it as well as towards the toes.
typedef struct { ClothVec center; float radius; } ClothContact;
enum { CLOTH_LEG_SAMPLES = 16 };
static void garment_leg_samples(ClothContact *out, const ClothVec *leg, ClothVec origin) {
    ClothVec knee = leg[0]-origin, ankle = leg[1]-origin, toe = leg[2]-origin;
    ClothVec down = ankle-knee, forward = toe-ankle;
    down /= sqrtf(cloth_sq(down));
    forward /= sqrtf(cloth_sq(forward));
    ClothVec front = forward - down*cloth_dot(forward,down);
    front /= sqrtf(fmaxf(cloth_sq(front), .16f));
    for (int h = 0; h <= 10; h++) {
        float s = h / 10.f;
        float muscle = fmaxf(0.f, 1.f-fabsf(s-.4f)*2.f);
        ClothVec center = knee + (ankle-knee)*s - front*(.014f*muscle);
        out[h] = (ClothContact){center, .099f - .024f*s + .014f*muscle};
    }
    out[11] = (ClothContact){ankle - .036f*forward + .03f*down, .073f};
    for (int h = 1; h <= 3; h++)
        out[11+h] = (ClothContact){ankle + (toe-ankle)*(h/3.f), .071f};
    out[15] = (ClothContact){toe + .026f*forward, .062f};
}

// The landscape solver builds one world-space plane per particle before
// integration. Reuse its active contacts after folds and leg corrections.
static const ClothVec *garment_planes(uint64_t sim, uint64_t data, unsigned n) {
    if (!LD8(sim+0x2e8) || !LD32(data+0x158)) return NULL;
    uint64_t mesh = LD64(sim+0x218), shapes = LD64(sim+0x220);
    if (!(mesh && mem_guest_readable(mesh, 36) && LD32(mesh+0x20)) &&
        !(shapes && mem_guest_readable(shapes, 36) && LD32(shapes+0x20))) return NULL;
    uint64_t ground = LD64(sim+0x210);
    if (!ground || !mem_guest_readable(ground, 160)) return NULL;
    uint64_t shape = LD64(ground+0x88);
    if (!shape || !mem_guest_readable(shape, 40) || LD32(shape+0x18) != 10) return NULL;
    uint64_t planes = LD64(shape+0x20);
    return planes && mem_guest_readable(planes, n*16u) ? (const ClothVec *)(uintptr_t)planes : NULL;
}

// Without landscape data, estimate support in a low stance or on
// a slope. Use the cross-slope only when both feet are down.
static ClothVec garment_support(const ClothVec *leg, ClothVec origin) {
    if (!leg) return (ClothVec){0};
    float height = origin[1]-leg[6][1];
    float left = leg[1][1]-leg[6][1], right = leg[4][1]-leg[6][1];
    float low = fminf(left,right);
    if (!(height > .6f && height < 1.42f && low > -.04f && low < .16f)) return (ClothVec){0};
    ClothVec normal = {0,1,0,0};
    ClothVec across = leg[1]-leg[4];
    across[1] = 0.f;
    float width2 = cloth_sq(across);
    if (width2 > .025f && fabsf(left-right) < .12f && fmaxf(left,right) < .17f) {
        normal -= across*((left-right)/width2);
        normal /= sqrtf(cloth_sq(normal));
    }
    if (height >= 1.26f && normal[1] > .995f) return (ClothVec){0};
    normal[3] = -cloth_dot(normal,leg[6]);
    return normal;
}

// If a ledge supports just part of a panel, leave the rest free.
static int garment_ground(uint64_t sim, uint64_t data, unsigned n, const float (*p)[4],
                          const ClothVec *leg, ClothVec origin, const ClothVec *x, ClothVec *ground) {
    const ClothVec *planes = garment_planes(sim, data, n);
    if (planes) {
        int found = 0;
        for (unsigned i = 0; i < n; i++) {
            if (!(p[i][1] > 0.f)) continue;
            ClothVec plane = planes[i];
            float len = cloth_sq(plane);
            if (!(plane[1] > .55f && len > .99f && len < 1.01f)) continue;
            plane[3] += cloth_dot(plane,origin);
            float gap = cloth_dot(plane,x[i]) + plane[3];
            if (gap > -.55f && gap < .16f) {
                ground[i] = plane;
                found = 1;
            }
        }
        if (found) return 1;
    }
    ClothVec support = garment_support(leg, origin);
    if (!support[1]) return 0;
    support[3] += cloth_dot(support,origin);
    for (unsigned i = 0; i < n; i++)
        if (p[i][1] > 0.f) ground[i] = support;
    return 2;
}

// The native contacts predate the final solver passes. If a fold pushes
// an unsupported point sideways into a ledge, stop at the edge instead of
// hoisting the hanging fabric onto the top.
static void garment_ledge(uint64_t sim, unsigned n, const float (*p)[4], const ClothVec *ground,
                          ClothVec origin, const ClothVec *prev, ClothVec *x) {
    uint64_t mesh = LD64(sim+0x218);
    if (!mesh || !mem_guest_readable(mesh, 36)) return;
    unsigned count = LD32(mesh+0x20);
    uint64_t vertices = LD64(mesh+0x18);
    if (!count || count > 32768u/n || !vertices || !mem_guest_readable(vertices, count*48u)) return;
    const ClothVec *tri = (const ClothVec *)(uintptr_t)vertices;
    for (unsigned t = 0; t < 3*count; t += 3) {
        ClothVec v[3] = {tri[t]-origin, tri[t+1]-origin, tri[t+2]-origin};
        ClothVec normal = cloth_cross(v[1]-v[0],v[2]-v[0]);
        float h = normal[1];
        if (!(h*h > .3f*cloth_sq(normal))) continue;
        for (unsigned i = 0; i < n; i++) {
            if (ground[i][1] || !(p[i][1] > 0.f)) continue;
            ClothVec start = prev[i]-origin;
            float depth = cloth_dot(normal,v[0]-x[i])/h;
            if (!(depth > 0.f && depth < .55f)) continue;
            float fraction = 1.f;
            int inside = 1;
            for (int j = 0; j < 3; j++) {
                ClothVec a = v[j], b = v[(j+1)%3];
                float after = cloth_cross(b-a,x[i]-a)[1]/h;
                if (after < 0.f) { inside = 0; break; }
                float before = cloth_cross(b-a,start-a)[1]/h;
                if (before <= 0.f && after > 0.f) fraction = fminf(fraction, -before/(after-before));
            }
            if (!inside) continue;
            // A point just outside the supporting mesh may land on top
            // again between the native pass and this correction.
            if (cloth_dot(normal,start-v[0])/h >= 0.f) {
                x[i][1] += depth + .001f;
            } else if (fraction < 1.f) {
                x[i][0] = start[0]+(x[i][0]-start[0])*(.98f*fraction);
                x[i][2] = start[2]+(x[i][2]-start[2])*(.98f*fraction);
            }
        }
    }
}

// Subdivide the simulation, not the asset. A midpoint belongs to the two
// neighbouring faces. Keep the original particle indices for the bone drivers.
enum { CLOTH_N = 256, CLOTH_F = 300, CLOTH_MAX = CLOTH_N + 3*CLOTH_F };
typedef struct {
    uint16_t a, b;
    float half;
    ClothVec offset, speed;
} ClothEdge;
typedef struct {
    uint64_t instance, resource;
    int64_t time;
    unsigned n, faces, size;
    uint16_t index[CLOTH_F][3], child[CLOTH_F][4][3];
    ClothEdge edge[CLOTH_MAX];
    float weight[CLOTH_MAX][4];
    int damp;
    float wet[CLOTH_N];
    ClothVec rest[CLOTH_N], last[CLOTH_N], velocity[CLOTH_N], origin;
    ClothVec pos[CLOTH_MAX], normal[CLOTH_MAX], sum[CLOTH_N];
} ClothDetail;

static int cloth_split(ClothDetail *d, const ClothVec *pose, const float (*p)[4], unsigned n,
                       const uint16_t *tri, unsigned faces) {
    if (n < 3 || n > CLOTH_N || !faces || faces > CLOTH_F) return 0;
    uint16_t table[2048] = {0};
    d->size = n;
    memset(d->weight, 0, sizeof d->weight);
    for (unsigned i = 0; i < n; i++) {
        if (!(cloth_sq(pose[i]) < 100.f && isfinite(p[i][1]) && p[i][1] >= 0.f)) return 0;
        d->rest[i] = pose[i];
    }
    for (unsigned t = 0; t < faces; t++) {
        const uint16_t *v = tri+3*t;
        if (v[0] >= n || v[1] >= n || v[2] >= n) return 0;
        float area = sqrtf(cloth_sq(cloth_cross(pose[v[1]]-pose[v[0]],pose[v[2]]-pose[v[0]])));
        if (!(area > 1.e-10f)) return 0;
        uint16_t (*f)[3] = d->child[t];
        for (int k = 0; k < 3; k++) {
            int next = (k+1)%3;
            uint16_t a = v[k], b = v[next];
            if (a > b) { uint16_t swap = a; a = b; b = swap; }
            unsigned h = (a*257u + b*31u) & 2047;
            while (table[h] && (d->edge[table[h]].a != a || d->edge[table[h]].b != b)) h = (h+1)&2047;
            if (!table[h]) {
                table[h] = d->size++;
                d->edge[table[h]] = (ClothEdge){a,b,.5f*sqrtf(cloth_sq(pose[b]-pose[a])),{0},{0}};
            }
            unsigned m = table[h];
            f[k][0] = v[k];
            f[k][1] = f[next][2] = f[3][k] = m;
            // Each midpoint belongs to three of the four children of this face.
            if (p[a][1] || p[b][1]) d->weight[m][0] += area;
        }
    }
    // The base solution already includes mass and wind. Hold it fixed during
    // the fine solve and scatter the residual back only once, before contacts.
    for (unsigned m = n; m < d->size; m++) {
        float mass = d->weight[m][0];
        if (mass > 0.f) d->weight[m][1] = 1.f/mass;
    }
    memcpy(d->index,tri,faces*6u);
    d->n = n;
    d->faces = faces;
    return 1;
}

static void cloth_limit(ClothDetail *d, unsigned i, unsigned j, float length) {
    ClothVec delta = d->pos[j] - d->pos[i];
    float l2 = cloth_sq(delta), a = d->weight[i][1], b = d->weight[j][1];
    if (!(l2 > length*length && a+b > 0.f)) return;
    delta *= (1.f-length/sqrtf(l2))/(a+b);
    d->pos[i] += delta*a;
    d->pos[j] -= delta*b;
}

static ClothVec cloth_bound(ClothVec v, float max) {
    float q = cloth_sq(v);
    return q > max*max ? v*(max/sqrtf(q)) : v;
}

// Player WorldInfo (1.4.3): local rainfall and the same shelter flag used by
// event queries. Do not opt the actor into an extra weather update.
static float cloth_rain(uint64_t actor) {
    uint64_t components = actor ? read_ptr(actor + 0x228) : 0;
    uint64_t info = components ? read_ptr(components + 0x518) : 0;
    uint32_t flags;
    float rain;
    if (!info || !read_guest(info + 0x30, &flags, sizeof flags) || (flags & 0x100) ||
        !read_guest(info + 0x70, &rain, sizeof rain) || !isfinite(rain)) return 0.f;
    return fminf(1.f, fmaxf(0.f, rain));
}

// Saturation travels with the fabric. Immersion, unlike absorbed water,
// produces buoyancy and strong drag only below the local waterline.
// Native ordinary-water level at the player. A clipped rigid body and
// the character controller cover different bodies of water.
static int garment_water(uint64_t actor, ClothVec *feet, float *level) {
    if (!actor || !read_guest(actor+0x2b4, feet, 12) || !isfinite((*feet)[0]+(*feet)[1]+(*feet)[2])) return 0;
    uint64_t components = read_ptr(actor+0x228);
    uint64_t physics = components ? read_ptr(components+0x50) : 0;
    uint64_t proxy = physics ? read_ptr(physics+0x20) : 0;
    uint64_t body = proxy ? read_ptr(proxy+0x10) : 0;
    uint64_t primary = body ? read_ptr(body+8) : 0;
    if (!primary) return 0;
    uint64_t rigid = read_ptr(primary+0x18), record = rigid ? read_ptr(rigid+0x208) : 0;
    unsigned char data[0xc8];
    if (record && read_guest(record, data, sizeof data) && read_ptr(rigid+0x208) == record &&
        read_ptr(primary+0x18) == rigid) {
        uint64_t owner;
        unsigned material;
        float wet, total, active, factor;
        memcpy(&owner, data+0xc0, 8);
        memcpy(&material, data+0x98, 4);
        memcpy(&active, data+0x4c, 4);
        memcpy(&factor, data+0x34, 4);
        memcpy(&wet, data+0x1c, 4);
        memcpy(&total, data+0x30, 4);
        memcpy(level, data+0x40, 4);
        float depth = *level-(*feet)[1];
        if (owner == rigid && material == 38 && active > .5f && factor > 0 && wet > 0 && total > 0 &&
            depth > -.55f && depth < 2.2f) return 1;
    }
    uint64_t controller = read_ptr(primary+0x30);
    if (!controller || !read_guest(controller+0xe0, data, 0xbe) || read_ptr(primary+0x30) != controller ||
        !(data[0xbc]&1) || !data[0xa8]) return 0;
    unsigned material;
    memcpy(&material, data+0x28, 4);
    if (material == 0x11c) memcpy(&material, data+0x4c, 4);
    memcpy(level, data+4, 4);
    float depth = *level-(*feet)[1];
    return material == 38 && depth > .015f && depth < 2.2f;
}

static void cloth_water(ClothDetail *d, ClothVec *x, ClothVec origin, const ClothVec *root,
                        const float (*p)[4], float dt) {
    uint64_t actor = frame_player_actor();
    float rain = cloth_rain(actor);
    ClothVec feet = {0};
    float level = 0.f;
    int water = garment_water(actor, &feet, &level);
    ClothVec offset = origin - (root ? *root : feet);
    water = water && cloth_sq(offset) < 6.25f;
    if (!water && !rain && !d->damp) return;
    // Exchange a little moisture along shared edges, including across folds.
    float flow[CLOTH_N] = {0};
    for (unsigned m = d->n; m < d->size; m++) {
        const ClothEdge *e = &d->edge[m];
        float transfer = .08f * (d->wet[e->a] - d->wet[e->b]);
        flow[e->a] -= transfer;
        flow[e->b] += transfer;
    }
    d->damp = 0;
    for (unsigned i = 0; i < d->n; i++) {
        float depth = water ? (level-feet[1]) - (offset[1]+x[i][1]) : -1.f;
        float u = fminf(1.f, fmaxf(0.f, .5f+depth*12.5f));
        float submerged = u*u*(3.f-2.f*u);
        float w = d->wet[i];
        float uptake = 14.f*submerged + .36f*rain;
        float drain = (.10f*w + (rain > 0.f ? 0.f : .045f))*(1.f-submerged)*(1.f-rain);
        w = (w + dt*(flow[i]+uptake-drain))/(1.f+dt*uptake);
        d->wet[i] = w = fminf(1.f, fmaxf(0.f, w));
        if (w > 0.f) d->damp = 1;
        if (!p[i][1] || (!submerged && !w)) continue;
        // Wet folds in air lose motion relative to the seam. Underwater
        // resistance acts on world motion instead, trailing the swimmer.
        ClothVec slip = x[i]-d->last[i];
        ClothVec travel = cloth_bound(slip+(origin-d->origin), 8.f*dt);
        float air = 6.f*w*(1.f-submerged), fluid = 16.f*submerged;
        ClothVec delta = -dt*(air*cloth_bound(slip, 6.f*dt) + fluid*travel);
        delta[1] += dt*dt*(14.f*submerged - 5.f*w*(1.f-submerged));
        delta[3] = 0.f;
        x[i] += delta/(1.f+dt*(air+fluid));
    }
}

// Evolve departures from the moving coarse triangles. Constant translation
// cancels, including travel far from the origin. A fine point inherits its
// neighbours' wind and only responds to the remaining normal acceleration.
static int cloth_refine(ClothDetail *d, ClothVec *x, ClothVec origin, float dt, int reset,
                        const ClothVec *ground, const ClothContact *leg, float clearance,
                        const ClothVec *root, const float (*p)[4]) {
    unsigned n = d->n;
    ClothVec shift = origin-d->origin;
    if (!(cloth_sq(origin) < 1.e12f)) return 0;
    for (unsigned i = 0; i < n; i++) {
        if (!(cloth_sq(x[i]) < 100.f)) return 0;
        if (cloth_sq(x[i]-d->last[i]+shift) > 1.f) reset = 1;
    }
    if (reset) {
        memset(d->wet,0,n*sizeof *d->wet);
        d->damp = 0;
        memcpy(d->last,x,n*sizeof *x);
        memset(d->velocity,0,n*sizeof *x);
        d->origin = origin;
        for (unsigned m = n; m < d->size; m++) {
            d->edge[m].offset = d->edge[m].speed = (ClothVec){0};
        }
        return 0;
    }
    cloth_water(d,x,origin,root,p,dt);
    for (unsigned i = 0; i < n; i++) {
        ClothVec v = (x[i]-d->last[i]+shift)/dt;
        d->sum[i] = (d->velocity[i]-v)/dt;
        d->sum[i][1] -= 9.81f;
        d->sum[i][3] = 0.f;
        d->velocity[i] = v;
        d->last[i] = d->pos[i] = x[i];
    }
    d->origin = origin;
    memset(d->normal+n,0,(d->size-n)*sizeof *x);
    for (unsigned t = 0; t < d->faces; t++) {
        const uint16_t *v = d->index[t];
        ClothVec normal = cloth_cross(x[v[1]]-x[v[0]],x[v[2]]-x[v[0]]);
        for (int k = 0; k < 3; k++) d->normal[d->child[t][3][k]] += normal;
    }
    for (unsigned m = n; m < d->size; m++) {
        ClothEdge *e = &d->edge[m];
        ClothVec mid = .5f*(x[e->a]+x[e->b]);
        d->pos[m] = mid;
        if (!d->weight[m][1]) continue;
        ClothVec axis = d->normal[m];
        axis /= sqrtf(1.e-16f+cloth_sq(axis));
        d->normal[m] = axis;
        float a = .5f*cloth_dot(d->sum[e->a]+d->sum[e->b],axis);
        float wet = .5f*(d->wet[e->a]+d->wet[e->b]);
        // Implicit damping and bending, with no preferred world direction.
        float h = fminf(dt,.04f);
        ClothVec drive = axis*fminf(24.f,fmaxf(-24.f,a));
        ClothVec speed = (e->speed+h*(.68f*drive-260.f*e->offset))/(1.f+(15.f+18.f*wet)*h+260.f*h*h);
        d->pos[m] += cloth_bound(e->offset+h*speed,fminf(.042f,.41f*e->half));
    }
    for (int pass = 0; pass < 3; pass++) {
        for (unsigned t = 0; t < d->faces; t++) {
            const uint16_t *mid = d->child[t][3];
            for (int k = 0; k < 3; k++)
                cloth_limit(d,mid[k],mid[(k+1)%3],1.006f*d->edge[mid[(k+2)%3]].half);
        }
        for (unsigned m = n; m < d->size; m++) {
            const ClothEdge *e = &d->edge[m];
            float limit = 1.006f*fmaxf(e->half,.5f*sqrtf(cloth_sq(x[e->b]-x[e->a])));
            cloth_limit(d,m,e->a,limit);
            cloth_limit(d,m,e->b,limit);
        }
        if (pass == 2 && leg) {
            for (unsigned t = 0; t < d->faces; t++)
                for (int k = 0; k < 4; k++)
                    for (int s = 0; s < 2*CLOTH_LEG_SAMPLES; s++)
                        cloth_contact(d->pos,d->weight,d->child[t][k],leg[s].center,leg[s].radius,-1);
        }
    }
    memset(d->sum,0,n*sizeof *x);
    for (unsigned m = n; m < d->size; m++) {
        ClothEdge *e = &d->edge[m];
        if (!d->weight[m][1]) continue;
        ClothVec mid = .5f*(x[e->a]+x[e->b]);
        ClothVec offset = cloth_bound(d->pos[m]-mid,fminf(.045f,.45f*e->half));
        // A shared support is valid across an edge. Never bridge a ledge.
        ClothVec plane = ground[e->a];
        if (plane[1] && ground[e->b][1] && cloth_dot(plane,ground[e->b]) > .98f) {
            plane += ground[e->b];
            float depth = clearance-.5f*(cloth_dot(plane,mid+offset)+plane[3]);
            plane[3] = 0.f;
            offset += .5f*fmaxf(0.f,depth)*plane;
        }
        offset[3] = 0.f;
        if (!(cloth_sq(offset) < .01f)) return 0;
        e->speed = cloth_bound((offset-e->offset)/dt,.85f);
        e->offset = offset;
        d->pos[m] = mid+offset;
        float mass = d->weight[m][0];
        offset[3] = 1.f;
        d->sum[e->a] += mass*offset;
        d->sum[e->b] += mass*offset;
    }
    return 1;
}

// The draw thread gets values only. No simulation or game pointers survive
// into the renderer. Keep an entire command buffer on one sample of the cloth.
enum { CLOTH_SLOTS = 16, CLOTH_VERTICES = 4096 };
typedef struct {
    unsigned n, faces;
    int64_t time;
    ClothVec rest[CLOTH_N], world[CLOTH_N], height[CLOTH_F];
    ClothVec lo, hi;
    int axis;
    float reach;
    uint16_t index[CLOTH_F][3];
} ClothSurface;
static ClothSurface cloth_surface[CLOTH_SLOTS];
static atomic_flag cloth_publish_lock = ATOMIC_FLAG_INIT;
static _Atomic int64_t cloth_time;

static void cloth_publish(unsigned slot, const ClothDetail *d, const ClothVec *ground) {
    if (atomic_flag_test_and_set_explicit(&cloth_publish_lock,memory_order_acquire)) return;
    ClothSurface *s = &cloth_surface[slot];
    s->n = d->n;
    s->faces = d->faces;
    s->time = d->time;
    memcpy(s->index,d->index,d->faces*6u);
    memcpy(s->rest,d->rest,d->n*sizeof(ClothVec));
    s->lo = s->hi = s->rest[0];
    s->axis = 0;
    for (unsigned j = 1; j < s->n; j++) {
        for (int k = 0; k < 3; k++) {
            s->lo[k] = fminf(s->lo[k], s->rest[j][k]);
            s->hi[k] = fmaxf(s->hi[k], s->rest[j][k]);
            if (s->hi[k]-s->lo[k] > s->hi[s->axis]-s->lo[s->axis]) s->axis = k;
        }
    }
    // Scale the binding radius down on cuffs and collars next to rigid armour.
    s->reach = fminf(.28f, .25f*(s->hi[s->axis]-s->lo[s->axis]));
    for (unsigned i = 0; i < d->n; i++) s->world[i] = d->origin + d->last[i];
    for (unsigned t = 0; t < d->faces; t++) {
        for (int k = 0; k < 3; k++) {
            unsigned m = d->child[t][3][k];
            const ClothEdge *e = &d->edge[m];
            float h = cloth_dot(e->offset,d->normal[m]);
            // Fade to the contact solution where the coarse mesh is supported.
            if (ground[e->a][1] || ground[e->b][1]) h = 0.f;
            s->height[t][k] = h;
        }
    }
    atomic_store_explicit(&cloth_time,s->time,memory_order_relaxed);
    atomic_flag_clear_explicit(&cloth_publish_lock,memory_order_release);
}

static int cloth_recent(int64_t now, int64_t time) {
    return time > 0 && now >= time && now-time <= 100000;
}

int frame_cloth_ready(void) {
    return atomic_load_explicit(&garment_motion,memory_order_relaxed) &&
           cloth_recent(frame_step_world_us(),atomic_load_explicit(&cloth_time,memory_order_relaxed));
}

static ClothVec cloth_vertex(const uint8_t *v) {
    _Float16 xyz[3];
    memcpy(xyz,v,6);
    return (ClothVec){xyz[0],xyz[1],xyz[2],0.f};
}

typedef struct { unsigned face; ClothVec w; } ClothBinding;

static ClothBinding cloth_bind(const ClothSurface *s, ClothVec point) {
    ClothBinding result = {0};
    for (int k = 0; k < 3; k++)
        if (point[k] < s->lo[k]-s->reach || point[k] > s->hi[k]+s->reach) return result;
    float best = s->reach*s->reach;
    for (unsigned t = 0; t < s->faces; t++) {
        const uint16_t *f = s->index[t];
        ClothVec a = s->rest[f[0]], b = s->rest[f[1]], c = s->rest[f[2]];
        ClothVec w = cloth_nearest(a,b,c,point);
        float q = cloth_sq(a*w[0]+b*w[1]+c*w[2]-point);
        if (q < best) {
            best = q;
            w[3] = fminf(1.f, (s->reach-sqrtf(q))*(3.36f/s->reach));
            result = (ClothBinding){t,w};
        }
    }
    return result;
}

// Require coverage in bind space AND agreement with the animated skin.
// A matching vertex format alone also describes hands, belts and armour.
static int cloth_match(const ClothSurface *s, const uint8_t *v, unsigned count,
                       const uint8_t *bones, unsigned matrices) {
    ClothVec lo = s->lo, hi = s->hi, first = {0};
    int axis = s->axis;
    float low = hi[axis], high = lo[axis], span = hi[axis]-lo[axis];
    unsigned hits = 0;
    const ClothVec *root = (const ClothVec *)bones;
    ClothVec translation = {root[0][3],root[1][3],root[2][3],0};
    if (!(cloth_sq(translation-s->world[0]) < 16.f)) return 0;
    for (unsigned i = 0; i < 32; i++) {
        if (i-hits > 9) return 0;
        const uint8_t *src = v+14*(i*count/32);
        ClothVec p = cloth_vertex(src), skin = {0};
        unsigned total = 0;
        for (int k = 0; k < 4; k++) {
            unsigned bone = src[6+k], weight = src[10+k];
            if (!weight) continue;
            if (bone >= matrices) return 0;
            const ClothVec *r = (const ClothVec *)(bones+48*bone);
            for (int a = 0; a < 3; a++) skin[a] += (weight/255.f)*(cloth_dot(r[a],p)+r[a][3]);
            total += weight;
        }
        if (total < 253 || total > 257 || !(cloth_sq(p) < 100.f)) return 0;
        ClothBinding b = cloth_bind(s,p);
        if (!b.w[3]) continue;
        const uint16_t *f = s->index[b.face];
        ClothVec err = skin-(s->world[f[0]]*b.w[0]+s->world[f[1]]*b.w[1]+s->world[f[2]]*b.w[2]);
        if (!(cloth_sq(err) < .75f*.75f)) continue;
        if (!hits) first = err;
        if (!(cloth_sq(err-first) < .5f*.5f)) continue;
        low = fminf(low,p[axis]);
        high = fmaxf(high,p[axis]);
        hits++;
    }
    return hits >= 23 && low < lo[axis]+.24f*span && high > hi[axis]-.24f*span && high-low > .68f*span;
}

static void cloth_normal(uint8_t *bytes, ClothVec normal, ClothVec gradient) {
    uint32_t bits;
    memcpy(&bits,bytes,4);
    ClothVec n = {0};
    for (int i = 0; i < 3; i++) n[i] = (float)((int32_t)(bits<<(22-i*10))>>22)/511.f;
    if (!(cloth_sq(n) > .5f && cloth_sq(n) < 1.5f)) return;
    n -= gradient*cloth_dot(n,normal);
    n *= 511.f/sqrtf(cloth_sq(n));
    bits &= 0xc0000000u;
    for (int i = 0; i < 3; i++) bits |= ((uint32_t)(int32_t)roundf(n[i])&1023u)<<(10*i);
    memcpy(bytes,&bits,4);
}

// Quadratic interpolation is zero at the original particles and hits all
// three simulated midpoints. Its derivative gives the normal correction.
static void cloth_displace(const ClothSurface *s, ClothBinding bind, uint8_t *v, uint8_t *packed) {
    ClothVec w = bind.w;
    if (!w[3]) return;
    const uint16_t *f = s->index[bind.face];
    ClothVec a = s->rest[f[0]], u = s->rest[f[1]]-a, z = s->rest[f[2]]-a;
    ClothVec n = cloth_cross(u,z);
    float len = sqrtf(cloth_sq(n));
    if (!(len > 1.e-7f)) return;
    n /= len;
    ClothVec h = s->height[bind.face]*(4.f*w[3]);
    if (!(cloth_sq(h) > 1.e-10f)) return;
    float lift = h[0]*w[0]*w[1]+h[1]*w[1]*w[2]+h[2]*w[2]*w[0];
    ClothVec pos = cloth_vertex(v)+n*fmaxf(-.03f,fminf(.03f,lift));
    _Float16 xyz[3] = {pos[0],pos[1],pos[2]};
    memcpy(v,xyz,6);
    if (packed) {
        float du = h[0]*(w[0]-w[1])+(h[1]-h[2])*w[2];
        float dz = h[2]*(w[0]-w[2])+(h[1]-h[0])*w[1];
        ClothVec slope = (du*cloth_cross(z,n)+dz*cloth_cross(n,u))/len;
        cloth_normal(packed,n,cloth_bound(slope,.36f));
    }
}

static int garment_draw(uint64_t batch, const uint8_t *v, unsigned count, const uint8_t *bones,
                        unsigned matrices, const uint8_t *normal, unsigned stride,
                        uint8_t *(*reserve)(void *, unsigned), void *context) {
    static struct {
        uint64_t batch;
        ClothSurface mesh[CLOTH_SLOTS];
    } sample;
    static struct {
        unsigned n, faces, count;
        ClothVec rest[CLOTH_N];
        uint16_t index[CLOTH_F][3];
        uint8_t src[CLOTH_VERTICES*14];
        ClothBinding map[CLOTH_VERTICES];
    } cache[CLOTH_SLOTS];
    int64_t now = frame_step_world_us();
    if ((!normal && stride) || count < 32 || count > CLOTH_VERTICES || !bones || !matrices || !v || !reserve ||
        (normal && (stride < 4 || stride > 32)) ||
        !cloth_recent(now,atomic_load_explicit(&cloth_time,memory_order_relaxed)) ||
        !atomic_load_explicit(&garment_motion,memory_order_relaxed)) return 0;
    if (!batch) return 0;
    if (batch != sample.batch) {
        if (atomic_flag_test_and_set_explicit(&cloth_publish_lock,memory_order_acquire)) return 0;
        for (int j = 0; j < CLOTH_SLOTS; j++) {
            const ClothSurface *s = cloth_surface+j;
            sample.mesh[j].time = 0;
            if (cloth_recent(now,s->time)) sample.mesh[j] = *s;
        }
        sample.batch = batch;
        atomic_flag_clear_explicit(&cloth_publish_lock,memory_order_release);
    }
    for (int j = 0; j < CLOTH_SLOTS; j++) {
        const ClothSurface *s = sample.mesh+j;
        if (!cloth_recent(now,s->time) || !cloth_match(s,v,count,bones,matrices)) continue;
        if (cache[j].count != count || cache[j].n != s->n || cache[j].faces != s->faces ||
            memcmp(cache[j].index,s->index,s->faces*6u) || memcmp(cache[j].rest,s->rest,s->n*sizeof(ClothVec)) ||
            memcmp(cache[j].src,v,count*14u)) {
            cache[j].count = count;
            cache[j].n = s->n;
            cache[j].faces = s->faces;
            memcpy(cache[j].src,v,count*14u);
            memcpy(cache[j].index,s->index,s->faces*6u);
            memcpy(cache[j].rest,s->rest,s->n*sizeof(ClothVec));
            for (unsigned i = 0; i < count; i++) {
                ClothVec point = cloth_vertex(v+14*i);
                if (!(cloth_sq(point) < 100.f)) {
                    cache[j].count = 0;
                    return 0;
                }
                cache[j].map[i] = cloth_bind(s,point);
            }
        }
        uint8_t *output = reserve(context,count*(14u+stride));
        if (!output) return 0;
        uint8_t *out_normal = output+count*14u;
        memcpy(output,v,count*14u);
        if (normal) memcpy(out_normal,normal,count*stride);
        for (unsigned i = 0; i < count; i++)
            cloth_displace(s,cache[j].map[i],output+14*i,normal ? out_normal+i*stride : NULL);
        static _Atomic int logged;
        if (!atomic_exchange_explicit(&logged,1,memory_order_relaxed))
            rt_log("cloth: vertex detail on %u skinned vertices, normal stride %u",count,stride);
        return 1;
    }
    return 0;
}

int frame_cloth_draw(uint64_t batch, const uint8_t *v, unsigned count, const uint8_t *bones, unsigned matrices,
                     const uint8_t *normal, unsigned stride, uint8_t *(*reserve)(void *, unsigned), void *context) {
    static atomic_flag drawing = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set_explicit(&drawing,memory_order_acquire)) return 0;
    int result = garment_draw(batch,v,count,bones,matrices,normal,stride,reserve,context);
    atomic_flag_clear_explicit(&drawing,memory_order_release);
    return result;
}

static void garment_detail(uint64_t sim, uint64_t data, unsigned n, const float (*p)[4],
                           const ClothVec *pose, const uint16_t *tri, unsigned faces, ClothVec *x,
                           ClothVec origin, float dt, const ClothVec *ground, const ClothContact *leg, float gap,
                           const ClothVec *root) {
    static ClothDetail pool[CLOTH_SLOTS];
    static struct { uint64_t sim; int64_t time; int active; } owner[CLOTH_SLOTS];
    static atomic_flag lock = ATOMIC_FLAG_INIT;
    if (n > CLOTH_N || faces > CLOTH_F || !(dt >= .001f && dt <= .067f)) return;
    int64_t now = frame_step_world_us();
    // Reserve only the history for this panel. The solver can run sleeves and skirts on different workers.
    unsigned slot = CLOTH_SLOTS;
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {}
    for (unsigned i = 0; i < CLOTH_SLOTS; i++) {
        if (owner[i].sim == sim) { slot = i; break; }
        if (!owner[i].active && (slot == CLOTH_SLOTS || !owner[i].sim || owner[i].time < owner[slot].time))
            slot = i;
    }
    if (slot == CLOTH_SLOTS || owner[slot].active) {
        atomic_flag_clear_explicit(&lock, memory_order_release);
        return;
    }
    owner[slot].active = 1;
    owner[slot].sim = sim;
    owner[slot].time = now;
    atomic_flag_clear_explicit(&lock, memory_order_release);
    ClothDetail *d = pool + slot;
    int changed = d->instance != sim || d->resource != data || d->n != n || d->faces != faces ||
                  memcmp(d->index,tri,faces*6u) || memcmp(d->rest,pose,n*sizeof *pose);
    if (!changed && d->time == now) goto done;
    if (changed) {
        d->instance = 0;
        if (!cloth_split(d,pose,p,n,tri,faces)) goto done;
        d->instance = sim;
        d->resource = data;
        static _Atomic int logged;
        if (!atomic_exchange_explicit(&logged,1,memory_order_relaxed))
            rt_log("cloth: refined %u points / %u faces to %u / %u",n,faces,d->size,4*faces);
    }
    int reset = changed || now < d->time || now-d->time > 100000;
    d->time = now;
    if (cloth_refine(d,x,origin,dt,reset,ground,leg,gap,root,p)) {
        if (n >= 16 && faces >= 12) cloth_publish(slot,d,ground);
        float scale = fminf(.30f,135.f*dt*dt);
        for (unsigned i = 0; i < n; i++) {
            if (!p[i][1] || !d->sum[i][3]) continue;
            ClothVec move = d->sum[i]*(scale/d->sum[i][3]);
            move[3] = 0.f;
            x[i] += move;
        }
    }
done:
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {}
    owner[slot].active = 0;
    atomic_flag_clear_explicit(&lock, memory_order_release);
}

// Share contact corrections with the position history to reduce rebound.
static void garment_finish(uint64_t sim, uint64_t data, unsigned n, const float (*p)[4],
                           const ClothVec *leg, int free_cape) {
    uint64_t indices = LD64(data + 0x160), sets = LD64(data + 0x88);
    unsigned count = LD32(data + 0x168), num_sets = LD32(data + 0x90);
    if (!indices || !count || count > 900 || count % 3 || !mem_guest_readable(indices, count*2u) ||
        !sets || !num_sets || num_sets > 32 || !mem_guest_readable(sets,num_sets*8u)) return;
    const uint16_t *tri = (const uint16_t *)(uintptr_t)indices;
    for (unsigned j = 0; j < count; j++) if (tri[j] >= n) return;
    uint64_t links = 0;
    unsigned edges = 0;
    for (unsigned i = 0; i < num_sets; i++) {
        uint64_t set = LD64(sets + i*8);
        if (set && mem_guest_readable(set, 52) && LD32(set + 0x24) == 1) {
            links = LD64(set + 0x28);
            edges = LD32(set + 0x30);
            break;
        }
    }
    ClothVec *world = (ClothVec *)(uintptr_t)LD64(sim+0x20), *prev = (ClothVec *)(uintptr_t)LD64(sim+0x30);
    if (!world || !prev || world == prev || LD32(sim+0x38) != n ||
        !mem_guest_readable((uintptr_t)world, n*16u) || !mem_guest_readable((uintptr_t)prev, n*16u)) return;
    // Accumulate small corrections locally, even far from the world origin.
    ClothVec x[256], origin = world[0];
    ClothContact contacts[2*CLOTH_LEG_SAMPLES];
    origin[3] = 0.f;
    for (unsigned i = 0; i < n; i++) x[i] = world[i]-origin;
    if (leg) {
        garment_leg_samples(contacts, leg, origin);
        garment_leg_samples(contacts+CLOTH_LEG_SAMPLES, leg+3, origin);
    }
    float dt;
    memcpy(&dt, (const void *)(uintptr_t)(sim+0x190), 4);
    const ClothVec *pose = garment_panel_pose(sim, data, n);
    float min_area[300];
    if (pose) {
        for (unsigned t = 0; t < count; t += 3) {
            const uint16_t *f = &tri[t];
            ClothVec a = pose[f[0]];
            min_area[t/3] = .50f*sqrtf(cloth_sq(cloth_cross(pose[f[1]]-a, pose[f[2]]-a)));
        }
    }
    ClothVec ground[256] = {0};
    int surface = garment_ground(sim, data, n, p, leg, origin, x, ground);
    const float clearance = .035f;
    int touching = 0;
    // Fitted garments keep their native pins, body contacts and range constraints.
    int passes = free_cape ? (dt > .02f ? 18 : 10) : 4;
    for (int pass = 0; pass < passes; pass++) {
        if (pose && pass == (free_cape ? 2 : 0))
            garment_detail(sim,data,n,p,pose,tri,count/3,x,origin,dt,ground,leg ? contacts : NULL,clearance,
                           leg ? &leg[6] : NULL);
        if ((links || free_cape) && !garment_tension(x, p, n, links, edges, pass & 1, 1.f)) return;
        for (unsigned t = 0; t < count; t += 3) {
            const uint16_t *f = &tri[t];
            if (pose) cloth_area(x, p, f, min_area[t/3]);
            // One vertex-face self-contact pass on small panels only.
            if (free_cape && pass == 1 && n <= 96) {
                for (unsigned j = 0; j < n; j++) {
                    if (j == f[0] || j == f[1] || j == f[2]) continue;
                    cloth_contact(x, p, f, x[j], .012f, j);
                }
            }
            if (!leg || (pass % 3 && pass != passes-1)) continue;
            for (int s = 0; s < 2*CLOTH_LEG_SAMPLES; s++)
                cloth_contact(x, p, f, contacts[s].center, contacts[s].radius, -1);
        }
        if (surface) {
            for (unsigned i = 0; i < n; i++) {
                ClothVec plane = ground[i];
                if (!plane[1]) continue;
                float depth = clearance - (cloth_dot(plane,x[i]) + plane[3]);
                plane[3] = 0.f;
                if (depth > 0.f) {
                    x[i] += depth*plane;
                    touching = 1;
                }
            }
        }
    }
    if (surface == 1) garment_ledge(sim, n, p, ground, origin, prev, x);
    for (unsigned i = 0; i < n; i++) {
        if (!(p[i][1] > 0.f)) continue;
        for (int a = 0; a < 3; a++) {
            float next = origin[a]+x[i][a];
            prev[i][a] += (next-world[i][a])*.55f;
            world[i][a] = next;
        }
        ClothVec plane = ground[i];
        if (plane[1] && cloth_dot(plane,x[i])+plane[3] < clearance+.001f) {
            float into = cloth_dot(plane,prev[i]-world[i]);
            plane[3] = 0.f;
            // Stop inward motion and let the hem slide with limited friction.
            ClothVec slide = prev[i]-world[i] - into*plane;
            slide[3] = 0.f;
            float friction = fminf(1.f, 6.f*dt*dt/sqrtf(cloth_sq(slide)+1.e-12f));
            prev[i] -= fmaxf(0.f,into)*plane + friction*slide;
        }
    }
    if (touching) {
        static _Atomic unsigned logged;
        if (!(atomic_fetch_or_explicit(&logged, surface, memory_order_relaxed) & surface))
            rt_log("cloth: hem contact via %s", surface == 1 ? "terrain" : "foot support");
    }
}

// Fit the stock torso capsules more closely. Keep the model's real arm,
// thigh and head contacts. No changes to the shared collision objects.
static int garment_body(uint64_t sim, uint64_t data, unsigned char shape[32][96],
                        unsigned char body[32][160], ClothVec leg[7]) {
    uint64_t list = LD64(sim+0x208), offsets = LD64(data+0xc0);
    unsigned count = LD32(sim+0x200), used = LD32(data+0xc8);
    if (!list || !count || count > 32 || !mem_guest_readable(list, count*160u)) return 0;
    int legs = 0;
    uint64_t originals = LD64(data+0xd0);
    unsigned defs = LD32(data+0xd8);
    if (originals && (defs > 32 || !mem_guest_readable(originals, defs*8u))) originals = 0;
    memcpy(body, (void *)(uintptr_t)list, count*160u);
    for (unsigned i = 0; i < count; i++) {
        uint64_t col = (uintptr_t)body[i], key = LD64(col+144) & ~UINT64_C(1);
        uint64_t src = LD64(col+136);
        if (!src || !LD8(col+159)) continue;
        if (originals && i < defs) {
            uint64_t def = LD64(originals+8*i);
            if (def && mem_guest_readable(def,160) && LD64(def+144)) key = LD64(def+144) & ~UINT64_C(1);
        }
        if (!key || !mem_guest_readable(key,28)) continue;
        const char *name = (const char *)(uintptr_t)key;
        if (strncmp(name, "Link:Collidable_", 16)) continue;
        name += 16;
        int chest = !strncmp(name, "Spine_2_1", 10);
        if (!legs && (chest || !strncmp(name, "Spine_2_3", 10)) &&
            offsets && i < used && mem_guest_readable(offsets + 64*i,64))
            legs = garment_legs((const ClothVec *)(uintptr_t)(col+32),
                                (const ClothVec *)(uintptr_t)(offsets+64*i), leg);
        if (!chest && strncmp(name, "Waist_1", 8)) continue;
        if (!mem_guest_readable(src, 96) || LD32(src+24) != 2) continue;
        memcpy(shape[i], (const void *)(uintptr_t)src, 96);
        float radius;
        memcpy(&radius, shape[i]+80, 4);
        if (radius > .13f && radius < .22f) {
            radius = .123f;
            memcpy(shape[i]+80, &radius, 4);
            ST64(col+136, (uintptr_t)shape[i]);
        }
    }
    return legs ? 2 : 1;
}

// The standard body pass reads each particle's collision radius and sliding friction.
// Give it private 1.4.3 descriptors. Position and history buffers still belong to
// this simulation. Neither the asset nor another instance sees the thinner cloth.
static __attribute__((noinline)) void garment_contacts(Cpu *c, uint64_t body, uint64_t data, unsigned n, int mesh) {
    _Alignas(16) unsigned char view[0x300], info[0x2e0];
    _Alignas(16) float particles[256][4];
    uint64_t sim = c->x[0], src = LD64(data + 0x40);
    if (!mem_guest_readable(src, n * 16u) || !mem_guest_readable(sim, sizeof view) ||
        !mem_guest_readable(data, sizeof info)) {
        rt_call(c, body, 0);
        return;
    }
    memcpy(view, (const void *)(uintptr_t)sim, sizeof view);
    memcpy(info, (const void *)(uintptr_t)data, sizeof info);
    memcpy(particles, (const void *)(uintptr_t)src, n * 16u);
    float padding = mesh == GARMENT_CAPE ? .012f : .065f;
    float margin = mesh == GARMENT_CAPE ? .008f : .03f;
    for (unsigned i = 0; i < n; i++) {
        // Keep small contact radii. Ease larger ones towards a thin margin and let
        // the loose end slide over a moving leg instead of following it.
        float excess = particles[i][2] - padding;
        if (!(excess > 0.f && particles[i][1] > 0.f)) continue;
        float slide = margin / (margin + excess);
        particles[i][2] = padding + excess * slide;
        particles[i][3] *= slide * slide;
    }
    ST64((uintptr_t)view + 0x18, (uintptr_t)info);
    ST64((uintptr_t)info + 0x40, (uintptr_t)particles);
    _Alignas(16) unsigned char shapes[32][96], contacts[32][160];
    ClothVec leg[7];
    int free_cape = mesh == GARMENT_CAPE && LD32(data+0x58) == 3 && n >= 16;
    int mapped = free_cape ? garment_body(sim, data, shapes, contacts, leg) : 0;
    if (mapped) ST64((uintptr_t)view+0x208, (uintptr_t)contacts);
    rt_call(c, body, 1, (uint64_t)(uintptr_t)view);
    garment_finish(sim, data, n, particles, mapped == 2 ? leg : NULL, free_cape);
    if (free_cape) {
        static _Atomic unsigned logged;
        if (!(atomic_fetch_or_explicit(&logged, 1u << mapped, memory_order_relaxed) & (1u << mapped)))
            rt_log("cloth: %u cape points, %s", n, mapped == 2 ? "animated knees, ankles and toes" : "native contacts only");
    }
}

void f_7003adfb30(Cpu *c) {
    const uint64_t body = 0x7001517ea0ull;
    uint64_t sim = c->x[0], data = LD64(sim + 0x18);
    if (atomic_load_explicit(&garment_motion, memory_order_relaxed) && data) {
        float max_radius;
        memcpy(&max_radius, (const void *)(uintptr_t)(data + 0xe0), sizeof max_radius);
        unsigned n = LD32(sim + 0x28);
        if (max_radius >= 0.f && max_radius < .5f && n >= 3 && n <= 256 &&
            LD32(data + 0x48) == n && LD32(sim + 0x178) == 1) {
            int mesh = garment_mesh(c->x[21]);
            if (mesh) {
                garment_contacts(c, body, data, n, mesh);
                return;
            }
        }
    }
    rt_call(c, body, 0);
}

// The single-step operator saves the old and new attachment points before
// replacing both histories. Apply the same correction to each particle's
// two positions, with less direct transport the farther it is from the seam.
static void garment_transport(unsigned n, const float (*particles)[4], float (*now)[4],
                              float (*prev)[4], const float (*pins)[2][4], unsigned count, const float (*pose)[4], float dt) {
    float shift[3] = {0}, cx = 0.f, cz = 0.f;
    float dot = 0.f, cross = 0.f;
    for (unsigned i = 0; i < count; i++) {
        const float *from = pins[i][0], *to = pins[i][1];
        for (int a = 0; a < 3; a++) shift[a] += to[a] - from[a];
        float x = from[0] - pins[0][0][0], z = from[2] - pins[0][0][2];
        float u = to[0] - pins[0][1][0], v = to[2] - pins[0][1][2];
        cx += x;
        cz += z;
        dot += x*u + z*v;
        cross += z*u - x*v;
    }
    for (int a = 0; a < 3; a++) {
        shift[a] /= count;
        if (!(fabsf(shift[a]) < 1.f)) return;
    }
    if (!(dot > .01f && fabsf(cross) < 2.f * dot)) return;
    float angle = atan2f(cross, dot);
    float blend = (5.f * dt) / (1.f + 5.f * dt);
    // Carry part of a jump in both position buffers. This leaves short
    // strides alone and does not add a vertical impulse on takeoff.
    float lift = 0.f, drag = 0.f;
    if (count == 3 && n >= 16) {
        float speed = fabsf(shift[1])/dt;
        float excess = fmaxf(0.f, speed-1.2f);
        lift = copysignf(.71f*dt*fminf(7.5f, excess), shift[1]);
        // Dampen only rapid upward slip. Release it again in free fall.
        float weight = fminf(1.f, excess)*fminf(1.f, fmaxf(0.f, (12.f-speed)*.25f));
        drag = 30.f*dt*weight;
        drag /= 1.f+drag;
    }
    float shared = .06f + .46f * fminf(1.f, fabsf(angle)/(9.f*dt));
    float top = pose[0][1], bottom = top;
    for (unsigned i = 1; i < n; i++) {
        top = fmaxf(top,pose[i][1]);
        bottom = fminf(bottom,pose[i][1]);
    }
    if (!(top-bottom > .1f && top-bottom < 4.f)) return;
    cx = pins[0][0][0] + cx / count;
    cz = pins[0][0][2] + cz / count;
    for (unsigned i = 0; i < n; i++) {
        if (!(particles[i][1] > 0.f)) continue;
        float fall = (top-pose[i][1]) / (top-bottom);
        float follow = (1.f-fall)*(1.f-fall);
        float yaw = angle * (shared + (.84f-shared)*follow);
        float s = sinf(yaw), c = cosf(yaw) - 1.f;
        float carry = .07f + .40f*follow;
        float x = now[i][0] - cx, z = now[i][2] - cz;
        float vx = now[i][0] - prev[i][0], vz = now[i][2] - prev[i][2];
        float dx = c*x + s*z + carry * shift[0], dz = c*z - s*x + carry * shift[2];
        now[i][0] += dx;
        now[i][2] += dz;
        prev[i][0] += dx - (c*vx + s*vz);
        prev[i][2] += dz - (c*vz - s*vx);
        // Follow sustained travel through velocity, not position. Short
        // changes of direction at the shoulders die away down the panel.
        prev[i][0] -= blend * ((1.f-carry)*shift[0] - (now[i][0]-prev[i][0]));
        prev[i][2] -= blend * ((1.f-carry)*shift[2] - (now[i][2]-prev[i][2]));
        float dy = .32f*follow*shift[1] + (1.f-.32f*follow)*lift;
        now[i][1] += dy;
        prev[i][1] += dy;
        if (drag > 0.f) {
            float rise = now[i][1]-prev[i][1] + dy-shift[1];
            prev[i][1] += drag*fmaxf(0.f, rise-1.1f*dt);
        }
    }
}

// Dampen velocity in the position history without generating wind.
static void garment_drag(unsigned n, const float (*particles)[4], const float (*now)[4],
                         float (*prev)[4], float dt) {
    for (unsigned i = 0; i < n; i++) {
        if (!(particles[i][1] > 0.f)) continue;
        float x = now[i][0] - prev[i][0];
        float y = now[i][1] - prev[i][1];
        float z = now[i][2] - prev[i][2];
        float d = sqrtf(x*x + y*y + z*z);
        if (!(d > 0.f && d < 30.f * dt)) continue;
        float drag = 1.45f * dt + .13f * d;
        drag /= 1.f + drag;
        // In world space a small change can round away far from the origin.
        for (int a = 0; a < 3; a++) {
            float old = prev[i][a], next = now[i][a];
            float damped = old + drag * (next - old);
            if (d < .10f * dt && damped == old && old != next) damped = nextafterf(old, next);
            prev[i][a] = damped;
        }
    }
}

void f_7003adfb40(Cpu *c) {
    if (!atomic_load_explicit(&garment_motion, memory_order_relaxed)) return;
    uint64_t fp = c->x[29], sim = c->x[23], data = c->x[27];
    if (LD64(fp + 8) != 0x70015129d0ull) return;
    uint64_t caller = fp + 0x60;
    if (LD64(caller + 0x98) != sim || LD32(sim + 0x178) != 1 ||
        LD8(LD64(caller + 0x40) + 0x2b)) return;
    int mesh = garment_mesh(LD64(caller + 0x88));
    if (!mesh) return;
    unsigned n = (unsigned)c->x[26];
    float dt;
    memcpy(&dt, &c->v[8], sizeof dt);
    if (n < 3 || n > 256 || !(dt >= .001f && dt <= .067f) ||
        LD32(data + 0x48) != n || LD32(sim + 0x28) != n || LD32(sim + 0x38) != n) return;
    const float (*particles)[4] = (const float (*)[4])(uintptr_t)LD64(data + 0x40);
    float (*now)[4] = (float (*)[4])(uintptr_t)LD64(sim + 0x20);
    float (*prev)[4] = (float (*)[4])(uintptr_t)LD64(sim + 0x30);
    unsigned count = LD32(data + 0x58);
    if (!particles || !now || !prev || now == prev) return;
    uint64_t pairs = LD64(caller + 0x30);
    if (mesh == GARMENT_CAPE && count >= 2 && count <= n && LD32(caller + 0x6c) == 1 &&
        pairs && mem_guest_readable(pairs, count * 32u) && LD32(data+0x80)) {
        uint64_t poses = LD64(data+0x78), rest = poses ? LD64(poses) : 0;
        uint64_t points = rest ? LD64(rest+0x20) : 0;
        if (points && LD32(rest+0x28) == n && mem_guest_readable(points, n*16u))
            garment_transport(n, particles, now, prev, (const float (*)[2][4])(uintptr_t)pairs,
                              count, (const float (*)[4])(uintptr_t)points, dt);
    }
    garment_drag(n, particles, now, prev, dt);
}

// A wide panel has three spine-driven pins. Only the yoke is gathered
// at the shoulders. Below it, limit the drop perpendicular to the seam:
// sliding or folding along the seam must not pull either corner sideways.
static int garment_tethers(uint64_t sim, uint64_t set, float strength) {
    uint64_t data = LD64(sim+0x18);
    unsigned n = LD32(sim+0x28), count = LD32(set+0x30);
    const ClothVec *pose = garment_panel_pose(sim, data, n);
    if (!pose || n < 16 || LD32(data+0x58) != 3 || count != n-3 || !(strength > 0.f && strength <= 1.f)) return 0;
    uint64_t fixed = LD64(data+0x50), links = LD64(set+0x28), points = LD64(sim+0x20);
    if (!fixed || !links || !points || !mem_guest_readable(fixed, 6) ||
        !mem_guest_readable(links, count*12u) || !mem_guest_readable(points, n*16u)) return 0;

    ClothVec *x = (ClothVec *)(uintptr_t)points;
    unsigned pin[3] = {LD16(fixed), LD16(fixed+2), LD16(fixed+4)};
    if (pin[0] >= n || pin[1] >= n || pin[2] >= n) return 0;
    unsigned left = pin[0], right = pin[1];
    for (int i = 0; i < 2; i++) {
        if (cloth_sq(pose[pin[i]]-pose[pin[2]]) > cloth_sq(pose[left]-pose[right])) {
            left = pin[i];
            right = pin[2];
        }
    }
    ClothVec axis = x[right]-x[left], rest_axis = pose[right]-pose[left];
    float width = sqrtf(cloth_sq(axis)), rest_width = sqrtf(cloth_sq(rest_axis));
    if (!(rest_width > .48f && rest_width < 3.f && width > .1f && width < 3.f)) return 0;
    axis /= width;
    rest_axis /= rest_width;
    ClothVec center = x[left] + .5f*(x[right]-x[left]);

    struct StretchLink { uint16_t from, to; float length, stiffness; } link[256];
    _Static_assert(sizeof(struct StretchLink) == 12, "1.4.3 stretch link size");
    memcpy(link, (const void *)(uintptr_t)links, count * sizeof *link);
    float longest = 0.f;
    for (unsigned j = 0; j < count; j++) {
        unsigned i = link[j].from, k = link[j].to;
        if ((i != pin[0] && i != pin[1] && i != pin[2]) || k >= n ||
            k == pin[0] || k == pin[1] || k == pin[2] ||
            !(link[j].length > 0.f && link[j].length < 8.f &&
              link[j].stiffness >= 0.f && link[j].stiffness <= 1.f)) return 0;
        float along = cloth_dot(pose[k]-pose[i], rest_axis);
        float drop2 = link[j].length*link[j].length - along*along;
        if (!(drop2 > 0.f)) return 0;
        link[j].length = sqrtf(drop2);
        longest = fmaxf(longest, link[j].length);
    }
    // The upper-arm capsule starts about 20 cm from the spine on each side.
    float shoulder = fminf(.20f, .5f*width);
    for (unsigned j = 0; j < count; j++) {
        unsigned k = link[j].to;
        float drop = link[j].length;
        if (drop < .20f*longest) continue;  // Local range already holds the collar.
        ClothVec d = x[k]-center;
        float along = cloth_dot(d,axis);
        if (drop < .50f*longest) along = fminf(shoulder, fmaxf(-shoulder, along));
        d -= along*axis;
        float q = cloth_sq(d);
        if (!(q > drop*drop)) continue;
        d[3] = 0.f;
        x[k] -= d*((1.f-drop/sqrtf(q))*strength*link[j].stiffness);
    }
    return 1;
}

void f_7003adfb50(Cpu *c) {
    unsigned type = LD32(c->x[25] + 0x24);
    // StandardLink, StretchLink, BendLink, BendStiffness and their packed (Mx) variants.
    if (!cloth_step_link(type) && type != 2) return;
    if (!step_word || LD8(c->x[23] + 0x2b) || LD32(c->x[19] + 0x178) != 1) return;
    uint32_t bits = (uint32_t)atomic_load_explicit(step_word, memory_order_acquire);
    float ratio, dt, strength;
    memcpy(&ratio, &bits, sizeof ratio);
    memcpy(&dt, (const void *)(uintptr_t)(c->x[19] + 0x190), sizeof dt);
    ratio = cloth_step_ratio(ratio, dt);
    if (!ratio) return;
    int style = atomic_load_explicit(&garment_motion, memory_order_relaxed);
    if (!style && (type == 2 || ratio >= 1.f)) return;
    int mesh = garment_mesh(c->x[21]);
    if (!mesh) return;
    memcpy(&strength, &c->v[0], sizeof strength);
    if (style && mesh == GARMENT_CAPE && type == 1 && strength > 0.f && strength <= 1.f) {
        uint64_t sim = c->x[19], data = LD64(sim+0x18), set = c->x[25];
        unsigned n = LD32(sim+0x28);
        if (n >= 16 && data && LD32(data+0x58) == 3 && garment_panel_pose(sim, data, n)) {
            uint64_t x = LD64(sim+0x20), p = LD64(data+0x40);
            if (x && p && mem_guest_readable(x,n*16u) && mem_guest_readable(p,n*16u) &&
                garment_tension((ClothVec *)(uintptr_t)x, (const float (*)[4])(uintptr_t)p, n,
                                 LD64(set+0x28), LD32(set+0x30), 0, strength)) {
                strength = 0.f;
                memcpy(&c->v[0], &strength, sizeof strength);
                return;
            }
        }
    }
    if (type == 2) {
        if (style && mesh == GARMENT_CAPE && garment_tethers(c->x[19], c->x[25], strength)) {
            static atomic_flag logged = ATOMIC_FLAG_INIT;
            if (!atomic_flag_test_and_set_explicit(&logged, memory_order_relaxed))
                rt_log("cloth: sliding seam active, free hem");
            strength = 0.f;  // Already projected. Skip the stock tether pass.
            memcpy(&c->v[0], &strength, sizeof strength);
        }
        return;
    }
    float scale = ratio * ratio;
    if (style) {
        // Keep seams taut. Let adjacent triangles fold instead of stretching the panel.
        if (type == 1 || type == 13) scale += .38f * ratio * (1.f - ratio);
        else if (mesh == GARMENT_CAPE) scale = 0.f;
        else if (type == 3 || type == 14) scale *= .012f;
        else scale *= .035f;
    }
    strength *= scale;
    memcpy(&c->v[0], &strength, sizeof strength);
}
void garment_init(_Atomic uint64_t *step) {
    step_word = step;
#ifdef RT_PATCH_PAGE
    rt_register_host(RT_PATCH_PAGE + 0xb30, f_7003adfb30);
    rt_register_host(RT_PATCH_PAGE + 0xb40, f_7003adfb40);
    rt_register_host(RT_PATCH_PAGE + 0xb50, f_7003adfb50);
#endif
}

void garment_toggle(int enabled) {
    if (!step_word) return;
    if (enabled == atomic_load_explicit(&garment_motion, memory_order_relaxed)) return;
    atomic_store_explicit(&garment_motion, enabled, memory_order_relaxed);
    rt_patch_switch(rt_patch_set("garments"), enabled);
}
