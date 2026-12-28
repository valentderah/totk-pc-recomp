// Achievement icons loaded directly from the player's TotK RomFS (UI/Tex/Icon/*.bntx.zs and
// UI/Tex/PictureBook/*_Icon.bntx.zs), decoded via romfs_zs_unpack + tex_bl_copy + astc_decode_ldr,
// and uploaded lazily as Vulkan textures for Dear ImGui. Falls back to a clean neutral/gold diamond
// if RomFS is unavailable or a texture fails to decode.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "backends/imgui_impl_vulkan.h"
#include "ui/ach_icon.h"

extern "C" {
#include "fs.h"
#include "platform/platform.h"
void tex_bl_copy(uint8_t *bl, uint8_t *lin, size_t pitch, uint32_t row_bytes, uint32_t rows, uint32_t slices,
                 unsigned th, unsigned td, int to_linear);
void astc_decode_ldr(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                     uint8_t *rgba_out);
void vk_queue_lock(void);
void vk_queue_unlock(void);
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

static VkPhysicalDevice g_phys = VK_NULL_HANDLE;
static VkDevice g_dev = VK_NULL_HANDLE;
static uint32_t g_qf = 0;
static VkQueue g_queue = VK_NULL_HANDLE;
static VkSampler g_sampler = VK_NULL_HANDLE;
static VkCommandPool g_pool = VK_NULL_HANDLE;
static bool g_vk_ready = false;

enum { MAX_ICONS = 96, MAX_UPLOADS_PER_FRAME = 4, MAX_PENDING_UPLOADS = 32, MAX_PREDECODED = 16 };
struct IconSlot {
    const char *path;
    int state;   // 0 = unused, 1 = loaded, -1 = failed
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkDescriptorSet ds;
};
struct PendingUpload {
    VkFence fence;
    VkCommandBuffer cb;
    VkBuffer stage_buf;
    VkDeviceMemory stage_mem;
};
struct PredecodedIcon {
    const char *path;
    uint8_t *rgba;
    uint32_t w, h;
};
static IconSlot g_slots[MAX_ICONS];
static int g_nslots = 0;
static PendingUpload g_pending_uploads[MAX_PENDING_UPLOADS];
static int g_npending_uploads = 0;
static PlatMutex g_predecode_lock = PLAT_MUTEX_INIT;
static PredecodedIcon g_predecoded[MAX_PREDECODED];
static int g_npredecoded = 0;
static int g_upload_frame = -1;
static int g_uploads_this_frame = 0;

static void reap_pending_uploads(bool wait_all) {
    if (!g_dev || g_npending_uploads <= 0) return;
    int keep = 0;
    for (int i = 0; i < g_npending_uploads; i++) {
        PendingUpload &u = g_pending_uploads[i];
        bool done = false;
        if (wait_all) {
            vkWaitForFences(g_dev, 1, &u.fence, VK_TRUE, 5000000000ull);
            done = true;
        } else {
            done = vkGetFenceStatus(g_dev, u.fence) == VK_SUCCESS;
        }
        if (done) {
            if (u.fence != VK_NULL_HANDLE) vkDestroyFence(g_dev, u.fence, nullptr);
            if (u.cb != VK_NULL_HANDLE && g_pool != VK_NULL_HANDLE) vkFreeCommandBuffers(g_dev, g_pool, 1, &u.cb);
            if (u.stage_buf != VK_NULL_HANDLE) vkDestroyBuffer(g_dev, u.stage_buf, nullptr);
            if (u.stage_mem != VK_NULL_HANDLE) vkFreeMemory(g_dev, u.stage_mem, nullptr);
        } else {
            g_pending_uploads[keep++] = u;
        }
    }
    g_npending_uploads = keep;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static bool fits(size_t n, size_t off, size_t len) { return off <= n && len <= n - off; }

// Bytes tex_bl_copy reads from block-linear storage (tex_deswizzle.c nvn_bl_offset): GOBs of 512 bytes fill blocks of
// 2^th GOB rows, blocks fill the level x -> y row-major. A header whose declared img_sz is smaller than this span lets
// the copy read past the buffer, so the span is checked against the file too. The last GOB's offsets and the copy's
// 16-byte reads stay inside it (gob_off < 512, segments + 16 < 512).
static size_t bl_span(uint32_t row_bytes, uint32_t rows, unsigned th) {
    uint64_t gobs_x = ((uint64_t)row_bytes + 63) / 64;
    uint64_t gob_rows = (uint64_t)8 << th;
    uint64_t blocks_y = ((uint64_t)rows + gob_rows - 1) / gob_rows;
    return (size_t)(gobs_x * blocks_y * (512ull << th));
}

static uint32_t find_mem_type(uint32_t type_bits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((type_bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

void ach_icons_vk_up(VkPhysicalDevice phys, VkDevice device, uint32_t queue_family, VkQueue queue) {
    if (g_vk_ready) ach_icons_vk_down();
    g_phys = phys;
    g_dev = device;
    g_qf = queue_family;
    g_queue = queue;

    VkSamplerCreateInfo si = {};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(g_dev, &si, nullptr, &g_sampler) != VK_SUCCESS) {
        g_sampler = VK_NULL_HANDLE;
        return;
    }

    VkCommandPoolCreateInfo pi = {};
    pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = g_qf;
    if (vkCreateCommandPool(g_dev, &pi, nullptr, &g_pool) != VK_SUCCESS) {
        vkDestroySampler(g_dev, g_sampler, nullptr);
        g_sampler = VK_NULL_HANDLE;
        g_pool = VK_NULL_HANDLE;
        return;
    }
    g_vk_ready = true;
}

void ach_icons_vk_down(void) {
    if (!g_dev) return;
    reap_pending_uploads(true);
    if (g_queue && g_nslots > 0) {
        vk_queue_lock();
        vkQueueWaitIdle(g_queue);
        vk_queue_unlock();
    }
    for (int i = 0; i < g_nslots; i++) {
        IconSlot &s = g_slots[i];
        if (s.ds != VK_NULL_HANDLE) ImGui_ImplVulkan_RemoveTexture(s.ds);
        if (s.view != VK_NULL_HANDLE) vkDestroyImageView(g_dev, s.view, nullptr);
        if (s.img != VK_NULL_HANDLE) vkDestroyImage(g_dev, s.img, nullptr);
        if (s.mem != VK_NULL_HANDLE) vkFreeMemory(g_dev, s.mem, nullptr);
        s = {};
    }
    g_nslots = 0;
    if (g_pool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(g_dev, g_pool, nullptr);
        g_pool = VK_NULL_HANDLE;
    }
    if (g_sampler != VK_NULL_HANDLE) {
        vkDestroySampler(g_dev, g_sampler, nullptr);
        g_sampler = VK_NULL_HANDLE;
    }
    g_vk_ready = false;
    g_phys = VK_NULL_HANDLE;
    g_dev = VK_NULL_HANDLE;
    g_queue = VK_NULL_HANDLE;
}

// Decode a TotK .bntx.zs icon into RGBA8 (malloc'd). Supports ASTC 4x4 (0x2d06 / 0x2d01) and RGBA8 (0x0b06 / 0x0b01).
static uint8_t *decode_bntx_zs(const char *rel, uint32_t *out_w, uint32_t *out_h) {
    size_t zs_n = 0, raw_n = 0;
    uint8_t *zs = (uint8_t *)romfs_load(rel, &zs_n, "achievement icon uses fallback");
    if (!zs) return nullptr;
    uint8_t *raw = (uint8_t *)romfs_zs_unpack(zs, zs_n, 8u << 20, &raw_n);
    free(zs);
    if (!raw || !fits(raw_n, 0, 0x30) || memcmp(raw, "BNTX", 4) != 0) {
        free(raw);
        return nullptr;
    }
    uint64_t brti_tbl = rd64(raw + 0x28);
    if (!fits(raw_n, (size_t)brti_tbl, 8)) {
        free(raw);
        return nullptr;
    }
    uint64_t brti = rd64(raw + brti_tbl);
    if (!fits(raw_n, (size_t)brti, 0x78) || memcmp(raw + brti, "BRTI", 4) != 0) {
        free(raw);
        return nullptr;
    }
    uint32_t fmt = rd32(raw + brti + 0x1c);
    uint32_t w = rd32(raw + brti + 0x24);
    uint32_t h = rd32(raw + brti + 0x28);
    uint32_t bh_log2 = rd32(raw + brti + 0x34);
    uint32_t img_sz = rd32(raw + brti + 0x50);
    uint64_t mip_tbl = rd64(raw + brti + 0x70);
    if (!w || !h || w > 1024 || h > 1024 || bh_log2 > 5 || !fits(raw_n, (size_t)mip_tbl, 8)) {
        free(raw);
        return nullptr;
    }
    uint64_t mip0 = rd64(raw + mip_tbl);
    if (!fits(raw_n, (size_t)mip0, img_sz)) {
        free(raw);
        return nullptr;
    }

    uint32_t fmt_base = fmt >> 8;
    bool is_srgb = (fmt & 0xff) == 6;
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!rgba) {
        free(raw);
        return nullptr;
    }

    if (fmt_base == 0x2d) {
        // ASTC 4x4 block-linear -> linear blocks -> RGBA8
        uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
        uint32_t row_bytes = bx * 16;
        if (!fits(raw_n, (size_t)mip0, bl_span(row_bytes, by, bh_log2))) {
            free(rgba);
            free(raw);
            return nullptr;
        }
        uint8_t *lin = (uint8_t *)malloc((size_t)row_bytes * by);
        if (!lin) {
            free(rgba);
            free(raw);
            return nullptr;
        }
        tex_bl_copy(raw + mip0, lin, row_bytes, row_bytes, by, 1, bh_log2, 0, 1);
        astc_decode_ldr(lin, w, h, 4, 4, is_srgb, rgba);
        free(lin);
    } else if (fmt_base == 0x0b) {
        // RGBA8 block-linear -> linear
        uint32_t row_bytes = w * 4;
        if (!fits(raw_n, (size_t)mip0, bl_span(row_bytes, h, bh_log2))) {
            free(rgba);
            free(raw);
            return nullptr;
        }
        tex_bl_copy(raw + mip0, rgba, row_bytes, row_bytes, h, 1, bh_log2, 0, 1);
    } else {
        free(rgba);
        free(raw);
        return nullptr;
    }
    free(raw);
    *out_w = w;
    *out_h = h;
    return rgba;
}

static bool upload_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, IconSlot &out) {
    if (!g_vk_ready || !rgba || !w || !h) return false;
    reap_pending_uploads(false);
    if (g_npending_uploads >= MAX_PENDING_UPLOADS) {
        PendingUpload &u = g_pending_uploads[0];
        vkWaitForFences(g_dev, 1, &u.fence, VK_TRUE, 5000000000ull);
        reap_pending_uploads(false);
    }
    VkDeviceSize sz = (VkDeviceSize)w * h * 4;

    VkBuffer stage_buf = VK_NULL_HANDLE;
    VkDeviceMemory stage_mem = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool ok = false;

    VkBufferCreateInfo bci = {};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = sz;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(g_dev, &bci, nullptr, &stage_buf) != VK_SUCCESS) goto cleanup;

    {
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(g_dev, stage_buf, &mr);
        uint32_t mt = find_mem_type(mr.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (mt == UINT32_MAX) goto cleanup;
        VkMemoryAllocateInfo mai = {};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(g_dev, &mai, nullptr, &stage_mem) != VK_SUCCESS) goto cleanup;
        if (vkBindBufferMemory(g_dev, stage_buf, stage_mem, 0) != VK_SUCCESS) goto cleanup;
        void *mapped = nullptr;
        if (vkMapMemory(g_dev, stage_mem, 0, sz, 0, &mapped) != VK_SUCCESS) goto cleanup;
        memcpy(mapped, rgba, (size_t)sz);
        vkUnmapMemory(g_dev, stage_mem);
    }

    {
        VkImageCreateInfo ici = {};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {w, h, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(g_dev, &ici, nullptr, &out.img) != VK_SUCCESS) goto cleanup;

        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(g_dev, out.img, &mr);
        uint32_t mt = find_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mt == UINT32_MAX) mt = find_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        if (mt == UINT32_MAX) goto cleanup;
        VkMemoryAllocateInfo mai = {};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(g_dev, &mai, nullptr, &out.mem) != VK_SUCCESS) goto cleanup;
        if (vkBindImageMemory(g_dev, out.img, out.mem, 0) != VK_SUCCESS) goto cleanup;
    }

    {
        VkCommandBufferAllocateInfo cbai = {};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = g_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(g_dev, &cbai, &cb) != VK_SUCCESS) goto cleanup;

        VkCommandBufferBeginInfo bi = {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) goto cleanup;

        VkImageMemoryBarrier b0 = {};
        b0.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b0.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b0.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b0.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b0.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b0.image = out.img;
        b0.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b0.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b0);

        VkBufferImageCopy reg = {};
        reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        reg.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(cb, stage_buf, out.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);

        VkImageMemoryBarrier b1 = {};
        b1.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b1.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b1.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b1.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b1.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b1.image = out.img;
        b1.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b1.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b1.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &b1);

        if (vkEndCommandBuffer(cb) != VK_SUCCESS) goto cleanup;

        VkFenceCreateInfo fci = {};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(g_dev, &fci, nullptr, &fence) != VK_SUCCESS) goto cleanup;

        VkSubmitInfo si = {};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        vk_queue_lock();
        VkResult sr = vkQueueSubmit(g_queue, 1, &si, fence);
        vk_queue_unlock();
        if (sr != VK_SUCCESS) goto cleanup;
    }

    {
        VkImageViewCreateInfo ivci = {};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = out.img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(g_dev, &ivci, nullptr, &out.view) != VK_SUCCESS) {
            vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ull);
            goto cleanup;
        }

        out.ds = ImGui_ImplVulkan_AddTexture(g_sampler, out.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (out.ds == VK_NULL_HANDLE) {
            vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ull);
            goto cleanup;
        }
    }

    // Queue transfer resources for non-blocking fence-gated cleanup; same-queue ordering ensures the
    // TRANSFER -> FRAGMENT_SHADER barrier completes before ImGui samples the image this frame.
    if (g_npending_uploads < MAX_PENDING_UPLOADS) {
        g_pending_uploads[g_npending_uploads++] = {fence, cb, stage_buf, stage_mem};
        fence = VK_NULL_HANDLE;
        cb = VK_NULL_HANDLE;
        stage_buf = VK_NULL_HANDLE;
        stage_mem = VK_NULL_HANDLE;
    } else {
        vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 5000000000ull);
    }
    ok = true;

