// RTAO bring-up. The probe captures a rasterized triangle, builds a BLAS and TLAS, and dispatches bounded rays.
#include "vk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "rtao_build_spv.h"
#include "rtao_capture_spv.h"
#include "rtao_composite_spv.h"
#include "rtao_probe_spv.h"
#include "rtao_scene_probe_spv.h"
#include "rtao_temporal_spv.h"
#include "rtao_visibility_spv.h"
#include "vk_exec.h"

int vk_rtao_probe_requested;

// The translator emits one vertex entry point and a Position member of its output block.
// Add transform feedback without changing the shader's instructions or interface IDs.
static uint32_t *capture_shader(const uint32_t *w, size_t words, size_t *patched_words) {
    enum {
        OP_ENTRY_POINT = 15, OP_EXECUTION_MODE = 16, OP_CAPABILITY = 17, OP_TYPE_POINTER = 32,
        OP_VARIABLE = 59, OP_DECORATE = 71, OP_MEMBER_DECORATE = 72,
        VERTEX = 0, OUTPUT = 3, BUILTIN = 11, POSITION = 0, XFB = 11, TRANSFORM_FEEDBACK = 53,
        OFFSET = 35, XFB_BUFFER = 36, XFB_STRIDE = 37,
    };
    size_t capabilities = 5, entry_end = 0, position_decoration = 0;
    uint32_t entry = 0, position_block = 0, member = 0, output_pointer = 0, output = 0;
    size_t interface = 0;
    if (words < 5 || w[0] != 0x07230203) return NULL;
    for (size_t i = 5; i < words;) {
        const uint32_t *op = w + i;
        uint32_t n = op[0] >> 16;
        if (!n || n > words - i) return NULL;
        switch (op[0] & 0xffff) {
        case OP_CAPABILITY:
            if (n != 2 || op[1] == TRANSFORM_FEEDBACK) return NULL;
            capabilities = i + n;
            break;
        case OP_ENTRY_POINT:
            if (entry || n < 4 || op[1] != VERTEX) return NULL;
            entry = op[2];
            entry_end = i + n;
            for (size_t j = i + 3; j < entry_end; j++) {
                if (!(w[j] & 0xff000000u)) {
                    interface = j + 1;
                    break;
                }
            }
            if (!interface) return NULL;
            break;
        case OP_MEMBER_DECORATE:
            if (n == 5 && op[3] == BUILTIN && op[4] == POSITION) {
                if (position_block) return NULL;
                position_block = op[1];
                member = op[2];
                position_decoration = i + n;
            }
            break;
        case OP_TYPE_POINTER:
            if (n == 4 && op[2] == OUTPUT && position_block && op[3] == position_block) output_pointer = op[1];
            break;
        case OP_VARIABLE:
            if (n >= 4 && output_pointer && op[1] == output_pointer && op[3] == OUTPUT) {
                for (size_t j = interface; j < entry_end; j++)
                    if (op[2] == w[j]) output = op[2];
            }
            break;
        }
        i += n;
    }
    if (!entry || !output || capabilities > entry_end || entry_end > position_decoration) return NULL;
    const uint32_t capability[] = {2u << 16 | OP_CAPABILITY, TRANSFORM_FEEDBACK};
    const uint32_t mode[] = {3u << 16 | OP_EXECUTION_MODE, entry, XFB};
    const uint32_t decorations[] = {
        5u << 16 | OP_MEMBER_DECORATE, position_block, member, OFFSET, 0,
        4u << 16 | OP_DECORATE, output, XFB_BUFFER, 0,
        4u << 16 | OP_DECORATE, output, XFB_STRIDE, 4 * sizeof(float),
    };
    const size_t extra = sizeof capability + sizeof mode + sizeof decorations;
    if (words > (SIZE_MAX - extra) / sizeof *w) return NULL;
    uint32_t *out = malloc(words * sizeof *w + extra);
    if (!out) return NULL;
    uint32_t *dst = out;
    size_t src = 0;
    const struct { size_t at, bytes; const uint32_t *code; } edits[] = {
        {capabilities, sizeof capability, capability}, {entry_end, sizeof mode, mode},
        {position_decoration, sizeof decorations, decorations},
    };
    for (size_t i = 0; i < sizeof edits / sizeof edits[0]; i++) {
        size_t span = edits[i].at - src;
        memcpy(dst, w + src, span * sizeof *w);
        dst += span;
        memcpy(dst, edits[i].code, edits[i].bytes);
        dst += edits[i].bytes / sizeof *w;
        src = edits[i].at;
    }
    memcpy(dst, w + src, (words - src) * sizeof *w);
    *patched_words = words + extra / sizeof *w;
    return out;
}

int vk_rtao_patch_capture_shader(uint32_t **spirv, uint64_t *words) {
    VkCtx *c = vk_ctx();
    if (!c || (!c->rtao_capture && !c->rtao_scene)) return 0;
    size_t count;
    uint32_t *code = capture_shader(*spirv, *words, &count);
    if (!code) return 0;
    free(*spirv);
    *spirv = code;
    *words = count;
    return 1;
}

typedef struct {
    VkBuffer buffer;
    VmaAllocation allocation;
    void *mapped;
} RtBuffer;

typedef struct {
    VkAccelerationStructureKHR handle;
    RtBuffer storage, scratch;
    VkDeviceSize scratch_size;
    VkAccelerationStructureBuildGeometryInfoKHR build;
} RtAcceleration;

typedef struct {
    PFN_vkCreateAccelerationStructureKHR create;
    PFN_vkDestroyAccelerationStructureKHR destroy;
    PFN_vkGetAccelerationStructureDeviceAddressKHR address;
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes;
    PFN_vkCmdBuildAccelerationStructuresKHR record;
} RtCommands;

static RtCommands rt_commands(VkDevice device) {
    return (RtCommands){
        (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"),
        (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"),
        (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"),
        (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"),
        (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR")};
}

enum { CAPTURE_EDGE = 8, CAPTURE_STRIDE = 4 * sizeof(float) };

typedef struct {
    VkImage image;
    VmaAllocation allocation;
    VkImageView view;
    VkShaderModule shader;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    PFN_vkCmdBindTransformFeedbackBuffersEXT bind;
    PFN_vkCmdBeginTransformFeedbackEXT begin;
    PFN_vkCmdEndTransformFeedbackEXT end;
} RtCapture;

static VkResult capture_create(VkCtx *c, RtCapture *cap) {
    cap->bind = (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    cap->begin = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    cap->end = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
    if (!cap->bind || !cap->begin || !cap->end) return VK_ERROR_EXTENSION_NOT_PRESENT;

    const VkFormat format = VK_FORMAT_D32_SFLOAT;
    VkImageCreateInfo image = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = format, .extent = {CAPTURE_EDGE, CAPTURE_EDGE, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo memory = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkResult r = vmaCreateImage(c->vma, &image, &memory, &cap->image, &cap->allocation, NULL);
    if (r != VK_SUCCESS) return r;
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = cap->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    if ((r = vkCreateImageView(c->device, &view, NULL, &cap->view)) != VK_SUCCESS) return r;
    VkPipelineLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if ((r = vkCreatePipelineLayout(c->device, &layout, NULL, &cap->layout)) != VK_SUCCESS) return r;
    size_t words;
    uint32_t *code = capture_shader(rtao_capture_spv, sizeof rtao_capture_spv / sizeof *rtao_capture_spv, &words);
    if (!code) return VK_ERROR_INITIALIZATION_FAILED;
    VkShaderModuleCreateInfo shader = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                       .codeSize = words * sizeof *code, .pCode = code};
    r = vkCreateShaderModule(c->device, &shader, NULL, &cap->shader);
    free(code);
    if (r != VK_SUCCESS) return r;

    VkPipelineShaderStageCreateInfo stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = cap->shader, .pName = "main"};
    VkPipelineVertexInputStateCreateInfo vertex = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                       .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkViewport vp = {0, 0, CAPTURE_EDGE, CAPTURE_EDGE, 0, 1};
    const VkRect2D rect = {{0, 0}, {CAPTURE_EDGE, CAPTURE_EDGE}};
    VkPipelineViewportStateCreateInfo viewport = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &rect};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                     .polygonMode = VK_POLYGON_MODE_FILL, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo samples = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                   .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo depth = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkPipelineRenderingCreateInfo render = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                            .depthAttachmentFormat = format};
    VkGraphicsPipelineCreateInfo pipeline = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &render,
        .stageCount = 1, .pStages = &stage, .pVertexInputState = &vertex, .pInputAssemblyState = &assembly,
        .pViewportState = &viewport, .pRasterizationState = &raster, .pMultisampleState = &samples,
        .pDepthStencilState = &depth, .layout = cap->layout};
    return vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &pipeline, NULL, &cap->pipeline);
}

static void capture_release(VkCtx *c, const RtCapture *cap) {
    if (cap->pipeline) vkDestroyPipeline(c->device, cap->pipeline, NULL);
    if (cap->shader) vkDestroyShaderModule(c->device, cap->shader, NULL);
    if (cap->layout) vkDestroyPipelineLayout(c->device, cap->layout, NULL);
    if (cap->view) vkDestroyImageView(c->device, cap->view, NULL);
    if (cap->image) vmaDestroyImage(c->vma, cap->image, cap->allocation);
}

static void capture_record(VkCommandBuffer cb, const RtCapture *cap, VkBuffer vertices, VkBuffer depth) {
    const VkPipelineStageFlags2 tests = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier2 image = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .dstStageMask = tests, .dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = cap->image, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    VkDependencyInfo dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &image};
    vkCmdPipelineBarrier2(cb, &dep);
    VkRenderingAttachmentInfo attachment = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = cap->view, .imageLayout = image.newLayout, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.depthStencil.depth = 1.0f};
    VkRenderingInfo render = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea.extent = {CAPTURE_EDGE, CAPTURE_EDGE},
                               .layerCount = 1, .pDepthAttachment = &attachment};
    vkCmdBeginRendering(cb, &render);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, cap->pipeline);
    const VkDeviceSize offset = 0, size = 3 * CAPTURE_STRIDE;
    cap->bind(cb, 0, 1, &vertices, &offset, &size);
    cap->begin(cb, 0, 0, NULL, NULL);
    vkCmdDraw(cb, 3, 1, 0, 0);
    cap->end(cb, 0, 0, NULL, NULL);
    vkCmdEndRendering(cb);

    image.srcStageMask = tests;
    image.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    image.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    image.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    image.oldLayout = image.newLayout;
    image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier2(cb, &dep);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
                                .imageExtent = {CAPTURE_EDGE, CAPTURE_EDGE, 1}};
    vkCmdCopyImageToBuffer(cb, cap->image, image.newLayout, depth, 1, &region);
}

static VkDeviceSize rt_buffer_bytes;   // what rt_buffer allocated, for the startup log

static VkResult rt_buffer(VkCtx *c, RtBuffer *out, VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags host) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VmaAllocationCreateInfo memory = {.usage = VMA_MEMORY_USAGE_AUTO,
                                      .flags = host ? host | VMA_ALLOCATION_CREATE_MAPPED_BIT : 0};
    VmaAllocationInfo alloc = {0};
    VkResult r = vmaCreateBuffer(c->vma, &info, &memory, &out->buffer, &out->allocation, &alloc);
    out->mapped = alloc.pMappedData;
    if (r == VK_SUCCESS) rt_buffer_bytes += alloc.size;
    return r;
}

