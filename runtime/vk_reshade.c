// A depth for ReShade (TOTK_RESHADE_DEPTH, 0 = off, the default; read at start; Windows). ReShade's own pick of the
// depth buffer flickers in TotK (reshade_link.cpp says why), so with this on the replay writes one depth image of its
// own every frame and reshade_link.cpp binds it to ReShade's DEPTH semantic.
//
// Where: the contact shadows' planner (vk_contact.c vk_contact_plan) finds the G-buffer pass and its R32F linear depth,
// and the lighting composite after it; at the composite the depth is final for the frame. vk_contact_exec then calls
// vk_reshade_record, in replay order and in the chunk that holds that point (vk_exec.c run_job), with or without the
// contact shadows themselves. runtime/shaders/reshade_depth.comp converts the linear depth into the encoding ReShade's
// effects read with their default settings (metres up to 1000, reversed). Effects sample it by texture coordinate, so
// an image of another size than the G-buffer lines up as well: a render scale below 100 % or an upscaler leaves it
// smaller than the window but aligned.
//
// Setup: the first vk_reshade_depth_on with the setting on registers with ReShade and makes the pipeline, once. When
// that fails (no ReShade with add-on support in the process), the feature is off for the session and the contact
// shadows' planner stops at its first line again unless the contact shadows are on.
//
// Lifetime: one image per window shape. It keeps the largest G-buffer size seen with that aspect, and the smaller
// G-buffers of dynamic resolution are converted into it (nearest texel), so a resolution tier change allocates nothing.
// A larger scene or another aspect (render scale, DLSS mode, window shape) makes a new image; ReShade gets its view
// from the next record on, once the submission that first wrote it is queued. The image before it waits in one
// retiring slot until ReShade's effects have bound the new view and a few frames have passed, then goes through the
// deferred destruction (vk_defer_view, vk_defer_image), freed after the GPU is past the submission being recorded.
// While the slot is taken, a size change keeps the current image and converts into it. So at most two images exist,
// and none is dropped. Every image stays in SHADER_READ_ONLY_OPTIMAL between frames, the layout ReShade samples it in.
#include "vk.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "reshade_depth_spv.h"
#include "vk_exec.h"

int reshade_link_start(void);
void reshade_link_depth(uint64_t view);
uint64_t reshade_link_bound(void);
void reshade_link_stop(void);

typedef struct {
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
    uint32_t w, h;
} DepthImage;

static struct {
    int state;   // __atomic: 0 not set up, 1 being set up, 2 set up (ok says how)
    int ok, logged;
    unsigned lines;   // image lines written to the log
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler sampler;
    DepthImage cur;   // the image the records write
    int written;      // cur has been through one record: its layout is SHADER_READ_ONLY_OPTIMAL
    int handed;       // ReShade has cur's view
    uint64_t handed_frame;   // gfx_counters.frames when it got it
    DepthImage old;   // the image before cur, until ReShade no longer reads it; img 0: the slot is free
} R;

static int init(VkCtx *c) {
    if (!reshade_link_start()) return 0;
    R.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &R.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof reshade_depth_spv, .pCode = reshade_depth_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!R.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &R.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &R.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &R.sampler) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("reshade_depth: off, its pipeline could not be created");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = R.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &R.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("reshade_depth: off, its pipeline could not be created");
        return 0;
    }
    return 1;
}

// On, and ReShade took the add-on. The first call with the setting on sets the link and the pipeline up; the scan and
// the replay ask from their own threads, so one of them does it and the other goes without until it is done.
int vk_reshade_depth_on(void) {
    int s = __atomic_load_n(&R.state, __ATOMIC_ACQUIRE);
    if (s == 2) return R.ok;
    if (s || !__atomic_compare_exchange_n(&R.state, &s, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 0;
    R.ok = cfg_bool("TOTK_RESHADE_DEPTH") && init(vk_ctx());
    __atomic_store_n(&R.state, 2, __ATOMIC_RELEASE);
    return R.ok;
}

static void image_log(const char *what, const DepthImage *d, uint32_t w, uint32_t h) {
    if (R.lines >= 64) return;
    if (++R.lines == 64)
        rt_log("reshade_depth: %s the %ux%u depth image (scene %ux%u); no more of these lines", what, d->w, d->h, w, h);
    else
        rt_log("reshade_depth: %s the %ux%u depth image (scene %ux%u)", what, d->w, d->h, w, h);
}

// Same aspect within 1 %.
static int same_aspect(uint32_t w, uint32_t h, uint32_t w2, uint32_t h2) {
    double a = (double)w * h2, b = (double)w2 * h;
    return a <= b * 1.01 && b <= a * 1.01;
}

// The image the scene's depth (w by h) is converted into: the current one when it has that aspect and is at least that
// large, or when the retiring slot is taken; else a new one, and the current one retires.
static int ensure_image(VkCtx *c, uint32_t w, uint32_t h) {
    DepthImage *d = &R.cur;
    if (d->img && (R.old.img || (same_aspect(w, h, d->w, d->h) && w <= d->w && h <= d->h))) return 1;
    uint32_t nw = w, nh = h;
    if (d->img && same_aspect(w, h, d->w, d->h)) nw = w > d->w ? w : d->w, nh = h > d->h ? h : d->h;
    DepthImage n = {.w = nw, .h = nh};
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R32_SFLOAT, .extent = {nw, nh, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &n.img, &n.alloc, NULL) != VK_SUCCESS) return d->img != VK_NULL_HANDLE;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = n.img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &n.view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, n.img, n.alloc);
        return d->img != VK_NULL_HANDLE;
    }
    R.old = *d;   // nothing when there was no image yet
    *d = n;
    R.written = R.handed = 0;
    image_log("made", d, w, h);
    return 1;
}