cleanup:
    if (fence != VK_NULL_HANDLE) vkDestroyFence(g_dev, fence, nullptr);
    if (cb != VK_NULL_HANDLE) vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
    if (stage_buf != VK_NULL_HANDLE) vkDestroyBuffer(g_dev, stage_buf, nullptr);
    if (stage_mem != VK_NULL_HANDLE) vkFreeMemory(g_dev, stage_mem, nullptr);
    if (!ok) {
        if (out.view != VK_NULL_HANDLE) vkDestroyImageView(g_dev, out.view, nullptr);
        if (out.img != VK_NULL_HANDLE) vkDestroyImage(g_dev, out.img, nullptr);
        if (out.mem != VK_NULL_HANDLE) vkFreeMemory(g_dev, out.mem, nullptr);
        out.view = VK_NULL_HANDLE;
        out.img = VK_NULL_HANDLE;
        out.mem = VK_NULL_HANDLE;
        out.ds = VK_NULL_HANDLE;
    }
    return ok;
}

static const char *icon_romfs_path(const StatsAch *a) {
    if (!a) return nullptr;
    switch (a->kind) {
    case STATS_STORY: {
        static const char *const kStoryIcons[STATS_STORY_COUNT] = {
            "UI/Tex/Icon/Obj_DRStone_Get.bntx.zs",
            "UI/Tex/Icon/Obj_Camera.bntx.zs",
            "UI/Tex/PictureBook/Animal_Bear_A_Icon.bntx.zs",
            "UI/Tex/Icon/Obj_AutoBuilder.bntx.zs",
            "UI/Tex/Icon/Obj_KorokNuts.bntx.zs",
            "UI/Tex/Icon/Obj_SageWill.bntx.zs",
            "UI/Tex/Icon/Weapon_Sword_070.bntx.zs",
            "UI/Tex/Icon/Weapon_Shield_030.bntx.zs",
            "UI/Tex/Icon/Obj_ProofKorok.bntx.zs",
            "UI/Tex/PictureBook/Enemy_DungeonBoss_Rito_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_DungeonBoss_Goron_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_DungeonBoss_Zora_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_DungeonBoss_Gerudo_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_DungeonBoss_Zonau_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_PhantomGanon_Icon.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoul_Rito.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoul_Goron.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoul_Zora.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoul_Gerudo.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoul_Zonau.bntx.zs",
            "UI/Tex/Icon/Obj_SageSoulPlus_Zonau.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Ganondorf_Icon.bntx.zs",
        };
        if (a->family >= 0 && a->family < STATS_STORY_COUNT) return kStoryIcons[a->family];
        return nullptr;
    }
    case STATS_FAMILY: {
        static const char *const kFamilyIcons[STATS_FAMILIES] = {
            "UI/Tex/PictureBook/Enemy_Bokoblin_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Moriblin_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Lizalfos_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Horablin_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Lynel_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Giant_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Golem_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_CaveMaster_000_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Drake_Fire_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Mogurudo_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_LikeLike_Plane_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Wizzrobe_Fire_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Zonau_Robot_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Keese_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Chuchu_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Octarock_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Zombie_Junior_Icon.bntx.zs",
            "UI/Tex/PictureBook/Enemy_Assassin_Junior_Icon.bntx.zs",
        };
        if (a->family >= 0 && a->family < STATS_FAMILIES) return kFamilyIcons[a->family];
        return nullptr;
    }
    case STATS_KILLS:
    case STATS_KINDS: return "UI/Tex/PictureBook/Enemy_Bokoblin_Junior_Icon.bntx.zs";
    case STATS_WEAPONS: return "UI/Tex/Icon/Weapon_Sword_001.bntx.zs";
    case STATS_ARMOR: return "UI/Tex/Icon/Armor_001_Head.bntx.zs";
    case STATS_SETS: return "UI/Tex/Icon/Armor_001_Upper.bntx.zs";
    case STATS_ITEMS: return "UI/Tex/Icon/Item_Fruit_A.bntx.zs";
    case STATS_COMPENDIUM: return "UI/Tex/Icon/Obj_Camera.bntx.zs";
    case STATS_MEALS: return "UI/Tex/Icon/Item_Cook_A_01.bntx.zs";
    case STATS_ELIXIRS: return "UI/Tex/Icon/Item_Cook_C_17_AttackUp.bntx.zs";
    case STATS_SIMPLE: return "UI/Tex/Icon/Item_Roast_03.bntx.zs";
    case STATS_DUBIOUS: return "UI/Tex/Icon/Item_Cook_O_01.bntx.zs";
    case STATS_DISTANCE:
    case STATS_DIST_SKY:
    case STATS_DIST_DEPTHS: return "UI/Tex/Icon/Obj_TreasureMap_00.bntx.zs";
    case STATS_HEARTS: return "UI/Tex/Icon/Obj_HeartUtuwa_A_01.bntx.zs";
    case STATS_STAMINA: return "UI/Tex/Icon/Obj_StaminaUtuwa_A_01.bntx.zs";
    }
    return nullptr;
}