static VkDeviceAddress buffer_address(VkCtx *c, VkBuffer buffer) {
    VkBufferDeviceAddressInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buffer};
    return vkGetBufferDeviceAddress(c->device, &info);
}

static VkResult rt_acceleration(VkCtx *c, const RtCommands *cmd, RtAcceleration *out, VkAccelerationStructureTypeKHR type,
                                const VkAccelerationStructureGeometryKHR *geometry, uint32_t align, uint32_t primitives,
                                const RtAcceleration *owner) {
    out->build = (VkAccelerationStructureBuildGeometryInfoKHR){
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = type,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1, .pGeometries = geometry};
    VkAccelerationStructureBuildSizesInfoKHR size = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    cmd->sizes(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &out->build, &primitives, &size);
    VkResult r = rt_buffer(c, &out->storage, size.accelerationStructureSize,
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0);
    if (r != VK_SUCCESS) return r;
    VkAccelerationStructureCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = out->storage.buffer, .size = size.accelerationStructureSize, .type = type};
    if ((r = cmd->create(c->device, &info, NULL, &out->handle)) != VK_SUCCESS) return r;
    out->build.dstAccelerationStructure = out->handle;
    out->scratch_size = size.buildScratchSize;
    // Only the owner holds a buffer to destroy. Keep a private allocation if the driver asks for more space.
    if (owner && owner->scratch.buffer && owner->scratch_size >= size.buildScratchSize) {
        out->build.scratchData = owner->build.scratchData;
        return VK_SUCCESS;
    }
    r = rt_buffer(c, &out->scratch, size.buildScratchSize + align - 1,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0);
    if (r != VK_SUCCESS) return r;
    VkDeviceAddress addr = buffer_address(c, out->scratch.buffer);
    if (!addr) return VK_ERROR_INITIALIZATION_FAILED;
    out->build.scratchData.deviceAddress = (addr + align - 1) & ~(VkDeviceAddress)(align - 1);
    return VK_SUCCESS;
}

static void rt_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 write,
                       VkPipelineStageFlags2 to, VkAccessFlags2 read) {
    VkMemoryBarrier2 barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = write,
                                .dstStageMask = to, .dstAccessMask = read};
    VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                   .pMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(cb, &dependency);
}

enum { SCENE_CAPTURE_TRIANGLES = 8192, SCENE_CAPTURE_PASSES = 4 };

typedef struct {
    VkDescriptorSetLayout set_layout;
    VkDescriptorSet set;
    VkPipelineLayout layout;
    VkPipeline pipeline;
} SceneCompute;

// The geometry buffer holds `opaque` triangle slots and, after them, `cutout` slots for draws whose fragments can be
// discarded. Each region gets its own BLAS: the opaque one with VK_GEOMETRY_OPAQUE_BIT_KHR, the cutout one without,
// so a ray query sees cutout hits as candidates it confirms or skips (rtao_visibility.comp). The TLAS holds one
// instance per BLAS.
typedef struct {
    RtCommands cmd;
    RtAcceleration blas, cutout, tlas;
    RtBuffer geometry, instance, hits;
    VkAccelerationStructureGeometryKHR mesh, cutout_mesh, top;
    VkDescriptorPool pool;
    SceneCompute convert, trace;
    uint32_t opaque, instances;
} SceneRays;

typedef struct {
    float viewport[4];
    uint32_t width, height, triangles;
} SceneRayParams;

// rtao_build.comp: converts `triangles` opaque slots from slot 0 and `cutout` slots from slot `cutout_base`.
typedef struct {
    float projection[4];
    uint32_t triangles, cutout, cutout_base;
} SceneBuildParams;

static VkResult scene_compute_create(VkCtx *c, VkDescriptorPool pool, SceneCompute *out,
                                     const VkDescriptorType *types, unsigned bindings,
                                     const uint32_t *code, size_t bytes, uint32_t params) {
    VkDescriptorSetLayoutBinding slots[9];
    if (bindings > sizeof slots / sizeof slots[0]) return VK_ERROR_INITIALIZATION_FAILED;
    for (unsigned i = 0; i < bindings; i++)
        slots[i] = (VkDescriptorSetLayoutBinding){i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo descriptor_layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                        .bindingCount = bindings, .pBindings = slots};
    VkResult r = vkCreateDescriptorSetLayout(c->device, &descriptor_layout, NULL, &out->set_layout);
    if (r != VK_SUCCESS) return r;
    VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
                                            .descriptorSetCount = 1, .pSetLayouts = &out->set_layout};
    if ((r = vkAllocateDescriptorSets(c->device, &allocate, &out->set)) != VK_SUCCESS) return r;
    VkPushConstantRange constants = {.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .size = params};
    VkPipelineLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &out->set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &constants};
    if ((r = vkCreatePipelineLayout(c->device, &layout, NULL, &out->layout)) != VK_SUCCESS) return r;
    VkShaderModuleCreateInfo shader = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule module;
    if ((r = vkCreateShaderModule(c->device, &shader, NULL, &module)) != VK_SUCCESS) return r;
    VkComputePipelineCreateInfo pipeline = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = out->layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module, .pName = "main"}};
    r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &pipeline, NULL, &out->pipeline);
    vkDestroyShaderModule(c->device, module, NULL);
    return r;
}

static void scene_compute_destroy(VkCtx *c, const SceneCompute *stage) {
    if (stage->pipeline) vkDestroyPipeline(c->device, stage->pipeline, NULL);
    if (stage->layout) vkDestroyPipelineLayout(c->device, stage->layout, NULL);
    if (stage->set_layout) vkDestroyDescriptorSetLayout(c->device, stage->set_layout, NULL);
}

static void scene_rays_destroy(VkCtx *c, SceneRays *rays) {
    if (rays->pool) vkDestroyDescriptorPool(c->device, rays->pool, NULL);
    scene_compute_destroy(c, &rays->trace);
    scene_compute_destroy(c, &rays->convert);
    if (rays->tlas.handle) rays->cmd.destroy(c->device, rays->tlas.handle, NULL);
    if (rays->cutout.handle) rays->cmd.destroy(c->device, rays->cutout.handle, NULL);
    if (rays->blas.handle) rays->cmd.destroy(c->device, rays->blas.handle, NULL);
    const RtBuffer buffers[] = {rays->hits, rays->instance, rays->geometry, rays->tlas.storage, rays->tlas.scratch,
                                rays->cutout.storage, rays->cutout.scratch, rays->blas.storage, rays->blas.scratch};
    for (size_t i = 0; i < sizeof buffers / sizeof buffers[0]; i++)
        if (buffers[i].buffer) vmaDestroyBuffer(c->vma, buffers[i].buffer, buffers[i].allocation);
}

// `count` opaque triangle slots and `cutout` slots after them (0: no cutout BLAS, one TLAS instance). `capture` holds
// the clip-space vertices of both regions in the same layout.
static VkResult scene_rays_create(VkCtx *c, SceneRays *rays, VkBuffer capture, uint32_t count, uint32_t cutout,
                                  int diagnostic, const SceneRays *owner) {
    rays->cmd = rt_commands(c->device);
    const RtCommands *cmd = &rays->cmd;
    if (!cmd->create || !cmd->destroy || !cmd->address || !cmd->sizes || !cmd->record)
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR as = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &as};
    vkGetPhysicalDeviceProperties2(c->phys, &props);
    uint32_t align = as.minAccelerationStructureScratchOffsetAlignment;
    if (!align || count > as.maxPrimitiveCount || cutout > as.maxPrimitiveCount) return VK_ERROR_FEATURE_NOT_PRESENT;
    rays->opaque = count;
    rays->instances = cutout ? 2 : 1;

    const VkDeviceSize bytes = (VkDeviceSize)count * 3 * CAPTURE_STRIDE;
    const VkDeviceSize all_bytes = (VkDeviceSize)(count + cutout) * 3 * CAPTURE_STRIDE;
    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    // Only the diagnostic traces against the original clip coordinates after conversion.
    // Gameplay builds both BLASes directly from the converted capture, owned by the frame slot.
    VkResult r;
    if (diagnostic) {
        r = rt_buffer(c, &rays->geometry, all_bytes, input | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0);
        if (r != VK_SUCCESS) return r;
    }
    const VkDeviceAddress vertices = buffer_address(c, diagnostic ? rays->geometry.buffer : capture);
    rays->mesh = (VkAccelerationStructureGeometryKHR){.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR, .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT, .vertexData.deviceAddress = vertices,
          .vertexStride = CAPTURE_STRIDE, .maxVertex = 3 * count - 1, .indexType = VK_INDEX_TYPE_NONE_KHR}};
    r = rt_acceleration(c, cmd, &rays->blas, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &rays->mesh, align, count,
                        owner ? &owner->blas : NULL);
    if (r != VK_SUCCESS) return r;
    if (cutout) {
        // No VK_GEOMETRY_OPAQUE_BIT_KHR: every hit on these triangles reaches the ray query as a candidate.
        rays->cutout_mesh = rays->mesh;
        // No duplicate candidates either: each cutout layer a ray passes counts once (rtao_visibility.comp).
        rays->cutout_mesh.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
        rays->cutout_mesh.geometry.triangles.vertexData.deviceAddress = vertices + bytes;
        rays->cutout_mesh.geometry.triangles.maxVertex = 3 * cutout - 1;
        r = rt_acceleration(c, cmd, &rays->cutout, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &rays->cutout_mesh,
                            align, cutout, owner ? &owner->cutout : NULL);
        if (r != VK_SUCCESS) return r;
    }
    VkAccelerationStructureInstanceKHR instances[2];
    for (uint32_t i = 0; i < rays->instances; i++) {
        VkAccelerationStructureDeviceAddressInfoKHR address = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
                                                               .accelerationStructure = i ? rays->cutout.handle : rays->blas.handle};
        instances[i] = (VkAccelerationStructureInstanceKHR){
            .transform.matrix = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}, .instanceCustomIndex = i, .mask = 0xff,
            .flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR,
            .accelerationStructureReference = cmd->address(c->device, &address)};
    }
    const VkDeviceSize instance_bytes = rays->instances * sizeof instances[0];
    r = rt_buffer(c, &rays->instance, instance_bytes, input, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    if (r != VK_SUCCESS) return r;
    memcpy(rays->instance.mapped, instances, (size_t)instance_bytes);
    if ((r = vmaFlushAllocation(c->vma, rays->instance.allocation, 0, VK_WHOLE_SIZE)) != VK_SUCCESS) return r;
    rays->top = (VkAccelerationStructureGeometryKHR){.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                               .data.deviceAddress = buffer_address(c, rays->instance.buffer)}};
    r = rt_acceleration(c, cmd, &rays->tlas, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, &rays->top, align,
                        rays->instances, owner ? &owner->tlas : NULL);
    if (r != VK_SUCCESS) return r;

    // Game frames: the conversion (2 buffers), the rays (2 buffers, 2 images), three composites (2 buffers, 2 images
    // each: scene colour, HDR scene colour, native AO) and the temporal pass (8 buffers, 1 image). The bounce-light
    // bindings are there whether or not RTGI is on.
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, diagnostic ? 4 : 18},
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 10},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3}};
    VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = diagnostic ? 2 : 6,
                                      .poolSizeCount = diagnostic ? 2 : 4, .pPoolSizes = sizes};
    if ((r = vkCreateDescriptorPool(c->device, &pool, NULL, &rays->pool)) != VK_SUCCESS) return r;
    const VkDescriptorType convert[] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    const uint32_t bindings = diagnostic ? 2 : 1;
    r = scene_compute_create(c, rays->pool, &rays->convert, convert, bindings,
                             diagnostic ? rtao_build_spv : rtao_build_in_place_spv,
                             diagnostic ? sizeof rtao_build_spv : sizeof rtao_build_in_place_spv, sizeof(SceneBuildParams));
    if (r != VK_SUCCESS) return r;
    const VkDescriptorBufferInfo in = {capture, 0, bytes}, in_all = {capture, 0, all_bytes};
    const VkDescriptorBufferInfo out = {rays->geometry.buffer, 0, all_bytes};
    const VkWriteDescriptorSet convert_writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rays->convert.set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &in_all},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rays->convert.set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out}};
    vkUpdateDescriptorSets(c->device, bindings, convert_writes, 0, NULL);
    if (!diagnostic) return VK_SUCCESS;

    const VkDeviceSize hit_bytes = (VkDeviceSize)count * sizeof(float);
    r = rt_buffer(c, &rays->hits, hit_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
    if (r != VK_SUCCESS) return r;
    const VkDescriptorType trace[] = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    r = scene_compute_create(c, rays->pool, &rays->trace, trace, 3, rtao_scene_probe_spv, sizeof rtao_scene_probe_spv,
                             sizeof(SceneRayParams));
    if (r != VK_SUCCESS) return r;
    const VkDescriptorBufferInfo hits = {rays->hits.buffer, 0, hit_bytes};
    const VkWriteDescriptorSetAccelerationStructureKHR tlas = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                               .accelerationStructureCount = 1, .pAccelerationStructures = &rays->tlas.handle};
    const VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &tlas, .dstSet = rays->trace.set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rays->trace.set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &in},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rays->trace.set, .dstBinding = 2,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &hits},
    };
    vkUpdateDescriptorSets(c->device, sizeof writes / sizeof writes[0], writes, 0, NULL);
    return VK_SUCCESS;
}

