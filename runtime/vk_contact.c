// Screen-space contact shadows (TOTK_CONTACT_SHADOWS, percent strength, 0 = off). TotK fills a full-resolution
// G-buffer whose targets include a B10G11R11 scene colour, an R32F linear depth (view distance / far) and a D32F depth
// (is_gbuffer), lights it in half resolution, and then composites the lighting into that scene colour in one pass
// whose only target is the scene colour, with a D16 depth that sorts pixels into material classes (is_composite).
// When the pass after the composite begins, or a dispatch or copy comes first, runtime/shaders/contact_shadow.comp
// marches each pixel of a surface facing the sun (normal from the linear depth) a short way toward the sun through the
// linear depth and darkens the scene colour where the ray passes behind nearby geometry: the small shadows at feet,
// under stones and in grass that the shadow maps are too coarse for. Surfaces turned away from the sun are left alone:
// they get no direct light to take away, and the colour the composite wrote already holds their ambient light and fog.
// Replacement AO writes the shadow pre-pass before lighting samples it. The game's SSAO shader marks the pixels
// it would shade. Contact shadows still read the separate lighting target after the composite.
//
// vk_contact_plan decides that in replay order and vk_contact_exec records it: a chunked replay's scan
// plans the march (vk_exec.c scan_contact) and the chunk that holds its op records it.
//
// Inputs from the game, read where the march is planned from the fragment stage's uniform block c4 bound in the
// composite pass (guest memory, so it may be one frame newer than the replay): the projection scales c4[7].x and
// c4[8].y, the far plane c4[14].y, and the first sun cascade's depth row c4[44].xyz, whose negated direction points from
// a view-space position toward
// the sun (the G-buffer shaders compare dot(c4[44].xyz, pos) + c4[44].w with the cascade map). The scene colour images
// get STORAGE usage when contact shadows are on or a Vulkan AO mode is chosen at start (vk_texture.c create_tex): storage
// usage can turn colour compression off for those targets on some GPUs, so players who keep game SSAO do not pay it.
//
// The compute pipelines are built on a background thread the first time a frame needs one, through the shared pipeline
// cache (vk_pipeline_compute_cached), not at device creation. Until it is ready the frame keeps game SSAO.
//
// Only sunlit pixels are darkened. The composite reads a half-resolution lighting pass (eight targets at half the scene
// size, the first RGBA8) whose first target's alpha is the sun's visibility: 1 in the sun, 0 in the shadow maps'
// shadow and everywhere underground (found by comparing frame dumps of a sunny path and a cave). The march's darkening
// is scaled by it, so a contact shadow takes away direct sunlight and leaves the ambient light and textures alone;
// darkening the whole colour turned caves flat, where nearly every ray toward the sun meets the rock overhead. A frame
// without that pass gets no contact shadows (vk_contact_exec). TOTK_CONTACT_DEBUG=2 shows the visibility in grey.
//
// Some caves get a sun visibility of 1 all the same (the Rauru Settlement Ruins well: every wall took contact shadows).
// Each frame, before the G-buffer, the game renders one face of a cube around the camera into a 64x64 depth and reduces
// it into one layer of a 16x16 R16F cube (is_enclosure): per texel clamp((distance - 5 m) / 5 m), 0 where geometry is
// within 5 m. The march samples the upward face (layer 2) and leaves pixels alone while rock covers most of it.
// TOTK_CONTACT_DEBUG=3 shows that cover in red (magenta: no cube in the frame).
#include "vk.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "contact_shadow_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"

static const char *const ao_names[] = {"SSAO", "HBAO+", "XeGTAO", "RTAO"};
static const char *const ao_qualities[] = {"low", "medium", "high", "ultra"};
#define AO_PIPE_VARIANTS 6
#define CONTACT_PIPE 5

static struct {
    int read, tried, ok, strength, debug, logged, logged_up;
    int replacement_supported;
    int storage;                       // fixed at the first read: the scene colour images get storage usage
    int settings_valid;
    unsigned settings_version;
    VkAoSettings settings;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe[AO_PIPE_VARIANTS];      // contact or HBAO+, then four XeGTAO presets; read once its ready bit is set
    unsigned pipeline_ready, pipeline_failed, ready_gen;   // atomic: the builder sets them
    unsigned settings_gen;                                  // ready_gen when settings was taken
    PlatMutex build_lock;              // requested, taken, running, worker
    unsigned requested, taken;         // variants asked for, and those the builder has started
    int running;
    PlatThread *worker;
    VkSampler sampler;
    VkExecTarget scene, depth;         // the last G-buffer's scene colour and linear depth
    VkExecTarget sun;                  // this frame's half-resolution lighting target (is_lighting); no img: none seen
    int native_pending;                // the game's SSAO pass armed a native AO job: it runs before the target is read
    VkExecJob ao_job;                  // saved at the SSAO draw, emitted when its target is no longer bound
    uint64_t scene_frame, ao_frame;     // only use this frame's G-buffer, once per frame
    uint64_t sun_frame;                // gfx_counters.frames when sun was taken: it serves that frame only
    int sun_missing;                   // the last march had no sun visibility
    unsigned sun_frames, sun_lines;    // marches since the visibility was last found or lost; log lines written
    VkTextureRef encl;                 // the last enclosure cube, without retaining its pin across frames
    uint64_t encl_frame;
    int pending;                       // the composite into scene ran; the march waits for the next pass
    uint64_t c4;
} C;

static int stock_ao_patched;

