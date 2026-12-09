// Resolve visible water against bounded height-field snapshots after the lighting composite.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "water_surface_spv.h"
#include "water_field.h"

static struct {
    int ok;                      // -1 not built, 0 failed, 1 ready
    int physical;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler nearest;
    struct Work {
        uint32_t w, h;
        VkImage copy, out, z;
        VmaAllocation copy_mem, out_mem, z_mem;
        VkImageView copy_view, out_view, z_view;
    } work;

} S = {.ok = -1};

// Host-visible snapshots are bounded and owned by their submission until its fence signals.
typedef struct {
    float vertical[4], flags[4];
    WaterTile tiles[WATER_PATCHES];
    int32_t shores[WATER_CELLS*WATER_PATCHES];
} WaveGpu;
_Static_assert(sizeof(WaterTile)==9632 && offsetof(WaveGpu,shores)==38560,"water GLSL layout");
static struct WaveFrame {
    VkBuffer buffer;
    VmaAllocation mem;
    WaveGpu *map;
    uint32_t ids[WATER_PATCHES];
    int busy, feedback;
} frames[9];
static int64_t next_shore;
static int water_logged;

static int wave_buffer(struct WaveFrame *f) {
    if(f->buffer) return 1;
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=sizeof(WaveGpu),
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai={.usage=VMA_MEMORY_USAGE_AUTO,
        .flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if(vmaCreateBuffer(vk_ctx()->vma,&bi,&ai,&f->buffer,&f->mem,&info)!=VK_SUCCESS) return 0;
    f->map=info.pMappedData;
    memset(f->map,0,sizeof *f->map);
    vmaFlushAllocation(vk_ctx()->vma,f->mem,0,VK_WHOLE_SIZE);
    return 1;
}
static void wave_done(void *opaque) {
    struct WaveFrame *f=opaque;
    if(f->feedback && vmaInvalidateAllocation(vk_ctx()->vma,f->mem,offsetof(WaveGpu,shores),VK_WHOLE_SIZE)==VK_SUCCESS)
        water_shores(f->ids,f->map->shores);
    __atomic_store_n(&f->busy,0,__ATOMIC_RELEASE);
}
static struct WaveFrame *wave_frame(const VkExecJob *j,int64_t t) {
    static _Thread_local WaterMap snapshot;
    if(!water_snapshot(&snapshot,t)) return NULL;
    for(unsigned i=0;i<sizeof frames/sizeof frames[0];i++) {
        struct WaveFrame *f=&frames[i];
        if(__atomic_exchange_n(&f->busy,1,__ATOMIC_ACQ_REL)) continue;
        if(!wave_buffer(f)) {__atomic_store_n(&f->busy,0,__ATOMIC_RELEASE);return NULL;}
        memcpy(f->map->vertical,j->water_axes[2],16);
        memcpy(f->map->tiles,snapshot.tiles,sizeof snapshot.tiles);
        memcpy(f->ids,snapshot.ids,sizeof f->ids);
        f->feedback=t>=next_shore;
        if(f->feedback) next_shore=t+200000;
        f->map->flags[0]=1; f->map->flags[1]=(float)f->feedback;
        for(int axis=0;axis<2;axis++) {
            const float *row=j->water_axes[axis];
            f->map->flags[axis+2]=row[0]*j->pc[4]+row[1]*j->pc[5]+row[2]*j->pc[6];
        }
        if(f->feedback) memset(f->map->shores,0,sizeof f->map->shores);
        vmaFlushAllocation(vk_ctx()->vma,f->mem,0,f->feedback?VK_WHOLE_SIZE:offsetof(WaveGpu,shores));
        return f;
    }
    return NULL;
}

void vk_water_frame(void) {
    if (rt_game_version == 143) {
        static int set = -1;
        if (set < 0) set = rt_patch_set("waterphysics");
        int on = cfg_bool("TOTK_WATER_PHYSICS");
        if (set >= 0 && rt_patch_enabled(set) != on) {
            rt_patch_switch(set, on);
            water_reset();
        }
        water_player_frame(set >= 0 && on);
        __atomic_store_n(&S.physical, set >= 0 && on, __ATOMIC_RELEASE);
    }
}

int vk_water_wanted(void) { return __atomic_load_n(&S.physical, __ATOMIC_ACQUIRE); }

static int image2d(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, VkImageUsageFlags usage, VkImage *img, VmaAllocation *mem,
                   VkImageView *view) {
    const VkCtx *c = vk_ctx();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = format, .extent = {w, h, 1}, .mipLevels = mips,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, mem, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, view) == VK_SUCCESS;
}

static void mem_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &di);
}

