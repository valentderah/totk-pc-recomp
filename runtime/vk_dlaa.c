// DLAA: NVIDIA DLSS at the scene's own size (TOTK_DLAA, totk.ini dlaa). NGX is loaded at run time from the driver's
// NGX core: on Windows _nvngx.dll, found through HKLM\SOFTWARE\NVIDIA Corporation\Global\NGXCore; on Linux
// libnvidia-ngx.so.1, which the NVIDIA driver installs on the library path. NGX loads the DLSS model from the folder of
// the executable: nvngx_dlss.dll on Windows, libnvidia-ngx-dlss.so.<version> on Linux. No NVIDIA SDK code or header is
// compiled in: the few NGX types used are declared here from the SDK's documented ABI, the way the Metroid Dread
// recomp's dlss.c reaches the core (read for behaviour only).
//
// The core's parameter object is a C++ class whose virtual functions are called through its vtable: the Set overloads
// in slots 0-7 and the Get overloads in 8-15. MSVC (the Windows core) lays out each group of overloads in reverse
// declaration order, the Itanium C++ ABI (the Linux core, built with GCC) in declaration order. vtable_ok checks the
// layout with a set-then-get round trip before anything relies on it.
//
// Where DLAA runs in the frame, the jitter and the motion vectors: see the sections below.
//
// The scene upscaler (scene_upscaler) is DLSS, AMD FSR 3.1 (vk_fsr3.cpp, built from the FidelityFX SDK 1.1.4 sources)
// or AMD FSR 4 (vk_ffx.c, AMD's FSR SDK 2.4 libraries, Windows): the arming, the jitter, the motion vectors and the
// copy of the result below are shared, and only the call that upscales differs (evaluate, fsr_evaluate).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "input.h"
#include "fs.h"
#include "travel_prefetch.h"
#include "gfx.h"
#include "ui/menu.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "vk_ffx.h"
#include "vk_fg.h"
#include "vk_fsr3.h"
#include "vk_xess.h"
#include "vk_rec.h"
#include "dlaa_mv_spv.h"
#include "fxaa_copy_spv.h"

typedef int NgxResult;   // NVSDK_NGX_Result: 1 success, 0xBAD00000 | n failures
#define NGX_OK(r) (((unsigned)(r) & 0xFFF00000u) != 0xBAD00000u)
#define NGX_VERSION_API 0x15
#define NGX_FEATURE_SUPERSAMPLING 1
#define NGX_PERFQ_DLAA 5   // NVSDK_NGX_PerfQuality_Value: 0 performance, 1 balanced, 2 quality, 3 ultra performance
typedef struct NgxParam NgxParam;
typedef struct NgxHandle NgxHandle;
typedef struct { void *slot[17]; } NgxParamVtbl;
struct NgxParam { const NgxParamVtbl *vt; };
typedef struct {   // NVSDK_NGX_ImageViewInfo_VK
    VkImageView view;
    VkImage image;
    VkImageSubresourceRange range;
    VkFormat format;
    unsigned width, height;
} NgxImageView;
typedef struct {   // NVSDK_NGX_Resource_VK
    union { NgxImageView img; struct { VkBuffer buffer; unsigned bytes; } buf; } r;
    int type;      // 0 image view, 1 buffer
    _Bool rw;
} NgxResourceVK;

typedef NgxResult (*PFN_Init)(unsigned long long app, const wchar_t *path, VkInstance, VkPhysicalDevice, VkDevice,
                              PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, int version, const void *info);
typedef NgxResult (*PFN_ReqExt)(unsigned *ni, const char ***ie, unsigned *nd, const char ***de);
typedef NgxResult (*PFN_Params)(NgxParam **);
typedef NgxResult (*PFN_DestroyParams)(NgxParam *);
typedef NgxResult (*PFN_Create)(VkCommandBuffer, int feature, NgxParam *, NgxHandle **);
typedef NgxResult (*PFN_Evaluate)(VkCommandBuffer, const NgxHandle *, const NgxParam *, void *callback);
typedef NgxResult (*PFN_Release)(NgxHandle *);

static struct {
    void *core;   // the NGX core library (an HMODULE on Windows)
    PFN_Init init;
    PFN_ReqExt req_ext;
    PFN_Params caps, alloc_params;
    PFN_DestroyParams destroy_params;
    PFN_Create create;
    PFN_Evaluate evaluate;
    PFN_Release release;
    int tried, loaded, available;
    int wanted;   // -1 not read yet
} N = {.wanted = -1};

typedef void (*SetI)(NgxParam *, const char *, int);
typedef void (*SetU)(NgxParam *, const char *, unsigned);
typedef void (*SetF)(NgxParam *, const char *, float);
typedef void (*SetP)(NgxParam *, const char *, void *);
typedef NgxResult (*GetI)(const NgxParam *, const char *, int *);
typedef NgxResult (*GetU)(const NgxParam *, const char *, unsigned *);
typedef NgxResult (*GetF)(const NgxParam *, const char *, float *);
typedef NgxResult (*GetP)(const NgxParam *, const char *, void **);
// The SDK declares Set(u64), Set(float), Set(double), Set(u32), Set(int), Set(ID3D11Resource *), Set(ID3D12Resource *),
// Set(void *), then the Get overloads in the same order, then Reset.
#ifdef _WIN32
enum { S_P = 0, S_D12, S_D11, S_I, S_U32, S_D, S_F, S_U64, G_P, G_D12, G_D11, G_I, G_U32, G_D, G_F, G_U64 };
#else
enum { S_U64 = 0, S_F, S_D, S_U32, S_I, S_D11, S_D12, S_P, G_U64, G_F, G_D, G_U32, G_I, G_D11, G_D12, G_P };
#endif
static void p_seti(NgxParam *p, const char *n, int v) { ((SetI)p->vt->slot[S_I])(p, n, v); }
static void p_setu(NgxParam *p, const char *n, unsigned v) { ((SetU)p->vt->slot[S_U32])(p, n, v); }
static void p_setf(NgxParam *p, const char *n, float v) { ((SetF)p->vt->slot[S_F])(p, n, v); }
static void p_setp(NgxParam *p, const char *n, void *v) { ((SetP)p->vt->slot[S_P])(p, n, v); }
static int p_geti(const NgxParam *p, const char *n, int *v) { return NGX_OK(((GetI)p->vt->slot[G_I])(p, n, v)); }
static int p_getu(const NgxParam *p, const char *n, unsigned *v) { return NGX_OK(((GetU)p->vt->slot[G_U32])(p, n, v)); }
static int p_getf(const NgxParam *p, const char *n, float *v) { return NGX_OK(((GetF)p->vt->slot[G_F])(p, n, v)); }
static int p_getp(const NgxParam *p, const char *n, void **v) { return NGX_OK(((GetP)p->vt->slot[G_P])(p, n, v)); }

#ifdef _WIN32
#define DLSS_MODEL "nvngx_dlss.dll"
#else
#define DLSS_MODEL "libnvidia-ngx-dlss.so.<version>"
#endif

// The scene upscaler picked at start (scene_upscaler; without it dlaa = 1 is DLSS): a restart applies another. AMD FSR
// 3.1 (vk_fsr3.cpp) and FSR 4 (vk_ffx.c) take the same inputs at the same point of the frame as DLSS; FSR 3.1 runs on
// any GPU, FSR 4 on Windows where AMD's libraries offer it for the GPU (vk_ffx_init). AMD ships those libraries for
// Windows only, so elsewhere fsr4 is off.
int vk_upscaler_engine(void) {
    static int e = -1;
    if (e < 0) {
        const char *v = cfg_scene_upscaler();
        e = !strcmp(v, "dlss") ? UPSCALER_DLSS : !strcmp(v, "fsr3") ? UPSCALER_FSR3
          : !strcmp(v, "fsr4") ? UPSCALER_FSR4 : !strcmp(v, "xess") ? UPSCALER_XESS : UPSCALER_OFF;
#ifndef _WIN32
        if (e == UPSCALER_FSR4) {
            rt_log("dlaa: scene_upscaler = fsr4 runs on Windows only (AMD's FSR SDK has no Linux libraries): off");
            e = UPSCALER_OFF;
        }
        if (e == UPSCALER_XESS) {
            rt_log("dlaa: scene_upscaler = xess runs on Windows only (Intel ships no native libxess.so yet, intel/xess#71): off");
            e = UPSCALER_OFF;
        }
#endif
    }
    return e;
}

// The setting's name of an engine, and the name the log gives it.
static const char *engine_value(int e) {
    return e == UPSCALER_DLSS ? "dlss" : e == UPSCALER_FSR3 ? "fsr3" : e == UPSCALER_FSR4 ? "fsr4"
         : e == UPSCALER_XESS ? "xess" : "off";
}
static const char *engine_name(int e) {
    return e == UPSCALER_DLSS ? "DLSS" : e == UPSCALER_FSR3 ? "FSR 3.1" : e == UPSCALER_FSR4 ? "FSR 4"
         : e == UPSCALER_XESS ? "XeSS" : "none";
}

// The engine picked at start while the settings still name it (the menu turns it off at once, as dlaa did). Read at
// each present and more (resolution.c, vk_mvprev.c), so the settings are looked up again only after one changed.
int vk_upscaler_on(void) {
    static volatile unsigned seen;   // the cfg_version read, + 1 (0: never)
    static volatile int on;
    unsigned v = cfg_version();
    if (__atomic_load_n(&seen, __ATOMIC_ACQUIRE) != v + 1) {
        int e = vk_upscaler_engine();
        __atomic_store_n(&on, e && !strcmp(cfg_scene_upscaler(), engine_value(e)), __ATOMIC_RELAXED);
        __atomic_store_n(&seen, v + 1, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&on, __ATOMIC_RELAXED);
}

// NGX is brought up only when DLSS is the scene upscaler at start: its device extensions can only be asked for at
// device creation, and loading the driver's NGX core on every NVIDIA machine would cost start time and change the device
// with DLSS off. So the choice applies after a restart; with DLSS not picked (off or FSR), nothing of NGX runs. FSR
// 4's device extensions are chosen at device creation as well (vk_ffx_device_exts).
int vk_dlaa_wanted(void) {
    static int wanted = -1;
    if (wanted < 0) wanted = vk_upscaler_engine() == UPSCALER_DLSS;
    return wanted;
}

static int core_load(void) {
    if (N.tried) return N.loaded;
    N.tried = 1;
    char path[PLAT_PATH_MAX];
    if (!plat_ngx_core_path(path, sizeof path)) {
        rt_log("dlaa: the driver has no NGX core (registry NGXCore missing): DLAA off");
        return 0;
    }
    N.core = plat_lib_open(path);
    if (!N.core) {
        char why[256];
        plat_lib_error(why, sizeof why);
        rt_log("dlaa: cannot load %s (%s; not an NVIDIA driver, or one without NGX): DLAA off", path, why);
        return 0;
    }
#define FN(f, name) N.f = plat_lib_sym(N.core, name)
    FN(init, "NVSDK_NGX_VULKAN_Init_Ext2");
    FN(req_ext, "NVSDK_NGX_VULKAN_RequiredExtensions");
    FN(caps, "NVSDK_NGX_VULKAN_GetCapabilityParameters");
    FN(alloc_params, "NVSDK_NGX_VULKAN_AllocateParameters");
    FN(destroy_params, "NVSDK_NGX_VULKAN_DestroyParameters");
    FN(create, "NVSDK_NGX_VULKAN_CreateFeature");
    FN(evaluate, "NVSDK_NGX_VULKAN_EvaluateFeature");
    FN(release, "NVSDK_NGX_VULKAN_ReleaseFeature");
#undef FN
    if (!N.init || !N.req_ext || !N.caps || !N.alloc_params || !N.create || !N.evaluate || !N.release) {
        rt_log("dlaa: the NGX core %s lacks Vulkan entry points: DLAA off", path);
        return 0;
    }
    N.loaded = 1;
    rt_log("dlaa: NGX core %s", path);
    return 1;
}

static int listed(const char *const *list, uint32_t n, const char *s) {
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i], s)) return 1;
    return 0;
}

void vk_dlaa_instance_exts(const char **ext, uint32_t *n, uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **ie = NULL, **de = NULL;
    vk_xess_instance_exts(ext, n, max);   // XeSS's, when it is the engine
    if (!vk_dlaa_wanted() || !core_load() || !NGX_OK(N.req_ext(&ni, &ie, &nd, &de))) return;
    for (unsigned i = 0; i < ni; i++)
        if (!listed(ext, *n, ie[i]) && *n < max) ext[(*n)++] = ie[i];
}

void vk_dlaa_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n,
                         uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **ie = NULL, **de = NULL;
    vk_ffx_device_exts(have, nhave, ext, n, max);   // FSR 4's, when it is the engine
    vk_xess_device_exts(have, nhave, ext, n, max);  // XeSS's, when it is the engine
    if (!vk_dlaa_wanted() || !core_load() || !NGX_OK(N.req_ext(&ni, &ie, &nd, &de))) return;
    for (unsigned i = 0; i < nd; i++) {
        int ok = 0;
        for (uint32_t k = 0; k < nhave && !ok; k++) ok = !strcmp(have[k].extensionName, de[i]);
        if (!ok) rt_log("dlaa: the device lacks %s, which NGX asks for", de[i]);
        else if (!listed(ext, *n, de[i]) && *n < max) ext[(*n)++] = de[i];
    }
}

static int vtable_ok(void) {
    NgxParam *p = NULL;
    if (!NGX_OK(N.alloc_params(&p)) || !p) return 0;
    int i = 0;
    unsigned u = 0;
    float f = 0;
    void *v = NULL;
    p_seti(p, "TotK.Test.I", -12345);
    p_setu(p, "TotK.Test.U", 4000000000u);
    p_setf(p, "TotK.Test.F", 1.25f);
    p_setp(p, "TotK.Test.P", (void *)p);
    int ok = p_geti(p, "TotK.Test.I", &i) && i == -12345 && p_getu(p, "TotK.Test.U", &u) && u == 4000000000u &&
             p_getf(p, "TotK.Test.F", &f) && f == 1.25f && p_getp(p, "TotK.Test.P", &v) && v == (void *)p;
    if (N.destroy_params) N.destroy_params(p);
    if (!ok) rt_log("dlaa: NGX parameter layout check failed (i=%d u=%u f=%g p=%p): DLAA off", i, u, f, v);
    return ok;
}

// The upscaler's half of the per-object motion's gate (vk_objmv_wanted, below the frame state): DLSS once NGX came up
// with it (vk_dlaa_available), FSR 3.1 whenever it is the scene upscaler picked at start, FSR 4 once AMD's libraries
// offered it for the device (vk_ffx_available), XeSS once its DLL answered (vk_xess_available). Latched in
// vk_dlaa_init, before the first frame: with no upscaler, or one that did not come up, it stays 0.
static int objmv;

void vk_dlaa_init(void) {
    objmv = vk_upscaler_engine() == UPSCALER_FSR3;
    if (vk_upscaler_engine() == UPSCALER_FSR4) {
        vk_ffx_init();
        objmv = vk_ffx_available();
        return;
    }
    if (vk_upscaler_engine() == UPSCALER_XESS) {
        vk_xess_init();
        objmv = vk_xess_available();
        return;
    }
}

// NGX starts workers that retain the Vulkan device. Tie its lifetime to the game renderer,
// not the short-lived devices used for shader preparation and Vulkan diagnostics.
void vk_dlss_start(void) {
    if (!vk_dlaa_wanted() || !core_load()) return;
    // The executable's folder, where NGX looks for the DLSS model library and writes its logs.
    wchar_t wdir[PLAT_PATH_MAX];
    if (!plat_exe_dir_wide(wdir, PLAT_PATH_MAX)) {
        rt_log("dlaa: cannot name the executable's folder for NGX: DLAA off");
        return;
    }
    // 231313132: the application id NVIDIA's DLSS samples use for builds without an NVIDIA-issued id
    const VkCtx *c = vk_ctx();
    NgxResult r = N.init(231313132ull, wdir, c->instance, c->phys, c->device, vkGetInstanceProcAddr,
                         vkGetDeviceProcAddr, NGX_VERSION_API, NULL);
    if (!NGX_OK(r)) {
        rt_log("dlaa: NGX init failed (%08x): DLAA off", (unsigned)r);
        return;
    }
    if (!vtable_ok()) return;
    NgxParam *caps = NULL;
    int avail = 0, driver = 0;
    if (NGX_OK(N.caps(&caps)) && caps) {
        p_geti(caps, "SuperSampling.Available", &avail);
        p_geti(caps, "SuperSampling.NeedsUpdatedDriver", &driver);
    }
    N.available = avail != 0;
    objmv = N.available;   // vk_dlaa_available: wanted, and DLSS came up
    rt_log("dlaa: NGX up; DLSS %s%s", avail ? "available" : "NOT available (is " DLSS_MODEL " next to the executable?)",
           driver ? "; the driver needs an update" : "");
}

int vk_dlaa_available(void) { return vk_dlaa_wanted() && N.available; }