extern "C" void ach_icon_predecode(const StatsAch *a) {
    const char *path = icon_romfs_path(a);
    if (!path || !*path) return;
    plat_mutex_lock(&g_predecode_lock);
    for (int i = 0; i < g_npredecoded; i++) {
        if (g_predecoded[i].path && !strcmp(g_predecoded[i].path, path)) {
            plat_mutex_unlock(&g_predecode_lock);
            return;
        }
    }
    plat_mutex_unlock(&g_predecode_lock);

    uint32_t w = 0, h = 0;
    uint8_t *rgba = decode_bntx_zs(path, &w, &h);
    if (!rgba) return;

    plat_mutex_lock(&g_predecode_lock);
    for (int i = 0; i < g_npredecoded; i++) {
        if (g_predecoded[i].path && !strcmp(g_predecoded[i].path, path)) {
            plat_mutex_unlock(&g_predecode_lock);
            free(rgba);
            return;
        }
    }
    if (g_npredecoded >= MAX_PREDECODED) {
        free(g_predecoded[0].rgba);
        memmove(&g_predecoded[0], &g_predecoded[1], (size_t)(g_npredecoded - 1) * sizeof g_predecoded[0]);
        g_npredecoded--;
    }
    g_predecoded[g_npredecoded++] = {path, rgba, w, h};
    plat_mutex_unlock(&g_predecode_lock);
}

