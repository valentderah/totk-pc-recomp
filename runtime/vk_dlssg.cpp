// NVIDIA DLSS Frame Generation (frame_gen = dlssg) through NVIDIA Streamline 2.x on Vulkan.
//
// How it fits the port (vk_dlssg.h has the interface):
// - The executable links vulkan-1.dll as always. With frame_gen = dlssg, vk_dlssg_preinit (vk_device.c vk_init, before
//   the instance) loads Streamline's sl.interposer.dll from the executable's folder, runs slInit, and points vk_sl (the
//   Vulkan calls Streamline intercepts) at the interposer's exports: its vkCreateInstance and vkCreateDevice add what
//   DLSS-G needs, and its vkQueuePresentKHR shows the generated frames between the game's, paced by Streamline and the
//   driver. Every other call goes to the Vulkan loader directly. Without the setting, or without the DLLs, nothing is
//   loaded and vk_sl stays on the loader's functions. The port presents one picture per game frame as before.
// - Per game frame, at the scene's end (vk_dlaa.c fg_motion, the point FSR 3's prepare runs at, with the same
//   inputs): the common constants (camera matrices from the scene camera block, near/far/FOV, depth convention) and
//   the tags of the D32F scene depth and the RG16F camera motion vectors (scene pixels, last frame's position minus
//   this frame's). Both are reused by the next frame, so they are tagged eOnlyValidNow: Streamline copies them into
//   its own images in the replay's command buffer there.
// - The frame is known by its Reflex ID (gfx_present.c vk_reflex_frame_begin), the same number the PCL markers carry:
//   simulation on the game's thread, render submit on the replay thread, present on the present thread. Streamline's
//   Reflex replaces the port's own VK_NV_low_latency2 use (DLSS-G requires Streamline's).
// - The back buffer (the swapchain image) is the colour DLSS-G interpolates: SDR (8-bit sRGB) or HDR10 (A2B10G10R10
//   with the ST.2084 colour space), both of which DLSS-G takes. The scene is smaller than the back buffer (the game's
//   dynamic resolution moves it), so the dynamic resolution flag is set and each tag carries its extent.
// - No HUD-less picture or UI alpha is tagged yet: the HUD is interpolated with the scene.
//
// Written for this port from NVIDIA's Streamline programming guides (ProgrammingGuide.md, ProgrammingGuideDLSS_G.md,
// ProgrammingGuideReflex.md); the Streamline headers (include/, MIT) are compiled against, Streamline's DLLs are loaded
// at run time from the executable's folder.
#include "vk_dlssg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern "C" {
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
}

// The loader's functions until Streamline is up (vk_dlssg_preinit)
extern "C" VkSlCalls vk_sl = {vkCreateInstance,        vkCreateDevice,        vkDeviceWaitIdle,
                              vkCreateSwapchainKHR,    vkDestroySwapchainKHR, vkGetSwapchainImagesKHR,
                              vkAcquireNextImageKHR,   vkQueuePresentKHR,     vkDestroySurfaceKHR,
                              nullptr};

static int g_wanted = -1;   // -1: not read yet; 0 as well once Streamline failed to start (the port's Reflex runs then)

extern "C" int vk_dlssg_wanted(void) {
    if (g_wanted < 0) g_wanted = !strcmp(cfg_value("TOTK_FRAME_GEN"), "dlssg");
    return g_wanted;
}

#ifdef _WIN32
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>

// ---------------------------------------------------------------- Streamline's API, resolved from sl.interposer.dll
// The headers declare these extern "C" without dllimport; the definitions here forward to the interposer's exports
// (the inline helpers of sl_dlss_g.h, sl_pcl.h and sl_reflex.h reach the plugins through slGetFeatureFunction).
static struct {
    void *lib;
    decltype(&slInit) init;
    decltype(&slShutdown) shutdown;
    decltype(&slIsFeatureSupported) supported;
    decltype(&slGetFeatureRequirements) requirements;
    decltype(&slGetFeatureFunction) function;
    decltype(&slGetNewFrameToken) token;
    decltype(&slSetConstants) constants;
    decltype(&slSetTagForFrame) tag;
} P;