// ---------------------------------------------------------------- where DLAA runs in TotK's frame
// Measured (TOTK_DUMP, frame 2100 at Lookout Landing, 2560x1440 scene): the G-buffer passes draw into five targets with
// the scene depth (d32f at the scene size), one of them the R11G11B10F light target; lighting and the transparents
// then draw into that light target alone, the last time with the scene depth attached; the first pass narrower than a
// quarter of the scene starts the bloom chain, which reads it. After the bloom come the tonemap and post passes, then
// the HUD is drawn into the same target and a last pass copies it to the 8-bit output.
// So: after the G-buffer, a pass at the scene size with exactly one colour target (R11G11B10F or RGBA16F) and the D32F
// depth arms the frame with that pair; the next pass at most a quarter as wide ends the scene (no jitter after it) and,
// when the scene is as wide as the output, runs DLAA on the armed target first. Bloom, tonemap, post and HUD then all
// work on the anti-aliased picture. With DLAA the scene ends before that, at the first pass into the light target after
// the lighting: the fog and the particles then go over DLAA's picture (effects_point).
// Upscaling (a scene smaller than the output: TOTK_DLSS quality/balanced/performance, or the game's own 5/6): measured
// at a 960x536 scene, 1920x1080 output, the bloom and its composite write back into the light target at the scene size,
// then one full-screen draw (the FXAA shader below, which also scales) reads it into an output-sized R11G11B10F target
// with no depth, and the HUD is drawn over that target at the output size. DLSS runs at the begin of that pass: it
// reads the light target and its result is blitted into the pass's target, whose scaling draw is then skipped. The
// HUD, drawn afterwards into the same target, is never jittered nor passed through DLSS.
// The scaling draw is not always that FXAA shader: at a 1280x720 scene and 1920x1080 output (1.4.3, dlss = quality)
// the game's tonemap (guest fs 7e114c4330dc212a) reads the light target and writes the output-sized target itself,
// over DLSS's picture, so the jittered scene reached the screen and the whole picture shook. So from DLSS's evaluation
// to the frame's end, draws in passes larger than the light target sample DLSS's output in its place
// (vk_dlaa_swap_img, applied by vk_exec_draw.c tex_info): whichever shader scales, it scales DLSS's picture.
static struct {
    VkExecTarget color, depth;   // the armed pair, valid in the frame it was armed
    int armed, done, gbuf;       // this frame: armed on the light target, DLAA ran, the G-buffer was drawn
    uint32_t gbuf_w;             // the widest G-buffer's width this frame
    VkImage nodepth;             // this frame: a G-buffer-size target drawn without depth while nothing was armed
    int ended, up;               // this frame: the scene is drawn (jitter over), DLSS wrote the scaled output
    int fx_copy;                 // this frame: the FXAA at the scene size got a copy in its place (scene_fxaa_copy)
    uint64_t fx_copies;          // the frames of those that were upscaled
    uint64_t end_fence;          // a chunked replay: the submission and op the scan ended the scene at (ended_at)
    uint32_t end_pos;
    struct Size {                // a DLSS feature and its work images per scene size (dynamic resolution flips it)
        uint32_t w, h, ow, oh;   // render size, output size
        VkImage out, mv;
        VmaAllocation out_mem, mv_mem;
        VkImageView out_view, mv_view;
        VkImage mask, chars[2];  // the mask DLSS or FSR 3.1 reads, the character class mask of this and last frame (R8)
        VmaAllocation mask_mem, chars_mem[2];
        VkImageView mask_view, chars_view[2];
        int chars_cur, chars_ok; // chars[chars_cur] is written next; chars_ok: the other holds last frame's
        NgxHandle *feat;
        uint64_t used;           // evals count when it last ran
    } sizes[5], *last;           // last: the one the previous DLAA frame ran with
    VkImage last_color;          // the target DLAA ran on last frame: another one means a new history
    NgxParam *params;
    int failed, reset;
    uint64_t evals, frames_missed, fx_frames;   // fx_frames: DLAA ran before the effects (effects_point)
    VkImage glight;              // this frame: the light target among the G-buffer's targets (gbuf_light)
    VkExecTarget glight_z;       // that G-buffer's depth, the scene depth
    VkImage light_z;             // this frame: the D16 depth the lighting draws into the light target with
    int fx_on;                   // dlaa_effects_after, read at each present while DLSS runs
    int fx_seen, fx_open, fx_bad;   // this frame: the point found / the scene not ended since / drawn on after it
    int fx_comp;                 // this frame: a full-size pass into the light target without depth after the lighting
    uint32_t fx_steady;          // DLSS frames in a row with the point found and nothing of the scene after it
    // jitter (vk_dlaa_viewport)
    VkImage jdepth;              // the scene depth of the last frame DLAA ran on: passes drawing with it are jittered
    float jx, jy;                // the offset the next scene draws take, render pixels (window x right, y down)
    float ux, uy;                // the offset this frame's scene draws took (DLSS and the motion vectors get these)
    uint32_t jframe;
    int jit_ok, jit_used, hold;  // jitter allowed this frame / a draw used it / frames left without it
    uint64_t holds;
    // camera (vk_dlaa_draw) and motion vectors (mv_pass)
    uint64_t cam_addr;           // this frame's scene camera block (c4 of a scene draw's vertex stage), 0: none seen
    VkBuffer camb;               // two CAM_SLOT slots: this frame's block and last frame's
    VmaAllocation camb_mem;
    VkBuffer mvm;                // MVM_SLOTS pairs of blocks for dlaa_mv.comp: the identity and the reprojection (mv_pass)
    VmaAllocation mvm_mem;
    uint8_t *mvm_map;
    uint32_t mvm_slot;
    double cam_prev[16];         // last frame's view-projection (rows 3-6 of its block), for the reprojection
    int cam_slot, cam_prev_ok;   // the slot this frame writes / the other slot holds last frame's camera
    VkDescriptorSetLayout mv_dsl;
    VkPipelineLayout mv_layout;
    VkPipeline mv_pipe;
    VkSampler mv_samp;
    int mv_ok;                   // -1 not built, 0 failed, 1 ready
    uint64_t mv_frames, mv_none, masked;   // masked: frames with the characters' bias mask
    uint64_t why[3];             // history resets: scene size changed, no camera, scene target changed
    int on;                      // the dlaa setting, read at each present (the menu switches it live)
    int preset, preset_dirty;    // the DLSS model features are created with (preset_value); a change pending
    int fixed_exposure;          // dlss_fixed_exposure the features are created with (preset_check)
    VkExecTarget ids;            // this frame's G-buffer target 0 (object classes in green), valid with ids_ok
    int ids_ok;
    unsigned cfg_seen;           // cfg_version when preset was read
    uint64_t last_eval_ns;       // plat_now_ns of the previous evaluation (FrameTimeDeltaInMsec)
    // frame generation (vk_fg.cpp): without an upscaler the scene is followed for it alone ("frame generation" below)
    int fg;                      // frame generation follows the scene this frame (vk_fg_wanted), read at each present
    int bloom;                   // this frame: the bloom chain began after the scene ended
    int hud, hud_wait, fin, gen; // this frame: the picture before the HUD was taken / hud_t is the scaling pass's
                                 // target and its scaling draw came / the copy into the window texture came / the
                                 // generation ran (vk_dlaa_sub_end)
    VkExecTarget hud_t, win;     // the output-sized target the scene is scaled into; the window texture
    VkExecTarget fg_pic;         // the float picture the HUD-less copy was taken from
    VkExecTarget lit;            // color as vk_dlaa_plan armed it, for a chunked replay's scan (vk_dlaa_hud_plan): the
                                 // chunks' records give color its image of their own op while the scan goes on (target_now)
    int fin_scan;                // this frame: a scan found the copy into the window texture, win is as it resolved it
    int fg_hdr;                  // the swapchain was HDR10 then: the float picture is interpolated, not the window texture
    float cam_dr[2];             // the viewport depth range of the draw cam_addr was noted at
    int fg_mv_ok;                // the SDK prepared from the frame's motion image (fg_motion, fg_prepare)
    int fsr;                     // the AMD FSR engine (UPSCALER_FSR3 or UPSCALER_FSR4, picked at start), 0: DLSS
    // The scene depth as it is before the first pass into the lit scene (depth_snapshot, "motion depth")
    VkImage zc;
    VmaAllocation zc_mem;
    VkImageView zc_view;
    uint32_t zc_gen;             // counts the copies made (atomic); 0 none yet
    uint32_t zc_w, zc_h;
    VkImage zc_src;              // the scene depth it was copied from this frame, VK_NULL_HANDLE: none this frame
} D = {.mv_ok = -1, .cfg_seen = ~0u};
#define DLSS_SIZES (sizeof D.sizes / sizeof D.sizes[0])

const VkTexImage *vk_dlaa_swap_img;
VkImageView vk_dlaa_swap_view;

// DLSS needs NGX and its model, FSR 4 AMD's libraries with FSR 4 for the GPU, FSR 3.1 runs on any GPU the back end
// runs on: on already says the engine is there (vk_dlaa_frame).
static int dl_active(void) { return !D.failed && D.on; }
// The scene is followed (its G-buffer, light target, end and camera): for the upscaler, for frame generation, or both.
static int track(void) { return dl_active() || D.fg; }
int vk_dlaa_fg_on;               // D.fg for vk_exec_draw.c's per-draw test (vk_dlaa_hud)

int vk_upscaler_running(void) {
    return dl_active() && D.evals ? (D.fsr ? D.fsr : UPSCALER_DLSS) : UPSCALER_OFF;
}

// For the menu. DLSS: after a start with it picked, what NGX said; before, an NVIDIA GPU and the DLL (an NVIDIA GPU
// without RTX shows only once NGX came up). FSR 4 likewise: Windows, AMD's two libraries, then after a start with it
// picked what they offered for the device (vk_ffx_init), before one an AMD GPU (the libraries decide which Radeons get
// FSR 4, so another Radeon shows only after that start). FSR 3.1 is built in.
int vk_upscaler_missing(int engine) {
    if (engine == UPSCALER_FSR4) {
#ifndef _WIN32
        return UPSCALER_MISSING_OS;
#else
        if (!res_ffx_dlls()) return UPSCALER_MISSING_DLL;
        if (vk_ffx_tried()) return vk_ffx_available() ? 0 : UPSCALER_MISSING_GPU;
        if (!vk_ctx()) return 0;   // settings window before the game device exists
        return vk_ctx()->props.vendorID == 0x1002 ? 0 : UPSCALER_MISSING_GPU;
#endif
    }
    if (engine == UPSCALER_XESS) {
#ifndef _WIN32
        // Intel's XeSS SDK Vulkan API (xess_vk.h) is cross-platform, but no native libxess.so is published yet
        // (intel/xess#71). The only Linux XMX-XeSS path today is Proton-prefix-only (igdext64.dll + a Vulkan layer),
        // which a native Vulkan app cannot load. When Intel ships libxess.so, drop this branch and wire vk_xess.c.
        return UPSCALER_MISSING_OS;
#else
        if (!res_xess_lib()) return UPSCALER_MISSING_DLL;
        if (vk_xess_tried()) return vk_xess_available() ? 0 : UPSCALER_MISSING_GPU;
        return 0; // XeSS runs on any recent GPU (Arc via XMX, others via DP4a); the SDK decides at init.
#endif
    }
    if (engine != UPSCALER_DLSS) return 0;
    if (!res_dlss_dll()) return UPSCALER_MISSING_DLL;
    if (N.tried) return N.available ? 0 : UPSCALER_MISSING_GPU;
    if (!vk_ctx()) return 0;   // settings window before the game device exists
    return vk_ctx()->props.vendorID == 0x10de ? 0 : UPSCALER_MISSING_GPU;
}

// TOTK_FG_OBJECTS (default 1, read once): frame generation's motion image gets the per-object pass over the camera's,
// as DLSS's does. The camera follows Link, so with the camera's motion alone his pixels carry the world's motion and
// the interpolation drew him twice (a soft second outline) and left a trail where he had been. 0 keeps the camera's
// motion alone (stage 2's vectors), for comparisons.
static int fg_objects(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("FG_OBJECTS", "1");
    return on;
}

int vk_fg_objects_on(void) { return D.fg && fg_objects(); }

// The per-object motion's gates (vk_mvprev.c's tables, vk_usnap.c's host copy, vk_exec_draw.c's motion draws and
// lock): the upscaler that reads the motion image (objmv: DLSS once NGX came up, FSR 3.1 picked at start, or FSR 4
// once it came up), or frame
// generation following the scene with its objects. Beside an upscaler frame generation reads the upscaler's motion
// image, objects included whatever TOTK_FG_OBJECTS says.
int vk_objmv_wanted(void) { return objmv || vk_fg_objects_on(); }

static void dl_fail(const char *what, NgxResult r) {
    rt_log("dlaa: %s failed (%08x): DLAA off for this run", what, (unsigned)r);
    D.failed = 1;
    D.jit_ok = 0;   // frame generation may follow the scene on without the upscaler: nothing resolves the jitter then
}

static int image2d(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage, VkImage *img, VmaAllocation *mem,
                   VkImageView *view) {
    const VkCtx *c = vk_ctx();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
                            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, mem, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, view) == VK_SUCCESS;
}

// A third scene size evicts an entry. Its images and views may be in flight or named by the recording open on this
// thread (vk_dlaa_swap_view goes into replay descriptors), which a device wait does not cover: they go through the
// deferred frees, stamped with that recording's value. The DLSS feature has no such path: it goes after an idle wait,
// which needs every queue's lock since the present thread and upload batches submit meanwhile.
static void free_size(struct Size *e) {
    vk_defer_view(e->out_view);
    vk_defer_view(e->mv_view);
    if (e->out) vk_defer_image(e->out, e->out_mem);
    if (e->mv) vk_defer_image(e->mv, e->mv_mem);
    vk_defer_view(e->mask_view);
    if (e->mask) vk_defer_image(e->mask, e->mask_mem);
    for (int i = 0; i < 2; i++) {
        vk_defer_view(e->chars_view[i]);
        if (e->chars[i]) vk_defer_image(e->chars[i], e->chars_mem[i]);
    }
    if (e->feat) {
        vk_queue_lock();
        vkDeviceWaitIdle(vk_ctx()->device);
        vk_queue_unlock();
        N.release(e->feat);
    }
    memset(e, 0, sizeof *e);
}

// The entry for a scene and output size: its output (RGBA16F at the output size, written by DLSS, then blitted into
// the target) and motion vectors (RG16F at the scene size, render pixels), both kept in GENERAL like every image of the
// back end. TotK's dynamic resolution switches between a few sizes; each keeps its feature, the least recently used
// goes for a new one.
// An entry is taken once it has its motion image. out: DLSS will write the output image; frame generation without DLSS
// (fg_motion) needs none, and an entry it made gets one when DLSS first runs at that size.
static void to_general(VkCommandBuffer cb, const VkImage *im, uint32_t n) {
    VkImageMemoryBarrier2 ib[5];
    for (uint32_t i = 0; i < n; i++)
        ib[i] = (VkImageMemoryBarrier2){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                        .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im[i],
                                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = n,
                           .pImageMemoryBarriers = ib};
    vkCmdPipelineBarrier2(cb, &di);
}

static VkFormat out_format(void) {
    static VkFormat fmt = VK_FORMAT_UNDEFINED;
    if (fmt == VK_FORMAT_UNDEFINED) {
        int want = (D.fsr == UPSCALER_FSR3 || D.fsr == UPSCALER_FSR4) && !vk_hdr_wanted() &&
                   rt_knob("FSR_R11G11B10", "1");
        if (want) {
            VkFormatProperties fp;
            vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &fp);
            VkFormatFeatureFlags need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            if ((fp.optimalTilingFeatures & need) == need) fmt = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        }
        if (fmt == VK_FORMAT_UNDEFINED) fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        if (D.fsr == UPSCALER_FSR3 || D.fsr == UPSCALER_FSR4)
            rt_log("fsr: output format %s (TOTK_FSR_R11G11B10)",
                   fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? "B10G11R11_UFLOAT_PACK32" : "R16G16B16A16_SFLOAT");
    }
    return fmt;
}

static struct Size *size_for(VkCommandBuffer cb, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, int out) {
    VkFormat ofmt = out_format();
    VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageUsageFlags u8 = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    struct Size *e = NULL, *lru = &D.sizes[0];
    for (size_t i = 0; i < DLSS_SIZES; i++) {
        struct Size *z = &D.sizes[i];
        if (z->mv && z->w == w && z->h == h && z->ow == ow && z->oh == oh) {
            if (out && !z->out) {
                if (!image2d(ow, oh, ofmt, u, &z->out, &z->out_mem, &z->out_view)) return NULL;
                to_general(cb, &z->out, 1);
            }
            return z;
        }
        if (!z->mv && !e) e = z;
        if (z->used < lru->used) lru = z;
    }
    if (!e) {
        if (D.last == lru) D.last = NULL;
        free_size(e = lru);
    }
    if ((out && !image2d(ow, oh, ofmt, u, &e->out, &e->out_mem, &e->out_view)) ||
        !image2d(w, h, VK_FORMAT_R16G16_SFLOAT, u | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &e->mv, &e->mv_mem, &e->mv_view) ||
        !image2d(w, h, VK_FORMAT_R8_UNORM, u8, &e->mask, &e->mask_mem, &e->mask_view) ||
        !image2d(w, h, VK_FORMAT_R8_UNORM, u8, &e->chars[0], &e->chars_mem[0], &e->chars_view[0]) ||
        !image2d(w, h, VK_FORMAT_R8_UNORM, u8, &e->chars[1], &e->chars_mem[1], &e->chars_view[1])) {
        free_size(e);   // the slot is free again, not an entry without its images
        return NULL;
    }
    VkImage im[5] = {e->mv, e->mask, e->chars[0], e->chars[1], e->out};
    to_general(cb, im, out ? 5 : 4);
    e->w = w, e->h = h, e->ow = ow, e->oh = oh;
    return e;
}

static void full_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &di);
}

static NgxResourceVK res_image(VkImageView v, VkImage img, VkFormat f, uint32_t w, uint32_t h, VkImageAspectFlags a,
                               int rw) {
    NgxResourceVK r;
    memset(&r, 0, sizeof r);
    r.r.img = (NgxImageView){v, img, {a, 0, 1, 0, 1}, f, w, h};
    r.type = 0;
    r.rw = rw;
    return r;
}

// ---------------------------------------------------------------- timing (TOTK_DLAA_TIMES=1)
// GPU timestamps around the camera motion dispatch, the per-object motion pass and DLSS's evaluation, and the CPU
// time of NGX's call and of draining the recorder before it, summed and logged every TIMES_SUMMARY frames:
//   dlaa times: gpu camera motion a ms, object motion b ms, DLSS c ms (frames timed); cpu: recorder drain d ms, NGX
//   evaluate e ms, motion pass recording f ms
// Each frame takes its own slot of TIMES_SLOTS; a slot's results are read when it comes round again (by then the GPU is
// long done with it; not ready: that frame is left out).
enum { T_MV0, T_MV1, T_OBJ, T_DL0, T_DL1, T_N };
#define TIMES_SLOTS 8u
#define TIMES_SUMMARY 600
static struct {
    int on;                      // -1 not read
    VkQueryPool pool;
    uint32_t slot;
    int used[TIMES_SLOTS];       // the slot holds a frame's timestamps (all T_N written)
    // Only count CPU costs when this same slot returns a complete set of GPU timestamps.
    struct { uint64_t drain, ngx, mv; } cpu[TIMES_SLOTS];
    double gpu[3];               // ms summed: camera motion, object motion, DLSS
    uint64_t frames, cpu_drain, cpu_ngx, cpu_mv;   // ns summed
} T = {.on = -1};

static int times_on(void) {
    if (T.on < 0) {
        T.on = rt_knob("DLAA_TIMES", "0");
        VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                    .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = TIMES_SLOTS * T_N};
        if (T.on && vkCreateQueryPool(vk_ctx()->device, &qi, NULL, &T.pool) != VK_SUCCESS) T.on = 0;
    }
    return T.on;
}

static void times_mark(VkCommandBuffer cb, int which) {
    if (times_on()) vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, T.pool, T.slot * T_N + (uint32_t)which);
}