static void scene_compute_record(VkCommandBuffer cb, const SceneCompute *stage, const void *params, uint32_t bytes, uint32_t groups) {
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, stage->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, stage->layout, 0, 1, &stage->set, 0, NULL);
    vkCmdPushConstants(cb, stage->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, bytes, params);
    vkCmdDispatch(cb, groups, 1, 1);
}

static void scene_build_record(VkCommandBuffer cb, const SceneRays *rays, const SceneBuildParams *params) {
    const VkPipelineStageFlags2 build = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    const VkPipelineStageFlags2 compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkAccessFlags2 as_write = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    const VkAccessFlags2 as_read = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    uint32_t cutout = rays->cutout.handle ? params->cutout : 0;
    SceneBuildParams convert = *params;
    convert.cutout = cutout;
    convert.cutout_base = rays->opaque;
    uint32_t groups = (params->triangles + cutout + 63) / 64;
    rt_barrier(cb, VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT, VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT,
               compute, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    scene_compute_record(cb, &rays->convert, &convert, sizeof convert, groups);
    // All gameplay builds use the graphics queue. Order scratch reuse across slots while allowing the
    // opaque and cutout builds within this slot to run concurrently with distinct scratch buffers.
    rt_barrier(cb, compute | build, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | as_write,
               build, VK_ACCESS_2_SHADER_READ_BIT | as_read | as_write);
    rec_build_accel(rays->cmd.record, cb, &rays->blas.build, params->triangles);
    // An empty cutout BLAS is valid and keeps the TLAS layout fixed; its instance then never reports a candidate.
    if (rays->cutout.handle) rec_build_accel(rays->cmd.record, cb, &rays->cutout.build, cutout);
    rt_barrier(cb, build, as_write, build, as_read);
    rec_build_accel(rays->cmd.record, cb, &rays->tlas.build, rays->instances);
    rt_barrier(cb, build, as_write, compute, as_read);
}

static void scene_rays_record(VkCommandBuffer cb, const SceneRays *rays, const SceneRayParams *params) {
    const SceneBuildParams build = {{1, 1, 0, 0}, params->triangles, 0, 0};
    scene_build_record(cb, rays, &build);
    scene_compute_record(cb, &rays->trace, params, sizeof *params, (params->triangles + 63) / 64);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

// Per frame: 786,432 opaque triangle slots, then 393,216 for cutout draws (vk_exec_draw.c capture_opaque_draw), each
// draw limited to 65,536. With the material pass captured (geometry_pass) a surface frame draws about 375,000 opaque and
// 126,000 cutout triangles; Great Sky Island's grass filled the earlier 196,608 cutout slots, and which draws came after
// a full budget, and went untraced, changed from frame to frame and flickered. The log reports the peak each region was
// asked for. Triangles wholly beyond 100 m are built inactive (rtao_build.comp), so the extra slots cost little build
// time. Each slot reuses 36 MiB of opaque and up to 18 MiB of cutout capture for the BLAS inputs. The cutout
// region has its own budget so foliage cannot crowd out the solid geometry.
enum { RTAO_FRAME_SLOTS = 3, RTAO_FRAME_TRIANGLES = 786432, RTAO_CUTOUT_TRIANGLES = 393216, RTAO_DRAW_TRIANGLES = 65536 };

// Rays per half-resolution pixel by TOTK_AO_QUALITY (low, medium, high, ultra). Four took about 0.1 ms at 2288x952.
static const uint32_t rtao_rays[4] = {4, 6, 8, 12};

typedef struct {
    float projection[4], viewport[4], size[4], offset[4];   // offset: xy projection offset, z cutout coverage, w near
    float rays[4];                                         // x: rays per pixel, y: this frame's turn of the rays
    float gi[4];                                           // RTGI: x strength (0 off), y albedo decode, z debug view
} RtaoRenderParams;

// rtao_temporal.comp: the render parameters' first four rows, then the view-to-view transform into last frame's view,
// last frame's projection (scale xy, offset zw). Reuse strength and cutout coverage for the temporal flags
// so devices with a 128-byte push constant limit can still accumulate history.
typedef struct {
    float projection[4], viewport[4], size[4], offset[4];
    float rel[3][4], last[4];
} RtaoTemporalParams;
_Static_assert(sizeof(RtaoTemporalParams) == 128, "RTAO temporal push constant layout");

typedef struct {
    SceneRays rays;
    SceneCompute composite[3];
    RtBuffer capture, occlusion;
    VkDeviceSize occlusion_bytes;
    // Temporal history (rtao_temporal.comp), one per slot: the next frame reads this one's. history: a vec4 per
    // half-resolution sample; resolved: the blended occlusion the composite filters.
    RtBuffer history, resolved;
    // RTGI bounce light, a vec4 per half-resolution sample: the rays' (bounce), its history and the temporal blend.
    RtBuffer bounce, bounce_history, bounce_resolved;
    SceneCompute temporal;
    int history_ok;                      // history holds a frame of this slot's size, camera and projection
    int gi_history;                      // bounce history was written on the last use
    int camera_ok;                       // a captured scene draw supplied its camera
    float view[12], projection[4];       // world to view, and projection scale/offset
    float radius;                        // history is only valid for the same ray length
    uint64_t fence;
    uint32_t triangles, cutout, width, height;
    uint64_t wanted, wanted_cutout;      // triangles the frame's draws asked for, captured or not
    VkViewport viewport;
    VkImage zbuffer, scene;              // the frame's D32 depth buffer and lit scene colour (geometry_pass)
    // RTGI: the colour targets the frame's geometry passes drew beside the scene colour, at its size (gbuffer_note);
    // slot: the target's index in its pass, pass: which geometry pass (0 the first) it was first seen in.
    VkExecTarget gbuf[8];
    uint8_t gbuf_slot[8], gbuf_pass[8];
    uint32_t ngbuf, passes;
    VkQueryPool timestamps;
    int timestamps_pending;
} RtaoFrame;

static struct {
    RtaoFrame frames[RTAO_FRAME_SLOTS], *active;
    VkSampler sampler;
    PFN_vkCmdBindTransformFeedbackBuffersEXT bind;
    PFN_vkCmdBeginTransformFeedbackEXT begin;
    PFN_vkCmdEndTransformFeedbackEXT end;
    uint32_t next;
    int ready, rendered, debug;
    uint32_t world_composites, world_fallbacks, peak_triangles, peak_cutout, reported;
    uint64_t peak_wanted, peak_wanted_cutout;
    uint32_t cutout_capped;              // world composites whose cutout region was full
    uint32_t capped;                     // world composites whose opaque region was full: draws after it went untraced
    int denoise;      // TOTK_RTAO_DENOISE: rtao_temporal.comp flags.y bits
    float coverage;   // TOTK_RTAO_CUTOUT / 100: the share of cutout-triangle hits a ray accepts; 0 skips their capture
    RtaoFrame *last;                     // the slot that composited last, whose history the next frame reads
    uint32_t turns;                      // frames whose rays turned for the temporal history
    uint32_t history_frames;             // world composites that found last frame's history
    int temporal;                        // the temporal pass is set up (push constants fit)
    uint64_t timestamp_mask, gpu_ns[3];
    uint32_t gpu_samples;
    // RTGI (TOTK_RTGI on/off, TOTK_RTGI_STRENGTH percent): bounce light from the RTAO rays' on-screen hits. Both apply
    // live (gi_settings); a frame slot allocates its bounce buffers the first time RTGI is on (gi_buffers).
    float gi;
    unsigned gi_version;                 // cfg_version when gi was read
    int gi_debug;                        // TOTK_RTGI_DEBUG: 1 the added light, 2 the albedo, 3 the bounce light
    int gi_albedo;                       // TOTK_RTGI_ALBEDO: the albedo's G-buffer index (gbuffer_note's list), -1 auto
    int gi_logged, gi_missing;
    uint32_t gi_frames;                  // world composites that added bounce light
} game_rtao;

static void game_rtao_read_timing(VkCtx *c, RtaoFrame *frame) {
    if (!frame->timestamps_pending) return;
    uint64_t t[4];
    if (vkGetQueryPoolResults(c->device, frame->timestamps, 0, 4, sizeof t, t, sizeof *t,
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        for (unsigned i = 0; i < 3; i++)
            game_rtao.gpu_ns[i] += (uint64_t)(((t[i + 1] - t[i]) & game_rtao.timestamp_mask) * (double)c->props.limits.timestampPeriod);
        game_rtao.gpu_samples++;
    }
    frame->timestamps_pending = 0;
}

void vk_rtao_release(VkCtx *c) {
    if (game_rtao.world_composites || game_rtao.world_fallbacks)
        rt_log("vk: RTAO gameplay: %u composites, %u XeGTAO fallbacks, peak %u captured triangles of %llu asked for "
               "(%u frames at the cap), %u cutout of %llu (%u frames at the cap)", game_rtao.world_composites,
               game_rtao.world_fallbacks, game_rtao.peak_triangles, (unsigned long long)game_rtao.peak_wanted,
               game_rtao.capped, game_rtao.peak_cutout, (unsigned long long)game_rtao.peak_wanted_cutout,
               game_rtao.cutout_capped);
    // Slot zero owns the shared build scratch.
    for (unsigned i = RTAO_FRAME_SLOTS; i-- > 0;) {
        RtaoFrame *frame = &game_rtao.frames[i];
        if (frame->timestamps) vkDestroyQueryPool(c->device, frame->timestamps, NULL);
        scene_rays_destroy(c, &frame->rays);
        scene_compute_destroy(c, &frame->composite[0]);
        scene_compute_destroy(c, &frame->composite[1]);
        scene_compute_destroy(c, &frame->composite[2]);
        if (frame->capture.buffer) vmaDestroyBuffer(c->vma, frame->capture.buffer, frame->capture.allocation);
        if (frame->occlusion.buffer) vmaDestroyBuffer(c->vma, frame->occlusion.buffer, frame->occlusion.allocation);
        if (frame->history.buffer) vmaDestroyBuffer(c->vma, frame->history.buffer, frame->history.allocation);
        if (frame->resolved.buffer) vmaDestroyBuffer(c->vma, frame->resolved.buffer, frame->resolved.allocation);
        const RtBuffer *gi[] = {&frame->bounce, &frame->bounce_history, &frame->bounce_resolved};
        for (unsigned k = 0; k < 3; k++)
            if (gi[k]->buffer) vmaDestroyBuffer(c->vma, gi[k]->buffer, gi[k]->allocation);
        scene_compute_destroy(c, &frame->temporal);
    }
    if (game_rtao.sampler) vkDestroySampler(c->device, game_rtao.sampler, NULL);
    memset(&game_rtao, 0, sizeof game_rtao);
}

static VkResult game_rtao_init(VkCtx *c) {
    game_rtao.bind = (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    game_rtao.begin = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    game_rtao.end = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
    if (!game_rtao.bind || !game_rtao.begin || !game_rtao.end) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkResult r = vkCreateSampler(c->device, &sampler, NULL, &game_rtao.sampler);
    if (r != VK_SUCCESS) return r;

    VkFormatProperties half;
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R16G16B16A16_SFLOAT, &half);
    if (rt_trace & RT_TRACE_PERF) {
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &count, NULL);
        VkQueueFamilyProperties *families = calloc(count, sizeof *families);
        if (families) {
            vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &count, families);
            uint32_t bits = c->gfx_family < count ? families[c->gfx_family].timestampValidBits : 0;
            if (bits) game_rtao.timestamp_mask = UINT64_MAX >> (64 - bits);
            free(families);
        }
    }
    const VkDescriptorType trace[] = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    const VkDescriptorType composite[] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                          VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    int percent = cfg_int("TOTK_RTAO_CUTOUT");
    game_rtao.coverage = (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100.0f;
    const uint32_t cutout = game_rtao.coverage > 0 ? RTAO_CUTOUT_TRIANGLES : 0;
    const VkDeviceSize bytes0 = rt_buffer_bytes;
    for (unsigned i = 0; i < RTAO_FRAME_SLOTS; i++) {
        RtaoFrame *frame = &game_rtao.frames[i];
        r = rt_buffer(c, &frame->capture, (RTAO_FRAME_TRIANGLES + cutout) * 3 * CAPTURE_STRIDE,
                      VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                      VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, 0);
        if (r != VK_SUCCESS) return r;
        r = scene_rays_create(c, &frame->rays, frame->capture.buffer, RTAO_FRAME_TRIANGLES, cutout, 0,
                              i ? &game_rtao.frames[0].rays : NULL);
        if (r != VK_SUCCESS) return r;
        VkDescriptorPool pool = frame->rays.pool;
        r = scene_compute_create(c, pool, &frame->rays.trace, trace, 5, rtao_visibility_spv, sizeof rtao_visibility_spv,
                                 sizeof(RtaoRenderParams));
        if (r != VK_SUCCESS) return r;
        r = scene_compute_create(c, pool, &frame->composite[0], composite, 5, rtao_composite_spv, sizeof rtao_composite_spv,
                                 sizeof(RtaoRenderParams));
        if (r != VK_SUCCESS) return r;
        if (vk_hdr_wanted() && (half.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
            r = scene_compute_create(c, pool, &frame->composite[1], composite, 5, rtao_composite_fp16_spv,
                                     sizeof rtao_composite_fp16_spv, sizeof(RtaoRenderParams));
            if (r != VK_SUCCESS) return r;
        }
        r = scene_compute_create(c, pool, &frame->composite[2], composite, 5, rtao_composite_native_spv,
                                 sizeof rtao_composite_native_spv, sizeof(RtaoRenderParams));
        if (r != VK_SUCCESS) return r;
        const VkDescriptorType temporal[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
        if (c->props.limits.maxPushConstantsSize >= sizeof(RtaoTemporalParams)) {
            r = scene_compute_create(c, pool, &frame->temporal, temporal, 9, rtao_temporal_spv, sizeof rtao_temporal_spv,
                                     sizeof(RtaoTemporalParams));
            if (r != VK_SUCCESS) return r;
        }
        if (game_rtao.timestamp_mask) {
            VkQueryPoolCreateInfo query = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                           .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 4};
            if (vkCreateQueryPool(c->device, &query, NULL, &frame->timestamps) != VK_SUCCESS)
                frame->timestamps = VK_NULL_HANDLE;
        }
    }
    rt_log("vk: RTAO: %u frame slots of %u opaque and %u cutout triangles (at most %u per draw), %.1f MiB of buffers",
           RTAO_FRAME_SLOTS, RTAO_FRAME_TRIANGLES, cutout, RTAO_DRAW_TRIANGLES,
           (double)(rt_buffer_bytes - bytes0) / (1024.0 * 1024.0));
    game_rtao.denoise = cfg_int("TOTK_RTAO_DENOISE");
    game_rtao.debug = cfg_int("TOTK_RTAO_DEBUG");   // 1 obscurance, 2 opaque (red) and cutout (green) hits, 3 history
    game_rtao.gi_debug = cfg_int("TOTK_RTGI_DEBUG");
    game_rtao.gi_albedo = cfg_int("TOTK_RTGI_ALBEDO") - 1;   // the setting counts from 1; 0 is auto
    game_rtao.gi_version = cfg_version() - 1;                 // read at the first frame
    game_rtao.temporal = game_rtao.frames[0].temporal.pipeline != VK_NULL_HANDLE;
    game_rtao.ready = 1;
    return VK_SUCCESS;
}

void vk_rtao_prepare(VkCtx *c) {
    if (!c->rtao_scene) return;
    VkResult r = game_rtao_init(c);
    if (r != VK_SUCCESS) {
        vk_rtao_release(c);
        c->rtao_scene = 0;
        rt_log("vk: RTAO setup failed (%d); using XeGTAO fallback", (int)r);
    }
}

// TOTK_RTGI and TOTK_RTGI_STRENGTH, read again whenever the settings changed (the menu writes them live).
static void gi_settings(void) {
    unsigned version = cfg_version();
    if (version == game_rtao.gi_version) return;
    game_rtao.gi_version = version;
    int strength = cfg_int("TOTK_RTGI_STRENGTH");
    float gi = cfg_bool("TOTK_RTGI") ? (strength < 0 ? 0 : strength > 300 ? 300 : strength) / 100.0f : 0.0f;
    if (gi != game_rtao.gi) {
        if (gi > 0) rt_log("vk: RTGI on at %.0f%%, albedo target %s", gi * 100.0f, game_rtao.gi_albedo < 0 ? "auto" : "set");
        else rt_log("vk: RTGI off");
    }
    game_rtao.gi = gi;
}

void vk_rtao_new_frame(void) {
    if (!game_rtao.rendered) game_rtao.last = NULL;   // a missing frame breaks reprojection
    game_rtao.active = NULL;
    game_rtao.rendered = 0;
    if (game_rtao.ready) gi_settings();
    uint32_t frames = game_rtao.world_composites + game_rtao.world_fallbacks;
    if (!(rt_trace & RT_TRACE_PERF) || frames - game_rtao.reported < 60) return;
    game_rtao.reported = frames;
    rt_log("vk: RTAO gameplay: %u composites, %u XeGTAO fallbacks, peak %u captured triangles of %llu asked for "
           "(%u frames at the cap), %u cutout of %llu (%u frames at the cap), %u with temporal history",
           game_rtao.world_composites, game_rtao.world_fallbacks, game_rtao.peak_triangles,
           (unsigned long long)game_rtao.peak_wanted, game_rtao.capped, game_rtao.peak_cutout,
           (unsigned long long)game_rtao.peak_wanted_cutout, game_rtao.cutout_capped, game_rtao.history_frames);
    if (game_rtao.gi > 0)
        rt_log("vk: RTGI: bounce light on %u composites, %u without (no albedo or buffers)", game_rtao.gi_frames,
               game_rtao.gi_missing);
    if (game_rtao.gpu_samples) {
        double scale = 1e-6 / game_rtao.gpu_samples;
        rt_log("vk: RTAO GPU mean over %u frames: geometry and BLAS/TLAS %.3f ms, rays %.3f ms, filter/composite %.3f ms",
               game_rtao.gpu_samples, game_rtao.gpu_ns[0] * scale, game_rtao.gpu_ns[1] * scale, game_rtao.gpu_ns[2] * scale);
    }
}

// A pass of the frame's opaque geometry: single-sampled, a D32 depth buffer, and the scene colour the
// composite darkens, all one size. TotK draws most of its world (terrain, grass, rocks, characters) in a material pass
// that writes albedo and normals beside the scene colour but no linear depth, and the rest in a pass that also writes
// the R32F linear depth; both share the depth buffer and the scene colour, so those two images name the frame.
// Passes after the composite (rendered) draw transparent and post effects and stay out.
static int geometry_pass(const VkExec *ex, const VkExecTarget **scene) {
    *scene = NULL;
    if (ex->pass_noatt || ex->pass_w < 640 || ex->pass_samples != 1 || ex->pass_layers != 1 || !ex->depth.image ||
        ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level) return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (t->image && !t->level && t->width == ex->pass_w && t->height == ex->pass_h &&
            t->img && t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
            (t->img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
            *scene = t;
            return 1;
        }
    }
    return 0;
}

// RTGI: the colour targets of a geometry pass other than the scene colour and the R32F linear depth, at the scene's
// size, in the order the frame's passes first draw them. The material pass's albedo is among them (gbuffer_albedo).
static void gbuffer_note(RtaoFrame *frame, const VkExec *ex, const VkExecTarget *scene) {
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || !t->img || t == scene || t->image == scene->image || t->level || t->is3d || t->blocks ||
            t->width != frame->width || t->height != frame->height || t->format == VK_FORMAT_R32_SFLOAT)
            continue;
        int known = 0;
        for (uint32_t k = 0; k < frame->ngbuf; k++) known |= frame->gbuf[k].image == t->image;
        if (known || frame->ngbuf == 8) continue;
        frame->gbuf_slot[frame->ngbuf] = (uint8_t)i;
        frame->gbuf_pass[frame->ngbuf] = (uint8_t)(frame->passes < 255 ? frame->passes : 255);
        frame->gbuf[frame->ngbuf++] = *t;
    }
    frame->passes++;
}

static int unorm8(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_A8B8G8R8_UNORM_PACK32 ||
           f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
}

static int srgb8(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

// The albedo among the frame's G-buffer targets: TOTK_RTGI_ALBEDO's index into gbuffer_note's list, or else the first
// 8-bit colour target that is not slot 0 of its pass (slot 0 holds object classes, vk_dlaa.c ids). NULL: none.
static const VkExecTarget *gbuffer_albedo(const RtaoFrame *frame, int *index) {
    *index = -1;
    if (game_rtao.gi_albedo >= 0)
        return (uint32_t)game_rtao.gi_albedo < frame->ngbuf ? &frame->gbuf[*index = game_rtao.gi_albedo] : NULL;
    for (uint32_t k = 0; k < frame->ngbuf; k++)
        if (frame->gbuf_slot[k] != 0 && (unorm8(frame->gbuf[k].format) || srgb8(frame->gbuf[k].format)))
            return &frame->gbuf[*index = (int)k];
    return NULL;
}

static void gi_buffers_free(VkCtx *c, RtaoFrame *frame) {
    RtBuffer *gi[] = {&frame->bounce, &frame->bounce_history, &frame->bounce_resolved};
    for (unsigned k = 0; k < 3; k++) {
        if (gi[k]->buffer) vmaDestroyBuffer(c->vma, gi[k]->buffer, gi[k]->allocation);
        *gi[k] = (RtBuffer){0};
    }
}

// Allocate the half-resolution bounce buffers together. Clear them before the first dispatch.
// Only a previous frame that actually wrote bounce history can supply it to the temporal filter.
static VkResult gi_buffers(VkCommandBuffer cb, RtaoFrame *frame, int temporal) {
    VkCtx *c = vk_ctx();
    RtBuffer *gi[] = {&frame->bounce, &frame->bounce_history, &frame->bounce_resolved};
    unsigned want = temporal ? 3 : 1;
    for (unsigned k = 0; k < want; k++) {
        VkResult r = rt_buffer(c, gi[k], 4 * frame->occlusion_bytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
        if (r != VK_SUCCESS) {
            gi_buffers_free(c, frame);
            return r;
        }
    }
    // Record clears only after all allocations succeed.
    for (unsigned k = 0; k < want; k++) {
        vkCmdFillBuffer(cb, gi[k]->buffer, 0, VK_WHOLE_SIZE, 0);
    }
    rt_barrier(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    return VK_SUCCESS;
}

// Transform feedback can leave holes in a draw's reserved slots. Start every slot at zero once,
// then clear just the two prefixes the previous use could have written. Both capture and conversion
// stay inside those prefixes, so the tails are still zero even when the next scene grows.
static unsigned clear_capture(VkCommandBuffer cb, const RtaoFrame *frame) {
    unsigned fills = 0;
    const VkDeviceSize stride = 3 * CAPTURE_STRIDE;
    if (!frame->fence) {
        vkCmdFillBuffer(cb, frame->capture.buffer, 0, VK_WHOLE_SIZE, 0);
        fills++;
    } else {
        if (frame->triangles) {
            vkCmdFillBuffer(cb, frame->capture.buffer, 0, frame->triangles * stride, 0);
            fills++;
        }
        if (frame->cutout) {
            vkCmdFillBuffer(cb, frame->capture.buffer, RTAO_FRAME_TRIANGLES * stride, frame->cutout * stride, 0);
            fills++;
        }
    }
    if (!fills) return 0;
    rt_barrier(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
               VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    return fills + 1;
}

void vk_rtao_begin_pass(VkExec *ex) {
    ex->rtao_geometry = 0;
    if (!game_rtao.ready || ex->ao.mode != AO_RTAO || ex->ao.strength == 0.0f || game_rtao.rendered) return;
    const VkExecTarget *scene;
    if (!geometry_pass(ex, &scene)) return;
    if (game_rtao.active) {
        ex->rtao_geometry = game_rtao.active->zbuffer == ex->depth.image && game_rtao.active->scene == scene->image;
        if (ex->rtao_geometry && game_rtao.gi > 0) gbuffer_note(game_rtao.active, ex, scene);
        return;
    }
    RtaoFrame *frame = NULL;
    uint64_t done = vk_sync_fence_done();
    for (unsigned i = 0; i < RTAO_FRAME_SLOTS; i++) {
        unsigned slot = (game_rtao.next + i) % RTAO_FRAME_SLOTS;
        if (game_rtao.frames[slot].fence > done) continue;
        frame = &game_rtao.frames[slot];
        game_rtao.next = (slot + 1) % RTAO_FRAME_SLOTS;
        break;
    }
    if (!frame) return;
    game_rtao_read_timing(vk_ctx(), frame);
    VkDeviceSize bytes = (VkDeviceSize)((scene->width + 1) / 2) * ((scene->height + 1) / 2) * sizeof(float);
    if (frame->occlusion_bytes < bytes) {
        VkCtx *c = vk_ctx();
        RtBuffer fresh = {0}, history = {0}, resolved = {0};
        if (4 * bytes > c->props.limits.maxStorageBufferRange ||
            rt_buffer(c, &fresh, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0) != VK_SUCCESS) return;
        if (game_rtao.temporal &&
            (rt_buffer(c, &history, 4 * bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0) != VK_SUCCESS ||
             rt_buffer(c, &resolved, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0) != VK_SUCCESS)) {
            vmaDestroyBuffer(c->vma, fresh.buffer, fresh.allocation);
            if (history.buffer) vmaDestroyBuffer(c->vma, history.buffer, history.allocation);
            return;
        }
        if (frame->occlusion.buffer) vmaDestroyBuffer(c->vma, frame->occlusion.buffer, frame->occlusion.allocation);
        if (frame->history.buffer) vmaDestroyBuffer(c->vma, frame->history.buffer, frame->history.allocation);
        if (frame->resolved.buffer) vmaDestroyBuffer(c->vma, frame->resolved.buffer, frame->resolved.allocation);
        frame->occlusion = fresh;
        frame->history = history;
        frame->resolved = resolved;
        frame->occlusion_bytes = bytes;
        gi_buffers_free(c, frame);   // sized for the old scene
    }
    if (game_rtao.gi > 0 && !frame->bounce.buffer) gi_buffers(ex->cb, frame, game_rtao.temporal);
    ex->recorded += clear_capture(ex->cb, frame);
    frame->camera_ok = 0;
    frame->history_ok = 0;   // until this frame's temporal pass writes it
    frame->triangles = frame->cutout = 0;
    frame->wanted = frame->wanted_cutout = 0;
    frame->fence = ex->fence;
    frame->zbuffer = ex->depth.image;
    frame->scene = scene->image;
    frame->width = scene->width;
    frame->height = scene->height;
    frame->ngbuf = frame->passes = 0;
    if (game_rtao.gi > 0) gbuffer_note(frame, ex, scene);
    game_rtao.active = frame;
    ex->rtao_geometry = 1;
}

// The vertex camera block begins with three orthonormal rows and a translation. Reject other uniform
// blocks of the same size and non-finite transforms before they can contaminate later frames.
static int valid_view(const float v[12]) {
    for (int i = 0; i < 12; i++)
        if (!isfinite(v[i])) return 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j <= i; j++) {
            float dot = 0;
            for (int k = 0; k < 3; k++) dot += v[4 * i + k] * v[4 * j + k];
            if (fabsf(dot - (i == j)) > 0.01f) return 0;
        }
    return 1;
}

// Opaque draws fill slots from 0, cutout draws the region after RTAO_FRAME_TRIANGLES (scene_rays_create's layout).
static int game_capture_begin(VkExec *ex, VkViewport viewport, uint64_t triangles, int cutout) {
    RtaoFrame *frame = game_rtao.active;
    if (!ex->rtao_geometry || !frame || (cutout && game_rtao.coverage <= 0)) return 0;
    uint32_t *used = cutout ? &frame->cutout : &frame->triangles;
    const uint32_t capacity = cutout ? RTAO_CUTOUT_TRIANGLES : RTAO_FRAME_TRIANGLES;
    *(cutout ? &frame->wanted_cutout : &frame->wanted) += triangles;
    if (*used == capacity) return 0;
    if (!frame->triangles && !frame->cutout) frame->viewport = viewport;
    if (memcmp(&frame->viewport, &viewport, sizeof viewport)) return 0;
    // Keep the submit-time camera from the geometry we trace, even with no upscaler or frame generation.
    // The uniform snapshot need not survive until the shadow pre-pass in a later submission.
    if (game_rtao.temporal && !frame->camera_ok) {
        const p_bind_buf *b = &ex->ubo[0][1];
        if (b->addr && b->size == 0x940) {
            const uint8_t *rows = vk_usnap_bytes(b->addr, sizeof frame->view);
            if (rows) {
                memcpy(frame->view, rows, sizeof frame->view);
                frame->camera_ok = valid_view(frame->view);
            }
        }
    }
    uint32_t available = capacity - *used;
    if (available > RTAO_DRAW_TRIANGLES) available = RTAO_DRAW_TRIANGLES;
    uint32_t slots = triangles < available ? (uint32_t)triangles : available;
    uint32_t first = (cutout ? RTAO_FRAME_TRIANGLES : 0) + *used;
    VkDeviceSize offset = (VkDeviceSize)first * 3 * CAPTURE_STRIDE, bytes = (VkDeviceSize)slots * 3 * CAPTURE_STRIDE;
    rec_xfb_begin(game_rtao.bind, game_rtao.begin, ex->cb, frame->capture.buffer, offset, bytes);
    *used += slots;
    frame->fence = ex->fence;
    return 1;
}

// Inverts the affine view matrix v (world to view, three rows of four) and composes last frame's with it: rel takes a
// position in this frame's view space to last frame's. Reject singular transforms and discontinuous motion.
static int view_to_view(const float last[12], const float v[12], float rel[3][4]) {
    double r[3][3], t[3], inv[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r[i][j] = v[i * 4 + j];
        t[i] = v[i * 4 + 3];
    }
    double det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) +
                 r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    if (!(fabs(det) > 1e-12)) return 0;
    double a[3][3] = {{r[1][1] * r[2][2] - r[1][2] * r[2][1], r[0][2] * r[2][1] - r[0][1] * r[2][2], r[0][1] * r[1][2] - r[0][2] * r[1][1]},
                      {r[1][2] * r[2][0] - r[1][0] * r[2][2], r[0][0] * r[2][2] - r[0][2] * r[2][0], r[0][2] * r[1][0] - r[0][0] * r[1][2]},
                      {r[1][0] * r[2][1] - r[1][1] * r[2][0], r[0][1] * r[2][0] - r[0][0] * r[2][1], r[0][0] * r[1][1] - r[0][1] * r[1][0]}};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) inv[i][j] = a[i][j] / det;
        inv[i][3] = -(inv[i][0] * t[0] + inv[i][1] * t[1] + inv[i][2] * t[2]);
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) {
            double x = last[i * 4 + 0] * inv[0][j] + last[i * 4 + 1] * inv[1][j] + last[i * 4 + 2] * inv[2][j];
            if (j == 3) x += last[i * 4 + 3];
            rel[i][j] = (float)x;
        }
    // Ignore camera cuts and teleports. The rotation trace is 1 + 2*cos(angle).
    float travel2 = 0.0f;
    for (int i = 0; i < 3; i++) travel2 += rel[i][3] * rel[i][3];
    return travel2 < 25.0f && rel[0][0] + rel[1][1] + rel[2][2] > 2.0f;
}

// rtao_temporal.comp over this frame's rays into frame->history and frame->resolved; last: the frame whose history it
// reads, NULL to start over.
static int record_temporal(VkCommandBuffer cb, RtaoFrame *frame, const RtaoFrame *last, const RtaoRenderParams *render,
                            const float view[12], VkDescriptorImageInfo depth, int gi) {
    RtaoTemporalParams params = {0};
    memcpy(params.projection, render->projection, sizeof params.projection);
    memcpy(params.viewport, render->viewport, sizeof params.viewport);
    memcpy(params.size, render->size, sizeof params.size);
    memcpy(params.offset, render->offset, sizeof params.offset);
    const int resume = last && view_to_view(last->view, view, params.rel);
    params.projection[3] = (float)gi;
    params.size[2] = (float)resume;
    params.offset[2] = (float)game_rtao.denoise;
    if (resume) memcpy(params.last, last->projection, sizeof params.last);
    VkDescriptorBufferInfo current = {frame->occlusion.buffer, 0, frame->occlusion_bytes};
    // Slots retain their largest allocation across resizes, even at identical current dimensions.
    const RtaoFrame *source = resume ? last : frame;
    VkDescriptorBufferInfo past = {source->history.buffer, 0, 4 * source->occlusion_bytes};
    VkDescriptorBufferInfo next = {frame->history.buffer, 0, 4 * frame->occlusion_bytes};
    VkDescriptorBufferInfo resolved = {frame->resolved.buffer, 0, frame->occlusion_bytes};
    // RTGI's bounce light; without it the shader reads none of these, and the occlusion history stands in.
    const VkDeviceSize light_bytes = 4 * frame->occlusion_bytes;
    VkDescriptorBufferInfo light[4] = {next, next, next, next};
    if (gi) {
        light[0] = (VkDescriptorBufferInfo){frame->bounce.buffer, 0, light_bytes};
        light[1] = (VkDescriptorBufferInfo){source->bounce_history.buffer, 0, 4 * source->occlusion_bytes};
        light[2] = (VkDescriptorBufferInfo){frame->bounce_history.buffer, 0, light_bytes};
        light[3] = (VkDescriptorBufferInfo){frame->bounce_resolved.buffer, 0, light_bytes};
    }
    // Without history the shader never reads binding 2; it still needs a buffer bound, and this frame's own serves.
    VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &depth},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &current},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 2,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &past},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 3,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &next},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 4,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &resolved},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = frame->temporal.set, .dstBinding = 5,
         .descriptorCount = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = light},
    };
    vkUpdateDescriptorSets(vk_ctx()->device, sizeof writes / sizeof writes[0], writes, 0, NULL);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, frame->temporal.pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, frame->temporal.layout, 0, 1, &frame->temporal.set, 0, NULL);
    vkCmdPushConstants(cb, frame->temporal.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof params, &params);
    vkCmdDispatch(cb, (frame->width + 15) / 16, (frame->height + 15) / 16, 1);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    return resume;
}

