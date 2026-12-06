// A depth for ReShade (TOTK_RESHADE_DEPTH, 0 = off, the default; read at start; Windows). ReShade's own pick of the
// depth buffer flickers in TotK (reshade_link.cpp says why), so with this on the replay writes one depth image of its
// own every frame and reshade_link.cpp binds it to ReShade's DEPTH semantic.
//
// Where: the contact shadows' planner (vk_contact.c vk_contact_plan) finds the G-buffer pass and its R32F linear depth,
// and the lighting composite after it; at the composite the depth is final for the frame. vk_contact_exec then calls
// vk_reshade_record, in replay order and in the chunk that holds that point (vk_exec.c run_job), with or without the
// contact shadows themselves. runtime/shaders/reshade_depth.comp converts the linear depth into the encoding ReShade's
// effects read with their default settings (metres up to 1000, reversed), at the G-buffer's size; effects sample it by
// texture coordinate, so a render scale below 100 % or an upscaler leaves it smaller than the window but aligned.
// The image stays in SHADER_READ_ONLY_OPTIMAL between frames, the layout ReShade samples it in; a size change makes a
// new image and keeps the old one until the device goes, as ReShade may still hold its view.
#include "vk.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "reshade_depth_spv.h"
#include "vk_exec.h"

int reshade_link_start(void);
void reshade_link_depth(uint64_t view);
void reshade_link_stop(void);

enum { OLD_MAX = 8 };
static struct {
    int read, on, tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler sampler;
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
    uint32_t w, h;
    int written;   // the image has been through one record: its layout is SHADER_READ_ONLY_OPTIMAL
    struct { VkImage img; VmaAllocation alloc; VkImageView view; } old[OLD_MAX];
    int nold;
} R;

int vk_reshade_depth_on(void) {
    if (!R.read) {
        R.on = cfg_bool("TOTK_RESHADE_DEPTH");
        R.read = 1;
    }
    return R.on;
}

static int init(VkCtx *c) {
    R.tried = 1;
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
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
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
    return R.ok = 1;
}

static int ensure_image(VkCtx *c, uint32_t w, uint32_t h) {
    if (R.img && R.w == w && R.h == h) return 1;
    if (R.img) {   // a resolution change: ReShade may still hold the old view, so it stays until the device goes
        if (R.nold < OLD_MAX) {
            R.old[R.nold].img = R.img, R.old[R.nold].alloc = R.alloc, R.old[R.nold].view = R.view;
            R.nold++;
        }
        R.img = VK_NULL_HANDLE, R.view = VK_NULL_HANDLE;
    }
    R.written = 0;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R32_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &R.img, &R.alloc, NULL) != VK_SUCCESS) {
        R.img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = R.img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &R.view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, R.img, R.alloc);
        R.img = VK_NULL_HANDLE, R.view = VK_NULL_HANDLE;
        return 0;
    }
    R.w = w, R.h = h;
    return 1;
}

static void image_barrier(VkCommandBuffer cb, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 s0,
                          VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s0, .srcAccessMask = a0,
                               .dstStageMask = s1, .dstAccessMask = a1, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = R.img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

// The frame's G-buffer linear depth (depth: R32F, view distance / far) and the far plane in metres: into the depth image.
void vk_reshade_record(VkExec *ex, const VkExecTarget *depth, float zfar) {
    VkCtx *c = vk_ctx();
    if (!R.tried) init(c);
    if (!R.ok || !depth->img || !(zfar > 1)) return;
    VkImageView in = vk_exec_target_view(depth->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                         0, 0, 1, 0);
    if (!in || !ensure_image(c, depth->width, depth->height)) return;
    if (!R.logged) {
        R.logged = 1;
        rt_log("reshade_depth: %ux%u from the G-buffer's linear depth, far plane %g m (ReShade reads metres up to 1000)",
               R.w, R.h, zfar);
    }
    vk_exec_barrier(ex);   // the linear depth's writes done, and it back in GENERAL (see vk_contact_exec)
    VkCommandBuffer cb = ex->cb;
    image_barrier(cb, R.written ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorImageInfo ii = {R.sampler, in, VK_IMAGE_LAYOUT_GENERAL}, oi = {VK_NULL_HANDLE, R.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    float pc[2] = {zfar, 1000.0f};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.pipe);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.layout, 0, 2, w);
    vkCmdPushConstants(cb, R.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (R.w + 7) / 8, (R.h + 7) / 8, 1);
    image_barrier(cb, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    R.written = 1;
    reshade_link_depth((uint64_t)(uintptr_t)R.view);
    ex->recorded += 5;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
}

void vk_reshade_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !R.tried) return;
    reshade_link_stop();
    for (int i = 0; i < R.nold; i++) {
        vkDestroyImageView(c->device, R.old[i].view, NULL);
        vmaDestroyImage(c->vma, R.old[i].img, R.old[i].alloc);
    }
    if (R.view) vkDestroyImageView(c->device, R.view, NULL);
    if (R.img) vmaDestroyImage(c->vma, R.img, R.alloc);
    if (R.pipe) vkDestroyPipeline(c->device, R.pipe, NULL);
    if (R.sampler) vkDestroySampler(c->device, R.sampler, NULL);
    if (R.layout) vkDestroyPipelineLayout(c->device, R.layout, NULL);
    if (R.dsl) vkDestroyDescriptorSetLayout(c->device, R.dsl, NULL);
    int read = R.read, on = R.on;
    memset(&R, 0, sizeof R);
    R.read = read, R.on = on;
}