// At the start of a frame's timing (mv_pass): the slot's last results are read and it is reset.
static void times_begin(VkCommandBuffer cb) {
    if (!times_on()) return;
    T.slot = (T.slot + 1) % TIMES_SLOTS;
    if (T.used[T.slot]) {
        uint64_t q[T_N];
        if (vkGetQueryPoolResults(vk_ctx()->device, T.pool, T.slot * T_N, T_N, sizeof q, q, sizeof q[0],
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            double ns = vk_ctx()->props.limits.timestampPeriod / 1e6;   // ticks to ms
            T.gpu[0] += (double)(q[T_MV1] - q[T_MV0]) * ns, T.gpu[1] += (double)(q[T_OBJ] - q[T_MV1]) * ns;
            T.gpu[2] += (double)(q[T_DL1] - q[T_DL0]) * ns;
            T.cpu_drain += T.cpu[T.slot].drain;
            T.cpu_ngx += T.cpu[T.slot].ngx;
            T.cpu_mv += T.cpu[T.slot].mv;
            if (++T.frames % TIMES_SUMMARY == 0) {
                rt_log("dlaa times: gpu camera motion %.3f ms, object motion %.3f ms, DLSS %.3f ms (%llu frames timed); "
                       "cpu: recorder drain %.3f ms, NGX evaluate %.3f ms, motion pass recording %.3f ms",
                       T.gpu[0] / TIMES_SUMMARY, T.gpu[1] / TIMES_SUMMARY, T.gpu[2] / TIMES_SUMMARY,
                       (unsigned long long)T.frames, T.cpu_drain / 1e6 / TIMES_SUMMARY, T.cpu_ngx / 1e6 / TIMES_SUMMARY,
                       T.cpu_mv / 1e6 / TIMES_SUMMARY);
                T.gpu[0] = T.gpu[1] = T.gpu[2] = 0, T.cpu_drain = T.cpu_ngx = T.cpu_mv = 0;
            }
        }
    }
    T.used[T.slot] = 0;
    vkCmdResetQueryPool(cb, T.pool, T.slot * T_N, T_N);
}

// ---------------------------------------------------------------- motion vectors
static int cam_mode(void);   // the jitter in the game's camera (below, "jitter in the game's camera")
static int cam_offset(uint64_t blk, float *sx, float *sy);
static int unj_put(VkCommandBuffer cb, const float *blk, float sx, float sy, VkBuffer buf, VkDeviceSize off);
static int unj_rows(VkCommandBuffer cb, const float *blk, float sx, float sy, VkBuffer buf, VkDeviceSize off, int keep);
// The camera's motion first (runtime/shaders/dlaa_mv.comp): this frame's scene camera block is copied out of the
// replay's uniform snapshot (vk_usnap.c, as of the submit call) into one slot of camb, last frame's stays in the other,
// and the compute pass reprojects every pixel's depth through the two (inv4 and mv_pass below). Then the per-object
// pass (vk_exec_draw.c, vk_mvobj_execute) writes the motion of whatever moves on its own over it.
#define CAM_BYTES 256u   // vec4 rows 0-15: view, view-projection (3-6), projection, inverse view
#define CAM_BLOCK 0x940u   // the whole block, kept for the per-object motion pass's vertex shaders (vk_exec_draw.c)
#define CAM_SLOT 0xa00u    // camb slot stride
#define MVM_SLOTS 16u      // frames the GPU may still be reading the reprojection blocks of

static int mv_init(void) {
    if (D.mv_ok >= 0) return D.mv_ok;
    D.mv_ok = 0;
    const VkCtx *c = vk_ctx();
    VkDescriptorSetLayoutBinding b[8] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 8, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dlaa_mv_spv,
                                   .pCode = dlaa_mv_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * CAM_SLOT,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vkCreateDescriptorSetLayout(c->device, &dci, NULL, &D.mv_dsl) != VK_SUCCESS) goto fail;
    VkBufferCreateInfo mbi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = MVM_SLOTS * 2 * CAM_BYTES,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo mai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo minfo;
    if (vmaCreateBuffer(c->vma, &mbi, &mai, &D.mvm, &D.mvm_mem, &minfo) != VK_SUCCESS) goto fail;
    D.mvm_map = minfo.pMappedData;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &D.mv_dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &D.mv_layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &D.mv_samp) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bi, &ai, &D.camb, &D.camb_mem, NULL) != VK_SUCCESS)
        goto fail;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = D.mv_layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &D.mv_pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) goto fail;
    return D.mv_ok = 1;
fail:
    rt_log("dlaa: the motion-vector pass could not be set up: DLAA runs with zero motion");
    return 0;
}

// The reprojection from this frame's clip space to last frame's, last * inverse(this), in double precision: the shader
// took each pixel back to world space through a float inverse of the view-projection, and with TotK's world
// coordinates in the thousands and its far plane the result was noise of a fraction of a pixel and more on distant
// surfaces, which DLSS followed into a shimmer like heat haze (roofs and trees, most of all in the upscaling modes).
// The shader is unchanged: its "this frame" block gets the identity and its "last frame" block this matrix, so it
// applies just the one matrix to each pixel. A still camera gives the identity, and zero motion exactly.
static int inv4(const double m[16], double o[16]) {
    double a[4][8];
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 8; k++) a[r][k] = k < 4 ? m[r * 4 + k] : (k - 4 == r);
    for (int col = 0; col < 4; col++) {
        int piv = col;
        for (int r = col + 1; r < 4; r++)
            if (fabs(a[r][col]) > fabs(a[piv][col])) piv = r;
        if (fabs(a[piv][col]) < 1e-300) return 0;
        for (int k = 0; k < 8; k++) { double t = a[col][k]; a[col][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[col][col];
        for (int k = 0; k < 8; k++) a[col][k] /= d;
        for (int r = 0; r < 4; r++)
            if (r != col) {
                double f = a[r][col];
                for (int k = 0; k < 8; k++) a[r][k] -= f * a[col][k];
            }
    }
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) o[r * 4 + k] = a[r][k + 4];
    return 1;
}

// TOTK_MVOBJ_SURFACE: the per-object motion is checked against the solid scene's depth (vk_mvobj_execute).
static int solid_check(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("MVOBJ_SURFACE", "1");
    return on;
}

// Outside a pass: the number of the copy of the scene depth for the motion draws' check, 0: there is none. It holds the
// depth from this frame's arming; a frame that armed where no copy is taken (DLAA before the effects) gets one here.
static uint32_t solid_gen(VkCommandBuffer cb) {
    const VkExecTarget *z = &D.depth;
    if (!solid_check() || !D.zc || !D.zc_view || D.zc_w != z->width || D.zc_h != z->height) return 0;
    if (D.zc_src != z->image) {
        if (z->format != VK_FORMAT_D32_SFLOAT || z->is3d) return 0;
        VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, z->level, z->base_layer, 1},
                         .dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .extent = {z->width, z->height, 1}};
        vkCmdCopyImage(cb, z->image, VK_IMAGE_LAYOUT_GENERAL, D.zc, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        full_barrier(cb);
    }
    return __atomic_load_n(&D.zc_gen, __ATOMIC_ACQUIRE);
}

// The pass, recorded through the recorder like the replay's own commands. 0: no camera this frame (the vectors stay
// zero and DLSS starts a new history). objects: the per-object pass and the TOTK_MV_CHECK hooks after the camera's
// (DLSS and FSR 3.1, and frame generation unless TOTK_FG_OBJECTS=0). bias > 0 with this frame's G-buffer classes (D.ids)
// also writes e->mask, the bias mask (dlaa_mv.comp); *masked says whether it did.
static int mv_pass(VkExec *ex, struct Size *e, VkImageView zv, float jx, float jy, float bias, int *masked, int objects) {
    *masked = 0;
    VkCommandBuffer cb = ex->cb;
    uint32_t w = e->w, h = e->h;
    VkDescriptorBufferInfo cam;
    if (!mv_init() || !D.cam_addr || !vk_usnap_find(D.cam_addr, CAM_BLOCK, UINT32_MAX, 4, &cam, NULL)) {
        D.mv_none++;
        D.cam_prev_ok = 0;
        e->chars_ok = 0;
        return 0;
    }
    // this frame's view-projection as the snapshot holds it, for the reprojection; kept as last frame's for the next
    const float *cr = (const float *)vk_usnap_bytes(D.cam_addr + 48, 64);
    double cur_vp[16], m[16], ci[16];
    int have_m = 0;
    float osx = 0.0f, osy = 0.0f;
    if (cam_mode()) cam_offset(D.cam_addr, &osx, &osy);
    if (cr) {
        for (int i = 0; i < 16; i++) cur_vp[i] = cr[i];
        for (int k = 0; k < 4; k++) cur_vp[k] -= osx * cr[12 + k], cur_vp[4 + k] -= osy * cr[12 + k];
        if (D.cam_prev_ok && inv4(cur_vp, ci)) {
            for (int r = 0; r < 4; r++)
                for (int k = 0; k < 4; k++) {
                    double v = 0;
                    for (int j = 0; j < 4; j++) v += D.cam_prev[r * 4 + j] * ci[j * 4 + k];
                    m[r * 4 + k] = v;
                }
            have_m = 1;
        }
    }
    int s = D.cam_slot, had_prev = D.cam_prev_ok;
    VkBufferCopy bc = {cam.offset, (VkDeviceSize)s * CAM_SLOT, CAM_BLOCK};
    vkCmdCopyBuffer(cb, cam.buffer, D.camb, 1, &bc);
    full_barrier(cb);
    const float *cb_bytes = osx != 0.0f || osy != 0.0f ? (const float *)vk_usnap_bytes(D.cam_addr, 0xb0) : NULL;
    if (cb_bytes && unj_put(cb, cb_bytes, osx, osy, D.camb, (VkDeviceSize)s * CAM_SLOT)) full_barrier(cb);
    D.cam_slot ^= 1, D.cam_prev_ok = cr != NULL;
    if (cr) memcpy(D.cam_prev, cur_vp, sizeof cur_vp);
    if (!had_prev || !have_m) {   // nothing to reproject into: zero motion, new history
        e->chars_ok = 0;
        return 0;
    }
    VkDescriptorImageInfo zi = {D.mv_samp, zv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, e->mv_view, VK_IMAGE_LAYOUT_GENERAL};
    uint32_t ms = D.mvm_slot++ % MVM_SLOTS;
    float *blk = (float *)(D.mvm_map + (size_t)ms * 2 * CAM_BYTES);   // rows 3-6 of each block are read
    memset(blk, 0, 2 * CAM_BYTES);
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++)
            blk[12 + r * 4 + k] = r == k ? 1.0f : 0.0f, blk[64 + 12 + r * 4 + k] = (float)m[r * 4 + k];
    vmaFlushAllocation(vk_ctx()->vma, D.mvm_mem, (VkDeviceSize)ms * 2 * CAM_BYTES, 2 * CAM_BYTES);
    VkDescriptorBufferInfo cur = {D.mvm, (VkDeviceSize)ms * 2 * CAM_BYTES, CAM_BYTES};
    VkDescriptorBufferInfo prev = {D.mvm, (VkDeviceSize)ms * 2 * CAM_BYTES + CAM_BYTES, CAM_BYTES};
    // The class mask needs the G-buffer at the scene size; otherwise bindings 4-7 get the mask images as stand-ins
    // (the shader returns before reading them with bias 0).
    const VkExecTarget *ids = &D.ids;
    int use = bias > 0 && D.ids_ok && ids->image && ids->width == w && ids->height == h && !ids->is3d;
    VkImageView iv = use ? vk_exec_target_view(ids->img, ids->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                               ids->level, ids->base_layer, 1, 0)
                         : e->mask_view;
    int cur_c = e->chars_cur;
    VkDescriptorImageInfo ii = {D.mv_samp, iv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo mki = {VK_NULL_HANDLE, e->mask_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo cpi = {VK_NULL_HANDLE, e->chars_view[cur_c ^ 1], VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo coi = {VK_NULL_HANDLE, e->chars_view[cur_c], VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr[8] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &zi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &cur},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &prev},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &mki},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &cpi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 7, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &coi}};
    times_begin(cb);
    times_mark(cb, T_MV0);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.mv_pipe);
    rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.mv_layout, 0, 8, wr);
    float pc[6] = {(float)w, (float)h, jx, jy, use ? bias : 0.0f, use && e->chars_ok ? 1.0f : 0.0f};
    vkCmdPushConstants(cb, D.mv_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    full_barrier(cb);
    times_mark(cb, T_MV1);
    if (!objects) {
        D.mv_frames++;
        e->chars_ok = 0;
        return 1;
    }
    vk_mvcheck_camera(cb, e->mv, w, h, jx, jy);   // TOTK_MV_CHECK (test)
    // the characters' own motion over the camera's (vk_exec_draw.c, per-object motion)
    uint64_t c0 = T.on > 0 ? kern_now_ns() : 0;
    // The motion draws rasterise this frame's position through the scene camera's snapshot, and their fragment shader
    // takes the jitter back off (vk_mvobj_fs.h). By now cam_unjitter has written that snapshot back without the jitter
    // (it runs from the scene's end, for the effects), so the draws landed a jitter away from the scene's depth and
    // their vectors carried the jitter: TOTK_MV_CHECK measured the object part equal to this frame's jitter in every
    // check on a still Link, which moved the upscaler's history of characters by up to a pixel each frame (shaking,
    // softness). The jittered rows go back for these draws and come off again after them.
    int rejit = cb_bytes && unj_rows(cb, cb_bytes, 0.0f, 0.0f, cam.buffer, cam.offset, 1);
    if (rejit) full_barrier(cb);
    if (vk_mvobj_execute(ex, D.cam_addr, e->mv_view, zv, D.depth.format, w, h, solid_gen(cb))) full_barrier(cb);
    if (rejit && unj_put(cb, cb_bytes, osx, osy, cam.buffer, cam.offset)) full_barrier(cb);
    if (T.on > 0) T.cpu[T.slot].mv = kern_now_ns() - c0;
    times_mark(cb, T_OBJ);
    vk_mvcheck_final(cb, ex->fence, e->mv, D.color.image, D.color.format, D.color.level, D.color.base_layer, w, h, jx, jy);
    D.mv_frames++;
    if (use) e->chars_cur ^= 1, e->chars_ok = 1, D.masked++;
    else e->chars_ok = 0;
    *masked = use;
    return 1;
}

// Last frame's camera block for the per-object motion pass, recorded before this frame's mv_pass: that pass writes
// this frame's into slot cam_slot and leaves the other slot, last frame's, as it is. 0: none (no history).
int vk_dlaa_prev_camera(VkDescriptorBufferInfo *out, float jitter[2]) {
    if (!track() || !D.cam_prev_ok || !D.camb) return 0;   // the upscaler, or frame generation (no jitter: D.jit_* stay 0)
    *out = (VkDescriptorBufferInfo){D.camb, (VkDeviceSize)(D.cam_slot ^ 1) * CAM_SLOT, CAM_BLOCK};
    if (cam_mode()) jitter[0] = D.jit_used ? D.ux : 0.0f, jitter[1] = D.jit_used ? D.uy : 0.0f;
    else jitter[0] = D.jit_ok ? D.jx : 0.0f, jitter[1] = D.jit_ok ? D.jy : 0.0f;
    return 1;
}

// ---------------------------------------------------------------- reactive mask
// Particles, smoke, sparks and other transparents have no motion vectors of their own: the motion image holds the
// surface's behind them, and DLSS carried their old colour along that surface (trails behind sparks, smoke smeared
// with the camera). DLSS takes a mask of where to trust this frame's colour over the history (NGX
// "DLSS.Input.Bias.Current.Color.Mask"). It is made from the picture itself, at no cost on the CPU: the light target is
// copied when the transparents start (the pass that arms DLAA, vk_dlaa_pass) and compared with what DLSS gets
// (runtime/dlaa_mask_spv.h, tools/make_dlaa_mask.py): the share of a pixel's colour that changed, from MASK_THR on,
// times MASK_GAIN. Off by default (TOTK_DLSS_REACTIVE=1 turns it on, TOTK_DLAA_MASKDEBUG=1 shows the mask instead of
// the picture): the pass that arms also draws the sky and blended fog layers over the solid scene, and the mask
// covered the sky, sunlit trees and roofs and a wide fog region besides the particles (seen with MASKDEBUG at 19:45 in
// the first save), where DLSS would give up its anti-aliasing. It needs the particle draws alone (drawn again into the
// mask, like the motion draws) before it can be on. In the upscaling modes the light target DLSS reads also holds the
// bloom by then; the copy would have to be compared at the end of the scene instead.
#include "dlaa_mask_spv.h"
#define MASK_THR 0.1f
#define MASK_GAIN 2.5f
#define SNAPS 3

static struct {
    struct Snap {                // per light target size and format: its copy at arming, and the mask
        uint32_t w, h;
        VkFormat f;
        VkImage before, mask;
        VmaAllocation before_mem, mask_mem;
        VkImageView before_view, mask_view;
        uint64_t used;
    } s[SNAPS];
    struct Snap *cur;            // this frame's copy, NULL: none
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    int ok, knob;                // ok: -1 not built, 0 failed, 1 ready; knob: -1 not read
    uint64_t made, missed;       // frames with a mask; frames DLSS ran without the copy
} R = {.ok = -1, .knob = -1};

static int mask_init(void) {
    if (R.knob < 0) R.knob = rt_knob("DLSS_REACTIVE", "0");
    if (!R.knob) return 0;
    if (R.ok >= 0) return R.ok;
    R.ok = 0;
    const VkCtx *c = vk_ctx();
    VkDescriptorSetLayoutBinding b[3] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 3, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dlaa_mask_spv,
                                   .pCode = dlaa_mask_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(c->device, &dci, NULL, &R.dsl) != VK_SUCCESS) goto fail;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &R.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &R.layout) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS)
        goto fail;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = R.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &R.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) goto fail;
    return R.ok = 1;
fail:
    rt_log("dlaa: the reactive mask pass could not be set up: DLSS runs without it");
    return 0;
}

// A fourth size: the evicted images may be in flight or named by the open recording, so they go through the deferred
// frees (as free_size's images).
static void free_snap(struct Snap *s) {
    vk_defer_view(s->before_view);
    vk_defer_view(s->mask_view);
    if (s->before) vk_defer_image(s->before, s->before_mem);
    if (s->mask) vk_defer_image(s->mask, s->mask_mem);
    memset(s, 0, sizeof *s);
}

static struct Snap *snap_for(VkCommandBuffer cb, uint32_t w, uint32_t h, VkFormat f) {
    static uint64_t tick;
    struct Snap *e = NULL, *lru = &R.s[0];
    for (int i = 0; i < SNAPS; i++) {
        if (R.s[i].w == w && R.s[i].h == h && R.s[i].f == f) return R.s[i].used = ++tick, &R.s[i];
        if (!R.s[i].before && !e) e = &R.s[i];
        if (R.s[i].used < lru->used) lru = &R.s[i];
    }
    if (!e) free_snap(e = lru);
    VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!image2d(w, h, f, u, &e->before, &e->before_mem, &e->before_view) ||
        !image2d(w, h, VK_FORMAT_R8_UNORM, u | VK_IMAGE_USAGE_STORAGE_BIT, &e->mask, &e->mask_mem, &e->mask_view)) {
        free_snap(e);
        return NULL;
    }
    VkImageMemoryBarrier2 ib[2];
    VkImage im[2] = {e->before, e->mask};
    for (int i = 0; i < 2; i++)
        ib[i] = (VkImageMemoryBarrier2){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                        .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im[i],
                                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 2,
                           .pImageMemoryBarriers = ib};
    vkCmdPipelineBarrier2(cb, &di);
    e->w = w, e->h = h, e->f = f, e->used = ++tick;
    return e;
}

// At arming: the light target as it is before the transparents, outside any pass.
static void mask_snapshot(VkExec *ex, const VkExecTarget *t) {
    R.cur = NULL;
    if (mask_init() <= 0) return;
    struct Snap *s = snap_for(ex->cb, t->width, t->height, t->format);
    if (!s) return;
    vk_exec_barrier(ex);
    VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, t->level, t->base_layer, 1},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {t->width, t->height, 1}};
    vkCmdCopyImage(ex->cb, t->image, VK_IMAGE_LAYOUT_GENERAL, s->before, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    full_barrier(ex->cb);
    ex->recorded += 2;
    R.cur = s;
}