int vk_rtao_debug(void) { return game_rtao.debug; }

// RTGI adds light to the scene colour, so with it on, RTAO keeps compositing into the scene colour after the game's
// lighting (vk_contact.c vk_ao_native_target) instead of writing the game's ambient occlusion channel.
int vk_rtgi_active(void) { return game_rtao.gi > 0.0f; }

int vk_rtao_render(VkExec *ex, const VkExecJob *job, VkImageView in, VkImageView out) {
    if (ex->ao.mode != AO_RTAO || job->pc[14] <= 0.0f) return 0;
    RtaoFrame *frame = game_rtao.active;
    int world = frame_step_world_us() >= 0;
    if (game_rtao.rendered && frame && frame->scene == job->scene.image) return 1;
    if (game_rtao.rendered || !frame || !(frame->triangles + frame->cutout) || frame->scene != job->scene.image ||
        frame->width != job->scene.width || frame->height != job->scene.height) {
        if (world) game_rtao.world_fallbacks++;
        return 0;
    }
    unsigned fp16 = job->scene.format == VK_FORMAT_R16G16B16A16_SFLOAT;
    SceneCompute *composite = &frame->composite[job->native_ao ? 2 : fp16];
    if (!composite->pipeline) {
        if (world) game_rtao.world_fallbacks++;
        return 0;
    }
    const SceneCompute *trace = &frame->rays.trace;
    float view[12];
    int temporal = game_rtao.temporal && frame->temporal.pipeline && frame->history.buffer && game_rtao.debug != 2;
    if (temporal && !(vk_dlaa_scene_view(view) && valid_view(view))) {
        temporal = frame->camera_ok;
        if (temporal) memcpy(view, frame->view, sizeof view);
    }
    RtaoFrame *last = game_rtao.last;
    const int resume = temporal && last && last != frame && last->history_ok && last->width == frame->width &&
                       last->height == frame->height && last->radius == job->pc[15] &&
                       !memcmp(&last->viewport, &frame->viewport, sizeof last->viewport);
    VkDescriptorImageInfo depth = {game_rtao.sampler, in, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo color = {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo occlusion = {frame->occlusion.buffer, 0, frame->occlusion_bytes};
    VkDescriptorBufferInfo filtered = temporal ? (VkDescriptorBufferInfo){frame->resolved.buffer, 0, frame->occlusion_bytes}
                                               : occlusion;
    // RTGI: the rays read the scene colour (sampled, before the composite writes it) and write the bounce light; the
    // composite reads the bounce light and the G-buffer's albedo. Without RTGI, or without its buffers or an albedo,
    // the occlusion buffer and the depth stand in and the shaders read neither.
    int albedo_index;
    const VkExecTarget *albedo = game_rtao.gi > 0 && game_rtao.debug != 2 && frame->bounce.buffer
                                     ? gbuffer_albedo(frame, &albedo_index) : NULL;
    VkImageView albedo_view = albedo ? vk_exec_target_view(albedo->img, albedo->format, VK_IMAGE_VIEW_TYPE_2D,
                                                           VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                     : VK_NULL_HANDLE;
    const int gi = albedo_view != VK_NULL_HANDLE && (!temporal || (frame->bounce_history.buffer && frame->bounce_resolved.buffer));
    if (game_rtao.gi > 0 && world && !game_rtao.gi_logged) {
        game_rtao.gi_logged = 1;
        rt_log("vk: RTGI: %u G-buffer targets beside the scene colour (rtgi_albedo counts from 1):", frame->ngbuf);
        for (uint32_t k = 0; k < frame->ngbuf; k++)
            rt_log("vk: RTGI:   %u: pass %u slot %u, format %d%s", k + 1, frame->gbuf_pass[k], frame->gbuf_slot[k],
                   (int)frame->gbuf[k].format, albedo == &frame->gbuf[k] ? " (albedo)" : "");
        if (!gi) rt_log("vk: RTGI: no albedo target or bounce buffers; RTAO without bounce light");
    }
    if (game_rtao.gi > 0 && world && !gi) game_rtao.gi_missing++;
    VkDescriptorImageInfo scene_in = {game_rtao.sampler, gi ? out : in, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo albedo_in = {game_rtao.sampler, gi ? albedo_view : in, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo bounce = gi ? (VkDescriptorBufferInfo){frame->bounce.buffer, 0, 4 * frame->occlusion_bytes}
                                       : occlusion;
    VkDescriptorBufferInfo bounce_filtered =
        gi && temporal ? (VkDescriptorBufferInfo){frame->bounce_resolved.buffer, 0, 4 * frame->occlusion_bytes} : bounce;
    VkWriteDescriptorSetAccelerationStructureKHR tlas = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1, .pAccelerationStructures = &frame->rays.tlas.handle};
    VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &tlas, .dstSet = trace->set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = trace->set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &depth},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = trace->set, .dstBinding = 2,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &occlusion},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = composite->set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &color},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = composite->set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &depth},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = composite->set, .dstBinding = 2,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &filtered},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = trace->set, .dstBinding = 3,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &scene_in},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = trace->set, .dstBinding = 4,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bounce},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = composite->set, .dstBinding = 3,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bounce_filtered},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = composite->set, .dstBinding = 4,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &albedo_in},
    };
    vkUpdateDescriptorSets(vk_ctx()->device, sizeof writes / sizeof writes[0], writes, 0, NULL);

    const float *pc = job->pc;
    const SceneBuildParams build = {{pc[0], pc[1], pc[12], pc[13]}, frame->triangles, frame->cutout, 0};
    const VkViewport *v = &frame->viewport;
    // With history the rays turn by the golden ratio each frame, so ten frames of history hold ten different sets.
    const float turn = temporal ? (float)fmod(0.61803398875 * (double)(game_rtao.turns++ % 1000003u), 1.0) : 0.0f;
    const RtaoRenderParams params = {{pc[0], pc[1], pc[2], pc[15]}, {v->x, v->y, v->width, v->height},
                                     {pc[8], pc[9], pc[14], game_rtao.debug}, {pc[12], pc[13], game_rtao.coverage, job->znear},
                                     {(float)rtao_rays[ex->ao.quality < 4 ? ex->ao.quality : 2], turn, 0, 0},
                                     {gi ? game_rtao.gi : 0.0f, albedo && unorm8(albedo->format) ? 1.0f : 0.0f,
                                      (float)game_rtao.gi_debug, 0}};
    VkCommandBuffer cb = ex->cb;
    VkQueryPool timings = world ? frame->timestamps : VK_NULL_HANDLE;
    if (timings) {
        vkCmdResetQueryPool(cb, timings, 0, 4);
        vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timings, 0);
    }
    scene_build_record(cb, &frame->rays, &build);
    if (timings) vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timings, 1);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, trace->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, trace->layout, 0, 1, &trace->set, 0, NULL);
    vkCmdPushConstants(cb, trace->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof params, &params);
    vkCmdDispatch(cb, (frame->width + 15) / 16, (frame->height + 15) / 16, 1);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    frame->gi_history = temporal && gi;
    if (temporal && record_temporal(cb, frame, resume && (!gi || last->gi_history) ? last : NULL, &params, view, depth, gi)) {
        // A resize must not free the previous slot's history while this submission is reading it.
        last->fence = ex->fence;
        if (world) game_rtao.history_frames++;
    }
    if (timings) vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timings, 2);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, composite->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, composite->layout, 0, 1, &composite->set, 0, NULL);
    vkCmdPushConstants(cb, composite->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof params, &params);
    const VkExecTarget *target = job->native_ao ? &job->sun : &job->scene;
    vkCmdDispatch(cb, (target->width + 7) / 8, (target->height + 7) / 8, 1);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    if (timings) {
        vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timings, 3);
        frame->timestamps_pending = 1;
        ex->recorded += 5;
    }
    vk_texture_storage_written(target->img);
    vk_exec_draw_compute_dirty(ex);
    ex->recorded += 20;
    frame->fence = ex->fence;
    game_rtao.rendered = 1;
    if (world && !game_rtao.world_composites) {
        rt_log("vk: RTAO composited %u opaque and %u cutout triangles at %ux%u (%s)", frame->triangles, frame->cutout,
               frame->width, frame->height,
               job->native_ao ? "into the game's SSAO target" : fp16 ? "over the RGBA16F scene" : "over the R11G11B10F scene");
    }
    frame->history_ok = temporal;
    if (temporal) {
        frame->radius = pc[15];
        memcpy(frame->view, view, sizeof view);
        frame->projection[0] = pc[0], frame->projection[1] = pc[1], frame->projection[2] = pc[12], frame->projection[3] = pc[13];
    }
    game_rtao.last = frame;
    if (world && gi) game_rtao.gi_frames++;
    if (world) {
        game_rtao.world_composites++;
        if (frame->triangles > game_rtao.peak_triangles) game_rtao.peak_triangles = frame->triangles;
        if (frame->triangles == RTAO_FRAME_TRIANGLES) game_rtao.capped++;
        if (frame->cutout > game_rtao.peak_cutout) game_rtao.peak_cutout = frame->cutout;
        if (frame->cutout == RTAO_CUTOUT_TRIANGLES) game_rtao.cutout_capped++;
        if (frame->wanted > game_rtao.peak_wanted) game_rtao.peak_wanted = frame->wanted;
        if (frame->wanted_cutout > game_rtao.peak_wanted_cutout) game_rtao.peak_wanted_cutout = frame->wanted_cutout;
    }
    return 1;
}