static int ao_mode(void) {
    const char *mode = cfg_value("TOTK_AO_MODE");
    if (!strcmp(mode, "rtao")) return AO_RTAO;
    if (!strcmp(mode, "xegtao")) return AO_XEGTAO;
    if (!strcmp(mode, "hbao_plus")) return AO_HBAO_PLUS;
    return AO_SSAO;
}

static int ao_replacement_supported(void) {
    VkCtx *ctx = vk_ctx();
    if (!ctx) return 0;
    VkPhysicalDeviceFeatures features;
    VkFormatProperties packed;
    vkGetPhysicalDeviceFeatures(ctx->phys, &features);
    vkGetPhysicalDeviceFormatProperties(ctx->phys, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &packed);
    return features.shaderStorageImageExtendedFormats && (packed.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);
}

static float ao_strength(void) {
    return (float)fmin(300.0, fmax(0.0, cfg_double("TOTK_AO_STRENGTH"))) * 0.01f;
}

static float ao_radius(void) {
    return (float)fmin(300.0, fmax(25.0, cfg_double("TOTK_AO_RADIUS"))) * 0.01f;
}

// The game's shadow pre-pass runs eight SSAO taps, then computes 1 - clamp(sum * 0.25, 0, 1).
// Match that instruction chain and the eight tap biases before redirecting the AO multiplier and the radius loads
// (fp_c1[34].y through fp_c1[36].x) to support_buffer.viewport_size.zw. The other outputs stay with the game shader.
int vk_ao_patch_shader(uint32_t **spirv, uint64_t *words) {
    enum { OP_NAME = 5, OP_EXT_INST = 12, OP_ENTRY_POINT = 15, OP_TYPE_INT = 21, OP_TYPE_FLOAT = 22,
           OP_TYPE_VECTOR = 23, OP_TYPE_STRUCT = 30, OP_TYPE_POINTER = 32, OP_CONSTANT = 43,
           OP_FUNCTION = 54, OP_VARIABLE = 59, OP_LOAD = 61, OP_ACCESS_CHAIN = 65, OP_MEMBER_DECORATE = 72,
           OP_FNEGATE = 127, OP_FADD = 129, OP_FMUL = 133, OP_LABEL = 248, SPV_UNIFORM = 2,
           SPV_OFFSET = 35, SPV_FRAGMENT = 4, GLSL_FCLAMP = 43 };

    const uint32_t *w = *spirv;
    uint64_t count = *words, function = 0, inject = 0, scale = 0, taps[16];
    uint32_t fp_c1 = 0, float_type = 0, int_type = 0, bias = 0, quarter = 0, zero = 0, one = 0;
    uint32_t support = 0, support_ptr = 0, scalar_ptr = 0, entry = 0, current = 0;
    uint32_t idx[37] = {0};
    unsigned n_bias = 0, n_taps = 0;
    for (uint64_t i = 5; i < count;) {
        uint32_t op = w[i] & 0xffff, size = w[i] >> 16;
        if (!size || i + size > count) return 0;
        if (op == OP_NAME && size == 4 && !memcmp(w + i + 2, "fp_c1", sizeof "fp_c1")) fp_c1 = w[i + 1];
        if (op == OP_NAME && size == 6 && !memcmp(w + i + 2, "support_buffer", sizeof "support_buffer")) support = w[i + 1];
        if (op == OP_ENTRY_POINT && size >= 4 && w[i + 1] == SPV_FRAGMENT) entry = w[i + 2];
        if (op == OP_TYPE_FLOAT && size == 3 && w[i + 2] == 32) float_type = w[i + 1];
        if (op == OP_TYPE_INT && size == 4 && w[i + 2] == 32 && w[i + 3] == 1) int_type = w[i + 1];
        if (op == OP_CONSTANT && size == 4) {
            if (w[i + 1] == float_type) {
                if (w[i + 3] == 0xbcf5c28fu) bias = w[i + 2];   // -0.03
                if (w[i + 3] == 0x3e800000u) quarter = w[i + 2];
                if (w[i + 3] == 0) zero = w[i + 2];
                if (w[i + 3] == 0x3f800000u) one = w[i + 2];
            } else if (w[i + 1] == int_type && w[i + 3] < 37) {
                idx[w[i + 3]] = w[i + 2];
            }
        }
        if (op == OP_FUNCTION && !function) {
            if (!fp_c1 || !bias || !quarter || !zero || !one || !entry || !support_ptr || !idx[2] || !idx[3]) return 0;
            function = i;
        }
        if (op == OP_VARIABLE && size >= 4 && w[i + 2] == support && w[i + 3] == SPV_UNIFORM) support_ptr = w[i + 1];
        if (op == OP_FUNCTION && size == 5) current = w[i + 2];
        if (current != entry) {
            i += size;
            continue;
        }
        if (!inject && op == OP_LABEL && size == 2) {
            inject = i + size;
            while (inject < count && (w[inject] & 0xffff) == OP_VARIABLE && (w[inject] >> 16) >= 4)
                inject += w[inject] >> 16;
        }
        if (op == OP_FADD && size == 5 && w[i + 4] == bias) n_bias++;
        if (op == OP_FMUL && size == 5 && w[i + 4] == quarter && n_bias == 8 && i + 22 <= count &&
            w[i + 5] == (8u << 16 | OP_EXT_INST) && w[i + 9] == GLSL_FCLAMP && w[i + 10] == w[i + 2] &&
            w[i + 11] == zero && w[i + 12] == one && w[i + 13] == (4u << 16 | OP_FNEGATE) && w[i + 16] == w[i + 7] &&
            w[i + 17] == (5u << 16 | OP_FADD) && w[i + 20] == w[i + 15] && w[i + 21] == one) {
            if (scale) return 0;
            scale = i + 4;
        }
        if (!scale && op == OP_ACCESS_CHAIN && size == 7 && w[i + 3] == fp_c1 &&
            w[i + 4] == idx[0] && ((w[i + 5] == idx[34] && w[i + 6] != idx[0]) || w[i + 5] == idx[35] ||
                                  (w[i + 5] == idx[36] && w[i + 6] == idx[0]))) {
            if (n_taps == 16 || i + 11 > count || w[i + 7] != (4u << 16 | OP_LOAD) ||
                w[i + 8] != float_type || w[i + 10] != w[i + 2]) return 0;
            scalar_ptr = w[i + 1];
            taps[n_taps++] = i + 7;
        }
        i += size;
    }
    if (!function || !inject || !scale || (n_taps != 8 && n_taps != 16) || inject >= taps[0]) return 0;
    uint32_t support_type = 0, float4_type = 0, viewport_type = 0;
    for (uint64_t i = 5; i < function; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, size = w[i] >> 16;
        if (op == OP_TYPE_POINTER && size == 4 && w[i + 1] == support_ptr && w[i + 2] == SPV_UNIFORM)
            support_type = w[i + 3];
        if (op == OP_TYPE_VECTOR && size == 4 && w[i + 2] == float_type && w[i + 3] == 4) float4_type = w[i + 1];
    }
    int viewport_offset_ok = 0;
    for (uint64_t i = 5; i < function; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, size = w[i] >> 16;
        if (op == OP_TYPE_STRUCT && size >= 6 && w[i + 1] == support_type) viewport_type = w[i + 5];
        if (op == OP_MEMBER_DECORATE && size == 5 && w[i + 1] == support_type && w[i + 2] == 3 &&
            w[i + 3] == SPV_OFFSET && w[i + 4] == 160) viewport_offset_ok = 1;
    }
    if (!float4_type || viewport_type != float4_type || !viewport_offset_ok) return 0;

    uint32_t next_id = w[3], strength_ptr = next_id++, strength_id = next_id++, radius_ptr = next_id++, radius_id = next_id++;
    uint32_t adjustment = next_id++, base = next_id++;
    uint32_t loads[] = {6u << 16 | OP_ACCESS_CHAIN, scalar_ptr, strength_ptr, support, idx[3], idx[2],
                        4u << 16 | OP_LOAD, float_type, strength_id, strength_ptr,
                        6u << 16 | OP_ACCESS_CHAIN, scalar_ptr, radius_ptr, support, idx[3], idx[3],
                        4u << 16 | OP_LOAD, float_type, radius_id, radius_ptr,
                        7u << 16 | OP_EXT_INST, float_type, adjustment, w[scale + 4], 37, strength_id, zero, // GLSL FMin
                        5u << 16 | OP_FADD, float_type, base, one, adjustment};
    uint32_t *out = malloc((count + sizeof loads / sizeof *loads + n_taps * 5) * sizeof *out);
    if (!out) return 0;
    memcpy(out, w, inject * sizeof *out);
    memcpy(out + inject, loads, sizeof loads);
    uint64_t dst = inject + sizeof loads / sizeof *loads;
    for (uint64_t i = inject, tap = 0; i < count;) {
        if (tap < n_taps && i == taps[tap]) {
            uint32_t load_id = next_id++;
            uint32_t ops[] = {w[i], float_type, load_id, w[i + 3],
                              5u << 16 | OP_FMUL, float_type, w[i + 2], load_id, radius_id};
            memcpy(out + dst, ops, sizeof ops);
            dst += 9;
            i += 4;
            tap++;
        } else {
            out[dst++] = i == scale ? strength_id : i == scale + 17 ? base : w[i];
            i++;
        }
    }
    out[3] = next_id;
    free(*spirv);
    *spirv = out;
    *words = dst;
    if (!__atomic_exchange_n(&stock_ao_patched, 1, __ATOMIC_RELAXED)) rt_log("vk: game SSAO shader supports live controls");
    return 1;
}