static uint8_t *take_predecoded(const char *path, uint32_t *out_w, uint32_t *out_h) {
    plat_mutex_lock(&g_predecode_lock);
    for (int i = 0; i < g_npredecoded; i++) {
        if (g_predecoded[i].path && !strcmp(g_predecoded[i].path, path)) {
            uint8_t *rgba = g_predecoded[i].rgba;
            *out_w = g_predecoded[i].w;
            *out_h = g_predecoded[i].h;
            memmove(&g_predecoded[i], &g_predecoded[i + 1],
                    (size_t)(g_npredecoded - i - 1) * sizeof g_predecoded[0]);
            g_npredecoded--;
            plat_mutex_unlock(&g_predecode_lock);
            return rgba;
        }
    }
    plat_mutex_unlock(&g_predecode_lock);
    return nullptr;
}

static ImTextureID get_icon_tex(const char *path) {
    if (!g_vk_ready || !path || !*path) return (ImTextureID)0;
    reap_pending_uploads(false);
    for (int i = 0; i < g_nslots; i++)
        if (g_slots[i].path && !strcmp(g_slots[i].path, path))
            return g_slots[i].state == 1 ? (ImTextureID)g_slots[i].ds : (ImTextureID)0;

    if (g_nslots >= MAX_ICONS) return (ImTextureID)0;
    int fc = ImGui::GetFrameCount();
    if (fc != g_upload_frame) {
        g_upload_frame = fc;
        g_uploads_this_frame = 0;
    }
    if (g_uploads_this_frame >= MAX_UPLOADS_PER_FRAME) return (ImTextureID)0;
    g_uploads_this_frame++;

    IconSlot &slot = g_slots[g_nslots++];
    slot = {};
    slot.path = path;
    uint32_t w = 0, h = 0;
    uint8_t *rgba = take_predecoded(path, &w, &h);
    if (!rgba) rgba = decode_bntx_zs(path, &w, &h);
    if (rgba && upload_rgba(rgba, w, h, slot)) {
        slot.state = 1;
    } else {
        slot.state = -1;
        rt_log("ach_icon: failed to load %s", path);
    }
    free(rgba);
    return slot.state == 1 ? (ImTextureID)slot.ds : (ImTextureID)0;
}