typedef struct VkRtaoCapture {
    RtBuffer vertices, depth;
    SceneRays rays;
    VkViewport viewport;
    PFN_vkCmdEndTransformFeedbackEXT end;
    uint32_t width, height, triangles, draws;
    int minus_w, traced;
} SceneCapture;

static void scene_capture_destroy(VkCtx *c, SceneCapture *cap) {
    scene_rays_destroy(c, &cap->rays);
    if (cap->depth.buffer) vmaDestroyBuffer(c->vma, cap->depth.buffer, cap->depth.allocation);
    if (cap->vertices.buffer) vmaDestroyBuffer(c->vma, cap->vertices.buffer, cap->vertices.allocation);
    free(cap);
}

// Sample each nondegenerate triangle at the pixel nearest its projected centroid. Interpolate depth
// at the pixel center in screen space. Occlusion and culling can make a valid triangle miss the depth check.
static int scene_depth_sample(const SceneCapture *cap, const float clip[3][4], float *expected, float *actual, float *distance) {
    const VkViewport *vp = &cap->viewport;
    float x[3], y[3], z[3];
    for (int v = 0; v < 3; v++) {
        float w = clip[v][3];
        if (!(w > 0.0f) || !isfinite(w)) return 0;
        x[v] = vp->x + (0.5f + 0.5f * clip[v][0] / w) * vp->width;
        y[v] = vp->y + (0.5f + 0.5f * clip[v][1] / w) * vp->height;
        float ndc = clip[v][2] / w;
        if (cap->minus_w) ndc = 0.5f + 0.5f * ndc;
        if (!(ndc > 0.0f && ndc < 1.0f)) return 0;
        z[v] = vp->minDepth + ndc * (vp->maxDepth - vp->minDepth);
    }
    float cx = floorf((x[0] + x[1] + x[2]) / 3.0f);
    float cy = floorf((y[0] + y[1] + y[2]) / 3.0f);
    if (!(cx >= 0 && cx < cap->width && cy >= 0 && cy < cap->height)) return 0;
    float dx = cx + 0.5f - x[0], dy = cy + 0.5f - y[0];
    float abx = x[1] - x[0], aby = y[1] - y[0], acx = x[2] - x[0], acy = y[2] - y[0];
    float area = abx * acy - aby * acx;
    if (!(fabsf(area) >= 2.0f)) return 0;
    float b = (dx * acy - dy * acx) / area, c = (abx * dy - aby * dx) / area;
    if (!(b > 0.0f && c > 0.0f && b + c < 1.0f)) return 0;
    *expected = z[0] + b * (z[1] - z[0]) + c * (z[2] - z[0]);
    *distance = 1.0f / ((1.0f - b - c) / clip[0][3] + b / clip[1][3] + c / clip[2][3]);
    *actual = ((const float *)cap->depth.mapped)[(size_t)cy * cap->width + (size_t)cx];
    return *actual > 0.0f && *actual < 1.0f;
}