// The image before cur goes once ReShade's effects were given cur's view and three more frames were presented: what
// ReShade recorded with the old view was submitted before, and the deferral waits for the submission being recorded.
static void retire_old(uint64_t frame) {
    if (!R.old.img || !R.handed || frame < R.handed_frame + 3 ||
        reshade_link_bound() != (uint64_t)(uintptr_t)R.cur.view)
        return;
    vk_defer_view(R.old.view);
    vk_defer_image(R.old.img, R.old.alloc);
    image_log("freed", &R.old, R.cur.w, R.cur.h);
    R.old = (DepthImage){0};
}

static void image_barrier(VkCommandBuffer cb, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 s0,
                          VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s0, .srcAccessMask = a0,
                               .dstStageMask = s1, .dstAccessMask = a1, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = R.cur.img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

// The frame's G-buffer linear depth (depth: R32F, view distance / far) and the far plane in metres: into the depth image.
void vk_reshade_record(VkExec *ex, const VkExecTarget *depth, float zfar) {
    VkCtx *c = vk_ctx();
    if (!R.ok || !depth->img || !(zfar > 1)) return;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    // cur was written by an earlier record, whose submission is queued: ReShade may read it from now on
    if (R.written && !R.handed) {
        reshade_link_depth((uint64_t)(uintptr_t)R.cur.view);
        R.handed = 1, R.handed_frame = frame;
    }
    retire_old(frame);
    VkImageView in = vk_exec_target_view(depth->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                         0, 0, 1, 0);
    if (!in || !ensure_image(c, depth->width, depth->height)) return;
    if (!R.logged) {
        R.logged = 1;
        rt_log("reshade_depth: %ux%u from the G-buffer's linear depth, far plane %g m (ReShade reads metres up to 1000)",
               depth->width, depth->height, zfar);
    }
    vk_exec_barrier(ex);   // the linear depth's writes done, and it back in GENERAL (see vk_contact_exec)
    VkCommandBuffer cb = ex->cb;
    image_barrier(cb, R.written ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorImageInfo ii = {R.sampler, in, VK_IMAGE_LAYOUT_GENERAL},
                          oi = {VK_NULL_HANDLE, R.cur.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    struct { float zfar, far; int32_t w, h; } pc = {zfar, 1000.0f, (int32_t)depth->width, (int32_t)depth->height};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.pipe);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.layout, 0, 2, w);
    vkCmdPushConstants(cb, R.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (R.cur.w + 7) / 8, (R.cur.h + 7) / 8, 1);
    image_barrier(cb, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    R.written = 1;
    ex->recorded += 5;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
}

void vk_reshade_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !__atomic_load_n(&R.state, __ATOMIC_ACQUIRE)) return;
    reshade_link_stop();
    DepthImage *d[2] = {&R.cur, &R.old};
    for (int i = 0; i < 2; i++) {
        if (d[i]->view) vkDestroyImageView(c->device, d[i]->view, NULL);
        if (d[i]->img) vmaDestroyImage(c->vma, d[i]->img, d[i]->alloc);
    }
    if (R.pipe) vkDestroyPipeline(c->device, R.pipe, NULL);
    if (R.sampler) vkDestroySampler(c->device, R.sampler, NULL);
    if (R.layout) vkDestroyPipelineLayout(c->device, R.layout, NULL);
    if (R.dsl) vkDestroyDescriptorSetLayout(c->device, R.dsl, NULL);
    memset(&R, 0, sizeof R);
}