int vk_contact_enabled(void) {
    if (!C.read) {   // once: the scan asks at every draw
        int s = cfg_int("TOTK_CONTACT_SHADOWS");
        C.strength = s < 0 ? 0 : s > 100 ? 100 : s;
        C.replacement_supported = ao_replacement_supported();
        // Only when a pass will write the scene colour: switching from game SSAO to a Vulkan mode (RTAO included) in
        // play needs a restart to give the images storage usage (vk_ao_needs_restart); between Vulkan modes and back to
        // SSAO stays live.
        C.storage = C.strength || (C.replacement_supported && ao_mode() != AO_SSAO);
        C.read = vk_ctx() != NULL;
    }
    return C.storage;
}

int vk_ao_needs_restart(void) {
    vk_contact_enabled();
    return C.read && C.replacement_supported && !C.storage && ao_mode() != AO_SSAO;
}

static void request_pipeline(unsigned variant);

VkAoSettings vk_ao_snapshot(void) {
    unsigned version = cfg_version();
    if (C.settings_valid && C.settings_version == version &&
        C.settings_gen == __atomic_load_n(&C.ready_gen, __ATOMIC_ACQUIRE))
        return C.settings;
    vk_contact_enabled();
    VkAoSettings ao = {.mode = ao_mode(), .quality = 2, .strength = ao_strength(), .radius = ao_radius()};
    if (ao.mode == AO_RTAO && !vk_ctx()->rtao_scene) {
        static int warned;
        if (!warned) rt_log("vk: RTAO is unavailable or disabled; using XeGTAO");
        warned = 1;
        ao.mode = AO_XEGTAO;
    }
    if (ao.mode == AO_XEGTAO || ao.mode == AO_RTAO) {
        const char *quality = cfg_value("TOTK_AO_QUALITY");
        for (uint32_t i = 0; i < sizeof ao_qualities / sizeof ao_qualities[0]; i++) {
            if (!strcmp(quality, ao_qualities[i])) {
                ao.quality = i;
                break;
            }
        }
    }
    unsigned variant = ao.mode == AO_XEGTAO || ao.mode == AO_RTAO ? 1 + ao.quality : 0, bit = 1u << variant;
    unsigned gen = __atomic_load_n(&C.ready_gen, __ATOMIC_ACQUIRE);
    if (C.strength) request_pipeline(CONTACT_PIPE);   // contact shadows
    if (ao.mode != AO_SSAO) {
        static int warned, restart_logged;
        int fallback = 1;
        if (!C.replacement_supported || (C.tried && !C.ok) ||
            (__atomic_load_n(&C.pipeline_failed, __ATOMIC_ACQUIRE) & bit)) {
            if (!warned) rt_log("vk: %s is unavailable on this device; using game SSAO", ao_names[ao.mode]);
            warned = 1;
        } else if (!C.storage) {
            if (!restart_logged) rt_log("vk: %s takes effect after a restart; using game SSAO", ao_names[ao.mode]);
            restart_logged = 1;
        } else if (!(__atomic_load_n(&C.pipeline_ready, __ATOMIC_ACQUIRE) & bit)) {
            request_pipeline(variant);   // game SSAO until the builder publishes it (ready_gen ends this snapshot)
        } else {
            fallback = 0;
        }
        if (fallback) {
            ao.mode = AO_SSAO;
            ao.radius = 1.0f;
            if (ao.strength > 0.0f) ao.strength = 1.0f;
        }
    }
    C.settings_gen = gen;
    if (!C.settings_valid || ao.mode != C.settings.mode || ao.quality != C.settings.quality ||
        ao.strength != C.settings.strength || ao.radius != C.settings.radius) {
        rt_log("vk: AO %s, strength %.0f%%, radius %.0f%%%s%s", ao_names[ao.mode], ao.strength * 100.0f,
               ao.radius * 100.0f, ao.mode == AO_XEGTAO ? ", quality " : "",
               ao.mode == AO_XEGTAO ? ao_qualities[ao.quality] : "");
    }
    C.settings = ao;
    C.settings_version = version;
    C.settings_valid = 1;
    return ao;
}