static void scene_capture_read(void *arg) {
    SceneCapture *cap = arg;
    VkCtx *c = vk_ctx();
    const float *hits = NULL;
    if (cap->traced) {
        if (vmaInvalidateAllocation(c->vma, cap->rays.hits.allocation, 0, VK_WHOLE_SIZE) == VK_SUCCESS)
            hits = cap->rays.hits.mapped;
        else rt_log("vk: RTAO scene ray readback failed");
    }
    if (vmaInvalidateAllocation(c->vma, cap->vertices.allocation, 0, VK_WHOLE_SIZE) == VK_SUCCESS &&
        vmaInvalidateAllocation(c->vma, cap->depth.allocation, 0, VK_WHOLE_SIZE) == VK_SUCCESS) {
        const float (*clip)[3][4] = cap->vertices.mapped;
        uint32_t captured = 0, sampled = 0, matched = 0, ray_matches = 0;
        for (uint32_t i = 0; i < cap->triangles; i++) {
            if (!clip[i][0][3] && !clip[i][1][3] && !clip[i][2][3]) continue;
            captured++;
            float expected, actual, distance;
            if (!scene_depth_sample(cap, clip[i], &expected, &actual, &distance)) continue;
            sampled++;
            if (fabsf(expected - actual) <= 0.000002f) {
                matched++;
                if (hits && hits[i] > 0.0f && fabsf(hits[i] - distance) <= fmaxf(0.0001f, distance * 0.001f)) ray_matches++;
            }
        }
        rt_log("vk: RTAO capture %ux%u: %u draws, %u/%u triangles written, %u/%u interior samples match raster depth",
               cap->width, cap->height, cap->draws, captured, cap->triangles, matched, sampled);
        if (hits) rt_log("vk: RTAO scene rays: %u/%u raster-depth matches confirmed by BLAS/TLAS", ray_matches, matched);
    } else {
        rt_log("vk: RTAO capture readback failed");
    }
    scene_capture_destroy(c, cap);
}