sl::Result slInit(const sl::Preferences &pref, uint64_t v) { return P.init(pref, v); }
sl::Result slShutdown() { return P.shutdown(); }
sl::Result slIsFeatureSupported(sl::Feature f, const sl::AdapterInfo &a) { return P.supported(f, a); }
sl::Result slGetFeatureRequirements(sl::Feature f, sl::FeatureRequirements &r) { return P.requirements(f, r); }
sl::Result slGetFeatureFunction(sl::Feature f, const char *name, void *&fn) { return P.function(f, name, fn); }
sl::Result slGetNewFrameToken(sl::FrameToken *&t, const uint32_t *i) { return P.token(t, i); }
sl::Result slSetConstants(const sl::Constants &c, const sl::FrameToken &t, const sl::ViewportHandle &v) {
    return P.constants(c, t, v);
}
sl::Result slSetTagForFrame(const sl::FrameToken &t, const sl::ViewportHandle &v, const sl::ResourceTag *r, uint32_t n,
                            sl::CommandBuffer *cb) {
    return P.tag(t, v, r, n, cb);
}

// sl.interposer.dll beside the executable, and the functions above from it. 0: missing (DLSS-G off, logged).
static int interposer_load(void) {
    char path[PLAT_PATH_MAX];
    if (!plat_exe_path(path, sizeof path)) return 0;
    char *slash = strrchr(path, '\\');
    char *fwd = strrchr(path, '/');
    if (fwd > slash) slash = fwd;
    size_t at = slash ? (size_t)(slash - path) + 1 : 0;
    if (at + sizeof "sl.interposer.dll" > sizeof path) return 0;
    memcpy(path + at, "sl.interposer.dll", sizeof "sl.interposer.dll");
    P.lib = plat_lib_open(path);
    if (!P.lib) {
        char why[256];
        plat_lib_error(why, sizeof why);
        rt_log("dlssg: cannot load %s (%s): DLSS frame generation off (Streamline's sl.interposer.dll, sl.common.dll, "
               "sl.dlss_g.dll, sl.reflex.dll, sl.pcl.dll and nvngx_dlssg.dll go next to totk.exe)", path, why);
        return 0;
    }
#define SYM(f, name) P.f = (decltype(P.f))plat_lib_sym(P.lib, name)
    SYM(init, "slInit");
    SYM(shutdown, "slShutdown");
    SYM(supported, "slIsFeatureSupported");
    SYM(requirements, "slGetFeatureRequirements");
    SYM(function, "slGetFeatureFunction");
    SYM(token, "slGetNewFrameToken");
    SYM(constants, "slSetConstants");
    SYM(tag, "slSetTagForFrame");
#undef SYM
    if (!P.init || !P.shutdown || !P.supported || !P.requirements || !P.function || !P.token || !P.constants || !P.tag) {
        rt_log("dlssg: %s lacks part of Streamline 2's API: DLSS frame generation off", path);
        return 0;
    }
    return 1;
}

// Streamline's manual hooking (ProgrammingGuideManualHooking.md, Vulkan): the proxies of the calls it intercepts come
// from the interposer's vkGetInstanceProcAddr / vkGetDeviceProcAddr once the instance or the device they belong to
// exists; every other call stays on the loader.
static PFN_vkGetInstanceProcAddr g_gipa;
static PFN_vkGetDeviceProcAddr g_gdpa;
static int g_hooked;   // vk_sl.CreateInstance is Streamline's