static int init(VkCtx *c) {
    C.tried = 1;
    if (!vk_contact_enabled()) return 0;
    const char *e = cfg_get("TOTK_CONTACT_DEBUG");   // 1: the contact shadow factor in grey, 2: the sun visibility
    C.debug = C.strength && e ? atoi(e) : 0;
    C.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[4] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 4, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &C.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!C.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &C.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &C.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &C.sampler) != VK_SUCCESS) {
        rt_log("vk: contact shadows and AO unavailable: compute setup failed");
        return 0;
    }
    return C.ok = 1;
}

// On the builder thread: one variant, published through pipeline_ready (and ready_gen, which ends vk_ao_snapshot's
// cached settings so the next frame switches over).
static void build_pipeline(VkCtx *c, unsigned variant) {
    int xegtao = variant > 0 && variant < CONTACT_PIPE;
    uint32_t preset = xegtao ? variant - 1 : 0;
    unsigned bit = 1u << variant;
    uint64_t start = plat_now_ns();
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = xegtao ? sizeof contact_shadow_xegtao_spv : variant == CONTACT_PIPE ? sizeof contact_shadow_spv : sizeof contact_shadow_hbao_spv,
        .pCode = xegtao ? contact_shadow_xegtao_spv : variant == CONTACT_PIPE ? contact_shadow_spv : contact_shadow_hbao_spv};
    VkSpecializationMapEntry quality = {.constantID = 0, .offset = 0, .size = sizeof preset};
    VkSpecializationInfo spec = {.mapEntryCount = 1, .pMapEntries = &quality,
                                 .dataSize = sizeof preset, .pData = &preset};
    VkShaderModule m = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .pName = "main",
                                                .pSpecializationInfo = xegtao ? &spec : NULL},
                                      .layout = C.layout};
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) == VK_SUCCESS) {
        ci.stage.module = m;
        pipe = vk_pipeline_compute_cached(c->device, &ci);
        vkDestroyShaderModule(c->device, m, NULL);
    }
    const char *format = variant == CONTACT_PIPE ? "R11G11B10F" : "RGBA8 native AO";
    if (!pipe) {
        __atomic_or_fetch(&C.pipeline_failed, bit, __ATOMIC_RELEASE);
        rt_log("vk: contact shadows and AO: the %s pipeline could not be created", format);
    } else {
        C.pipe[variant] = pipe;
        __atomic_or_fetch(&C.pipeline_ready, bit, __ATOMIC_RELEASE);
        double ms = (plat_now_ns() - start) / 1e6;
        if (variant == CONTACT_PIPE && C.strength)
            rt_log("vk: contact shadows %s, strength %d%%%s (pipeline %.1f ms)", format, C.strength,
                   C.debug == 3 ? " (debug view: overhead cover)" : C.debug == 2 ? " (debug view: sun visibility)" : C.debug ? " (debug view)" : "", ms);
        if (variant != CONTACT_PIPE && C.replacement_supported && C.storage)
            rt_log("vk: %s %s pipeline ready in %.1f ms%s%s", ao_names[xegtao ? AO_XEGTAO : AO_HBAO_PLUS], format, ms,
                   xegtao ? ", quality " : "", xegtao ? ao_qualities[preset] : "");
    }
    __atomic_add_fetch(&C.ready_gen, 1, __ATOMIC_RELEASE);
}