// ---------------------------------------------------------------- motion depth
// The depth the motion vectors, the upscaler and frame generation read while frame generation follows the scene: the
// scene depth copied at arming, before the first pass into the lit scene. That pass draws, besides the transparents, the foliage the camera is inside or right
// behind, faded out and blended over the scene, and those draws still write depth: with the camera in a canopy
// (Korok Forest) the scene depth at the end of the scene held a layer of leaves about half a metre away over the whole
// screen (frame dump: nearest depth 0.975 after the G-buffer, 0.79 after that pass, the sky covered), invisible in the
// picture. The camera pass reprojected that layer (hundreds of pixels of motion while the camera turned, worse than
// none), the per-object pass's depth test hid every object behind it, and frame generation showed the world twice.
// Opaque geometry is drawn into the G-buffer before arming; what that pass draws is blended.
// With frame generation off DLSS and FSR read the scene depth at the end of the scene, as before the copy: on DLSS in an
// ordinary forest the copy moved the camera warp error from 0.0209 to 0.0229 (PR #1496 thread, RTX 4080 SUPER), so the
// upscalers alone keep their inputs until the copy is judged for them. The per-object motion alone reads it there too
// (solid_check): what fades over the scene must not give its motion to what shows through it.
static int zc_alloc(VkCommandBuffer cb, uint32_t w, uint32_t h) {
    if (D.zc && D.zc_w == w && D.zc_h == h) return 1;
    const VkCtx *c = vk_ctx();
    if (D.zc) {   // deferred: this frame's list of motion draws may still write descriptors with the old view
        vk_defer_view(D.zc_view), vk_defer_image(D.zc, D.zc_mem);
        D.zc = VK_NULL_HANDLE, D.zc_view = VK_NULL_HANDLE;
    }
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_D32_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &D.zc, &D.zc_mem, NULL) != VK_SUCCESS) return D.zc = VK_NULL_HANDLE, 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = D.zc,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &D.zc_view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, D.zc, D.zc_mem);
        return D.zc = VK_NULL_HANDLE, 0;
    }
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = D.zc,
                                .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(cb, &di);
    D.zc_w = w, D.zc_h = h;
    __atomic_add_fetch(&D.zc_gen, 1, __ATOMIC_RELEASE);
    return 1;
}

// At arming, outside any pass, with frame generation or the motion draws' check on: D.depth (just set by
// vk_dlaa_plan) into the copy. TOTK_MV_DEPTH_COPY=0 takes no copy: no check, and the motion, the upscaler and frame
// generation read the scene depth as it is at the end of the scene.
static void depth_snapshot(VkExec *ex) {
    static int on = -1;
    if (on < 0) on = rt_knob("MV_DEPTH_COPY", "1");
    const VkExecTarget *z = &D.depth;
    D.zc_src = VK_NULL_HANDLE;
    if (!on || !(D.fg || solid_check()) || !z->image || z->format != VK_FORMAT_D32_SFLOAT || z->is3d ||
        !zc_alloc(ex->cb, z->width, z->height))
        return;
    vk_exec_barrier(ex);
    VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, z->level, z->base_layer, 1},
                     .dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .extent = {z->width, z->height, 1}};
    vkCmdCopyImage(ex->cb, z->image, VK_IMAGE_LAYOUT_GENERAL, D.zc, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    full_barrier(ex->cb);
    ex->recorded += 2;
    D.zc_src = z->image;
}

// The depth for this frame's motion, upscaler and frame generation: the copy when frame generation is on and it was
// taken of D.depth this frame, else D.depth itself (DLAA before the effects arms at another point). *tmp holds the substitute; *zv gets its view.
static const VkExecTarget *motion_depth(VkExecTarget *tmp, VkImageView *zv) {
    const VkExecTarget *z = &D.depth;
    if (D.fg && D.zc_src && D.zc_src == z->image && D.zc_w == z->width && D.zc_h == z->height) {
        *tmp = *z;
        tmp->image = D.zc, tmp->level = 0, tmp->base_layer = 0;
        *zv = D.zc_view;
        return tmp;
    }
    *zv = vk_exec_target_view(z->img, z->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT, z->level,
                              z->base_layer, 1, 0);
    return z;
}

uint32_t vk_dlaa_solid_depth(VkDescriptorImageInfo *out) {
    uint32_t gen = __atomic_load_n(&D.zc_gen, __ATOMIC_ACQUIRE);   // before the view: a copy made meanwhile has another number
    if (!gen || !solid_check() || !D.zc || !D.zc_view || !D.mv_samp) return 0;
    *out = (VkDescriptorImageInfo){D.mv_samp, D.zc_view, VK_IMAGE_LAYOUT_GENERAL};
    return gen;
}

// Before DLSS: the mask from the copy and the light target (view cv). NULL: none this frame.
static struct Snap *mask_pass(VkCommandBuffer cb, VkImageView cv, uint32_t w, uint32_t h) {
    struct Snap *s = R.cur;
    R.cur = NULL;
    if (mask_init() <= 0) return NULL;
    if (!s || s->w != w || s->h != h || s->f != D.color.format) return R.missed++, NULL;
    VkDescriptorImageInfo bi = {D.mv_samp, s->before_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo ai = {D.mv_samp, cv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo mi = {VK_NULL_HANDLE, s->mask_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &bi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ai},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &mi}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.pipe);
    rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.layout, 0, 3, wr);
    float pc[4] = {(float)w, (float)h, MASK_THR, MASK_GAIN};
    vkCmdPushConstants(cb, R.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    full_barrier(cb);
    R.made++;
    return s;
}

// ---------------------------------------------------------------- jitter
// On 1.4.3 the game's camera carries the jitter instead (below, "jitter in the game's camera"); on the other versions
// the scene's draws (every pass drawing with the scene depth, until the DLAA point) have their viewport moved by a
// sub-pixel Halton(2,3) offset, which shifts what they rasterise as a jittered projection would; full-screen passes
// that shade by window position are unaffected. Jitter only follows a frame DLSS ran on: a jittered frame that DLSS
// does not resolve shakes on screen, so a missed DLAA point stops the jitter for a second.
static float halton(uint32_t i, uint32_t b) {
    float f = 1, r = 0;
    for (; i; i /= b) f /= (float)b, r += f * (float)(i % b);
    return r;
}

// The scene is drawn at the op ex records. A chunked replay's scan ends it ahead of the chunks that still record the
// scene's draws, so a chunk compares its op with the scan's (the chunks after it are taken once the scan is past their
// ops); a later submission of the frame is past it.
static int ended_at(const VkExec *ex) {
    if (!__atomic_load_n(&D.ended, __ATOMIC_ACQUIRE)) return 0;
    return !ex->chunked || ex->fence != D.end_fence || ex->pos >= D.end_pos;
}

void vk_dlaa_viewport(VkExec *ex, VkViewport *v) {
    if (cam_mode()) return;   // the camera carries the jitter
    if (!D.jit_ok || !ex->depth.image || ex->depth.image != D.jdepth || ended_at(ex)) return;
    v->x += D.jx, v->y += D.jy;
    D.ux = D.jx, D.uy = D.jy;
    __atomic_store_n(&D.jit_used, 1, __ATOMIC_RELAXED);
}

// The scene camera: c4 of the last scene draw before the scene ends. A chunked replay's scan notes it in replay order
// (vk_dlaa_scan_draw): chunks recording side by side would leave the block of whichever drew last.
static void note_camera(const VkExec *ex) {
    const p_bind_buf *b = &ex->ubo[0][1];   // constant bank c4: the replay keeps user banks from c3 on
    const VkExecTarget *z = &ex->depth;
    if (b->size == 0x940 && b->addr && z->image && z->width >= DLAA_SCENE_MIN_W && z->format == VK_FORMAT_D32_SFLOAT &&
        (!D.jdepth || z->image == D.jdepth)) {
        if (cam_mode() && b->addr != D.cam_addr) {
            float sx, sy;
            int j = cam_offset(b->addr, &sx, &sy);
            D.ux = sx * (float)z->width * 0.5f, D.uy = -sy * (float)z->height * 0.5f;
            __atomic_store_n(&D.jit_used, j, __ATOMIC_RELAXED);
        }
        D.cam_addr = b->addr;
        D.cam_dr[0] = ex->depth_range[0], D.cam_dr[1] = ex->depth_range[1];
    }
}

void vk_dlaa_draw(VkExec *ex) {
    if (!track() || ended_at(ex)) return;
    static int survey = -1;   // TOTK_DLAA_SURVEY=1 (test): what is drawn into the armed light target
    if (survey < 0) survey = rt_knob("DLAA_SURVEY", "0");
    static uint64_t dfn[16];   // scene draws writing depth, by depth test (reversed depth: GREATER/GEQUAL)
    if (survey && ex->depth.image && ex->depth.image == D.jdepth && ex->pipe.ds.dt && ex->pipe.ds.dw)
        dfn[ex->pipe.ds.df & 15]++;
    if (survey && D.armed && ex->color[0].image == D.color.image) {
        static uint64_t n[2][2][2], arms, frames, last_frame;   // [blend][depth write][depth test]
        const VkPipeState *s = &ex->pipe;
        n[s->color.blend_en & 1][s->ds.dw][s->ds.dt]++;
        uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (f != last_frame) last_frame = f, frames++;
        static uint64_t ps;
        if (ex->pass_serial != ps) ps = ex->pass_serial, arms++;
        if (frames % 300 == 0) {
            static uint64_t logged;
            if (logged != frames) {
                logged = frames;
                rt_log("dlaa survey: scene draws writing depth by depth test (NVN func 1-8: never less equal lequal "
                       "greater notequal gequal always): %llu %llu %llu %llu %llu %llu %llu %llu",
                       (unsigned long long)dfn[1], (unsigned long long)dfn[2], (unsigned long long)dfn[3],
                       (unsigned long long)dfn[4], (unsigned long long)dfn[5], (unsigned long long)dfn[6],
                       (unsigned long long)dfn[7], (unsigned long long)dfn[8]);
                rt_log("dlaa survey: %llu frames, %.1f passes a frame into the light target after arming; draws a frame "
                       "(blend/depth write/depth test): 000 %.1f 001 %.1f 010 %.1f 011 %.1f 100 %.1f 101 %.1f 110 %.1f 111 %.1f",
                       (unsigned long long)frames, (double)arms / frames, (double)n[0][0][0] / frames, (double)n[0][0][1] / frames,
                       (double)n[0][1][0] / frames, (double)n[0][1][1] / frames, (double)n[1][0][0] / frames,
                       (double)n[1][0][1] / frames, (double)n[1][1][0] / frames, (double)n[1][1][1] / frames);
            }
        }
    }
    if (!ex->chunked) note_camera(ex);
}

void vk_dlaa_scan_draw(const VkExec *ex) {
    if (track() && !D.ended) note_camera(ex);
}

// The jitter moves on right after DLAA ran, not at the present: the replay can record the next frame's scene before
// the present of this one is handled, and a step taken there landed in the middle of a frame (worse after an off/on
// switch, which shifted that order). Jitter needs a frame DLSS ran on; a frame without the DLAA point stops it.
// The sequence is as long as NVIDIA's DLSS guide asks for the upscaling ratio, 8 x (output / scene)^2 phases (18 in
// Quality, 24 in Balanced, 32 in Performance, 72 in Ultra Performance), and 16 at least, the length DLAA has used from the start.
static void next_jitter(uint32_t w, uint32_t ow) {
    static int nj = -1;
    if (nj < 0) nj = !rt_knob("DLAA_JITTER", "1");   // TOTK_DLAA_JITTER=0: no jitter (test)
    double r = w ? (double)ow / w : 1.0;
    uint32_t phases = (uint32_t)ceil(8.0 * r * r - 1e-6);
    if (phases < 16) phases = 16;
    if (phases > 72) phases = 72;
    uint32_t i = D.jframe++ % phases + 1;
    D.jx = halton(i, 2) - 0.5f, D.jy = halton(i, 3) - 0.5f;
    D.jit_ok = !D.hold && !nj;
}

// ---------------------------------------------------------------- jitter in the game's camera (1.4.3)
// Moving the viewport jitters what the scene draws rasterise, but not the camera the game reconstructs positions with:
// its full-screen passes rebuild each pixel's view ray from the camera block (the half-size lighting's vertex shaders
// read the projection's centre terms, P[0][2] and P[1][2], with its tangents) and its depth, so with the depth half a
// pixel off they put a surface's points off the surface by half a pixel of its depth slope. On water seen at a low
// angle that decides whether a screen-space reflection ray hits or misses, and whole patches of a pond flipped between
// the trees' reflection and the sky's with the jitter's phase (a period of three frames), more than DLSS could resolve;
// measured without DLSS with the same jitter, the pond's brightness swung 2.3-3.0 levels with the viewport moved and
// 0.03-0.04 with the camera moved, the edges shimmering alike. So on 1.4.3 the jitter goes into the camera itself, where
// the game copies its matrices into each camera's uniform block (f_70000e31d4: the projection, rows 7-10, then the
// view-projection, rows 3-6, each a 64-byte memcpy, which ov_memcpy hands over): a perspective camera with the scene's
// aspect, the main one and its half-size copy among them, gets the offset in its projection's centre terms and the same
// in its view-projection, x_clip += sx w and y_clip += sy w. Its shadow cascades are orthographic and stay as they are.
// The offset moves on at the first projection copied after each of the game's presents (vk_dlaa_game_present): the game
// fills two sets of blocks in turn, one per frame, so a block written again is not a new frame.
// The replay reads the offset back from the snapshot of the scene camera's block (cam_offset, the snapshot is the block
// as of the submit) for DLSS, the motion vectors and the per-object pass, which reproject with the camera unjittered;
// after the DLSS point the snapshots of the jittered blocks are written back unjittered (cam_unjitter), so the effects
// drawn over DLSS's picture stay unjittered as before. A block's centre terms count as an offset only when they are one
// this code gave that block (CJ.given): the game has off-centre projections of its own, such as the inventory's camera,
// which draws Link right of the screen's centre with P[0][2] about -0.6, and read as a jitter that sent DLSS an offset
// of 1152 pixels, smearing the world behind the inventory into horizontal streaks. TOTK_DLAA_CAM_JITTER=0 (test) moves
// the viewport as on the other game versions.
#define CAMJ_P_LR 0x70000e3688ull    // the return address of the projection's copy (rows 7-10)
#define CAMJ_VP_LR 0x70000e36f4ull   // and of the view-projection's (rows 3-6)
#define CAMJ_BLOCKS 16
#define CAMJ_GIVEN 256               // offsets given lately, by block: about 40 frames' worth, the replay is a few behind
#define UNJ_SLOTS 4096u              // 64-byte patches in flight (cam_unjitter, mv_pass): about 60 frames' worth

static struct {
    PlatMutex lk;
    uint64_t presents, moved;        // the game's presents, and their count when the offset last moved on
    struct { uint64_t blk; float sx, sy; } cur[CAMJ_BLOCKS];   // this frame's blocks and the offset each projection took
    int ncur;
    struct { uint64_t blk; float sx, sy; } given[CAMJ_GIVEN];  // each offset given and its block, a ring
    uint32_t ngiven;
    uint32_t idx;                    // phases handed out
    float sx, sy;                    // this frame's offset, clip units (0: none)
    VkBuffer unj;                    // UNJ_SLOTS host-visible patches the replay copies from
    VmaAllocation unj_mem;
    uint8_t *unj_map;
    uint32_t unj_slot;
} CJ = {.lk = PLAT_MUTEX_INIT};

static int cam_mode(void) {
    static int on = -1;
    if (on < 0) on = rt_game_version == 143 && rt_knob("DLAA_CAM_JITTER", "1") && rt_knob("UBO_SNAPSHOT", "1");
    return on;
}

static int in_list(const uint64_t *l, int n, uint64_t a) {
    for (int i = 0; i < n; i++)
        if (l[i] == a) return 1;
    return 0;
}

void vk_dlaa_game_present(void) {
    __atomic_add_fetch(&CJ.presents, 1, __ATOMIC_RELEASE);
    // frame generation stops while a menu's background (the map, the pause menu; AppMap_00 is open all through play:
    // the minimap) or a loading or event fade is up (the game's screens, read on its thread);
    // the frame after it starts without history
    // Reuse the frame generation scan for the travel overlay. Only the game thread reads guest screens.
    int travel = romfs_travel_enabled();
#ifdef _WIN32
    if (travel_prefetch_available()) {
        static uint64_t sample_at;
        uint64_t now = plat_now_ms();
        if (now >= sample_at) {
            float xyz[3];
            if (frame_step_player_pos(xyz)) travel_prefetch_player(xyz[0], xyz[1], xyz[2]);
            sample_at = now + 100;
        }
    }
#endif
    if (!vk_fg_active()) {
        if (travel) {
            static uint64_t next;
            uint64_t now = plat_now_ms();
            if (now >= next) {
                int loading = menu_ui_open("LoadingFade_00");
                menu_travel_screen(loading);
                next = now + (loading || travel_prefetch_active() ? 0 : 50);
            }
        }
        return;
    }
    static const char *const ui[] = {"AppMenuBG_00", "LoadingFade_00", "EventFade_00"};
    static int last = -1;
    int m = 0;
    for (int i = 0; i < 3; i++) m |= menu_ui_open(ui[i]) << i;
    if (travel) menu_travel_screen((m & 2) != 0);
    if (m != last) rt_log("fg: screens open: %s%s%s%s", m & 1 ? "menu background (map, pause menu) " : "", m & 2 ? "loading fade " : "",
                          m & 4 ? "event fade" : "", m ? "" : "none (frame generation may run)");
    last = m;
    vk_fg_menu(m != 0);
}