static ImU32 col_a(int r, int g, int b, int a, float mul) {
    int out = (int)(a * mul);
    if (out < 0) out = 0;
    if (out > 255) out = 255;
    return IM_COL32(r, g, b, out);
}

void ach_icon_draw(ImDrawList *dl, ImVec2 c, float r, const StatsAch *a, float alpha) {
    bool unlocked = a && a->unlocked != 0;
    bool major = a && a->is_major != 0;
    float round = r * 0.32f;
    ImVec2 p0(c.x - r, c.y - r), p1(c.x + r, c.y + r);

    ImU32 bg = unlocked ? (major ? col_a(46, 39, 22, 240, alpha) : col_a(34, 32, 27, 235, alpha))
                        : col_a(22, 22, 20, 225, alpha);
    ImU32 border = unlocked ? (major ? col_a(238, 202, 118, 255, alpha) : col_a(220, 184, 108, 215, alpha))
                            : col_a(76, 74, 68, 175, alpha);

    dl->AddRectFilled(p0, p1, bg, round);
    ImTextureID tex = get_icon_tex(icon_romfs_path(a));
    if (tex) {
        float inset = r * 0.10f;
        ImU32 tint = unlocked ? col_a(255, 255, 255, 255, alpha) : col_a(128, 126, 120, 175, alpha);
        dl->AddImageRounded(tex, ImVec2(p0.x + inset, p0.y + inset), ImVec2(p1.x - inset, p1.y - inset),
                            ImVec2(0, 0), ImVec2(1, 1), tint, round * 0.8f);
    } else {
        ImU32 fg = unlocked ? col_a(226, 192, 116, 235, alpha) : col_a(112, 110, 104, 180, alpha);
        float s = r * 0.45f;
        ImVec2 d[4] = {ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y), ImVec2(c.x, c.y + s), ImVec2(c.x - s, c.y)};
        dl->AddConvexPolyFilled(d, 4, fg);
    }
    dl->AddRect(p0, p1, border, round, 0, major && unlocked ? 1.8f : 1.2f);
}