static void builder(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);   // the game's threads win; a build takes tens of milliseconds
    VkCtx *c = vk_ctx();
    for (;;) {
        plat_mutex_lock(&C.build_lock);
        unsigned left = C.requested & ~C.taken;
        if (!left || !c) {
            C.running = 0;
            plat_mutex_unlock(&C.build_lock);
            return;
        }
        unsigned variant = (unsigned)__builtin_ctz(left);
        C.taken |= 1u << variant;
        plat_mutex_unlock(&C.build_lock);
        build_pipeline(c, variant);
    }
}

// Queues a build of variant on the builder thread, once. From the recording thread (vk_ao_snapshot, vk_contact_exec).
static void request_pipeline(unsigned variant) {
    unsigned bit = 1u << variant;
    if (!C.ok || ((__atomic_load_n(&C.pipeline_ready, __ATOMIC_ACQUIRE) |
                   __atomic_load_n(&C.pipeline_failed, __ATOMIC_ACQUIRE)) & bit))
        return;
    plat_mutex_lock(&C.build_lock);
    if (!(C.requested & bit)) {
        C.requested |= bit;
        if (!C.running) {
            if (C.worker) plat_thread_join(C.worker);   // it emptied the queue and returned
            C.worker = plat_thread_new(builder, NULL, "ao-build");
            C.running = C.worker != NULL;
            if (!C.worker) {
                __atomic_or_fetch(&C.pipeline_failed, bit, __ATOMIC_RELEASE);
                __atomic_add_fetch(&C.ready_gen, 1, __ATOMIC_RELEASE);
                rt_log("vk: contact shadows and AO: the pipeline builder thread could not start");
            }
        }
    }
    plat_mutex_unlock(&C.build_lock);
}

// The pipeline of variant, or VK_NULL_HANDLE while it builds (it is queued) or after it failed.
static VkPipeline contact_pipeline(unsigned variant) {
    if (__atomic_load_n(&C.pipeline_ready, __ATOMIC_ACQUIRE) & (1u << variant)) return C.pipe[variant];
    request_pipeline(variant);
    return VK_NULL_HANDLE;
}

// At device creation: only the layouts and the sampler (no pipelines), and only when a pass can run at all.
void vk_contact_prepare(void) {
    VkCtx *c = vk_ctx();
    if (!c || C.tried || !vk_contact_enabled()) return;
    init(c);
}

// A G-buffer pass: a B10G11R11 scene colour, an R32F linear depth and a D32F depth, all one size, at least 640 wide.
int vk_contact_is_gbuffer(const VkExec *ex, const VkExecTarget **scene, const VkExecTarget **depth) {
    *scene = *depth = NULL;
    if (ex->pass_noatt || ex->pass_w < 640 || ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level) return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || t->level || t->width != ex->pass_w || t->height != ex->pass_h) continue;
        if (t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && !*scene) *scene = t;
        if (t->format == VK_FORMAT_R32_SFLOAT && !*depth) *depth = t;
    }
    return *scene && *depth && (*scene)->img && ((*scene)->img->usage & VK_IMAGE_USAGE_STORAGE_BIT);
}

static void mem_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

// The half-resolution lighting pass after the G-buffer: eight targets at half the scene's size, the first RGBA8.
static int is_lighting(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    return C.scene.image && ex->pass_ncolor == 8 && t->image && t->img && !t->level &&
           t->format == VK_FORMAT_R8G8B8A8_UNORM && ex->pass_w * 2 == C.scene.width && ex->pass_h * 2 == C.scene.height;
}

// The game's enclosure cube: one 16x16 R16F target, a layer of a six-layer image, the pass's only target.
static int is_enclosure(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    return ex->pass_ncolor == 1 && t->image && t->img && !t->level && t->format == VK_FORMAT_R16_SFLOAT &&
           t->width == 16 && t->height == 16 && t->img->layers == 6 && t->base_layer < 6;
}

// Why a draw's target cannot take the native AO pass: 0 it can, else the first condition that fails (ao_target_names).
enum { AOT_NATIVE, AOT_SSAO, AOT_OFF, AOT_DEBUG, AOT_FORMAT, AOT_STORAGE, AOT_UNPLANNED, AOT_N };
static const char *const ao_target_names[AOT_N] = {
    "native", "game SSAO selected or a Vulkan mode not ready", "strength 0", "RTAO debug view or RTGI scene composite",
    "colour target 0 is not RGBA8 UNORM level 0", "colour target 0 has no storage usage (restart after choosing the mode)",
    "no matching AO job, keeping game SSAO"};