// The game's thread, after a 64-byte memcpy: lr is the copy's return address into the game, dst where it copied to, off
// the member's offset in the block. f_70000e31d4 takes each offset from the shader's layout of the block (x8 at both
// copies, dst = the block's base + x8), so a block takes the offset only with its matrices where the rest of this
// code reads and writes them, the projection at 0x70 and the view-projection at 0x30, as in the scene camera's block.
void vk_dlaa_camera_copied(uint64_t lr, uint64_t dst, uint64_t off) {
    if ((lr != CAMJ_P_LR && lr != CAMJ_VP_LR) || !cam_mode() || !dl_active()) return;
    if (lr == CAMJ_P_LR && off != 0x70) return;
    float *m = (float *)(uintptr_t)dst;
    uint64_t blk = dst - off;
    plat_mutex_lock(&CJ.lk);
    if (lr == CAMJ_P_LR) {
        unsigned o[2], s[2];
        res_sizes(o, s);
        float asp = s[1] ? (float)s[0] / (float)s[1] : 0.0f;
        // perspective (w = -z), symmetric, with the scene's aspect
        if (m[14] != -1.0f || m[15] != 0.0f || m[2] != 0.0f || m[6] != 0.0f || !(m[0] > 0.0f) ||
            fabsf(m[5] / m[0] - asp) > 0.01f * asp) {
            plat_mutex_unlock(&CJ.lk);
            return;
        }
        uint64_t pf = __atomic_load_n(&CJ.presents, __ATOMIC_ACQUIRE);
        if (pf != CJ.moved) {   // the first projection of a new frame
            static int nj = -1;
            if (nj < 0) nj = !rt_knob("DLAA_JITTER", "1");
            CJ.moved = pf, CJ.ncur = 0, CJ.sx = CJ.sy = 0.0f;
            if (dl_active() && !__atomic_load_n(&D.hold, __ATOMIC_RELAXED) && !nj && s[0] && s[1]) {
                double r = (double)o[0] / s[0];
                uint32_t ph = (uint32_t)ceil(8.0 * r * r - 1e-6);
                ph = ph < 16 ? 16 : ph > 72 ? 72 : ph;
                uint32_t i = CJ.idx++ % ph + 1;
                CJ.sx = 2.0f * (halton(i, 2) - 0.5f) / (float)s[0];    // content right by the offset in pixels
                CJ.sy = -2.0f * (halton(i, 3) - 0.5f) / (float)s[1];   // and down: NDC +y is the top row
            }
        }
        int i = 0;
        while (i < CJ.ncur && CJ.cur[i].blk != blk) i++;
        if ((CJ.sx != 0.0f || CJ.sy != 0.0f) && i < CAMJ_BLOCKS) {   // no room: no offset, its view-projection takes none
            m[2] -= CJ.sx, m[6] -= CJ.sy;
            CJ.cur[i].blk = blk, CJ.cur[i].sx = CJ.sx, CJ.cur[i].sy = CJ.sy, CJ.ncur += i == CJ.ncur;
        }
    } else {   // the view-projection takes the offset its block's projection took this frame
        for (int i = 0; i < CJ.ncur; i++)
            if (CJ.cur[i].blk == blk) {
                if (off != 0x30) {   // elsewhere in this block: the projection goes back to its centre terms of 0
                    float *pm = (float *)(uintptr_t)(blk + 0x70);
                    pm[2] += CJ.cur[i].sx, pm[6] += CJ.cur[i].sy;
                    CJ.cur[i] = CJ.cur[--CJ.ncur];
                    break;
                }
                for (int k = 0; k < 4; k++) m[k] += CJ.cur[i].sx * m[12 + k], m[4 + k] += CJ.cur[i].sy * m[12 + k];
                // Given only now that both matrices carry it: a block whose view-projection did not take it is never
                // read back as jittered, nor written back by cam_unjitter.
                uint32_t g = CJ.ngiven++ % CAMJ_GIVEN;
                CJ.given[g].blk = blk, CJ.given[g].sx = CJ.cur[i].sx, CJ.given[g].sy = CJ.cur[i].sy;
                break;
            }
    }
    plat_mutex_unlock(&CJ.lk);
}

// The offset a camera block took (clip units), from its snapshot, else from guest memory: a chunked replay's scan can
// come before the snapshot, and the block holds this frame's bytes until the game's next frame. Centre terms this code
// did not give the block are the game's own and read as no offset.
static int cam_offset(uint64_t blk, float *sx, float *sy) {
    *sx = *sy = 0.0f;
    if (!blk) return 0;
    const float *p = (const float *)vk_usnap_bytes(blk + 0x70, 32);
    if (!p) p = (const float *)(uintptr_t)(blk + 0x70);
    float x = -p[2], y = -p[6];
    if (x == 0.0f && y == 0.0f) return 0;
    int ours = 0;
    plat_mutex_lock(&CJ.lk);
    for (uint32_t i = 0, n = CJ.ngiven < CAMJ_GIVEN ? CJ.ngiven : CAMJ_GIVEN; i < n && !ours; i++)
        ours = CJ.given[i].blk == blk && CJ.given[i].sx == x && CJ.given[i].sy == y;
    plat_mutex_unlock(&CJ.lk);
    if (ours) *sx = x, *sy = y;
    return ours;
}

// Records copies that write a block's view-projection rows 3-4 and projection rows 7-8 back without the offset (blk:
// the block's bytes as the snapshot holds them) into buf at off, the block's place there. keep: the rows as they are,
// with the offset (rejit). 0: no room.
static int unj_rows(VkCommandBuffer cb, const float *blk, float sx, float sy, VkBuffer buf, VkDeviceSize off, int keep) {
    // Publish the mapping and allocation together, including on a retry after allocation failure.
    static PlatMutex unj_lock = PLAT_MUTEX_INIT;
    uint8_t *map = __atomic_load_n(&CJ.unj_map, __ATOMIC_ACQUIRE);
    if (!map) {
        plat_mutex_lock(&unj_lock);
        map = CJ.unj_map;
        if (!map) {
            VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UNJ_SLOTS * 64u,
                                     .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
            VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                          .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                   VMA_ALLOCATION_CREATE_MAPPED_BIT};
            VmaAllocationInfo inf;
            if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &CJ.unj, &CJ.unj_mem, &inf) != VK_SUCCESS) {
                CJ.unj = VK_NULL_HANDLE;
                plat_mutex_unlock(&unj_lock);
                return 0;
            }
            map = inf.pMappedData;
            __atomic_store_n(&CJ.unj_map, map, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&unj_lock);
    }
    uint32_t sl = __atomic_fetch_add(&CJ.unj_slot, 1, __ATOMIC_RELAXED) % UNJ_SLOTS;
    float v[16];
    for (int k = 0; k < 4; k++) v[k] = blk[12 + k] - sx * blk[24 + k], v[4 + k] = blk[16 + k] - sy * blk[24 + k];
    memcpy(v + 8, blk + 28, 32);
    if (keep) memcpy(v, blk + 12, 32);
    else v[10] = 0.0f, v[14] = 0.0f;
    memcpy(map + (size_t)sl * 64, v, sizeof v);
    vmaFlushAllocation(vk_ctx()->vma, CJ.unj_mem, (VkDeviceSize)sl * 64, 64);
    VkBufferCopy r[2] = {{(VkDeviceSize)sl * 64, off + 0x30, 32}, {(VkDeviceSize)sl * 64 + 32, off + 0x70, 32}};
    vkCmdCopyBuffer(cb, CJ.unj, buf, 2, r);
    return 1;
}

static int unj_put(VkCommandBuffer cb, const float *blk, float sx, float sy, VkBuffer buf, VkDeviceSize off) {
    return unj_rows(cb, blk, sx, sy, buf, off, 0);
}

// After the DLSS point, once in each command buffer of the frame: the snapshots of the blocks that took an offset are
// written back without it, so the effects drawn over DLSS's picture use the camera unjittered, as before the move.
static void cam_unjitter(VkExec *ex) {
    if (!cam_mode() || !dl_active() || !ended_at(ex)) return;
    static PlatMutex lk = PLAT_MUTEX_INIT;
    static VkCommandBuffer done[32];
    static int nd;
    static uint64_t done_frame = UINT64_MAX;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    plat_mutex_lock(&lk);
    if (f != done_frame) done_frame = f, nd = 0;
    int dup = 0;
    for (int i = 0; i < nd && !dup; i++) dup = done[i] == ex->cb;
    if (!dup && nd < 32) done[nd++] = ex->cb;
    plat_mutex_unlock(&lk);
    if (dup) return;
    uint64_t blocks[CAMJ_BLOCKS];   // the blocks given an offset lately, newest first
    int n = 0;
    plat_mutex_lock(&CJ.lk);
    for (uint32_t k = 0, m = CJ.ngiven < CAMJ_GIVEN ? CJ.ngiven : CAMJ_GIVEN; k < m && n < CAMJ_BLOCKS; k++) {
        uint64_t blk = CJ.given[(CJ.ngiven - 1 - k) % CAMJ_GIVEN].blk;
        if (!in_list(blocks, n, blk)) blocks[n++] = blk;
    }
    plat_mutex_unlock(&CJ.lk);
    int any = 0;
    for (int i = 0; i < n; i++) {
        VkDescriptorBufferInfo bi;
        float sx, sy;
        const float *b = (const float *)vk_usnap_bytes(blocks[i], 0xb0);
        if (!b || !cam_offset(blocks[i], &sx, &sy) || !vk_usnap_find(blocks[i], 0xb0, UINT32_MAX, 4, &bi, NULL)) continue;
        if (!any) full_barrier(ex->cb);   // the scene's draws read the jittered rows until here
        any |= unj_put(ex->cb, b, sx, sy, bi.buffer, bi.offset);
    }
    if (any) full_barrier(ex->cb), ex->recorded += 3;
}

// The DLSS model (TOTK_DLSS_PRESET, live): default takes NVIDIA's model per mode (evaluate: K for DLAA, Quality and
// Balanced, M for Performance, L for Ultra Performance), 0 here. A letter a..m takes that model in every mode: k pins
// K, j is the other transformer model, which NVIDIA describes as slightly less ghosting at the cost of extra flicker, e
// the older CNN model, cheaper on slower RTX cards. The value is an NVSDK_NGX_DLSS_Hint_Render_Preset (1 A ... 13 M),
// read when a feature is created; a change recreates the features (preset_check).
static int preset_value(void) {
    const char *v = cfg_get("TOTK_DLSS_PRESET");
    int c = v && v[0] && !v[1] ? v[0] | 0x20 : 0;
    return c >= 'a' && c <= 'm' ? c - 'a' + 1 : 0;
}

// How strongly DLSS favours the current frame on characters and where they just were (TOTK_DLSS_CHAR_MASK, percent,
// live; 0 off). Where a character's vectors are the camera's only (dlaa_objmv = 0, or a draw the per-object pass
// skips), one that moves on its own drags a faint copy of itself through DLSS's history; the bias mask makes DLSS take
// less of the history there, at the cost of some of its anti-aliasing on those pixels.
static float char_bias(void) {
    if (D.fsr && D.fsr != UPSCALER_FSR3) return 0.0f;
    // FSR 3.1 takes the same image as a reactive mask. Its strength is independent of DLSS.
    const char *v = cfg_get(D.fsr == UPSCALER_FSR3 ? "TOTK_FSR3_CHAR_MASK" : "TOTK_DLSS_CHAR_MASK");
    long n = v && *v ? strtol(v, NULL, 10) : (D.fsr == UPSCALER_FSR3 ? 0 : 65);
    return n <= 0 ? 0.0f : n >= 100 ? 1.0f : (float)n / 100.0f;
}

// The quality setting DLSS is created with, from the scene's share of the output width.
static int perf_quality(uint32_t w, uint32_t ow) {
    if (w >= ow) return NGX_PERFQ_DLAA;
    double k = (double)w / ow;
    return k >= 0.66 ? 2 : k >= 0.57 ? 1 : k >= 0.49 ? 0 : 3;
}

// A target of the scene's shape (resolution.c's scene size, within 5 %; the dynamic resolution tiers keep it). In the
// inventory the game renders the items' icons as the slots fill in, each through a G-buffer and a light target of its
// own with a D32F depth, square (432x432 or 426x426 at a 3840x2160 scene) and with no wider G-buffer before it in the
// frame; DLSS armed on that, scaled it to the output and wrote it over the menu, so a weapon filled the screen on the
// frames an icon was drawn.
static int scene_shaped(const VkExecTarget *c) {
    unsigned o[2], s[2];
    res_sizes(o, s);
    uint64_t a = (uint64_t)c->width * s[1], b = (uint64_t)c->height * s[0];
    return a * 20 >= b * 19 && b * 20 >= a * 19;
}

// FSR's half of evaluate (FSR 3.1: vk_fsr3.cpp, FSR 4: vk_ffx.c), after the motion vectors and the recorder's drain:
// the time step, then the dispatch into e->out. Both engines get the same inputs.
// 0 when it failed (DLAA is then off for the run). cam: the camera evaluate read (FSR wants the near and far planes
// and the vertical field of view for its depth tests).
static int fsr_evaluate(VkExec *ex, struct Size *e, const VkExecTarget *t, const VkExecTarget *z, uint32_t ow,
                        uint32_t oh, float jx, float jy, int timed, const VkFgScene *cam, int masked) {
    // the SDK takes whole images: the scene's targets are level 0, layer 0 of their own images
    if (t->level || t->base_layer || z->level || z->base_layer || z->format != VK_FORMAT_D32_SFLOAT)
        return dl_fail("FSR input (not level 0, layer 0 of a colour and a D32F depth image)", 0), 0;
    uint64_t now = plat_now_ns();
    double dt = D.last_eval_ns ? (now - D.last_eval_ns) / 1e6 : 0;
    D.last_eval_ns = now;
    // FSR's own sharpening (fsr_sharpness, live): the game's sharpening is part of its FXAA, which FSR's frames go
    // without (vk_dlaa_skip_draw), so without it FSR's picture is softer than the game's own
    int sharp = cfg_int("TOTK_FSR_SHARPNESS");
    sharp = sharp < 0 ? 0 : sharp > 100 ? 100 : sharp;
    float far_m = cam->infinite || cam->far_m <= cam->near_m ? 1e5f : cam->far_m;
    float dt_ms = dt > 0 && dt < 100 ? (float)dt : 16.67f;
    uint64_t c0 = timed ? kern_now_ns() : 0;
    int ok;
    if (D.fsr == UPSCALER_XESS) {
        VkXessDispatch xd = {.color = {t->image, t->format, t->width, t->height},
                             .depth = {z->image, z->format, t->width, t->height},
                             .mv = {e->mv, VK_FORMAT_R16G16_SFLOAT, t->width, t->height},
                             .out = {e->out, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh}, .jx = jx, .jy = jy,
                             .sharpness = sharp / 100.0f, .reset = D.reset, .fence = ex->fence};
        ok = vk_xess_dispatch(ex->cb, &xd);
    } else if (D.fsr == UPSCALER_FSR4) {
        VkFfxDispatch fd = {.color = {t->image, t->format, t->width, t->height},
                            .depth = {z->image, z->format, t->width, t->height},
                            .mv = {e->mv, VK_FORMAT_R16G16_SFLOAT, t->width, t->height},
                            .out = {e->out, out_format(), ow, oh}, .jx = jx, .jy = jy,
                            .dt_ms = dt_ms, .cam_near = cam->near_m, .cam_far = far_m, .fov_y = cam->fov_y,
                            .sharpness = sharp / 100.0f, .reset = D.reset, .fence = ex->fence};
        ok = vk_ffx_dispatch(ex->cb, &fd);
    } else {
        Fsr3Frame fr = {.reactive = masked ? e->mask : VK_NULL_HANDLE,
                        .color = t->image, .color_format = t->format, .depth = z->image, .mv = e->mv, .out = e->out,
                        .out_format = out_format(),
                        .w = t->width, .h = t->height, .ow = ow, .oh = oh, .jx = jx, .jy = jy, .near_m = cam->near_m,
                        .far_m = far_m, .fov_y = cam->fov_y, .dt_ms = dt_ms, .reset = D.reset,
                        .sharpness = sharp / 100.0f, .fence = ex->fence};
        ok = fsr3_dispatch(ex->cb, &fr);
    }
    if (timed) T.cpu[T.slot].ngx = kern_now_ns() - c0;
    if (!ok) {
        // the SDK may have bound a pipeline or descriptor sets of its own before it failed: the next draw binds
        // everything again, and the game's own scaling and FXAA run from the next frame (DLAA off for the run)
        vk_exec_draw_new_cb(ex);
        return dl_fail(D.fsr == UPSCALER_FSR4 ? "FSR 4 dispatch" : "FSR 3.1 dispatch", 0), 0;
    }
    return 1;
}

static int fg_depth_ok(const VkExecTarget *z, uint32_t w, uint32_t h) {
    if (!z->level && !z->base_layer && z->format == VK_FORMAT_D32_SFLOAT && z->width == w && z->height == h) return 1;
    static int said;
    if (!said) said = 1, rt_log("fg: the scene depth is not the first level and layer of a D32F image of the light "
                                "target's size (format %d, level %u, layer %u): no frame generation",
                                (int)z->format, z->level, z->base_layer);
    return 0;
}

// Frame generation beside the upscaler: the SDK's prepare on the upscaler's own inputs, before the upscaler runs.
// The motion image is fg_motion's but for the per-object pass, which the upscaler always has: render pixels without
// the jitter. The depth is the jittered one; the SDK's blobs read depth and motion at the same render pixel and never
// use the jitter (FFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS, tools/ffx_shaders.py).
static void fg_prepare(VkExec *ex, const struct Size *e, const VkExecTarget *z, const VkFgScene *cam, float jx,
                       float jy, int reset) {
    if (!fg_depth_ok(z, e->w, e->h)) return;
    uint64_t c0 = kern_now_ns();
    unsigned o[2], sc[2];
    res_sizes(o, sc);
    VkFgScene s = *cam;
    s.depth = z->image, s.mv = e->mv, s.w = e->w, s.h = e->h, s.ow = o[0], s.oh = o[1];
    s.jx = jx, s.jy = jy, s.reset = reset;
    D.fg_mv_ok = vk_fg_prepare(ex->cb, &s);
    ex->recorded += 2;
    vk_fg_cpu(kern_now_ns() - c0);
}