static int init(void) {
    if (S.ok >= 0) return S.ok;
    S.ok = 0;
    const VkCtx *c = vk_ctx();
    VkFormatProperties rgba, r11, depth;
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R32_SFLOAT, &depth);
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R16G16B16A16_SFLOAT, &rgba);
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &r11);
    VkFormatFeatureFlags work = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                VK_FORMAT_FEATURE_BLIT_DST_BIT;
    VkFormatFeatureFlags scene = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    VkFormatFeatureFlags z = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                             VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((rgba.optimalTilingFeatures & work) != work || (r11.optimalTilingFeatures & scene) != scene ||
        (depth.optimalTilingFeatures & z) != z) {
        rt_log("water physics: the device lacks a required scene or depth format feature");
        return 0;
    }
    VkDescriptorSetLayoutBinding b[6] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkSamplerCreateInfo sn = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof water_surface_spv,
                                   .pCode = water_surface_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!vk_pipeline_push_fn() || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &S.dsl) != VK_SUCCESS) goto fail;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &S.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &S.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sn, NULL, &S.nearest) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS)
        goto fail;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = S.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &S.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) goto fail;
    return S.ok = 1;
fail:
    rt_log("water physics: could not initialize the surface pipeline");
    return 0;
}

static void work_free(void *arg) {
    struct Work *k = arg;
    const VkCtx *c = vk_ctx();
    if (k->z_view) vkDestroyImageView(c->device,k->z_view,NULL);
    if (k->z) vmaDestroyImage(c->vma,k->z,k->z_mem);
    if (k->copy_view) vkDestroyImageView(c->device, k->copy_view, NULL);
    if (k->out_view) vkDestroyImageView(c->device, k->out_view, NULL);
    if (k->copy) vmaDestroyImage(c->vma, k->copy, k->copy_mem);
    if (k->out) vmaDestroyImage(c->vma, k->out, k->out_mem);
    free(k);
}

// S.work large enough for a w x h scene, in GENERAL: as it is, or new images that cover both sizes. The ones they
// replace were read by the frames before this one, so they go when the GPU has finished this submission, which comes
// after them. 0: no memory.
static int work_for(VkExec *ex, uint32_t w, uint32_t h) {
    struct Work *k = &S.work;
    if (k->copy && k->w >= w && k->h >= h) return 1;
    struct Work n = {.w = k->w > w ? k->w : w, .h = k->h > h ? k->h : h};
    struct Work *old = malloc(sizeof *old);
    VkImageUsageFlags xfer = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!old ||
        !image2d(n.w, n.h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | xfer, &n.copy, &n.copy_mem, &n.copy_view) ||
        !image2d(n.w,n.h,1,VK_FORMAT_R32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|xfer,&n.z,&n.z_mem,&n.z_view) ||
        !image2d(n.w, n.h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | xfer, &n.out, &n.out_mem, &n.out_view)) {
        if (old) *old = n, work_free(old);
        return 0;
    }
    *old = *k, *k = n;
    if (old->copy) vk_completion_add(ex->fence, work_free, old);
    else free(old);
    VkImageMemoryBarrier2 ib[3];
    VkImage im[3] = {k->copy, k->out, k->z};
    for (int i = 0; i < 3; i++)
        ib[i] = (VkImageMemoryBarrier2){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                        .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im[i],
                                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 3,
                           .pImageMemoryBarriers = ib};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
    return 1;
}

static void blit(VkCommandBuffer cb, VkImage src, uint32_t sl, uint32_t slayer, uint32_t sw, uint32_t sh, VkImage dst,
                 uint32_t dl, uint32_t dlayer, uint32_t dw, uint32_t dh, VkFilter f) {
    VkImageBlit b = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, sl, slayer, 1},
                     .srcOffsets = {{0, 0, 0}, {(int32_t)sw, (int32_t)sh, 1}},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, dl, dlayer, 1},
                     .dstOffsets = {{0, 0, 0}, {(int32_t)dw, (int32_t)dh, 1}}};
    vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &b, f);
    mem_barrier(cb);
}