static int ao_target_check(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    if (ex->ao.mode == AO_SSAO) return AOT_SSAO;
    if (!(ex->ao.strength > 0)) return AOT_OFF;
    if (ex->ao.mode == AO_RTAO && (vk_rtao_debug() || vk_rtgi_active())) return AOT_DEBUG;
    if (t->format != VK_FORMAT_R8G8B8A8_UNORM || !t->img || t->level) return AOT_FORMAT;
    if (!(t->img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return AOT_STORAGE;
    return AOT_NATIVE;
}

// Each draw of the game's SSAO shader (gfx_shader_is_game_ssao), from the replay: the log names the outcome whenever it
// changes, and counts them every 3600 such draws. A Vulkan AO mode that looks like the game's SSAO shows here as draws
// that kept the game's own AO, with the reason.
static struct { int last; unsigned lines, n[AOT_N], total; } AOD = {.last = -1};

void vk_ao_note_draw(VkExec *ex) {
    int r = ao_target_check(ex);
    if (r == AOT_NATIVE) {
        ex->ao_native = ex->chunked ? ex->ao_pos == ex->pos : vk_ao_plan_draw(ex);
        if (!ex->ao_native) r = AOT_UNPLANNED;
    }
    __atomic_add_fetch(&AOD.n[r], 1, __ATOMIC_RELAXED);
    int prev = __atomic_exchange_n(&AOD.last, r, __ATOMIC_RELAXED);
    if (prev != r && __atomic_add_fetch(&AOD.lines, 1, __ATOMIC_RELAXED) <= 64) {
        const VkExecTarget *t = &ex->color[0];
        rt_log("vk: game SSAO draw: %s (AO mode %s, %d colour targets, target 0 format %d %ux%u)", ao_target_names[r],
               ao_names[ex->ao.mode], ex->pass_ncolor, (int)t->format, ex->pass_w, ex->pass_h);
    }
    if (__atomic_add_fetch(&AOD.total, 1, __ATOMIC_RELAXED) % 3600 == 0) {
        unsigned n[AOT_N];
        for (int k = 0; k < AOT_N; k++) n[k] = __atomic_load_n(&AOD.n[k], __ATOMIC_RELAXED);
        rt_log("vk: game SSAO draws so far: %u native, %u game SSAO or not ready, %u off, %u debug or GI, %u other or unplanned",
               n[AOT_NATIVE], n[AOT_SSAO], n[AOT_OFF], n[AOT_DEBUG], n[AOT_FORMAT] + n[AOT_STORAGE] + n[AOT_UNPLANNED]);
    }
}

// The lighting composite: the remembered scene colour as the only target, with a D16 depth of its size.
static int is_composite(const VkExec *ex) {
    return C.scene.image && ex->pass_ncolor >= 1 && ex->color[0].image == C.scene.image && !ex->color[0].level &&
           ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_w == C.scene.width && ex->pass_h == C.scene.height;
}

// The frames presented so far. The replay and the plan run in the order of the game's submissions and presents (the
// replay thread handles a present after the submissions queued before it), so the value names the frame being replayed.
static uint64_t frame_now(void) {
    return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
}

static int contact_job(const VkExec *ex, int native, VkExecJob *j);

// Called in submission order, either by the scan or by the sequential draw. Match the shader, since the game
// reuses attachments and the eight-target lighting pass comes too late to replace the shadow pre-pass.
int vk_ao_plan_draw(const VkExec *ex) {
    uint64_t frame = frame_now();
    if (ao_target_check(ex) != AOT_NATIVE || !C.c4 || !C.scene.img || C.scene_frame != frame ||
        C.ao_frame == frame || C.native_pending) return 0;
    const VkExecTarget *t = &ex->color[0];
    if (!((t->width * 4 == C.scene.width && t->height * 4 == C.scene.height) ||
          (t->width * 2 == C.scene.width && t->height * 2 == C.scene.height))) return 0;
    if (!contact_job(ex, 1, &C.ao_job)) return 0;
    C.ao_frame = frame;
    C.native_pending = 1;
    return 1;
}

int vk_contact_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (!C.strength && (ex->ao.mode == AO_SSAO || ex->ao.strength == 0.0f)) {
        C.pending = C.native_pending = 0;
        return 0;
    }
    // Keep the job pending across draws using the same attachment, then run it before the first consumer.
    int emit = 0;
    if (C.native_pending && (!pass || ex->color[0].image != C.ao_job.sun.image || C.ao_frame != frame_now())) {
        C.native_pending = 0;
        if (C.ao_frame == frame_now()) *j = C.ao_job, emit = 1;
    }
    if (pass) {
        const VkExecTarget *scene, *depth;
        // The camera block: c4 of the fragment stage, 0x940 bytes. The composite binds it only after its pass begins, so
        // the newest one seen at any pass start serves.
        const p_bind_buf *b = &ex->ubo[1][1];
        if (b->addr && b->size == 0x940) C.c4 = b->addr;
        if (vk_contact_is_gbuffer(ex, &scene, &depth)) {
            C.pending = 0;
            // A later G-buffer pass into the same scene colour and depth continues this frame's scene after its
            // lighting pass (the cooking scene draws one): keep the sun visibility, or the frame's march finds none.
            // The march takes it (below), so the next frame's first G-buffer pass starts without one. A frame whose
            // march did not run leaves it behind: the frame stamp drops it, because its texture record and pin may be
            // freed once the submissions of that frame are done (vk_texture.c destroy_tex, nvn_pins_sweep).
            int same = C.sun.img && C.sun_frame == frame_now() && C.scene.image == scene->image &&
                       C.depth.image == depth->image;
            C.scene = *scene, C.depth = *depth, C.scene_frame = frame_now();
            if (!same) C.sun = (VkExecTarget){0};
            return emit;
        }
        if (is_enclosure(ex)) {
            C.encl = vk_texture_ref(ex->color[0].img);
            C.encl_frame = frame_now();
            return emit;
        }
        if (is_lighting(ex)) {
            C.sun = ex->color[0], C.sun_frame = frame_now();
            return emit;
        }
        if (is_composite(ex)) {
            C.pending = C.c4 && (C.strength || (ex->ao.mode == AO_RTAO && (vk_rtao_debug() || vk_rtgi_active())));
            return emit;
        }
    }
    if (emit || !C.pending) return emit;
    C.pending = 0;
    return contact_job(ex, 0, j);
}

static int contact_job(const VkExec *ex, int native, VkExecJob *j) {
    // This frame's target, or none: one from an earlier frame may be freed already. The native AO job writes the game's
    // SSAO target; the contact shadows' march after the composite reads the lighting target's sun visibility.
    VkExecTarget sun = native ? ex->color[0]
                              : C.sun_frame == frame_now() ? C.sun : (VkExecTarget){0};
    if (!native) C.sun = (VkExecTarget){0};
    else if (!sun.img) return 0;   // native: .sun carries the game's SSAO target, which the job writes
    const float *u = (const float *)(uintptr_t)C.c4;
    float lx = -u[44 * 4 + 0], ly = -u[44 * 4 + 1], lz = -u[44 * 4 + 2], ll = sqrtf(lx * lx + ly * ly + lz * lz);
    float px = u[7 * 4 + 0], py = u[8 * 4 + 1], zfar = u[14 * 4 + 1];
    if (!isfinite(px) || !isfinite(py) || !isfinite(zfar) || !(px > 0) || !(py > 0) || !(zfar > 1)) return 0;
    // The linear depth target holds (z - near) / (far - near), not z / far: with the near plane at about 1 m, reading
    // it as z / far put every reconstructed position about 1 m too close. Row 14 x is the near plane; it is taken only
    // when the projection (rows 9 and 10) agrees with it, else 0 keeps z / far.
    float znear = u[14 * 4 + 0], p22 = u[9 * 4 + 2], p23 = u[9 * 4 + 3], from_proj = p22 != 1.0f ? p23 / (p22 - 1.0f) : 0.0f;
    if (!(isfinite(znear) && znear > 0.0f && znear < zfar && u[10 * 4 + 2] == -1.0f &&
          fabsf(from_proj - znear) <= 0.01f * znear))
        znear = 0.0f;
    int have_sun = isfinite(ll) && ll > 1e-6f;
    float strength = !native && have_sun ? (float)C.strength / 100.0f : 0.0f;
    float ao_strength = (native || (ex->ao.mode == AO_RTAO && (vk_rtao_debug() || vk_rtgi_active()))) && ex->ao.mode != AO_SSAO && __atomic_load_n(&stock_ao_patched, __ATOMIC_RELAXED) ? ex->ao.strength : 0.0f;
    if (strength == 0.0f && ao_strength == 0.0f) return 0;
    if (have_sun) {
        lx /= ll, ly /= ll, lz /= ll;
    } else {
        lx = ly = lz = 0.0f;
    }
    float w = (float)C.scene.width, h = (float)C.scene.height;
    *j = (VkExecJob){.native_ao = native, .znear = znear, .scene = C.scene, .depth = C.depth, .sun = sun,
                     // The game renders one face per frame but skips some frames (about one in nine in the
                     // Rauru well): a cube from up to 30 frames back serves, or the march flickered on and off.
                     .encl = frame_now() - C.encl_frame <= 30 ? C.encl : (VkTextureRef){0},
                     .pc = {px, py, zfar, strength,
                            lx, ly, lz, 0.6f,
                            w, h, 1.0f / w, 1.0f / h,
                            isfinite(u[7 * 4 + 2]) ? u[7 * 4 + 2] : 0.0f,
                            isfinite(u[8 * 4 + 2]) ? u[8 * 4 + 2] : 0.0f, ao_strength, ex->ao.radius}};
    return 1;
}

void vk_contact_exec(VkExec *ex, const VkExecJob *j) {
    if (!C.tried) init(vk_ctx());
    if (!C.ok) return;
    VkImageView in = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                         0, 0, 1, 0);
    const VkExecTarget *target = j->native_ao ? &j->sun : &j->scene;
    if (!target->img) return;
    VkImageView out = vk_exec_target_view(target->img, target->format, VK_IMAGE_VIEW_TYPE_2D,
                                          VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!in || !out) return;
    VkImageView sun = !j->native_ao && j->sun.img ? vk_exec_target_view(j->sun.img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
                                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                 : VK_NULL_HANDLE;
    // No sun visibility this frame: no contact shadows. Darkening every pixel instead made rooms and caves dark, where
    // every march toward the sun meets the roof or rock, and the march's streaks drew thin dark lines on the walls. The
    // log says when the visibility goes missing and when it comes back.
    if (j->pc[3] > 0.0f && (sun != VK_NULL_HANDLE) == C.sun_missing) {
        if (C.sun_lines < 200) {
            C.sun_lines++;
            if (sun)
                rt_log("vk: contact shadows: sun visibility back after %u frames", C.sun_frames);
            else
                rt_log("vk: contact shadows: no sun visibility after %u frames, contact shadows off until it returns",
                       C.sun_frames);
        }
        C.sun_missing = !sun, C.sun_frames = 0;
    }
    if (j->pc[3] > 0.0f) C.sun_frames++;
    if (!sun && !(j->pc[14] > 0.0f)) return;   // nothing to draw: AO, which runs without the sun visibility, is off
    VkImageView up = VK_NULL_HANDLE;
    if (j->pc[3] > 0.0f && j->encl.use_seq) {
        vk_texture_lock();
        const VkTexImage *cube = vk_texture_resolve_locked(j->encl);
        if (cube) up = vk_exec_target_view(cube, VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 1, 0);   // layer 2: +Y, up
        vk_texture_unlock();
    }
    // A full barrier that also takes the images in the feedback layout back to GENERAL (vk_exec.c barrier_to): the
    // G-buffer's linear depth and scene colour are such images once a draw sampled them in their own pass, and the march
    // binds them in GENERAL. A memory barrier alone left them in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT.
    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    float pcv[20] = {0};
    memcpy(pcv, j->pc, sizeof j->pc);
    pcv[16] = j->znear;
    pcv[17] = up ? 1.0f : 0.0f;
    if (!sun) pcv[3] = 0.0f;   // contact shadows need this frame's sun visibility; the AO below does not
    if (j->native_ao && pcv[14] > 0.0f) {   // once per mode: the native pass reaches the game's SSAO target
        static unsigned logged;
        unsigned bit = 1u << ex->ao.mode;
        if (!(__atomic_fetch_or(&logged, bit, __ATOMIC_RELAXED) & bit))
            rt_log("vk: %s writes its occlusion into the game's %ux%u SSAO target (blue)",
                   ao_names[ex->ao.mode], j->sun.width, j->sun.height);
    }
    if (vk_rtao_render(ex, j, in, out)) {   // RTAO wrote the occlusion: the pass below adds only contact shadows
        if (pcv[3] <= 0.0f) return;
        pcv[14] = 0.0f;
    }
    if (!j->native_ao && !(ex->ao.mode == AO_RTAO && vk_rtgi_active())) pcv[14] = 0.0f;
    unsigned variant = !j->native_ao ? CONTACT_PIPE : ex->ao.mode == AO_HBAO_PLUS ? 0 : 1 + ex->ao.quality;
    VkPipeline pipeline = contact_pipeline(variant);
    if (!pipeline) return;
    pcv[12] = pcv[3] > 0.0f ? (float)C.debug : 0.0f;
    pcv[13] = sun ? 1.0f : 0.0f;
    if (!C.logged && pcv[3] > 0.0f) {
        C.logged = 1;
        rt_log("vk: contact shadows on a %ux%u scene, sun toward %.3f %.3f %.3f (view space), near %g, far %g; "
               "sunlit pixels only", j->scene.width, j->scene.height, pcv[4], pcv[5], pcv[6], pcv[16], pcv[2]);
    }
    if (up && !C.logged_up) {
        C.logged_up = 1;
        rt_log("vk: contact shadows: the game's enclosure cube found; none under rock overhead");
    }
    VkDescriptorImageInfo ii = {C.sampler, in, VK_IMAGE_LAYOUT_GENERAL}, oi = {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL},
                          si = {C.sampler, sun ? sun : in, VK_IMAGE_LAYOUT_GENERAL},
                          ui = {C.sampler, up ? up : in, VK_IMAGE_LAYOUT_GENERAL};     // not read without an up view
    VkWriteDescriptorSet w[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ui}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    rec_push(C.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, C.layout, 0, 4, w);
    vkCmdPushConstants(cb, C.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
    // XeGTAO shares a tile across 4x4 outputs, including when it provides RTAO's fallback.
    uint32_t tile = variant > 0 && variant < CONTACT_PIPE ? 4 : 8;
    vkCmdDispatch(cb, (target->width + tile - 1) / tile, (target->height + tile - 1) / tile, 1);
    vk_texture_storage_written(target->img);   // the march wrote the scene colour: a fence write-back snapshot made before is stale
    mem_barrier(cb);   // and what follows sees the darkened colour
    ex->recorded += 6;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
}

// The sequential replay's hooks; a chunk leaves the marches to the scan.
void vk_contact_pass_begin(VkExec *ex) {
    VkExecJob j;
    if (!ex->chunked && vk_contact_plan(ex, 1, &j)) vk_contact_exec(ex, &j);
}

void vk_contact_flush(VkExec *ex) {
    VkExecJob j;
    if (!ex->chunked && (C.pending || C.native_pending) && vk_contact_plan(ex, 0, &j)) vk_contact_exec(ex, &j);
}

void vk_contact_release(void) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&C.build_lock);
    PlatThread *worker = C.worker;
    C.worker = NULL;
    C.requested = C.taken;   // nothing more starts
    plat_mutex_unlock(&C.build_lock);
    if (worker) plat_thread_join(worker);   // a build in flight finishes before its layout goes
    if (c && C.tried) {
        for (int k = 0; k < AO_PIPE_VARIANTS; k++)
            if (C.pipe[k]) vkDestroyPipeline(c->device, C.pipe[k], NULL);
        if (C.sampler) vkDestroySampler(c->device, C.sampler, NULL);
        if (C.layout) vkDestroyPipelineLayout(c->device, C.layout, NULL);
        if (C.dsl) vkDestroyDescriptorSetLayout(c->device, C.dsl, NULL);
    }
    memset(&C, 0, sizeof C);
}