// dst: the target DLSS's picture goes to, NULL for the light target itself (DLAA in place).
static void evaluate(VkExec *ex, const VkExecTarget *dst) {
    const VkExecTarget *t = &D.color, *z;
    VkExecTarget zt;
    VkImageView zv;
    z = motion_depth(&zt, &zv);   // the depth from before the blended foliage
    if (!dst) dst = t;
    uint32_t w = t->width, h = t->height, ow = dst->width, oh = dst->height;
    VkCommandBuffer cb = ex->cb;
    vk_exec_barrier(ex);   // what drew the scene is done (no pass is open here)
    if (D.preset_dirty) {   // another model: features are created with it, so every size gets a new one
        for (size_t i = 0; i < DLSS_SIZES; i++)
            if (D.sizes[i].mv) free_size(&D.sizes[i]);
        D.last = NULL, D.preset_dirty = 0;
    }
    struct Size *e = size_for(cb, w, h, ow, oh, 1);
    if (!e) return dl_fail("work image creation", 0);
    if (e != D.last) D.reset = 1, D.why[0]++, e->chars_ok = 0;   // another size's history is from another moment
    if (!D.fsr && !D.params && !NGX_OK(N.alloc_params(&D.params))) return dl_fail("parameter allocation", 0);
    NgxParam *p = D.params;
    float jx = D.jit_used ? D.ux : 0.0f, jy = D.jit_used ? D.uy : 0.0f;
    static int no_mv = -1;
    if (no_mv < 0) no_mv = !rt_knob("DLAA_MV", "1");   // TOTK_DLAA_MV=0: zero motion (test)
    int masked = 0;
    if (D.fg) vk_fg_mark(cb, FG_T_MV0);
    int have_mv = !no_mv && mv_pass(ex, e, zv, jx, jy, char_bias(), &masked, 1);
    if (!have_mv) {
        VkClearColorValue zero = {{0, 0, 0, 0}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, e->mv, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        full_barrier(cb);
        if (!no_mv) D.reset = 1, D.why[1]++;   // no camera: the history cannot be moved along
    }
    if (D.fg) vk_fg_mark(cb, FG_T_MV1);
    // The camera from the scene camera block's rows 0-10 (vk_fg.cpp vk_fg_camera), once a frame: it tells a cut (a
    // cutscene's camera jump) by its last call, and a cut starts a new history for FSR and for frame generation. The
    // block's bytes are the snapshot's host copy, which vk_usnap.c keeps while the per-object motion runs
    // (vk_objmv_wanted, so with every upscaler).
    static VkFgScene cam = {.near_m = 0.1f, .far_m = 25000.0f, .fov_y = 0.8727f};   // until the first camera read
    const float *rows = (D.fsr || D.fg) && D.cam_addr ? (const float *)vk_usnap_bytes(D.cam_addr, 11 * 16) : NULL;
    int cut = rows && vk_fg_camera(rows, nvn_depth_minus_w(), D.cam_dr, &cam);
    if (D.last_color != t->image) D.reset = 1, D.why[2]++, D.last_color = t->image;
    if (cut && D.fsr) D.reset = 1, D.why[1]++;
    VkImageView cv = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                         t->base_layer, 1, 0);
    struct Snap *mk = !D.fsr && D.mv_samp ? mask_pass(cb, cv, w, h) : NULL;   // the separate transparency pass is DLSS only
    if (D.fg) fg_prepare(ex, e, z, &cam, jx, jy, D.reset || cut || !rows);
    int timed = have_mv && T.on > 0;   // mv_pass began this frame's slot
    if (timed) times_mark(cb, T_DL0);
    uint64_t c0 = timed ? kern_now_ns() : 0;
    rec_drain();   // NGX and FSR record into the command buffer themselves: the recorder thread must have made every call
    if (timed) T.cpu[T.slot].drain = kern_now_ns() - c0;
    if (D.fsr) {
        if (!fsr_evaluate(ex, e, t, z, ow, oh, jx, jy, timed, &cam, masked)) return;
        goto engine_done;
    }
    if (!e->feat) {
        p_setu(p, "CreationNodeMask", 1);
        p_setu(p, "VisibilityNodeMask", 1);
        p_setu(p, "Width", w);
        p_setu(p, "Height", h);
        p_setu(p, "OutWidth", ow);
        p_setu(p, "OutHeight", oh);
        p_seti(p, "PerfQualityValue", perf_quality(w, ow));
        // IsHDR | MVLowRes: linear scene light, motion vectors at the render size, no exposure texture; AutoExposure
        // (1 << 6) unless dlss_fixed_exposure. With AutoExposure DLSS estimates the exposure from each frame itself, and
        // in the Depths, where the whole scene is dark, the estimate moved with the camera; distant blocks under uniform
        // fog came out up to 0.7 levels (of 255) darker or brighter for a frame, where the game's own picture held one
        // value (a 64x64 patch at 30.79 without DLAA read 30.09-30.79 frame to frame with AutoExposure and 30.4-30.7,
        // steady, without it). Without it DLSS takes the exposure as 1.
        p_seti(p, "DLSS.Feature.Create.Flags", (1 << 0) | (1 << 1) | (D.fixed_exposure ? 0 : 1 << 6));
        p_seti(p, "DLSS.Enable.Output.Subrects", 0);
        // The model per mode (NVSDK_NGX_DLSS_Hint_Render_Preset: 1 A ... 11 K, 12 L, 13 M), as NVIDIA recommends for
        // DLSS 4.5 (310.x): K (transformer) for DLAA, Quality and Balanced, M for Performance, L for Ultra Performance.
        // M and L cost more on cards without FP8 (RTX 20/30). dlss_preset (D.preset, preset_check) takes one model for
        // every mode instead.
        int pk = D.preset ? D.preset : 11, pm = D.preset ? D.preset : 13, pl = D.preset ? D.preset : 12;
        p_setu(p, "DLSS.Hint.Render.Preset.DLAA", (unsigned)pk);
        p_setu(p, "DLSS.Hint.Render.Preset.UltraQuality", (unsigned)pk);
        p_setu(p, "DLSS.Hint.Render.Preset.Quality", (unsigned)pk);
        p_setu(p, "DLSS.Hint.Render.Preset.Balanced", (unsigned)pk);
        p_setu(p, "DLSS.Hint.Render.Preset.Performance", (unsigned)pm);
        p_setu(p, "DLSS.Hint.Render.Preset.UltraPerformance", (unsigned)pl);
        NgxResult r = N.create(cb, NGX_FEATURE_SUPERSAMPLING, p, &e->feat);
        if (!NGX_OK(r) || !e->feat) {
            vk_exec_draw_new_cb(ex);   // as after a failed evaluation below
            return dl_fail("DLSS feature creation", r);
        }
        D.reset = 1;
        int q = perf_quality(w, ow), pr = q == 0 ? pm : q == 3 ? pl : pk;
        rt_log("dlaa: DLSS feature created at %ux%u -> %ux%u, quality value %d, preset %c (scene format %d, depth format "
               "%d)", w, h, ow, oh, q, 'A' + pr - 1, (int)t->format, (int)z->format);
    }
    NgxResourceVK rc = res_image(cv, t->image, t->format, w, h, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    NgxResourceVK ro = res_image(e->out_view, e->out, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh, VK_IMAGE_ASPECT_COLOR_BIT, 1);
    NgxResourceVK rz = res_image(zv, z->image, z->format, w, h, VK_IMAGE_ASPECT_DEPTH_BIT, 0);
    NgxResourceVK rm = res_image(e->mv_view, e->mv, VK_FORMAT_R16G16_SFLOAT, w, h, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    p_setp(p, "Color", &rc);
    p_setp(p, "Output", &ro);
    p_setp(p, "Depth", &rz);
    p_setp(p, "MotionVectors", &rm);
    p_setf(p, "Jitter.Offset.X", jx);
    p_setf(p, "Jitter.Offset.Y", jy);
    p_setf(p, "Sharpness", 0.0f);
    p_seti(p, "Reset", D.reset);
    // One bias mask: the reactive one (TOTK_DLSS_REACTIVE, a test) where it ran, else the characters' (mv_pass), else
    // none. The parameter object is reused, so it is cleared explicitly.
    NgxResourceVK rk = mk ? res_image(mk->mask_view, mk->mask, VK_FORMAT_R8_UNORM, w, h, VK_IMAGE_ASPECT_COLOR_BIT, 0)
                          : res_image(e->mask_view, e->mask, VK_FORMAT_R8_UNORM, w, h, VK_IMAGE_ASPECT_COLOR_BIT, 0);
    p_setp(p, "DLSS.Input.Bias.Current.Color.Mask", mk || masked ? (void *)&rk : NULL);
    p_setu(p, "DLSS.Input.Bias.Current.Color.Subrect.Base.X", 0);
    p_setu(p, "DLSS.Input.Bias.Current.Color.Subrect.Base.Y", 0);
    p_setf(p, "MV.Scale.X", 1.0f);
    p_setf(p, "MV.Scale.Y", 1.0f);
    p_setu(p, "DLSS.Render.Subrect.Dimensions.Width", w);
    p_setu(p, "DLSS.Render.Subrect.Dimensions.Height", h);
    p_setf(p, "DLSS.Pre.Exposure", 1.0f);
    p_setf(p, "DLSS.Exposure.Scale", 1.0f);
    // The time since the previous evaluation, which DLSS weighs its history by; 60 fps before the first and after a
    // gap (a pause, a load), where no history carries over anyway.
    uint64_t now = plat_now_ns();
    double dt = D.last_eval_ns ? (now - D.last_eval_ns) / 1e6 : 0;
    D.last_eval_ns = now;
    p_setf(p, "FrameTimeDeltaInMsec", dt > 0 && dt < 100 ? (float)dt : 16.67f);
    c0 = timed ? kern_now_ns() : 0;
    NgxResult r = N.evaluate(cb, e->feat, p, NULL);
    if (timed) T.cpu[T.slot].ngx = kern_now_ns() - c0;
    if (!NGX_OK(r)) {
        // the motion pass, frame generation's prepare and NGX may have bound pipelines and descriptor sets of their
        // own: the next draw binds everything again, as after a DLSS frame
        vk_exec_draw_new_cb(ex);
        return dl_fail("DLSS evaluation", r);
    }
engine_done:
    if (timed) {
        times_mark(cb, T_DL1);   // through the recorder, after NGX's or FSR's own commands
        T.used[T.slot] = 1;
    }
    D.reset = 0;
    D.last = e, e->used = D.evals + 1;
    full_barrier(cb);
    vk_mvcheck_output(cb, e->out, ow, oh);   // TOTK_MV_CHECK (test)
    // the result into the scene target (DLAA: the bloom, the post passes and the HUD read it and draw over it) or into
    // the scaling pass's target (the HUD draws over it)
    VkImageBlit b = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                     .srcOffsets = {{0, 0, 0}, {(int32_t)ow, (int32_t)oh, 1}},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, dst->level, dst->base_layer, 1},
                     .dstOffsets = {{0, 0, 0}, {(int32_t)ow, (int32_t)oh, 1}}};
    // TOTK_DLAA_MVDEBUG=1 (test): the motion vectors in place of the picture, x in red and y in green, render pixels
    // as scene light (the post passes still run over them)
    static int mvdebug = -1;
    if (mvdebug < 0) mvdebug = rt_knob("DLAA_MVDEBUG", "0");
    static int maskdebug = -1;
    if (maskdebug < 0) maskdebug = rt_knob("DLAA_MASKDEBUG", "0");
    if (mvdebug || (maskdebug && mk)) b.srcOffsets[1] = (VkOffset3D){(int32_t)w, (int32_t)h, 1};
    vkCmdBlitImage(cb, mvdebug ? e->mv : maskdebug && mk ? mk->mask : e->out, VK_IMAGE_LAYOUT_GENERAL, dst->image, VK_IMAGE_LAYOUT_GENERAL, 1, &b,
                   VK_FILTER_NEAREST);
    full_barrier(cb);
    if (dst != t) vk_dlaa_swap_img = t->img, vk_dlaa_swap_view = e->out_view, vk_bind_epoch_bump();   // the scaling draw reads DLSS's picture
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);   // NGX bound pipelines and descriptor sets of its own: the next draw binds everything again
    D.jdepth = D.depth.image;   // the scene's own depth, not the motion depth's copy
    next_jitter(w, ow);
    cam_unjitter(ex);
    D.fx_copies += (uint64_t)__atomic_load_n(&D.fx_copy, __ATOMIC_RELAXED);
    if (++D.evals == 1 || D.evals == 300 || D.evals % 3600 == 0)   // 300: one early line with the frames counted
        rt_log("dlaa: %llu frames anti-aliased%s (scene %ux%u, output %ux%u; %llu before the effects, %llu frames without the "
               "DLAA point, %llu with camera motion, %llu with the characters' mask, %llu without a camera, %llu jitter "
               "holds; resets: %llu size, %llu camera, %llu target; reactive mask %llu, without its copy %llu; %llu without "
               "the game's FXAA before the upscaler)",
               (unsigned long long)D.evals, D.fsr == UPSCALER_FSR4 ? " by FSR 4" : D.fsr == UPSCALER_XESS ? " by XeSS" : D.fsr ? " by FSR 3.1" : "", w, h, ow, oh, (unsigned long long)D.fx_frames, (unsigned long long)D.frames_missed,
               (unsigned long long)D.mv_frames, (unsigned long long)D.masked, (unsigned long long)D.mv_none,
               (unsigned long long)D.holds, (unsigned long long)D.why[0], (unsigned long long)D.why[1],
               (unsigned long long)D.why[2], (unsigned long long)R.made, (unsigned long long)R.missed,
               (unsigned long long)D.fx_copies);
}

// More than half the scene size resolution.c set, on each side (the dynamic resolution tiers go down to 80 %). Around
// the quick weapon menu the only G-buffer before the scene's end is at times the half-size one (1920x1080 at a
// 3840x2160 scene), and the half-size RGBA16F effects target with its D32F depth armed; DLSS scaled the effects to the
// output in place of the scene, which showed dark and blurred for that frame.
static int scene_large(const VkExecTarget *c) {
    unsigned o[2], s[2];
    res_sizes(o, s);
    return c->width * 2 > s[0] && c->height * 2 > s[1];
}

static int scene_color(VkFormat f) {
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
}

// The bloom chain's first pass: at most a quarter of the scene's width, into level 0 of a scene colour target. At some
// views (seen in the yard of Lookout Landing) the game draws a full-screen pass without depth into the light target,
// then a half-size scene colour target and its mips, and only then the light target with the scene depth. Level 1 of
// those mips is a quarter of the scene's width; taken for the bloom it ended the scene before anything was armed, DLSS
// skipped those frames, and the picture flickered between anti-aliased frames and plain ones as the view changed.
// The pass also has the scene's shape (resolution.c's scene size, within 5 %) and no depth. In rain by a waterfall the
// game drew two transparents into the light target with the scene depth before its sky lookups (25x25 and 256x256
// RGBA16F) and its quarter-size particles (960x540 RGBA16F with a depth of their own), which then ended the armed
// scene: DLSS ran before the mist and most transparents, which were drawn over its picture unprocessed, on runs of
// frames, and the mist in the distance darkened or brightened for a frame wherever a frame in between came out whole.
static int bloom_start(const VkExec *ex, uint32_t scene_w) {
    const VkExecTarget *c = &ex->color[0];
    if (!ex->pass_w || ex->pass_w * 4 > scene_w || !c->image || !scene_color(c->format) || c->level || ex->depth.image)
        return 0;
    unsigned o[2], s[2];
    res_sizes(o, s);
    uint64_t a = (uint64_t)ex->pass_w * s[1], b = (uint64_t)ex->pass_h * s[0];
    return a * 20 >= b * 19 && b * 20 >= a * 19;
}

// The light target is one of the G-buffer's targets (the emissive surfaces go into it there), the only one of a scene
// colour format and the depth's size. NULL when that is not so.
static void gbuf_light(const VkExec *ex) {
    const VkExecTarget *z = &ex->depth, *l = NULL;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || !scene_color(t->format) || t->width != z->width || t->height != z->height || t->level ||
            t->samples > 1 || t->is3d)
            continue;
        if (l) return (void)(D.glight = VK_NULL_HANDLE);
        l = t;
    }
    D.glight = l ? l->image : VK_NULL_HANDLE, D.glight_z = *z, D.light_z = VK_NULL_HANDLE;
}

// DLAA (the scene as wide as the output) runs on the solid scene alone, before the effects. Measured in a shrine and
// in the yard of Lookout Landing (3840x2160, frame dumps and a log of the passes into the light target): after the
// G-buffer the deferred lighting draws into the light target with a D16 depth of its own, and from there on every draw
// into the light target blends: in the shrine a fog layer with the scene depth, the volumetric fog drawn at half size
// and blended over the whole picture by a full-screen draw without depth (79 % of the pixels change), and the dust with
// the scene depth (dots of 1-3 pixels and soft discs); in the yard the field's effects composite without depth, then
// the particles with the scene depth; with an ability's targeting view open, the highlight of the objects it can take,
// with a D16 depth of its own, another one than the lighting's. Run at the bloom, DLSS took the dust and the fog in
// with the motion of the walls behind them and no jitter of their own, and wiped out the smallest motes. So the first
// pass into the light target after the lighting runs DLSS before it, and the effects are drawn over its picture without
// jitter, as the game draws them without DLSS. The lighting is the first pass into the light target with a D16 depth
// after the G-buffer, and its depth tells the lighting from the effects: the order of the effects changes from frame
// to frame (the yard's half-size effects pass is there in some frames only; the ability highlight comes before the
// fog layer in some frames and after it in others), and every rule that waited for one of them, or took any D16 pass
// for the lighting, ran DLSS before some effects in one frame and after them in the next, and the picture flickered.
// The point is also taken only where it held for FX_STEADY frames in a row with nothing of the scene drawn after it
// (fx_watch: a G-buffer pass, or the lighting's depth into the light target again, up to the bloom): a frame that
// breaks it puts DLSS back at the bloom until it holds again, so a frame the rule does not fit changes the picture at
// most once a second instead of from frame to frame.
// dlaa_effects_after = 0 (the Screen tab, read each frame): DLSS at the bloom, effects included.
// The point waits for the first full-size pass into the light target without depth after the lighting (the composite
// of the half-size clouds outdoors, of the volumetric fog in shrines, of the field's effects in the yard) and runs DLSS
// before the next pass with a depth, the particles or the dust. Run at the first pass after the lighting, it left the
// fog layer and those composites over its picture: they decide per pixel from the scene depth whether a pixel is sky
// or a surface, and that depth is still this frame's jittered one while DLSS's picture is not, so on a silhouette
// against clouds or fog a pixel the picture shows as sky took the surface's side of the test in some frames. No clouds
// or fog there that frame: a brighter dot along distant ridges at night and at dawn, flickering with the jitter's
// phase and never resolved, since it came after DLSS. Measured at 2560x1440 with FSR 4 (frame dumps, a ridge against
// the night sky): a ridge pixel brighter than the sky and the mountain beside it in 34 % of the columns with the point
// before the fog layer, 15 % with it after the composite (6 % with the upscaler off). These layers are smooth and
// follow the scene, so DLSS takes them with the scene's motion; the particles and the dust still go over its picture.
// A frame without such a composite before the bloom runs DLSS at the bloom, and the FX_STEADY count holds the point
// back as for any frame the rule does not fit.
#define FX_STEADY 60u

static int effects_point(const VkExec *ex) {
    const VkExecTarget *c = &ex->color[0], *z = &ex->depth;
    if (!D.fx_on || D.fx_bad || !D.glight || D.ended || ex->pass_ncolor != 1 || c->image != D.glight || c->level) return 0;
    if (!D.light_z) {
        if (z->image && z->format == VK_FORMAT_D16_UNORM) D.light_z = z->image;
        return 0;
    }
    if (z->image == D.light_z) return 0;
    unsigned o[2], s[2];
    res_sizes(o, s);
    if (c->width < o[0] || !scene_shaped(c) || !scene_large(c)) return 0;
    if (!z->image) D.fx_comp = 1;   // asked again at the same pass: the same answer
    if (!D.fx_comp || !z->image) return 0;
    D.fx_seen = D.fx_open = 1;
    return D.fx_steady >= FX_STEADY;
}

static void fx_watch(const VkExec *ex) {
    const VkExecTarget *z = &ex->depth;
    if (bloom_start(ex, D.glight_z.width)) {
        D.fx_open = 0;
        return;
    }
    int light = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) light |= ex->color[i].image == D.glight;
    int geometry = ex->pass_ncolor >= 3 && z->image && z->format == VK_FORMAT_D32_SFLOAT && z->width >= D.gbuf_w;
    if (geometry || (light && z->image && z->image == D.light_z)) D.fx_seen = D.fx_open = 0, D.fx_bad = 1;
}