void vk_water_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_water_wanted()) return;
    int64_t world_us = frame_step_world_us();
    if (!water_active(world_us) || !init()) return;
    const VkExecTarget *scene = &j->scene, *depth = &j->depth, *cls = &j->water_class;
    if (!scene->img || !depth->img || !cls->img || scene->samples != VK_SAMPLE_COUNT_1_BIT ||
        depth->samples != VK_SAMPLE_COUNT_1_BIT || depth->width < scene->width || depth->height < scene->height ||
        !(scene->img->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(scene->img->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !(depth->img->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return;
    uint32_t w = scene->width, h = scene->height;
    if (!work_for(ex, w, h)) {
        rt_log("water physics: insufficient work image memory for %ux%u", w, h);
        S.ok = 0;
        return;
    }
    const struct Work *k = &S.work;
    VkImageView dv = vk_exec_target_view(depth->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                         depth->level, depth->base_layer, 1, 0);
    VkImageView cv = vk_exec_target_view(cls->img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
                                         VK_IMAGE_ASPECT_COLOR_BIT, 0, cls->base_layer, 1, 0);
    if (!dv || !cv) return;
    const float *x = j->water_axes[0], *z = j->water_axes[1], *up = j->water_axes[2];
    float xx = x[0]*x[0] + x[1]*x[1] + x[2]*x[2], zz = z[0]*z[0] + z[1]*z[1] + z[2]*z[2];
    float yy = up[0]*up[0] + up[1]*up[1] + up[2]*up[2], xz = x[0]*z[0] + x[1]*z[1] + x[2]*z[2];
    int valid = world_us >= 0 && fabsf(xx-1) < .02f && fabsf(zz-1) < .02f && fabsf(xz) < .02f &&
                fabsf(yy-1) < .02f && isfinite(x[3]) && isfinite(z[3]) && isfinite(up[3]);
    if (!valid) return;
    struct WaveFrame *frame = wave_frame(j, world_us);
    if (!frame) return;
    // A full barrier that also takes the G-buffer's images out of the feedback layout (vk_contact_exec says why).
    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    blit(cb, scene->image, 0, scene->base_layer, w, h, k->copy, 0, 0, w, h, VK_FILTER_NEAREST);
    VkDescriptorImageInfo si = {S.nearest, k->copy_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo di = {S.nearest, dv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo ci = {S.nearest, cv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, k->out_view, VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo *infos[4] = {&si, &di, &ci, &oi};
    VkWriteDescriptorSet wr[6];
    for (uint32_t i = 0; i < 4; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                                               : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       .pImageInfo = infos[i]};
    float pc[16] = {j->pc[0], j->pc[1], j->pc[2], 0.1f, (float)w, (float)h};
    memcpy(pc + 8, j->water_axes, 8 * sizeof(float));
    VkDescriptorBufferInfo buffer={frame->buffer,0,sizeof(WaveGpu)};
    VkDescriptorImageInfo out_z={VK_NULL_HANDLE,k->z_view,VK_IMAGE_LAYOUT_GENERAL};
    wr[4]=(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstBinding=4,
        .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&buffer};
    wr[5]=(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstBinding=5,
        .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,.pImageInfo=&out_z};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipe);
    rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 6, wr);
    vkCmdPushConstants(cb, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    mem_barrier(cb);
    VkImageCopy copy={.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
        .dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,depth->level,depth->base_layer,1},.extent={w,h,1}};
    vkCmdCopyImage(cb,k->z,VK_IMAGE_LAYOUT_GENERAL,depth->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
    mem_barrier(cb);
    vk_texture_storage_written(depth->img);
    if(frame->feedback) {
        VkMemoryBarrier2 host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,.srcAccessMask=VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask=VK_PIPELINE_STAGE_2_HOST_BIT,.dstAccessMask=VK_ACCESS_2_HOST_READ_BIT};
        VkDependencyInfo dep={.sType=VK_STRUCTURE_TYPE_DEPENDENCY_INFO,.memoryBarrierCount=1,.pMemoryBarriers=&host};
        vkCmdPipelineBarrier2(cb,&dep);
    }
    vk_completion_add(ex->fence,wave_done,frame);
    if (!water_logged) {
        water_logged = 1;
        rt_log("water physics: displaced surface and linear depth at %ux%u", w, h);
    }
    // Publish the shaded surface and its matching depth to subsequent passes.
    blit(cb, k->out, 0, 0, w, h, scene->image, 0, scene->base_layer, w, h, VK_FILTER_NEAREST);
    vk_texture_storage_written(scene->img);   // as the contact march does: a fence write-back snapshot made before is stale
    ex->recorded += 9;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
}

void vk_water_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || S.ok < 0) return;
    struct Work *k = &S.work;
    if (k->z_view) vkDestroyImageView(c->device,k->z_view,NULL);
    if (k->z) vmaDestroyImage(c->vma,k->z,k->z_mem);
    if (k->copy_view) vkDestroyImageView(c->device, k->copy_view, NULL);
    if (k->out_view) vkDestroyImageView(c->device, k->out_view, NULL);
    if (k->copy) vmaDestroyImage(c->vma, k->copy, k->copy_mem);
    if (k->out) vmaDestroyImage(c->vma, k->out, k->out_mem);
    for(unsigned i=0;i<sizeof frames/sizeof frames[0];i++)
        if(frames[i].buffer) vmaDestroyBuffer(c->vma,frames[i].buffer,frames[i].mem);
    memset(frames,0,sizeof frames);
    next_shore=0; water_logged=0; water_reset();
    if (S.pipe) vkDestroyPipeline(c->device, S.pipe, NULL);
    if (S.nearest) vkDestroySampler(c->device, S.nearest, NULL);
    if (S.layout) vkDestroyPipelineLayout(c->device, S.layout, NULL);
    if (S.dsl) vkDestroyDescriptorSetLayout(c->device, S.dsl, NULL);
    memset(&S, 0, sizeof S);
    S.ok = -1;
}