int vk_rtao_capture_begin(VkExec *ex, VkViewport viewport, uint32_t vertices, uint32_t instances, int cutout) {
    static unsigned passes;
    VkCtx *c = vk_ctx();
    SceneCapture *cap = ex->rtao_capture;
    const uint64_t triangles = (uint64_t)(vertices / 3) * instances;
    if (!triangles) return 0;
    if (ex->ao.mode == AO_RTAO) return game_capture_begin(ex, viewport, triangles, cutout);
    if (cutout) return 0;   // the depth diagnostic compares opaque triangles with the depth buffer only
    if (!c->rtao_capture) return 0;
    if (!cap) {
        const VkExecTarget *scene, *linear;
        const VkExecTarget *depth = &ex->depth;
        if (passes >= SCENE_CAPTURE_PASSES || frame_step_world_us() < 1000000 || ex->pass_samples != 1 ||
            depth->layers != 1 || depth->aspect != VK_IMAGE_ASPECT_DEPTH_BIT || !depth->img ||
            !(depth->img->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !vk_contact_is_gbuffer(ex, &scene, &linear)) return 0;
        cap = calloc(1, sizeof *cap);
        if (!cap) return 0;
        passes++;
        cap->viewport = viewport;
        cap->minus_w = nvn_depth_minus_w();
        cap->width = depth->width, cap->height = depth->height;
        cap->end = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
        VkDeviceSize vertex_bytes = SCENE_CAPTURE_TRIANGLES * 3 * CAPTURE_STRIDE;
        VkDeviceSize depth_bytes = (VkDeviceSize)cap->width * cap->height * sizeof(float);
        if (!cap->end ||
            rt_buffer(c, &cap->vertices, vertex_bytes,
                      VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) != VK_SUCCESS ||
            rt_buffer(c, &cap->depth, depth_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) != VK_SUCCESS) {
            rt_log("vk: RTAO capture could not allocate readback buffers");
            scene_capture_destroy(c, cap);
            return 0;
        }
        memset(cap->vertices.mapped, 0, (size_t)vertex_bytes);
        if (vmaFlushAllocation(c->vma, cap->vertices.allocation, 0, VK_WHOLE_SIZE) != VK_SUCCESS) {
            rt_log("vk: RTAO capture could not clear vertex readback");
            scene_capture_destroy(c, cap);
            return 0;
        }
        ex->rtao_capture = cap;
    }
    if (cap->triangles == SCENE_CAPTURE_TRIANGLES || cap->minus_w != nvn_depth_minus_w() ||
        memcmp(&cap->viewport, &viewport, sizeof viewport)) return 0;
    uint32_t remaining = SCENE_CAPTURE_TRIANGLES - cap->triangles;
    uint32_t slots = triangles < remaining ? (uint32_t)triangles : remaining;
    VkDeviceSize offset = cap->triangles * 3 * CAPTURE_STRIDE, size = slots * 3 * CAPTURE_STRIDE;
    PFN_vkCmdBindTransformFeedbackBuffersEXT bind =
        (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    PFN_vkCmdBeginTransformFeedbackEXT begin =
        (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    if (!bind || !begin) return 0;
    rec_xfb_begin(bind, begin, ex->cb, cap->vertices.buffer, offset, size);
    cap->triangles += slots;
    cap->draws++;
    return 1;
}

void vk_rtao_capture_end(VkExec *ex) {
    rec_xfb_end(ex->ao.mode == AO_RTAO ? game_rtao.end : ex->rtao_capture->end, ex->cb);
}

void vk_rtao_capture_pass_end(VkExec *ex) {
    SceneCapture *cap = ex->rtao_capture;
    ex->rtao_capture = NULL;
    const VkExecTarget *depth = &ex->depth;
    VkImageLayout layout = ex->fbl_mask & 0x100 ? VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT : VK_IMAGE_LAYOUT_GENERAL;
    VkImageMemoryBarrier2 image = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
        .oldLayout = layout, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = depth->image, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, depth->level, 1, depth->base_layer, 1}};
    VkDependencyInfo dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &image};
    vkCmdPipelineBarrier2(ex->cb, &dep);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, depth->level, depth->base_layer, 1},
                                .imageExtent = {cap->width, cap->height, 1}};
    vkCmdCopyImageToBuffer(ex->cb, depth->image, image.newLayout, cap->depth.buffer, 1, &region);
    image.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    image.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    image.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    image.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    image.oldLayout = image.newLayout;
    image.newLayout = layout;
    vkCmdPipelineBarrier2(ex->cb, &dep);
    VkCtx *c = vk_ctx();
    if (c->has_ray_query && cap->triangles) {
        VkResult r = scene_rays_create(c, &cap->rays, cap->vertices.buffer, cap->triangles, 0, 1, NULL);
        if (r == VK_SUCCESS) {
            const VkViewport *v = &cap->viewport;
            const SceneRayParams params = {{v->x, v->y, v->width, v->height}, cap->width, cap->height, cap->triangles};
            scene_rays_record(ex->cb, &cap->rays, &params);
            vk_exec_draw_compute_dirty(ex);
            cap->traced = 1;
            ex->recorded += 15;
        } else rt_log("vk: RTAO scene ray setup failed (%d)", (int)r);
    }
    rt_barrier(ex->cb, VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COPY_BIT,
               VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    vk_completion_add(ex->fence, scene_capture_read, cap);
    ex->recorded += 4;
}