int vk_dlaa_plan(const VkExec *ex, VkExecJob *j) {
    const VkExecTarget *c = &ex->color[0], *z = &ex->depth;
    if (D.fx_open && dl_active()) fx_watch(ex);
    // frame generation's picture before the HUD comes after the bloom chain (vk_dlaa_hud): with DLAA before the effects
    // the scene ends earlier, and the volumetric fog's composite, a full-screen pass without depth into the light
    // target, would pass for the HUD's first
    if (D.fg && D.armed && D.ended && !D.bloom && bloom_start(ex, D.color.width)) D.bloom = 1;
    if (!track() || D.done) return 0;
    // The G-buffer: several colour targets with a D32F depth of at least DLAA_SCENE_MIN_W wide. Only the light target drawn after it
    // arms the frame; at night the game draws into the light target alone with the scene depth before the G-buffer too,
    // and DLAA then ran at a small pass ahead of the whole scene, which reached the screen jittered.
    if (ex->pass_ncolor >= 3 && z->image && z->format == VK_FORMAT_D32_SFLOAT && z->width >= DLAA_SCENE_MIN_W) {
        D.gbuf_w = D.gbuf && D.gbuf_w > z->width ? D.gbuf_w : z->width;
        D.gbuf = 1, D.armed = 0;
        // target 0 is the object-class buffer (RGBA8, the scene size): the characters' bias mask reads its green. A
        // smaller pass of the same shape (640x360, seen while loading) does not replace the scene's in the same frame.
        if (c->image && c->format == VK_FORMAT_R8G8B8A8_UNORM && c->width == z->width && c->height == z->height &&
            c->samples <= 1 && !c->is3d && (!D.ids_ok || c->width >= D.ids.width))
            D.ids = *c, D.ids_ok = 1;
        if (z->width >= D.gbuf_w) gbuf_light(ex);
        return 0;
    }
    if (effects_point(ex)) {
        D.color = D.lit = *c, D.depth = D.glight_z, D.armed = 1;
        D.end_fence = ex->fence, D.end_pos = ex->pos;
        __atomic_store_n(&D.ended, 1, __ATOMIC_RELEASE);
        D.done = 1, D.fx_frames++;
        *j = (VkExecJob){.kind = VK_JOB_DLSS};   // DLAA in place
        return 1;
    }
    // A pass into one scene colour target of the G-buffer's size or larger without depth while nothing is armed ends
    // the scene once the bloom chain follows with still nothing armed: in the inventory (1.4.3) the preview's light
    // target is drawn that way before the bloom, and with the scene depth only after it, while the menu is composed;
    // DLAA ran on the finished menu picture with the previous frame's history, which left stray dark pixels around Link.
    // Arming cancels the end, on that target too: at some camera angles the field's effects composite (a full-screen
    // draw without depth into the light target) comes before the first pass with the scene depth, and with that target
    // barred from arming DLSS stopped for as long as the view held (in the inventory the bloom chain always ended the
    // scene first, in both modes, menu opening included). While the scope zooms in, a second G-buffer pass disarms the
    // frame, the scene is copied into an output-sized target without depth, and only then is the light target drawn
    // again with the scene depth.
    // The G-buffer's width is the widest of the frame: the game also draws a half-size G-buffer, after which a
    // half-size pass without depth ended the scene at some camera angles.
    if (D.gbuf && !D.armed && !D.ended && !z->image && ex->pass_ncolor == 1 && c->image && scene_color(c->format) &&
        c->width >= D.gbuf_w && !c->level)
        D.nodepth = c->image;
    if (D.nodepth && !D.armed && !D.ended && bloom_start(ex, D.gbuf_w)) {
        D.end_fence = ex->fence, D.end_pos = ex->pos;
        __atomic_store_n(&D.ended, 1, __ATOMIC_RELEASE);
    }
    // the scene depth is D32F; a D16 target of the scene size also serves one composite pass before the transparents.
    // A smaller pair never takes over an armed one: the camera rune draws a half-size RGBA16F target with a half-size
    // D32F depth after the lighting (852x480 under a 1704x960 scene), and DLSS ran on that and wrote its picture into
    // the scene's own light target, which left every object black. Nor does a pair narrower than the frame's widest
    // G-buffer arm at all: the game draws its particles into a half-size RGBA16F target with a half-size D32F depth, and
    // with the scope open, where the light target is drawn with a D16 depth and never arms, that effects pass was the
    // first pair to arm; DLSS then scaled the effects into the light target, which filled the lens with garbage in the
    // DLAA mode.
    if (D.gbuf && !D.ended && ex->pass_ncolor == 1 && c->image && scene_color(c->format) && z->image && z->format == VK_FORMAT_D32_SFLOAT &&
        c->width == z->width && c->height == z->height && c->width >= DLAA_SCENE_MIN_W && c->width >= D.gbuf_w && scene_shaped(c) &&
        (!D.armed || (c->width >= D.color.width && c->height >= D.color.height)) &&
        c->samples <= 1 && !c->is3d && scene_large(c)) {
        int first = !D.armed;
        D.color = D.lit = *c, D.depth = *z, D.armed = 1, D.nodepth = VK_NULL_HANDLE;
        if (!first) return 0;   // with frame generation alone too, for the motion depth
        *j = (VkExecJob){.kind = VK_JOB_DLSS_MASK, .scene = *c};   // the lit scene, before the transparents (reactive mask)
        return 1;
    }
    if (!D.armed) return 0;
    if (!D.ended) {
        // The bloom chain's first pass ends the scene (bloom_start). With the camera rune or the scope open the game
        // draws a 160-wide depth-only pass and 160x90 RG16F and RGBA8 passes right after the lighting, then more
        // geometry and the transparents; DLSS ended the scene at those, the next G-buffer pass disarmed it and the
        // scaling pass found nothing to evaluate.
        if (!bloom_start(ex, D.color.width)) return 0;
        D.end_fence = ex->fence, D.end_pos = ex->pos;
        __atomic_store_n(&D.ended, 1, __ATOMIC_RELEASE);
        D.bloom = 1;
        unsigned o[2], s[2];
        res_sizes(o, s);
        if (dl_active() && D.color.width < o[0]) return 0;   // wait for the scaling pass
        D.done = 1;
        *j = (VkExecJob){.kind = VK_JOB_DLSS};   // DLAA in place; without DLSS frame generation's motion, at any size
        return 1;
    }
    // the game's scaling pass: one colour target of the output size, no depth
    unsigned o[2], s[2];
    res_sizes(o, s);
    if (ex->pass_ncolor == 1 && c->image && !z->image && scene_color(c->format) && c->width > D.color.width &&
        c->width == o[0] && c->height == o[1] && c->samples <= 1 && !c->is3d) {
        D.done = 1;
        *j = (VkExecJob){.kind = VK_JOB_DLSS, .scene = *c};
        return 1;
    }
    return 0;
}

// ---------------------------------------------------------------- frame generation (vk_fg.cpp)
// Without an upscaler the scene is followed as for DLSS (vk_dlaa_plan: armed on the light target, ended at the bloom
// chain's first pass), without the jitter, the reactive mask or NGX. Three points of the frame, in replay order:
// 1. The scene's end (fg_motion, the VK_JOB_DLSS point): the motion vectors at the scene's size (mv_pass: the camera's
//    reprojection, as Savage Wind's fg_mv.frag does, then the per-object pass over it unless TOTK_FG_OBJECTS=0) and
//    the SDK's prepare, which reads them with the scene depth while that still holds the scene. With an upscaler
//    this point is the upscaler's (evaluate, fg_prepare).
// 2. The picture before the HUD (vk_dlaa_hud, before a draw): measured in a frame dump of 1.4.3 (PR #1089, a 1920x1080
//    scene and output), after the bloom chain the game draws its bloom composite and FXAA into the light target with
//    the scene depth attached; then the HUD, in passes on the light target alone without depth, with the HUD's own
//    small targets in between; and one last draw copies the light target into the 8-bit window texture. With a scene
//    smaller than the output the game's scaling draw comes first, alone, into an output-sized target without depth,
//    and the HUD is drawn over that. So, after the scene's end and the bloom chain's start, the picture is what the
//    HUD's target holds before the first draw into the light target in a pass without depth (the scene as large as
//    the output), before the second draw into the scaling pass's target (smaller), or, in a frame without HUD (a
//    cutscene), before the draw into an 8-bit target of the output's size, the copy into the window texture.
//    (The rule is PR #1089's vk_dlaa_hud_plan, by xellow78-lgtm.)
//    With an upscaler the same rule finds the upscaled picture, as the hook comes before vk_dlaa_skip_draw: in place
//    the upscaler wrote the light target at the scene's end; FSR skips only the FXAA there, which has the scene depth
//    attached, and the game's tonemap after it is drawn as without an upscaler (vk_dlaa_skip_draw never skips it, #1494),
//    so the rule stops at the same draw as without one. Scaled, the upscaler wrote the scaling pass's target as that
//    pass began, and the scaling draw, skipped or not, is still its first.
// 3. The submission's end after the copy into the window texture (vk_dlaa_sub_end): the optical flow and the
//    interpolation, which read the window texture as the picture with the HUD.
// A chunked replay (replay_workers) keeps the three in that order. Point 1 is the record planned at the scene's end
// (VK_JOB_DLSS), made on the chunk that holds its op once the chunks before it are recorded. Point 2's rule runs in the
// scan (vk_dlaa_hud_plan), which is ahead of that record and so takes the planned prepare for a done one; the copy is a
// record of its own (VK_JOB_FG_HUD), made after point 1's (vk_exec.c run_job takes the records in the scan's order),
// and it does nothing where the prepare failed. Point 3 is recorded by the submitting thread after the last chunk. The
// rule's state (hud, hud_wait, fin, hud_t, win) is the submitting thread's alone, scan or sequential replay, so a
// frame may mix chunked submissions and others; what a record leaves for a later point (fg_mv_ok, fg_pic's image) is
// read only by later records and after the chunks are done.
static void fg_motion(VkExec *ex) {
    const VkExecTarget *t = &D.color, *z = &D.depth;
    uint32_t w = t->width, h = t->height;
    VkCommandBuffer cb = ex->cb;
    uint64_t c0 = kern_now_ns();
    VkExecTarget zt;
    VkImageView zv;
    if (!ex->chunked) D.done = 1;   // chunked, the scan set it when it planned this record
    vk_exec_barrier(ex);   // what drew the scene is done (no pass is open here)
    D.jdepth = z->image;   // the scene depth note_camera knows the scene's draws by in the next frame
    static int said;
    if (!fg_depth_ok(z, w, h)) return;
    struct Size *e = size_for(cb, w, h, w, h, 0);
    if (!e) {
        if (!said) said = 1, rt_log("fg: no memory for the motion image at %ux%u: no frame generation", w, h);
        return;
    }
    e->used = D.evals + 1;
    z = motion_depth(&zt, &zv);   // the depth from before the blended foliage
    unsigned o[2], sc[2];
    res_sizes(o, sc);
    VkFgScene s = {.depth = z->image, .mv = e->mv, .w = w, .h = h, .ow = o[0], .oh = o[1]};
    // the camera as the snapshot holds it (rows 0-10: view, view-projection, projection), read before mv_pass keeps
    // this frame's view-projection as last frame's
    const float *cam = D.cam_addr ? (const float *)vk_usnap_bytes(D.cam_addr, 11 * 16) : NULL;
    int cut = cam ? vk_fg_camera(cam, nvn_depth_minus_w(), D.cam_dr, &s) : 1;
    vk_fg_mark(cb, FG_T_MV0);
    int masked = 0, have = cam && mv_pass(ex, e, zv, 0.0f, 0.0f, 0.0f, &masked, fg_objects());
    if (!have) {   // no camera or no last frame: zero motion, and the SDK starts over
        VkClearColorValue zero = {{0, 0, 0, 0}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, e->mv, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        full_barrier(cb);
    }
    vk_fg_mark(cb, FG_T_MV1);
    s.reset = !have || cut;
    D.fg_mv_ok = vk_fg_prepare(cb, &s);
    ex->recorded += 6;
    vk_exec_draw_new_cb(ex);   // the passes bound pipelines and descriptors of their own: the next draw binds everything again
    vk_fg_cpu(kern_now_ns() - c0);
}

// The scan resolved its targets without making entries (vk_texture_revive); a record made on a chunk takes their images
// now, as the scan's pointers may be stale by then.
static void target_now(VkExecTarget *t) {
    const VkTexImage *i = t->tex ? vk_texture_get(t->tex) : NULL;
    if (i) t->img = i, t->image = i->image;
}

static int rgba8(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB ||
           f == VK_FORMAT_B8G8R8A8_UNORM;
}

// Point 2's rule at a draw, in replay order: 1 when the picture before the HUD (*pic) is to be copied before it.
// prepared: the SDK's prepare ran this frame, or a scan planned it. lit: the light target.
static int hud_rule(const VkExec *ex, int prepared, const VkExecTarget *lit, VkExecTarget *pic) {
    if (!prepared || !D.armed || !D.ended || !D.bloom || D.fin) return 0;
    const VkExecTarget *c = &ex->color[0];
    if (ex->pass_ncolor != 1 || !c->image || ex->depth.image || c->level || c->is3d || c->samples > 1) return 0;
    unsigned o[2], sc[2];
    res_sizes(o, sc);
    if (c->width != o[0] || c->height != o[1]) return 0;
    if (D.hud) {   // after the picture: the copy into the window texture
        if (rgba8(c->format)) D.win = *c, D.fin = 1;
        return 0;
    }
    // a scene of another width than the output reaches it through the game's scaling draw: a smaller one (an upscaler's
    // or the game's own resolution), or a larger one (render_scale above 100), which that draw scales down; with
    // "smaller" alone a larger scene never had its picture taken and frame generation made no frame (#1657)
    int scaled = lit->width != o[0];
    const VkExecTarget *p = scaled ? &D.hud_t : lit;
    if (scene_color(c->format)) {
        if (scaled && !D.hud_wait) {   // the scaling draw
            D.hud_t = *c, D.hud_wait = 1;
            return 0;
        }
        if (c->image != p->image) return 0;
    } else if (!rgba8(c->format) || (scaled && !D.hud_wait)) {
        return 0;
    }
    D.hud = 1;
    if (rgba8(c->format)) D.win = *c, D.fin = 1;   // no HUD this frame: this draw is the copy
    *pic = D.fg_pic = *p, D.fg_hdr = vk_hdr_active();
    return 1;
}

static void hud_copy(VkExec *ex, const VkExecTarget *p) {
    vk_exec_barrier(ex);   // what drew the picture is done
    vk_fg_hudless(ex->cb, p->image, p->format, p->level, p->base_layer, p->width, p->height, D.fg_hdr);
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);   // the copy's draw bound a pipeline, a descriptor and the viewport of its own
}

void vk_dlaa_hud(VkExec *ex) {
    VkExecTarget p;
    if (ex->chunked || !hud_rule(ex, D.fg_mv_ok, &D.color, &p)) return;
    uint64_t c0 = kern_now_ns();
    vk_exec_pass_end(ex);
    hud_copy(ex, &p);
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_pass_begin(ex);
    vk_fg_cpu(kern_now_ns() - c0);
}

int vk_dlaa_hud_plan(const VkExec *ex, VkExecJob *j) {
    VkExecTarget p;
    int due = hud_rule(ex, D.done, &D.lit, &p);
    D.fin_scan |= D.fin;
    if (due) *j = (VkExecJob){.kind = VK_JOB_FG_HUD, .scene = p};
    return due;
}

void vk_dlaa_sub_end(VkExec *ex) {
    if (!D.fin || D.gen) return;
    D.gen = 1;
    uint64_t c0 = kern_now_ns();
    if (D.fin_scan) target_now(&D.win);
    vk_exec_barrier(ex);   // the window texture is drawn
    const VkExecTarget *w = &D.win;
    if (D.fg_hdr) {   // the present will read the float picture the window texture was copied from: only that one fits
        VkImage src = VK_NULL_HANDLE;
        VkFormat sf = VK_FORMAT_UNDEFINED;
        int copied = vk_hdr_copy_source(w->image, &src, &sf);
        if (copied && src == D.fg_pic.image && sf == D.fg_pic.format) {
            w = &D.fg_pic;
        } else {
            // (a window texture's first frame always lands here: vk_hdr.c tracks it from its first present)
            static int said;
            if (said < 4)
                said++, rt_log("fg: HDR: the window texture's last draw %s (format %d; the HUD-less picture's is %d): "
                                 "no frame generated for such frames", !copied ? "is not a copy of a float picture"
                                 : "copies another float picture than the one taken before the HUD", (int)sf,
                                 (int)D.fg_pic.format);
            w = NULL;
        }
    }
    if (w && !w->level && !w->base_layer)
        vk_fg_generate(ex->cb, ex->fence, __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1, w->image, w->format,
                       w->width, w->height);
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);   // the SDK bound pipelines and descriptor sets of its own
    vk_fg_cpu(kern_now_ns() - c0);
}

void vk_dlaa_exec(VkExec *ex, const VkExecJob *j) {
    VkExecTarget t = j->scene;
    if (j->kind == VK_JOB_FG_HUD) {
        if (!D.fg_mv_ok) return;
        uint64_t c0 = kern_now_ns();
        target_now(&t);
        D.fg_pic = t;   // vk_dlaa_sub_end compares the image the copy was taken from
        hud_copy(ex, &t);
        return vk_fg_cpu(kern_now_ns() - c0);
    }
    if (ex->chunked) {
        target_now(&t), target_now(&D.color), target_now(&D.depth);
        if (D.ids_ok) target_now(&D.ids);
    }
    if (j->kind == VK_JOB_DLSS_MASK) {   // the motion depth, then (DLSS, FSR) the reactive mask's copy
        depth_snapshot(ex);
        if (dl_active()) mask_snapshot(ex, &t);
        return;
    }
    if (!dl_active()) return fg_motion(ex);
    if (!t.tex) return evaluate(ex, NULL);
    D.up = 1;
    evaluate(ex, &t);
}

void vk_dlaa_pass(VkExec *ex) {
    cam_unjitter(ex);
    VkExecJob j;
    if (!ex->chunked && vk_dlaa_plan(ex, &j)) vk_dlaa_exec(ex, &j);
}

// TOTK_DLSS, read at each present (the menu switches it live): the scene size of the mode (resolution.c) and the
// texture bias that goes with it while the upscaler runs. DLSS below native takes NVIDIA's log2(scene / output) - 1
// (DLSS Programming Guide 310.6, 3.5), the -1 from TOTK_DLSS_LOD_BIAS (-1 to 0: the guide's range for scenes that
// flicker); dlaa keeps the game's bias. FSR 3.1 and FSR 4 take AMD's log2(scene / output) - 1 (FidelityFX FSR 3
// upscaler docs, "Mipmap biasing"), so -1 also in place. The bias follows the settings and the upscaler going on or
// off; the engine is fixed for the run.
static void dlss_mode(void) {
    static char mode[32];
    static unsigned seen;   // the cfg_version read, + 1 (0: never); the present thread alone
    static float bias;   // what the material samplers have (vk_texture.c starts at 0)
    static float dlss_extra;   // TOTK_DLSS_LOD_BIAS
    unsigned v = cfg_version();
    if (seen != v + 1) {
        seen = v + 1;
        const char *m = cfg_value("TOTK_DLSS");
        if (strcmp(m, mode)) {
            snprintf(mode, sizeof mode, "%s", m);
            res_dlss_mode(m);
        }
        dlss_extra = (float)fmin(0.0, fmax(-1.0, cfg_double("TOTK_DLSS_LOD_BIAS")));
    }
    float b = 0.0f;
    int e = vk_upscaler_engine();
    if (dl_active()) {
        b = res_dlss_lod_bias();
        if (e == UPSCALER_FSR3 || e == UPSCALER_FSR4) b -= 1.0f;
        else if (b < 0) b += dlss_extra;
    }
    if (b != bias) bias = b, vk_sampler_dlss_bias(b);
}