static int interposer_vulkan(void) {
    g_gipa = (PFN_vkGetInstanceProcAddr)plat_lib_sym(P.lib, "vkGetInstanceProcAddr");
    g_gdpa = (PFN_vkGetDeviceProcAddr)plat_lib_sym(P.lib, "vkGetDeviceProcAddr");
    PFN_vkCreateInstance ci = g_gipa ? (PFN_vkCreateInstance)g_gipa(VK_NULL_HANDLE, "vkCreateInstance") : nullptr;
    if (!g_gdpa || !ci) return 0;
    vk_sl.CreateInstance = ci;   // adds the instance extensions DLSS-G needs
    g_hooked = 1;
    return 1;
}

extern "C" void vk_dlssg_instance_ready(VkInstance inst) {
    if (!g_hooked) return;
    // the interposer's vkCreateDevice finds the instance of a physical device in a map its vkEnumeratePhysicalDevices
    // fills (sl.interposer vulkan/wrapper.cpp): the port enumerates through the loader, so once through Streamline here
    auto enumerate = (PFN_vkEnumeratePhysicalDevices)g_gipa(inst, "vkEnumeratePhysicalDevices");
    uint32_t n = 0;
    if (enumerate && enumerate(inst, &n, nullptr) == VK_SUCCESS && n) {
        VkPhysicalDevice pd[16];
        if (n > 16) n = 16;
        enumerate(inst, &n, pd);
    }
#define VKI(f) if (auto p = (decltype(vk_sl.f))g_gipa(inst, "vk" #f)) vk_sl.f = p
    VKI(CreateDevice);   // adds the device extensions, features and queues DLSS-G needs, and tells Streamline the device
    VKI(CreateWin32SurfaceKHR);
    VKI(DestroySurfaceKHR);
#undef VKI
}

static void device_calls(VkDevice dev) {
#define VKD(f) if (auto p = (decltype(vk_sl.f))g_gdpa(dev, "vk" #f)) vk_sl.f = p
    VKD(CreateSwapchainKHR);
    VKD(DestroySwapchainKHR);
    VKD(GetSwapchainImagesKHR);
    VKD(AcquireNextImageKHR);
    VKD(QueuePresentKHR);
    VKD(DeviceWaitIdle);
#undef VKD
}

static struct {
    int up;              // slInit succeeded
    int supported;       // DLSS-G supported on the device
    int frames;          // numFramesToGenerate wanted (dlssg_frames - 1)
    int max_frames;      // DLSSGState::numFramesToGenerateMax, 0 until read
    volatile int menu;   // vk_dlssg_menu
    // present thread
    int mode_set;        // the mode last given to slDLSSGSetOptions (-1: never)
    int frames_set;
    uint32_t sc_w, sc_h;
    VkFormat sc_fmt;
    uint64_t presents, last_state_present;
    // replay thread
    volatile uint64_t last_tag_frame;   // the last frame tagged (the present thread turns generation off without tags)
    uint64_t tags, tag_fail, cuts;
    double prev_vp[16];  // last frame's view-projection, game convention (M * v), depth 0..1
    int have_prev;
    uint64_t logged_tags;
} S = {.mode_set = -1};

static const sl::ViewportHandle kViewport{0u};

static void sl_log(sl::LogType type, const char *msg) {
    if (type == sl::LogType::eInfo && !cfg_bool("TOTK_DLSSG_VERBOSE")) return;
    static int said;
    if (type != sl::LogType::eInfo && said++ > 200) return;   // a message per frame would fill the log
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) n--;
    rt_log("dlssg: sl %s: %.*s", type == sl::LogType::eError ? "error" : type == sl::LogType::eWarn ? "warn" : "info",
           (int)n, msg);
}

static const char *res_name(sl::Result r) {
    static char b[32];
    snprintf(b, sizeof b, "%d", (int)r);
    return b;
}

static int preinit(void);

extern "C" int vk_dlssg_preinit(void) {
    if (!vk_dlssg_wanted()) return 0;
    if (preinit()) return 1;
    g_wanted = 0;
    return 0;
}