static VkResult run_probe(VkCtx *c, const RtCommands *rt, PFN_vkCmdPushDescriptorSetKHR push, uint32_t results[4],
                          int capture, int *depth_matches, int *scene_matches) {
    VkResult r;
    RtBuffer vertices = {0}, instances = {0}, output = {0}, depth = {0};
    RtaoFrame gi_test = {.occlusion_bytes = 16 * sizeof(float)};
    RtCapture cap = {0};
    SceneRays scene_rays = {0};
    RtAcceleration blas = {0}, tlas = {0};
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
    VkShaderModule module = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkCommandBuffer cb;
#define CHECK(call) do { if ((r = (call)) != VK_SUCCESS) { printf("probe-rtao: %s failed (%d)\n", #call, r); goto cleanup; } } while (0)

    VkPhysicalDeviceAccelerationStructurePropertiesKHR as = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &as};
    vkGetPhysicalDeviceProperties2(c->phys, &props);
    uint32_t align = as.minAccelerationStructureScratchOffsetAlignment;
    if (!align) return VK_ERROR_INITIALIZATION_FAILED;

    const float triangle[3][4] = {{-1, -1, 0.75f, 1}, {1, -1, 0.75f, 1}, {0, 1, 0.75f, 1}};
    const VkBufferUsageFlags input_usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const uint32_t capture_slots = 2;   // the second slot stays empty, as a suppressed draw's reservation would
    VkBufferUsageFlags vertex_usage = input_usage;
    if (capture) vertex_usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    CHECK(rt_buffer(c, &vertices, sizeof triangle * (capture ? capture_slots : 1), vertex_usage,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT));
    if (capture) {
        CHECK(capture_create(c, &cap));
        CHECK(rt_buffer(c, &depth, CAPTURE_EDGE * CAPTURE_EDGE * sizeof(float), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT));
        CHECK(scene_rays_create(c, &scene_rays, vertices.buffer, capture_slots, 0, 1, NULL));
    } else {
        memcpy(vertices.mapped, triangle, sizeof triangle);
        CHECK(vmaFlushAllocation(c->vma, vertices.allocation, 0, VK_WHOLE_SIZE));
    }
    VkAccelerationStructureGeometryKHR mesh = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR, .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT, .vertexData.deviceAddress = buffer_address(c, vertices.buffer),
          .vertexStride = sizeof triangle[0], .maxVertex = 2, .indexType = VK_INDEX_TYPE_NONE_KHR}};
    CHECK(rt_acceleration(c, rt, &blas, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &mesh, align, 1, NULL));
    VkAccelerationStructureDeviceAddressInfoKHR blas_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
                                                            .accelerationStructure = blas.handle};
    const VkAccelerationStructureInstanceKHR instance = {
        .transform = {.matrix = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}, .mask = 0xff,
        .flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR,
        .accelerationStructureReference = rt->address(c->device, &blas_info)};
    CHECK(rt_buffer(c, &instances, sizeof instance, input_usage, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT));
    memcpy(instances.mapped, &instance, sizeof instance);
    CHECK(vmaFlushAllocation(c->vma, instances.allocation, 0, VK_WHOLE_SIZE));
    VkAccelerationStructureGeometryKHR scene = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                               .data.deviceAddress = buffer_address(c, instances.buffer)}};
    CHECK(rt_acceleration(c, rt, &tlas, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, &scene, align, 1, NULL));
    const VkDeviceSize result_bytes = 4 * sizeof *results;
    CHECK(rt_buffer(c, &output, result_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT));

    VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo desc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 2, .pBindings = bindings};
    CHECK(vkCreateDescriptorSetLayout(c->device, &desc, NULL, &layout));
    VkPipelineLayoutCreateInfo pipeline_layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                  .setLayoutCount = 1, .pSetLayouts = &layout};
    CHECK(vkCreatePipelineLayout(c->device, &pipeline_layout, NULL, &pipe_layout));
    VkShaderModuleCreateInfo shader = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                       .codeSize = sizeof rtao_probe_spv, .pCode = rtao_probe_spv};
    CHECK(vkCreateShaderModule(c->device, &shader, NULL, &module));
    VkComputePipelineCreateInfo pipeline = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pipe_layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module, .pName = "main"}};
    CHECK(vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &pipeline, NULL, &pipe));

    VkCommandPoolCreateInfo commands = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = c->gfx_family};
    CHECK(vkCreateCommandPool(c->device, &commands, NULL, &pool));
    VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(c->device, &alloc, &cb));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cb, &begin));
    // Exercise the same allocation, transfer usage and barriers as a frame with temporal GI.
    CHECK(gi_buffers(cb, &gi_test, 1));
    if (capture) {
        vkCmdFillBuffer(cb, vertices.buffer, 0, VK_WHOLE_SIZE, 0);
        rt_barrier(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                   VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        capture_record(cb, &cap, vertices.buffer, depth.buffer);
        rt_barrier(cb, VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT, VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT,
                   VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_HOST_BIT,
                   VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
        rt_barrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    }
    const VkAccelerationStructureBuildRangeInfoKHR range = {.primitiveCount = 1};
    const VkAccelerationStructureBuildRangeInfoKHR *ranges[] = {&range};
    rt->record(cb, 1, &blas.build, ranges);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
               VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    rt->record(cb, 1, &tlas.build, ranges);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    VkWriteDescriptorSetAccelerationStructureKHR structure = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                              .accelerationStructureCount = 1, .pAccelerationStructures = &tlas.handle};
    VkDescriptorBufferInfo data = {.buffer = output.buffer, .range = result_bytes};
    VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &structure, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &data}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    push(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_layout, 0, 2, writes);
    vkCmdDispatch(cb, 1, 1, 1);
    rt_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    if (capture) {
        const SceneRayParams params = {{0, 0, CAPTURE_EDGE, CAPTURE_EDGE}, CAPTURE_EDGE, CAPTURE_EDGE, capture_slots};
        scene_rays_record(cb, &scene_rays, &params);
    }
    CHECK(vkEndCommandBuffer(cb));
    VkFenceCreateInfo completed = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(c->device, &completed, NULL, &fence));
    VkCommandBufferSubmitInfo part = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &part};
    vk_queue_lock();
    r = vkQueueSubmit2(c->gfx_queue, 1, &submit, fence);
    vk_queue_unlock();
    if (r != VK_SUCCESS) goto cleanup;
    r = vkWaitForFences(c->device, 1, &fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) {
        vkDeviceWaitIdle(c->device);
        goto cleanup;
    }
    printf("probe-rtao: RTGI bounce, history and resolved clears completed\n");
    CHECK(vmaInvalidateAllocation(c->vma, output.allocation, 0, VK_WHOLE_SIZE));
    memcpy(results, output.mapped, result_bytes);
    if (capture) {
        CHECK(vmaInvalidateAllocation(c->vma, vertices.allocation, 0, VK_WHOLE_SIZE));
        CHECK(vmaInvalidateAllocation(c->vma, depth.allocation, 0, VK_WHOLE_SIZE));
        const float (*positions)[4] = vertices.mapped;
        const float (*pixels)[CAPTURE_EDGE] = depth.mapped;
        float center = pixels[CAPTURE_EDGE / 2][CAPTURE_EDGE / 2];
        float outside = pixels[CAPTURE_EDGE - 1][0];
        unsigned seen = 0;
        for (size_t i = 0; i < 3; i++) {
            for (size_t j = 0; j < 3; j++)
                if (!memcmp(positions[i], triangle[j], sizeof triangle[j])) seen |= 1u << j;
        }
        *depth_matches = seen == 7 && center == positions[0][2] / positions[0][3] && outside == 1.0f;
        printf("probe-rtao: capture %s (vertex mask 0x%x, center depth %.3f, outside %.3f)\n",
               *depth_matches ? "passed" : "failed", seen, center, outside);
        CHECK(vmaInvalidateAllocation(c->vma, scene_rays.hits.allocation, 0, VK_WHOLE_SIZE));
        const float *distances = scene_rays.hits.mapped;
        *scene_matches = fabsf(distances[0] - 1.0f) < 0.0001f && distances[1] == 0.0f;
        printf("probe-rtao: scene build and ray %s (view distance %.6f, empty slot %.6f)\n",
               *scene_matches ? "passed" : "failed", distances[0], distances[1]);
    }

cleanup:
    if (fence) vkDestroyFence(c->device, fence, NULL);
    if (pool) vkDestroyCommandPool(c->device, pool, NULL);
    if (pipe) vkDestroyPipeline(c->device, pipe, NULL);
    if (module) vkDestroyShaderModule(c->device, module, NULL);
    if (pipe_layout) vkDestroyPipelineLayout(c->device, pipe_layout, NULL);
    if (layout) vkDestroyDescriptorSetLayout(c->device, layout, NULL);
    if (tlas.handle) rt->destroy(c->device, tlas.handle, NULL);
    if (blas.handle) rt->destroy(c->device, blas.handle, NULL);
    gi_buffers_free(c, &gi_test);
    capture_release(c, &cap);
    scene_rays_destroy(c, &scene_rays);
    RtBuffer buffers[] = {depth, output, instances, vertices, tlas.storage, tlas.scratch, blas.storage, blas.scratch};
    for (size_t i = 0; i < sizeof buffers / sizeof buffers[0]; i++)
        if (buffers[i].buffer) vmaDestroyBuffer(c->vma, buffers[i].buffer, buffers[i].allocation);
#undef CHECK
    return r;
}

int vk_rtao_probe(void) {
    vk_rtao_probe_requested = 1;
    if (!vk_init()) return 1;
    VkCtx *c = vk_ctx();
    if (!c->has_ray_query) {
        printf("probe-rtao: skipped, the Vulkan device lacks ray queries or acceleration structures\n");
        vk_mem_shutdown();
        vk_shutdown();
        return 0;
    }
    const RtCommands rt = rt_commands(c->device);
    PFN_vkCmdPushDescriptorSetKHR push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accel = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                                                             .pNext = c->has_transform_feedback ? &xfb : NULL};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &accel};
    vkGetPhysicalDeviceFeatures2(c->phys, &features);
    printf("probe-rtao: indirect acceleration structure builds %s\n", accel.accelerationStructureIndirectBuild ? "supported" : "unavailable");
    if (!xfb.transformFeedback) printf("probe-rtao: capture skipped, the Vulkan device lacks transform feedback\n");
    uint32_t hits[4] = {0}, expected[] = {1, 0, 0, 1};
    int depth_matches = 0, scene_matches = 0;
    VkResult r = rt.create && rt.destroy && rt.address && rt.sizes && rt.record && push
                 ? run_probe(c, &rt, push, hits, xfb.transformFeedback, &depth_matches, &scene_matches) : VK_ERROR_EXTENSION_NOT_PRESENT;
    vk_mem_shutdown();
    vk_shutdown();
    long errors = vk_validation_errors_total();
    int ok = r == VK_SUCCESS && !memcmp(hits, expected, sizeof hits) &&
             (!xfb.transformFeedback || (depth_matches && scene_matches)) && !errors;
    char validation[64];
    vk_validation_summary(validation, errors);
    printf("probe-rtao: %s (hits %u/%u/%u/%u, Vulkan result %d, %s)\n",
           ok ? "passed" : "failed", hits[0], hits[1], hits[2], hits[3], r, validation);
    return !ok;
}