// The preset and dlss_fixed_exposure, read again when a setting changed (the menu); a different one recreates the
// features at the next DLAA run.
static void preset_check(void) {
    unsigned v = cfg_version();
    if (v == D.cfg_seen) return;
    D.cfg_seen = v;
    int p = preset_value(), x = cfg_bool("TOTK_DLSS_FIXED_EXPOSURE");
    if (p == D.preset && x == D.fixed_exposure) return;
    if (D.evals && p != D.preset) {
        if (p) rt_log("dlaa: DLSS preset %c in every mode; the features are created again", 'A' + p - 1);
        else rt_log("dlaa: DLSS presets per mode; the features are created again");
    }
    if (D.evals && x != D.fixed_exposure)
        rt_log("dlaa: DLSS %s; the features are created again", x ? "exposure fixed at 1" : "auto exposure");
    D.preset = p, D.fixed_exposure = x, D.preset_dirty = 1, D.reset = 1;
}

void vk_dlaa_frame(void) {
    vk_dlaa_swap_img = NULL, vk_dlaa_swap_view = VK_NULL_HANDLE;
    vk_bind_epoch_bump();
    dlss_mode();
    preset_check();
    // the engine is fixed for the run: D.fsr never changes while on. FSR 4 runs once AMD's libraries offered it for
    // the device (vk_ffx_init said why not otherwise, and the upscaler stays off)
    int e = vk_upscaler_engine();
    int fsr = e == UPSCALER_FSR3 || e == UPSCALER_FSR4 || e == UPSCALER_XESS ? e : 0;
    int ready = e == UPSCALER_FSR3 ? 1
              : e == UPSCALER_FSR4 ? vk_ffx_available()
              : e == UPSCALER_XESS ? vk_xess_available()
              : N.available;
    int on = ready && vk_upscaler_on();
    vk_fg_frame();
    int fg = vk_fg_wanted();
    D.bloom = D.hud = D.hud_wait = D.fin = D.fin_scan = D.gen = D.fg_mv_ok = D.fx_copy = 0;
    if (on != D.on || fg != D.fg) {
        if (on != D.on)
            rt_log("dlaa: %s%s%s", on ? "on" : "off", on && fsr ? " with " : "",
                   on && fsr == UPSCALER_FSR4 ? vk_ffx_version() : on && fsr == UPSCALER_XESS ? vk_xess_version() : on && fsr ? "FSR 3.1" : "");
        if (fg != D.fg)
            rt_log("dlaa: the scene is %s for frame generation%s%s", fg ? "followed" : "no longer followed",
                   fg && on && !D.failed ? ", beside " : "", fg && on && !D.failed ? engine_name(e) : "");
        // frame generation alone goes on or off (a menu opens) while the upscaler runs on: its history and jitter stay
        int kept = on == D.on && dl_active();
        D.on = on, D.fg = vk_dlaa_fg_on = fg, D.fsr = fsr;
        if (!kept) {
            // either way the next DLAA frame starts a new history from an unjittered frame
            D.reset = 1, D.cam_prev_ok = 0, D.jit_ok = D.jit_used = D.armed = D.done = D.gbuf = D.ended = D.up = 0;
            D.fx_seen = D.fx_open = D.fx_bad = D.fx_comp = 0, D.fx_steady = 0;
            D.nodepth = D.glight = D.light_z = VK_NULL_HANDLE;
            D.hold = 0;
            return;
        }
    }
    if (!track()) return;
    static unsigned fx_seen;   // the cfg_version read, + 1 (0: never)
    static int fx_after;
    if (fx_seen != cfg_version() + 1) fx_seen = cfg_version() + 1, fx_after = cfg_bool("TOTK_DLAA_EFFECTS_AFTER");
    D.fx_on = dl_active() && fx_after;   // DLSS's point alone
    if (!D.done) D.frames_missed++;
    else D.fx_steady = D.fx_seen ? D.fx_steady + (D.fx_steady < FX_STEADY) : 0;
    D.fx_seen = D.fx_open = D.fx_bad = D.fx_comp = 0;
    if (D.jit_used && !D.done) D.hold = 60, D.holds++;   // jittered but not resolved: that frame shook
    else if (D.hold) D.hold--;
    if (!D.done) D.jit_ok = 0;
    D.armed = D.done = D.jit_used = D.gbuf = D.ended = D.up = D.ids_ok = 0;
    D.nodepth = D.glight = D.light_z = VK_NULL_HANDLE;
    D.zc_src = VK_NULL_HANDLE;   // the motion depth is this frame's only
    D.cam_addr = 0;
}

// ---------------------------------------------------------------- the game's FXAA (TOTK_FXAA, live)
// TotK's FXAA is two full-screen passes after the bloom, just before the HUD: one copies the scene target into a
// scratch target, the other draws the anti-aliased result back over the scene (found by diffing frame dumps with the
// game's own switch, ModelSceneExtensionParam EnableFXAA, on and off). With fxaa = 0 the draws of that second pass's
// fragment shader are skipped, so the scene reaches the HUD as it was. Shaders are known by the FNV-1a hash of their
// SPIR-V, as vk_dump.c names them (on a host without 64-bit floats module_hash gives another one, and the log prints
// that); a translator change gives new hashes and the switch then does nothing.
// With a scene smaller than the output (the game's own 5/6 render scale, or a DLSS mode) the same shader draws the
// scaled picture into the output-sized target, in a pass without the depth attachment the in-place FXAA has: there it
// is always drawn, whatever fxaa says (skipping it would leave the 3D picture out), unless DLSS already wrote that
// target this frame.
// The stock translator's hash, the one with tools/xlate patch 0010 (PCSS, PR #89) applied, the one with patches 0010
// and 0011 (the shadow filter spread) applied, and that one with the zero_locals job flag (Mesa, vk_caps.c). Patch 0017
// (soft shadows per cascade) adds two support buffer fields, which every translated shader declares, so the last two
// change with it: the two after them. A scaling draw this list misses still scales DLSS's picture, not the jittered
// scene: after DLSS ran, passes larger than the light target sample DLSS's output (vk_dlaa_swap_img). That draw then
// scales an output-sized picture as if it were the scene, and the screen shows the scene's share of it, the top left,
// stretched over the whole screen.
// These six are 1.4.3's FXAA (agl_technique_pfx.sharcb, guest shader key ac58fc18...); translator patch 0018 (subgroup
// ops kept in place) leaves the last two as they are, since the FXAA has no subgroup ops. 1.2.1 ships its own build
// of that FXAA (key a3a570eb..., the same fast-reciprocal constants and 12 texture reads, without 1.4.3's sharpening
// term), so none of them match there (#1658): its hashes with patch 0017 or later follow, then with zero_locals. Found
// offline: the game's shader files fed to the translator as gfx_shader.c build_request does, and checked against the
// 1.4.3 hashes above and the 1.2.1 scaling draw a player's log names (ba11c29f17450462).
static const uint64_t FXAA_FS[] = {0xf450003ebeb3dc52ull, 0x0a12f4bc2a9a4fbeull, 0x5c43ae18948d52cbull,
                                   0xaad42238801d31d8ull, 0xde20aef90fea4ce6ull, 0x755964e8dce7f34dull,
                                   0xba11c29f17450462ull, 0xc3c02a4760bf4aeaull};
// Below native the game also runs an FXAA at the scene size, before the scaling pass: the tonemap writes a scratch
// target and this shader draws it smoothed back into the light target, without depth. An upscaler then reads a picture
// that already lost its fine detail, so it gets a copy instead (scene_fxaa_copy). The hashes with patches 0010 to 0018,
// then with zero_locals; the same on 1.2.1 and 1.4.3.
static const uint64_t FXAA_SCENE_FS[] = {0x74315e0de33fa4ecull, 0x626b8ed8812e3f83ull};
// The draw on the scene target with fragment shader a0fd34391f2af811 (9d065204aac9766b with patch 0017) samples the
// scene target and writes it in place, which reads like the FXAA's first pass copying it onto itself, but on 1.4.3 it
// is the game's tonemap: it adds the bloom (the 320x180 target) to the light target and compresses it with
// 1 - exp(-x) and a saturation term. Skipped in FSR's frames, the picture showed the linear light clipped, brighter
// and washed out (frame dumps with scene_upscaler = off and fsr3 at Lookout Landing: 12 % higher mean), so
// vk_dlaa_skip_draw never skips it.

static uint64_t fnv_word(uint64_t h, uint32_t v) {
    for (int k = 0; k < 4; k++, v >>= 8) h = (h ^ (v & 0xff)) * 0x100000001b3ull;
    return h;
}

// The FNV-1a hash of a module as the translator writes it for a host with 64-bit floats. There it declares Float64 in
// every shader (Ryujinx SpirvGenerator.cs, right after SampledBuffer); for a host without shaderFloat64, such as an
// Intel Iris Xe, it leaves that out. This alone gave the FXAA another hash than FXAA_FS lists, so the scaling draw was
// not found and the picture was zoomed into its top left (#1521). The missing instruction is hashed at its place, so
// one entry serves both kinds of host.
static uint64_t module_hash(const uint32_t *w, uint64_t words) {
    enum { OP_CAPABILITY = 2 << 16 | 17, CAP_FLOAT64 = 10, CAP_SAMPLED_BUFFER = 46 };
    uint64_t h = 0xcbf29ce484222325ull, missing = 0;   // missing: the word Float64 would start at; 0: it is there
    for (uint64_t i = 5; i + 1 < words && w[i] == OP_CAPABILITY; i += 2) {
        if (w[i + 1] == CAP_FLOAT64) { missing = 0; break; }
        if (w[i + 1] == CAP_SAMPLED_BUFFER) missing = i + 2;
    }
    for (uint64_t i = 0; i < words; i++) {
        if (missing && i == missing) h = fnv_word(fnv_word(h, OP_CAPABILITY), CAP_FLOAT64);
        h = fnv_word(h, w[i]);
    }
    return h;
}

// Chunks of one submission look shaders up side by side: an entry's hash is stored before its shader, and entries are
// added under the lock.
static uint64_t spirv_hash(const GfxShader *s) {
    static struct { const GfxShader *s; uint64_t h; } tab[8192];
    static PlatMutex lk = PLAT_MUTEX_INIT;
    uintptr_t k = ((uintptr_t)s >> 4) * 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0, j = (uint32_t)(k >> 51); i < 8192; i++, j = (j + 1) & 8191) {
        const GfxShader *e = __atomic_load_n(&tab[j].s, __ATOMIC_ACQUIRE);
        if (e == s) return tab[j].h;
        if (e) continue;
        plat_mutex_lock(&lk);
        e = tab[j].s;
        if (!e) {
            uint64_t words = 0;
            const uint32_t *w = gfx_shader_spirv(s, &words);
            uint64_t h = module_hash(w, w ? words : 0);
            tab[j].h = h;
            __atomic_store_n(&tab[j].s, s, __ATOMIC_RELEASE);
            plat_mutex_unlock(&lk);
            return h;
        }
        plat_mutex_unlock(&lk);
        if (e == s) return tab[j].h;
    }
    return 0;   // table full: no skip
}

// The copy in place of the FXAA at the scene size: handle 8 is fragment texture slot 0, which the FXAA reads. The shader
// and the size check of its source come from EmperorRK's PR 321 (THIRD_PARTY_NOTICES.md).
static const char FXAA_COPY_RES[] =
    "{\"key\":\"fxaa_copy\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[],\"sbufs\":[],\"textures\":["
    "{\"binding\":1,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,"
    "\"flags\":0}],\"images\":[]}";
static const GfxShader *fxaa_copy;

static void fxaa_copy_init(void *arg) {
    (void)arg;
    fxaa_copy = gfx_shader_own(fxaa_copy_spv, sizeof fxaa_copy_spv / 4, FXAA_COPY_RES);
    if (!fxaa_copy) rt_log("dlaa: the copy in place of the game's FXAA is malformed: the FXAA stays below native");
}

// A pass the FXAA at the scene size may be drawn in. The pass is 2128 wide where the scene is set to 2133, and the
// dynamic resolution goes down to 80 %, so its size is only bounded: over half the scene (scene_large), under the output.
static int scene_fxaa_pass(const VkExec *ex, const unsigned o[2], const unsigned s[2]) {
    return !ex->depth.image && ex->pass_ncolor == 1 && ex->color[0].image && scene_color(ex->color[0].format) &&
           ex->pass_w < o[0] && ex->pass_w * 2 > s[0] && ex->pass_h * 2 > s[1];
}

// The copy, when the texture it reads pixel for pixel covers the pass. NULL: the game's FXAA stays.
static const GfxShader *scene_fxaa_copy(const VkExec *ex) {
    uint64_t h = ex->tex[1][0];   // 1: the fragment stage
    if (!h) return NULL;
    vk_texture_lock();
    const VkTexImage *src = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    int fits = src && src->width >= ex->pass_w && src->height >= ex->pass_h;
    vk_texture_unlock();
    if (!fits) return NULL;
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, fxaa_copy_init, NULL);
    return fxaa_copy;
}

int vk_dlaa_skip_draw(VkExec *ex, const GfxShader **fsp) {
    const GfxShader *fs = *fsp;
    static uint64_t frame_read = ~0ull;
    static int fxaa = 1, up_fxaa;
    static unsigned out[2], scene[2];
    // fxaa = 0 reports once whether it found the game's FXAA draw: the first skip, or a minute of frames (3600) with
    // none, which is what a translator change that moves FXAA_FS looks like on every GPU, with or without DLSS
    static uint64_t fx_off_frames;
    static int fx_found, fx_reported;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f != frame_read) {   // once a frame: the menu switches it live
        frame_read = f, fxaa = cfg_bool("TOTK_FXAA"), up_fxaa = cfg_bool("TOTK_UPSCALER_FXAA");
        res_sizes(out, scene);
        if (!fxaa && !fx_found && !fx_reported && ++fx_off_frames == 3600) {
            fx_reported = 1;
            rt_log("dlaa: fxaa = 0 found no draw of the game's FXAA in %llu frames (its fragment shader is in neither "
                   "FXAA_FS nor FXAA_SCENE_FS): the FXAA stays on", (unsigned long long)fx_off_frames);
        }
    }
    // FSR 3.1 or FSR 4 in place (the scene as large as the output, so no scaling draw follows) goes without the game's
    // FXAA on every frame, as codexx-dev found for FSR (pull request #1245, vk_dlaa.c vk_dlaa_skip_draw there), and
    // keeps the tonemap that follows it (the comment after FXAA_FS). Measured there on 1.4.3 at a 2560x1440 scene and
    // output: with the upscaler on the game ran its FXAA, which also sharpens, on 17 frames in every 96, so the picture
    // went soft and sharp in turns. Here the dynamic resolution stays at 100 % while FSR runs (resolution.c
    // res_dynres_live) and FSR sharpens its own output (fsr_sharpness, fsr_evaluate) in place of the FXAA's sharpening. Scaled frames (D.up) need nothing more: there
    // FSR's picture already replaces the scaling FXAA draw below.
    int fsr_in_place = D.done && !D.up && D.fsr;
    // The FXAA at the scene size, before an upscaler that will scale this frame (armed, the scene ended) or with fxaa = 0.
    // Not by D.done: a chunked replay's scan sets it when it plans the scaling pass, ahead of this draw.
    int before_up = !up_fxaa && dl_active() && D.armed && !D.up;
    if ((before_up || !fxaa) && fs && scene_fxaa_pass(ex, out, scene) && (!fxaa || ended_at(ex))) {
        uint64_t h = spirv_hash(fs);
        for (size_t i = 0; i < sizeof FXAA_SCENE_FS / sizeof FXAA_SCENE_FS[0]; i++) {
            if (h != FXAA_SCENE_FS[i]) continue;
            const GfxShader *c = scene_fxaa_copy(ex);
            if (!c) return 0;
            static int logged_scene;
            if (!logged_scene)
                logged_scene = 1, rt_log("dlaa: a copy in place of the game's FXAA at the scene size (fragment shader "
                                         "%016llx, %s)", (unsigned long long)h, fxaa ? "upscaler_fxaa = 0" : "fxaa = 0");
            __atomic_store_n(&D.fx_copy, 1, __ATOMIC_RELAXED);
            if (!fxaa) fx_found = 1;
            *fsp = c;
            return 0;
        }
    }
    if (fxaa && !D.up && !fsr_in_place) return 0;   // nothing to skip: no shader lookup per draw at the defaults
    if (!fs) return 0;
    // 1.2.1 scales the light target to the output with an upscaler of its own (12 texelFetch taps around the source
    // pixel, fragment shader e6f7ae35b8479ef3 with this build's translator) or, at a 1920x1080 scene and 2560x1440
    // output (#1658), with its FXAA shader (ba11c29f17450462), in a pass without depth. The upscaler addresses its
    // source in the scene's pixels (constant bank 3), so DLSS's output-sized picture swapped in
    // (tex_info) showed only its top-left part, the scene's share of the output (two thirds at DLSS quality), over
    // the whole screen (#1106). DLSS already wrote its picture into that pass's target
    // (evaluate), so on 1.2.1 a draw there that samples the light target is skipped instead; the HUD drawn later into
    // the same target samples other textures and stays. On 1.4.3 a tonemap can be the draw that scales (the comment
    // above struct D), and it keeps the swap.
    if (D.up && !RT_V143 && !ex->depth.image && vk_dlaa_swap_img && ex->pass_w > vk_dlaa_swap_img->width + 1 &&
        vk_exec_draw_samples(ex, fs, vk_dlaa_swap_img)) {
        static int logged;
        if (!logged) logged = 1, rt_log("dlaa: DLSS replaces the game's scaling draw (fragment shader %016llx)",
                                        (unsigned long long)spirv_hash(fs));
        return 1;
    }
    uint64_t h = spirv_hash(fs);
    int known = 0;
    for (size_t i = 0; i < sizeof FXAA_FS / sizeof FXAA_FS[0]; i++) known |= h == FXAA_FS[i];
    if (fsr_in_place) {
        static int logged_fxaa;
        if (known && ex->depth.image) {
            if (!logged_fxaa)
                logged_fxaa = 1, rt_log("dlaa: FSR skips the game's FXAA (fragment shader %016llx) and sharpens its "
                                        "own picture (fsr_sharpness)", (unsigned long long)h);
            return 1;
        }
        if (fxaa) return 0;
    }
    if (!known) return 0;
    if (!ex->depth.image) return D.up;   // the scaling pass, which DLSS replaced
    if (!fxaa && !fx_found) {
        fx_found = 1;
        rt_log("dlaa: fxaa = 0 skips the game's FXAA (fragment shader %016llx)", (unsigned long long)h);
    }
    return !fxaa;
}