static int preinit(void) {
    static wchar_t dir[PLAT_PATH_MAX];
    if (!plat_exe_dir_wide(dir, PLAT_PATH_MAX)) {
        rt_log("dlssg: cannot name the executable's folder: DLSS frame generation off");
        return 0;
    }
    if (!interposer_load()) return 0;
    static const wchar_t *paths[1];
    paths[0] = dir;
    static const sl::Feature features[] = {sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = cfg_bool("TOTK_DLSSG_VERBOSE") ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = dir;     // sl.log beside the executable
    pref.logMessageCallback = sl_log;
    // no over-the-air plugin downloads: the DLLs beside the executable are the ones that run
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseFrameBasedResourceTagging |
                 sl::PreferenceFlags::eUseManualHooking;   // vk_sl: the interposer only for the calls it intercepts
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = (uint32_t)(sizeof features / sizeof features[0]);
    pref.applicationId = 231313132;   // the id NVIDIA's samples use for builds without an NVIDIA-issued one (vk_dlaa.c)
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "totk-pc-recomp";
    pref.projectId = "6f3b2a4e-7d1c-4b8e-9a35-1c2d3e4f5a6b";
    pref.renderAPI = sl::RenderAPI::eVulkan;
    sl::Result r = slInit(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) {
        rt_log("dlssg: slInit failed (%s): DLSS frame generation off (sl.interposer.dll and the sl.*.dll plugins must "
               "be next to totk.exe)", res_name(r));
        return 0;
    }
    if (!interposer_vulkan()) {
        rt_log("dlssg: sl.interposer.dll lacks vkGetInstanceProcAddr or vkGetDeviceProcAddr: DLSS frame generation off");
        slShutdown();
        return 0;
    }
    S.up = 1;
    int x = cfg_int("TOTK_DLSSG_FRAMES");   // the multiplier: 2 (one generated frame per game frame) to 4
    if (x < 2) x = 2;
    if (x > 6) x = 6;
    S.frames = x - 1;
    rt_log("dlssg: Streamline up (SDK %llx), DLSS-G %dx requested", (unsigned long long)sl::kSDKVersion, x);
    return 1;
}

extern "C" void vk_dlssg_device_ready(VkPhysicalDevice phys, VkDevice dev) {
    if (!S.up) return;
    device_calls(dev);
    sl::AdapterInfo ai{};
    ai.vkPhysicalDevice = (void *)phys;
    sl::Result r = slIsFeatureSupported(sl::kFeatureDLSS_G, ai);
    if (r != sl::Result::eOk) {
        rt_log("dlssg: DLSS-G not supported on this GPU or system (%s; it needs an RTX 40 or newer, a current driver and "
               "hardware-accelerated GPU scheduling on): off", res_name(r));
        return;
    }
    S.supported = 1;
    sl::FeatureRequirements req{};
    if (slGetFeatureRequirements(sl::kFeatureDLSS_G, req) == sl::Result::eOk)
        rt_log("dlssg: requirements: flags %#x, %u extra graphics and %u extra compute queues, %u instance and %u device "
               "extensions", (unsigned)req.flags, req.vkNumGraphicsQueuesRequired, req.vkNumComputeQueuesRequired,
               req.vkNumInstanceExtensions, req.vkNumDeviceExtensions);
    sl::ReflexOptions ro{};
    ro.mode = sl::ReflexMode::eLowLatency;
    // dlssg_fps: the frame rate on screen, generated frames included; Reflex holds the game's frames to that over the
    // multiplier (157 at 2x: 78.5 rendered). 0: the port's own pacer (fps_limit) alone.
    int fps = cfg_int("TOTK_DLSSG_FPS");
    ro.frameLimitUs = fps > 0 ? (uint32_t)(1e6 * (S.frames + 1) / fps) : 0;
    if (fps > 0) rt_log("dlssg: %d fps on screen: the game's frames held to %.1f fps (%u us) by Reflex", fps,
                        (double)fps / (S.frames + 1), ro.frameLimitUs);
    PFun_slReflexSetOptions *set = nullptr;
    void *f = nullptr;
    if (slGetFeatureFunction(sl::kFeatureReflex, "slReflexSetOptions", f) == sl::Result::eOk && f) {
        set = (PFun_slReflexSetOptions *)f;
        r = set(ro);
        rt_log("dlssg: Streamline Reflex low latency %s", r == sl::Result::eOk ? "on" : "FAILED");
    } else {
        rt_log("dlssg: no slReflexSetOptions: DLSS-G will refuse to run without Reflex");
    }
    rt_log("dlssg: DLSS-G supported; it turns on at the first tagged frame");
}

extern "C" int vk_dlssg_available(void) { return S.up && S.supported; }
extern "C" int vk_dlssg_live(void) { return vk_dlssg_available() && __atomic_load_n(&S.last_tag_frame, __ATOMIC_RELAXED) != 0; }

static sl::FrameToken *token(uint64_t id) {
    sl::FrameToken *t = nullptr;
    uint32_t idx = (uint32_t)id;
    if (slGetNewFrameToken(t, &idx) != sl::Result::eOk) return nullptr;
    return t;
}

extern "C" void vk_dlssg_marker(int marker, uint64_t id) {
    if (!vk_dlssg_available() || !id) return;
    // the port's marker numbers are VkLatencyMarkerNV's: 0-5 match sl::PCLMarker; 6 (input sample) is PCL's 13
    sl::PCLMarker m = marker == 6 ? sl::PCLMarker::eControllerInputSample : (sl::PCLMarker)marker;
    if (marker > 6) return;
    sl::FrameToken *t = token(id);
    if (t) slPCLSetMarker(m, *t);
}

extern "C" void vk_dlssg_sleep(uint64_t id) {
    if (!vk_dlssg_available() || !id) return;
    static PFun_slReflexSleep *sleep_fn;
    if (!sleep_fn) {
        void *f = nullptr;
        if (slGetFeatureFunction(sl::kFeatureReflex, "slReflexSleep", f) != sl::Result::eOk || !f) return;
        sleep_fn = (PFun_slReflexSleep *)f;
    }
    sl::FrameToken *t = token(id);
    if (t) sleep_fn(*t);
}

extern "C" void vk_dlssg_menu(int open) { __atomic_store_n(&S.menu, open, __ATOMIC_RELAXED); }

static void api_error(const sl::APIError &e) {
    static int said;
    if (said++ < 8) rt_log("dlssg: Vulkan error %d in Streamline's present", (int)e.vkRes);
}

extern "C" void vk_dlssg_before_present(uint32_t sc_w, uint32_t sc_h, VkFormat sc_fmt) {
    if (!vk_dlssg_available()) return;
    S.presents++;
    // generation runs while the game's frames are tagged and no menu or fade is up; a present without a tagged
    // frame in the last few (a loading screen, the title before the world) turns it off
    uint64_t last = __atomic_load_n(&S.last_tag_frame, __ATOMIC_RELAXED);
    uint64_t now = vk_reflex_frame();
    int on = last && now - last < 4 && !__atomic_load_n(&S.menu, __ATOMIC_RELAXED);
    if (S.max_frames == 0 || S.presents - S.last_state_present > 600) {   // the state now and then: the max and the status
        S.last_state_present = S.presents;
        sl::DLSSGState st{};
        if (slDLSSGGetState(kViewport, st, nullptr) == sl::Result::eOk) {
            if (st.numFramesToGenerateMax) S.max_frames = (int)st.numFramesToGenerateMax;
            static unsigned said_status = ~0u;
            if ((unsigned)st.status != said_status) {
                said_status = (unsigned)st.status;
                rt_log("dlssg: state: status %#x%s%s%s%s, up to %u generated frames, %.0f MB, %u presented since the "
                       "last check", (unsigned)st.status,
                       (st.status & sl::DLSSGStatus::eFailResolutionTooLow) ? " (resolution too low)" : "",
                       (st.status & sl::DLSSGStatus::eFailReflexNotDetectedAtRuntime) ? " (Reflex not detected)" : "",
                       (st.status & sl::DLSSGStatus::eFailHDRFormatNotSupported) ? " (HDR format not supported)" : "",
                       (st.status & sl::DLSSGStatus::eFailCommonConstantsInvalid) ? " (constants invalid)" : "",
                       st.numFramesToGenerateMax, st.estimatedVRAMUsageInBytes / 1048576.0, st.numFramesActuallyPresented);
            }
        }
    }
    int frames = S.frames;
    if (S.max_frames && frames > S.max_frames) frames = S.max_frames;
    if (on == S.mode_set && frames == S.frames_set && sc_w == S.sc_w && sc_h == S.sc_h && sc_fmt == S.sc_fmt) return;
    sl::DLSSGOptions o{};
    o.mode = on ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    o.numFramesToGenerate = (uint32_t)frames;
    // the scene's depth and motion are smaller than the back buffer and move with the game's dynamic resolution;
    // keep the resources over menus (eOff) so coming back does not stutter
    o.flags = sl::DLSSGFlags::eDynamicResolutionEnabled | sl::DLSSGFlags::eRetainResourcesWhenOff;
    o.colorWidth = sc_w, o.colorHeight = sc_h;
    o.colorBufferFormat = (uint32_t)sc_fmt;
    o.mvecBufferFormat = VK_FORMAT_R16G16_SFLOAT;
    o.depthBufferFormat = VK_FORMAT_D32_SFLOAT;
    o.onErrorCallback = api_error;
    sl::Result r = slDLSSGSetOptions(kViewport, o);
    if (on != S.mode_set || frames != S.frames_set)
        rt_log("dlssg: frame generation %s (%dx, back buffer %ux%u format %d)%s", on ? "on" : "off", frames + 1, sc_w, sc_h,
               (int)sc_fmt, r == sl::Result::eOk ? "" : " - slDLSSGSetOptions FAILED");
    S.mode_set = on, S.frames_set = frames, S.sc_w = sc_w, S.sc_h = sc_h, S.sc_fmt = sc_fmt;
}

// ---------------------------------------------------------------- matrices (doubles: the world is kilometres wide)
static void mat_load(double m[16], const float *rows) {   // 4 rows of 4 floats, game convention (clip = M * v)
    for (int i = 0; i < 16; i++) m[i] = rows[i];
}

// NVN's -w..w clip depth to Vulkan's 0..w: z' = 0.5 z + 0.5 w, so device depth = z' / w as the depth image holds it
static void depth_01(double m[16]) {
    for (int j = 0; j < 4; j++) m[8 + j] = 0.5 * m[8 + j] + 0.5 * m[12 + j];
}

static void mat_mul(double r[16], const double a[16], const double b[16]) {
    double t[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
            t[i * 4 + j] = s;
        }
    memcpy(r, t, sizeof t);
}

static int mat_inv(double r[16], const double m[16]) {
    double a[4][8];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i);
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int i = c + 1; i < 4; i++)
            if (fabs(a[i][c]) > fabs(a[p][c])) p = i;
        if (fabs(a[p][c]) < 1e-30) return 0;
        if (p != c)
            for (int j = 0; j < 8; j++) {
                double t = a[c][j];
                a[c][j] = a[p][j], a[p][j] = t;
            }
        double d = a[c][c];
        for (int j = 0; j < 8; j++) a[c][j] /= d;
        for (int i = 0; i < 4; i++)
            if (i != c) {
                double f = a[i][c];
                for (int j = 0; j < 8; j++) a[i][j] -= f * a[c][j];
            }
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i * 4 + j] = a[i][j + 4];
    return 1;
}

// Streamline's matrices are row-major for row vectors (v * M): the transpose of the game's (M * v)
static sl::float4x4 to_sl(const double m[16]) {
    sl::float4x4 o;
    for (int i = 0; i < 4; i++)
        o.row[i] = sl::float4((float)m[0 * 4 + i], (float)m[1 * 4 + i], (float)m[2 * 4 + i], (float)m[3 * 4 + i]);
    return o;
}

static sl::Resource image_res(VkImage img, VkImageView view, VkFormat f, uint32_t w, uint32_t h, uint32_t usage) {
    sl::Resource r(sl::ResourceType::eTex2d, (void *)img, nullptr, (void *)view, (uint32_t)VK_IMAGE_LAYOUT_GENERAL);
    r.width = w, r.height = h, r.nativeFormat = (uint32_t)f, r.mipLevels = 1, r.arrayLayers = 1;
    r.flags = 0, r.usage = usage;
    return r;
}

extern "C" int vk_dlssg_tag(VkCommandBuffer cb, uint64_t id, const VkFgScene *s, VkImageView depth_view,
                            VkImageView mv_view, const float *rows, int minus_w, float jx, float jy) {
    if (!vk_dlssg_available() || !id || !rows) return 0;
    sl::FrameToken *t = token(id);
    if (!t) return S.tag_fail++, 0;
    double p[16], vp[16];
    mat_load(p, rows + 7 * 4);
    mat_load(vp, rows + 3 * 4);
    if (minus_w) depth_01(p), depth_01(vp);
    double ip[16], ivp[16];
    if (!mat_inv(ip, p) || !mat_inv(ivp, vp)) return S.tag_fail++, 0;
    sl::Constants c{};
    c.cameraViewToClip = to_sl(p);
    c.clipToCameraView = to_sl(ip);
    // row vectors: clip_prev = clip * clipToPrevClip, with clip = world * VP: clipToPrevClip = VP^-1 * VP_prev, which in
    // the game's convention (column vectors) is VP_prev * VP^-1, transposed
    double c2p[16], p2c[16];
    int reset = s->reset || !S.have_prev;
    if (reset) {
        memcpy(c2p, (const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, sizeof c2p);
        memcpy(p2c, c2p, sizeof p2c);
    } else {
        mat_mul(c2p, S.prev_vp, ivp);
        if (!mat_inv(p2c, c2p)) memcpy(p2c, (const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, sizeof p2c);
    }
    memcpy(S.prev_vp, vp, sizeof vp);
    S.have_prev = 1;
    S.cuts += reset;
    c.clipToPrevClip = to_sl(c2p);
    c.prevClipToClip = to_sl(p2c);
    c.clipToLensClip = to_sl((const double[16]){1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    c.jitterOffset = sl::float2(jx, jy);   // DLSS's jitter (render pixels), 0 without DLSS
    c.mvecScale = sl::float2(1.0f / (float)s->w, 1.0f / (float)s->h);   // scene pixels to [-1, 1]
    c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    c.cameraPos = sl::float3(s->pos[0], s->pos[1], s->pos[2]);
    c.cameraUp = sl::float3(s->up[0], s->up[1], s->up[2]);
    c.cameraRight = sl::float3(s->right[0], s->right[1], s->right[2]);
    c.cameraFwd = sl::float3(s->fwd[0], s->fwd[1], s->fwd[2]);
    c.cameraNear = s->near_m;
    c.cameraFar = s->infinite || s->far_m <= s->near_m ? 100000.0f : s->far_m;
    c.cameraFOV = s->fov_y;
    c.cameraAspectRatio = (float)s->w / (float)s->h;
    c.depthInverted = s->inverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eFalse;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = sl::Boolean::eFalse;
    if (slSetConstants(c, *t, kViewport) != sl::Result::eOk) return S.tag_fail++, 0;
    const uint32_t zu = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const uint32_t mu = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sl::Resource depth = image_res(s->depth, depth_view, VK_FORMAT_D32_SFLOAT, s->w, s->h, zu);
    sl::Resource mv = image_res(s->mv, mv_view, VK_FORMAT_R16G16_SFLOAT, s->w, s->h, mu);
    sl::Extent ext{0, 0, s->w, s->h};
    sl::ResourceTag tags[] = {sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &ext),
                              sl::ResourceTag(&mv, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &ext)};
    sl::Result r = slSetTagForFrame(*t, kViewport, tags, 2, (sl::CommandBuffer *)cb);
    if (r != sl::Result::eOk) {
        if (S.tag_fail++ < 4) rt_log("dlssg: slSetTagForFrame failed (%s)", res_name(r));
        return 0;
    }
    if (!S.tags++)
        rt_log("dlssg: first frame tagged: frame %llu, scene %ux%u, near %g m, far %g m, vertical FOV %.1f degrees, depth %s",
               (unsigned long long)id, s->w, s->h, c.cameraNear, c.cameraFar, s->fov_y * 57.29578f,
               s->inverted ? "inverted" : "standard");
    __atomic_store_n(&S.last_tag_frame, id, __ATOMIC_RELAXED);
    return 1;
}

extern "C" void vk_dlssg_frame(void) {
    if (!vk_dlssg_available()) return;
    if (S.tags >= S.logged_tags + 3000) {
        S.logged_tags = S.tags;
        rt_log("dlssg: %llu frames tagged (%llu without history), %llu tag failures", (unsigned long long)S.tags,
               (unsigned long long)S.cuts, (unsigned long long)S.tag_fail);
    }
}

extern "C" void vk_dlssg_shutdown(void) {
    if (!S.up) return;
    rt_log("dlssg: over the run %llu frames tagged (%llu without history), %llu tag failures", (unsigned long long)S.tags,
           (unsigned long long)S.cuts, (unsigned long long)S.tag_fail);
    slShutdown();
    S.up = S.supported = 0;
}

extern "C" __declspec(dllimport) void *__stdcall GetCurrentProcess(void);
extern "C" __declspec(dllimport) int __stdcall TerminateProcess(void *process, unsigned code);

extern "C" void vk_dlssg_exit(int code) {
    if (!S.up) return;
    rt_log("dlssg: exiting without unloading Streamline");
    fflush(stdout);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), (unsigned)code);
}

#else   // Streamline is Windows-only: frame_gen = dlssg does nothing elsewhere

extern "C" int vk_dlssg_preinit(void) {
    if (vk_dlssg_wanted()) rt_log("dlssg: NVIDIA DLSS frame generation runs on Windows only: off"), g_wanted = 0;
    return 0;
}
extern "C" void vk_dlssg_instance_ready(VkInstance inst) { (void)inst; }
extern "C" void vk_dlssg_device_ready(VkPhysicalDevice phys, VkDevice dev) { (void)phys, (void)dev; }
extern "C" int vk_dlssg_available(void) { return 0; }
extern "C" int vk_dlssg_live(void) { return 0; }
extern "C" void vk_dlssg_marker(int marker, uint64_t frame_id) { (void)marker, (void)frame_id; }
extern "C" void vk_dlssg_sleep(uint64_t frame_id) { (void)frame_id; }
extern "C" void vk_dlssg_before_present(uint32_t sc_w, uint32_t sc_h, VkFormat sc_fmt) {
    (void)sc_w, (void)sc_h, (void)sc_fmt;
}
extern "C" void vk_dlssg_menu(int open) { (void)open; }
extern "C" int vk_dlssg_tag(VkCommandBuffer cb, uint64_t frame_id, const VkFgScene *s, VkImageView depth_view,
                            VkImageView mv_view, const float *rows, int minus_w, float jitter_x, float jitter_y) {
    (void)cb, (void)frame_id, (void)s, (void)depth_view, (void)mv_view, (void)rows, (void)minus_w, (void)jitter_x,
        (void)jitter_y;
    return 0;
}
extern "C" void vk_dlssg_frame(void) {}
extern "C" void vk_dlssg_shutdown(void) {}
extern "C" void vk_dlssg_exit(int code) { (void)code; }

#endif
