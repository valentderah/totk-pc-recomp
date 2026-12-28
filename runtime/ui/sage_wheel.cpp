// The Map-slot badge and expanded sage wheel share a four-column RGBA atlas, one column per D-pad direction.
// Both views draw initials until the local or RomFS icons are ready.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

#include "ach_icon.h"
#include "sage_wheel.h"

extern "C" {
#include "host.h"              // rt_config, rt_log
#include "platform/platform.h" // plat_exe_path, plat_file_read, plat_now_ns
#include "sage_covenant.h"
#include "ui_text.h"           // menu_text_lang
void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]);
void vk_queue_lock(void);
void vk_queue_unlock(void);
}

// ---- palette and copy
struct Rgb { float r, g, b; };
static const Rgb kInk{9, 15, 19};
static const Rgb kCream{243, 235, 214};
static const Rgb kGold{214, 187, 124};
static const Rgb kGoldBright{255, 233, 172};
static const Rgb kSlate{116, 124, 130};
static const Rgb kSlateText{146, 153, 158};   // #92999e, locked captions
static const Rgb kDarkRim{30, 36, 40};
static const Rgb kLockedIn{17, 23, 27};
static const Rgb kLockedOut{27, 33, 38};
static const Rgb kCooldownIn{8, 24, 49};
static const Rgb kCooldownOut{14, 58, 106};
static const Rgb kCooldownEdge{84, 184, 238};
static const Rgb kCooldownText{179, 229, 255};
static const Rgb kTextBright{236, 242, 236};
static const Rgb kKeyInk{60, 42, 34};         // the B badge letter on cream

struct SageDef {
    UiTextId name, title;
    Rgb colour;                        // measured from the v1.4.3 Vow icons
};
// Slot order is the D-pad order and the atlas column order: up Tulin/wind, right Riju/lightning, down Yunobo/fire,
// left Sidon/water.
static const SageDef kSages[SAGE_COUNT] = {
    {UI_SAGE_TULIN, UI_ACH_S_SAGE_WIND, {71, 191, 119}},
    {UI_SAGE_RIJU, UI_ACH_S_SAGE_LIGHTNING, {230, 173, 40}},
    {UI_SAGE_YUNOBO, UI_ACH_S_SAGE_FIRE, {235, 70, 70}},
    {UI_SAGE_SIDON, UI_ACH_S_SAGE_WATER, {56, 170, 251}},
};
// Wedge centre angle in degrees in screen space (y down): up -90, right 0, down 90, left 180.
static const float kDirAngle[SAGE_COUNT] = {-90.0f, 0.0f, 90.0f, 180.0f};

// The atlas has three rows. Only a ready avatar uses the luminous row.
enum { SAGE_LOCKED = 0, SAGE_UNLOCKED = 1, SAGE_READY = 2 };

// ---- small helpers
static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
static float ease_out_cubic(float t) {
    t = clamp01(t);
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}
static Rgb mix(Rgb a, Rgb b, float t) {
    return Rgb{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}
// A palette colour at alpha * fade. Everything drawn goes through this so the opening fade covers the whole wheel.
static ImU32 col(Rgb c, float alpha, float fade) {
    float a = alpha * fade;
    if (a <= 0.0f) return 0;
    if (a > 1.0f) a = 1.0f;
    int r = (int)(c.r + 0.5f), g = (int)(c.g + 0.5f), b = (int)(c.b + 0.5f);
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return IM_COL32(r, g, b, (int)(a * 255.0f + 0.5f));
}

// ---- text: AddText has no letter spacing, so caps and Chinese lines are drawn glyph by glyph.
static int utf8_len(const char *p) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x6) return 2;
    if ((c >> 4) == 0xE) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}
static float tracked_width(ImFont *font, float size, const char *s, float track) {
    float w = 0.0f;
    int n = 0;
    for (const char *p = s; *p;) {
        int len = utf8_len(p);
        w += font->CalcTextSizeA(size, FLT_MAX, 0.0f, p, p + len).x;
        if (n++) w += track;
        p += len;
    }
    return w;
}
static float tracked_draw(ImDrawList *dl, ImFont *font, float size, float x, float y, const char *s, ImU32 c, float track) {
    for (const char *p = s; *p;) {
        int len = utf8_len(p);
        dl->AddText(font, size, ImVec2(x, y), c, p, p + len);
        x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, p, p + len).x + track;
        p += len;
    }
    return x;
}
static void tracked_centered(ImDrawList *dl, ImFont *font, float size, float cx, float y, const char *s, ImU32 c,
                             float track, float max_width = FLT_MAX) {
    float w = tracked_width(font, size, s, track);
    // Fit longer translations inside the same badge or hub, keeping their vertical centre.
    if (w > max_width) {
        float ratio = max_width / w;
        y += size * (1 - ratio) * 0.5f;
        size *= ratio;
        track *= ratio;
        w = max_width;
    }
    tracked_draw(dl, font, size, cx - w * 0.5f, y, s, c, track);
}

// A filled triangle pointing along a D-pad direction (0 up, 1 right, 2 down, 3 left), centred at (x, y).
static void add_arrow(ImDrawList *dl, float x, float y, int dir, float s, ImU32 c) {
    ImVec2 a, b, d;
    switch (dir) {
    case 0: a = ImVec2(x, y - s); b = ImVec2(x - s * 0.86f, y + s * 0.68f); d = ImVec2(x + s * 0.86f, y + s * 0.68f); break;
    case 1: a = ImVec2(x + s, y); b = ImVec2(x - s * 0.68f, y - s * 0.86f); d = ImVec2(x - s * 0.68f, y + s * 0.86f); break;
    case 2: a = ImVec2(x, y + s); b = ImVec2(x - s * 0.86f, y - s * 0.68f); d = ImVec2(x + s * 0.86f, y - s * 0.68f); break;
    default: a = ImVec2(x - s, y); b = ImVec2(x + s * 0.68f, y - s * 0.86f); d = ImVec2(x + s * 0.68f, y + s * 0.86f); break;
    }
    dl->AddTriangleFilled(a, b, d, c);
}

// The D-pad glyph of the bottom hint: four gold triangles around a small rounded square.
static void add_dpad(ImDrawList *dl, float cx, float cy, float size, ImU32 fill, ImU32 ink) {
    add_arrow(dl, cx, cy - size, 0, size * 0.62f, fill);
    add_arrow(dl, cx + size, cy, 1, size * 0.62f, fill);
    add_arrow(dl, cx, cy + size, 2, size * 0.62f, fill);
    add_arrow(dl, cx - size, cy, 3, size * 0.62f, fill);
    float r = size * 0.42f;
    dl->AddRectFilled(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), fill, r * 0.35f);
    dl->AddRect(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), ink, r * 0.35f, 0, fmaxf(1.0f, size * 0.09f));
}

// A cream circular B badge with the letter in ink, as in the TotK button prompts.
static void add_b_badge(ImDrawList *dl, ImFont *font, float cx, float cy, float r, ImU32 fill, ImU32 ink) {
    dl->AddCircleFilled(ImVec2(cx, cy), r, fill, 32);
    float fs = r * 1.15f;
    ImVec2 sz = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, "B");
    dl->AddText(font, fs, ImVec2(cx - sz.x * 0.5f, cy - sz.y * 0.5f), ink, "B");
}

// ---- the icon atlas: CPU pixels and one Vulkan texture
enum { SAGE_ATLAS_W = 768, SAGE_ATLAS_H = 576, SAGE_ATLAS_CELL = 192, SAGE_ATLAS_COLS = 4, SAGE_ATLAS_ROWS = 3 };
static const uint32_t kAtlasBytes = (uint32_t)SAGE_ATLAS_W * SAGE_ATLAS_H * 4;

static int g_atlas_bad_logged, g_atlas_tex_logged;
static uint64_t g_atlas_retry_ns;
static PlatThread *g_atlas_worker;
static uint8_t *g_atlas_result;   // the render thread takes ownership only after joining the worker

static VkDevice g_dev;
static VkImage g_image;
static VkDeviceMemory g_image_mem;
static VkImageView g_view;
static VkSampler g_sampler;
static VkDescriptorSet g_set;        // the ImTextureID the icons are drawn with

// Use the inventory's Vow and Solemn Vow icons, in D-pad order. The locked row shares the Vow silhouette.
static uint8_t *atlas_from_romfs(void) {
    static const char *const tribes[] = {"Rito", "Gerudo", "Goron", "Zora"};
    uint8_t *atlas = (uint8_t *)calloc(1, kAtlasBytes);
    if (!atlas) return nullptr;
    for (int col = 0; col < SAGE_ATLAS_COLS; col++) {
        for (int row = SAGE_UNLOCKED; row <= SAGE_READY; row++) {
            char path[80];
            snprintf(path, sizeof path, "UI/Tex/Icon/Obj_SageSoul%s_%s.bntx.zs", row == SAGE_READY ? "Plus" : "", tribes[col]);
            uint32_t w, h;
            uint8_t *icon = romfs_icon_rgba(path, &w, &h);
            if (!icon) {
                free(atlas);
                return nullptr;
            }
            // Keep the native 144 px emblems at full resolution and fit larger texture packs into the same cells.
            const unsigned size = 144, pad = (SAGE_ATLAS_CELL - size) / 2;
            for (unsigned y = 0; y < size; y++) {
                size_t offset = (y + pad) * SAGE_ATLAS_W + col * SAGE_ATLAS_CELL + pad;
                uint8_t *locked = atlas + 4 * offset;
                uint8_t *dest = locked + 4 * row * SAGE_ATLAS_CELL * SAGE_ATLAS_W;
                const uint8_t *src = icon + 4 * (y * h / size) * w;
                for (unsigned x = 0; x < size; x++) {
                    const uint8_t *pixel = src + 4 * (x * w / size);
                    memcpy(dest + 4 * x, pixel, 4);
                    if (row == SAGE_UNLOCKED) {
                        int grey = (77 * pixel[0] + 150 * pixel[1] + 29 * pixel[2]) / 256;
                        memset(locked + 4 * x, grey, 3);
                        locked[4 * x + 3] = pixel[3] * 5 / 8;
                    }
                }
            }
            free(icon);
        }
    }
    return atlas;
}

// A custom atlas takes precedence over the emblems in the player's RomFS.
static uint8_t *atlas_load_cpu(void) {
    char paths[3][PLAT_PATH_MAX + 80];
    int n = 0;
    char exe[PLAT_PATH_MAX];
    if (plat_exe_path(exe, sizeof exe)) {
        char *sep = plat_last_sep(exe);
        if (sep) {
            *sep = 0;
            snprintf(paths[n++], sizeof paths[0], "%s/sage_wheel/sage_icons_atlas.rgba", exe);
            snprintf(paths[n++], sizeof paths[0], "%s/mods/Sage Covenant Wheel/sage_wheel/sage_icons_atlas.rgba", exe);
        }
    }
    const RtConfig *cfg = rt_config();
    if (cfg && cfg->profile && cfg->profile[0] && n < 3)
        snprintf(paths[n++], sizeof paths[0], "%s/sage_wheel/sage_icons_atlas.rgba", cfg->profile);
    for (int i = 0; i < n; i++) {
        uint64_t size = 0;
        uint8_t *data = plat_file_read(paths[i], &size);
        if (!data) continue;
        if (size != kAtlasBytes) {
            if (!g_atlas_bad_logged) {
                rt_log("sage: icon atlas %s is %llu bytes, expected %u (768x576 RGBA8); skipping", paths[i],
                       (unsigned long long)size, kAtlasBytes);
                g_atlas_bad_logged = 1;
            }
            free(data);
            continue;
        }
        rt_log("sage: icon atlas loaded from %s (%dx%d RGBA8, straight alpha)", paths[i], SAGE_ATLAS_W, SAGE_ATLAS_H);
        return data;
    }
    uint8_t *atlas = atlas_from_romfs();
    rt_log("sage: %s", atlas ? "loaded Vow icons from RomFS" : "icons unavailable; drawing vector emblems");
    return atlas;
}

static void atlas_load_worker(void *) {
    g_atlas_result = atlas_load_cpu();
}

static uint32_t memory_type_index(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

// Uploads the atlas as a device-local RGBA8 image (the cells carry straight alpha; the format matches the font
// atlas) and registers a linear/clamp sampler and view with the ImGui Vulkan backend.
static int atlas_texture_up(const MenuTarget *t, const uint8_t *pixels) {
    const VkDevice dev = t->device;
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(t->phys, &mp);

    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory image_mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo mai = {};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    // Destroy everything made so far (the atlas descriptor and the committed globals only appear after AddTexture
    // succeeds, so a failure leaves the previous state alone) and return 0.
    auto fail = [&]() -> int {
        if (pool) vkDestroyCommandPool(dev, pool, NULL);
        if (staging) vkDestroyBuffer(dev, staging, NULL);
        if (staging_mem) vkFreeMemory(dev, staging_mem, NULL);
        if (view) vkDestroyImageView(dev, view, NULL);
        if (sampler) vkDestroySampler(dev, sampler, NULL);
        if (image) vkDestroyImage(dev, image, NULL);
        if (image_mem) vkFreeMemory(dev, image_mem, NULL);
        if (!g_atlas_tex_logged) {
            g_atlas_tex_logged = 1;
            rt_log("sage: icon atlas texture upload failed; drawing vector emblems");
        }
        return 0;
    };

    // Staging buffer holding the raw pixels.
    VkBufferCreateInfo bci = {};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = kAtlasBytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(dev, &bci, NULL, &staging) != VK_SUCCESS) return fail();
    vkGetBufferMemoryRequirements(dev, staging, &req);
    uint32_t mt = memory_type_index(&mp, req.memoryTypeBits,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == UINT32_MAX) return fail();
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mt;
    if (vkAllocateMemory(dev, &mai, NULL, &staging_mem) != VK_SUCCESS) return fail();
    if (vkBindBufferMemory(dev, staging, staging_mem, 0) != VK_SUCCESS) return fail();
    {
        void *mapped = NULL;
        if (vkMapMemory(dev, staging_mem, 0, kAtlasBytes, 0, &mapped) != VK_SUCCESS || !mapped) return fail();
        memcpy(mapped, pixels, kAtlasBytes);
        vkUnmapMemory(dev, staging_mem);
    }

    // The sampled image: TRANSFER_DST | SAMPLED, one level, RGBA8 UNORM.
    VkImageCreateInfo ici = {};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent.width = SAGE_ATLAS_W;
    ici.extent.height = SAGE_ATLAS_H;
    ici.extent.depth = 1;
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev, &ici, NULL, &image) != VK_SUCCESS) return fail();
    vkGetImageMemoryRequirements(dev, image, &req);
    mt = memory_type_index(&mp, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt == UINT32_MAX) mt = memory_type_index(&mp, req.memoryTypeBits, 0);
    if (mt == UINT32_MAX) return fail();
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mt;
    if (vkAllocateMemory(dev, &mai, NULL, &image_mem) != VK_SUCCESS) return fail();
    if (vkBindImageMemory(dev, image, image_mem, 0) != VK_SUCCESS) return fail();

    // One upload command buffer: copy the pixels, then move the image to SHADER_READ_ONLY.
    VkCommandPoolCreateInfo cpci = {};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    cpci.queueFamilyIndex = t->queue_family;
    if (vkCreateCommandPool(dev, &cpci, NULL, &pool) != VK_SUCCESS) return fail();
    VkCommandBufferAllocateInfo cbai = {};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(dev, &cbai, &cb) != VK_SUCCESS) return fail();
    VkCommandBufferBeginInfo cbbi = {};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &cbbi) != VK_SUCCESS) return fail();
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                         &barrier);
    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width = SAGE_ATLAS_W;
    region.imageExtent.height = SAGE_ATLAS_H;
    region.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(cb, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL,
                         1, &barrier);
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) return fail();
    {
        VkSubmitInfo si = {};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        // Only the submit needs the queue lock. Wait for the upload before releasing its staging resources.
        VkFenceCreateInfo fci = {};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence done;
        if (vkCreateFence(dev, &fci, NULL, &done) != VK_SUCCESS) return fail();
        vk_queue_lock();
        VkResult r = vkQueueSubmit(t->queue, 1, &si, done);
        vk_queue_unlock();
        if (r == VK_SUCCESS) {
            r = vkWaitForFences(dev, 1, &done, VK_TRUE, UINT64_MAX);
            if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST) {
                // A failed host wait can leave the upload in flight.
                vk_queue_lock();
                r = vkQueueWaitIdle(t->queue);
                vk_queue_unlock();
            }
        }
        vkDestroyFence(dev, done, NULL);
        if (r != VK_SUCCESS) return fail();
    }
    cb = VK_NULL_HANDLE;   // freed with the pool below
    vkDestroyCommandPool(dev, pool, NULL);
    pool = VK_NULL_HANDLE;
    vkDestroyBuffer(dev, staging, NULL);
    staging = VK_NULL_HANDLE;
    vkFreeMemory(dev, staging_mem, NULL);
    staging_mem = VK_NULL_HANDLE;

    VkImageViewCreateInfo ivci = {};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(dev, &ivci, NULL, &view) != VK_SUCCESS) return fail();

    VkSamplerCreateInfo sci = {};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.compareEnable = VK_FALSE;
    sci.compareOp = VK_COMPARE_OP_ALWAYS;
    sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    sci.unnormalizedCoordinates = VK_FALSE;
    if (vkCreateSampler(dev, &sci, NULL, &sampler) != VK_SUCCESS) return fail();

    {
        VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!set) return fail();
        g_dev = dev;
        g_image = image;
        g_image_mem = image_mem;
        g_view = view;
        g_sampler = sampler;
        g_set = set;
    }
    return 1;
}

extern "C" void sage_wheel_vk_reset(void) {
    if (g_atlas_worker) {
        plat_thread_join(g_atlas_worker);
        g_atlas_worker = nullptr;
        free(g_atlas_result);
        g_atlas_result = nullptr;
    }
    if (g_set) {
        ImGui_ImplVulkan_RemoveTexture(g_set);
        g_set = VK_NULL_HANDLE;
    }
    if (g_view) {
        vkDestroyImageView(g_dev, g_view, NULL);
        g_view = VK_NULL_HANDLE;
    }
    if (g_sampler) {
        vkDestroySampler(g_dev, g_sampler, NULL);
        g_sampler = VK_NULL_HANDLE;
    }
    if (g_image) {
        vkDestroyImage(g_dev, g_image, NULL);
        g_image = VK_NULL_HANDLE;
    }
    if (g_image_mem) {
        vkFreeMemory(g_dev, g_image_mem, NULL);
        g_image_mem = VK_NULL_HANDLE;
    }
    g_dev = VK_NULL_HANDLE;
    g_atlas_retry_ns = 0;   // the next back end gets another try at once
}

// ---- drawing
// Scaled geometry and shared state of one frame. R/r/hub and all sizes below are already multiplied by the current
// scale (including the opening animation).
struct Ui {
    ImDrawList *dl;
    ImFont *font;
    float scale, cx, cy;
    float R, r, hub;
    float screen_w, screen_h;
    bool cjk;
    bool atlas;
    ImTextureID atlas_tex;
    int flash;                      // the sage whose direction was just pressed, -1 none
    SageSlotState slot[SAGE_COUNT];
};
static bool cooling(const SageSlotState &s) { return s.unlocked && s.summoned && s.cooldown > 0.0f; }

static int atlas_row(const SageSlotState &s) {
    if (!s.unlocked) return SAGE_LOCKED;
    return s.summoned && s.ready && !cooling(s) ? SAGE_READY : SAGE_UNLOCKED;
}

static const char *status_label(const SageSlotState &s) {
    if (!s.unlocked) return menu_text(UI_SAGE_LOCKED);
    if (!s.summoned) return menu_text(UI_SAGE_DISMISSED);
    if (cooling(s)) return menu_text(UI_SAGE_COOLDOWN);
    return menu_text(s.ready ? UI_SAGE_READY : UI_SAGE_UNAVAILABLE);
}

// Full-screen ink veil. The frozen native wheel sits around the screen centre (radius about 0.22 H at y == 0.39 H,
// inside 1.1 R of the centre) and must not show through the gaps between our wedges or while the wheel fades in, so
// the middle is darkened in steps until it is effectively opaque; the corners keep the game image faintly visible,
// as in the mockup.
static void draw_backdrop(const Ui &u, float veil) {
    ImDrawList *dl = u.dl;
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(u.screen_w, u.screen_h), IM_COL32(3, 7, 10, (int)(206.0f * veil + 0.5f)));
    for (int k = 0; k < 14; k++) {
        float rr = u.R * (2.10f - 1.05f * (float)k / 13.0f);
        dl->AddCircleFilled(ImVec2(u.cx, u.cy), rr, col(kInk, 0.14f * veil, 1.0f), 64);
    }
}

// The ornament behind the wedges: a faint ring, 72 tick marks that leave the cardinals and diagonals clear, and a
// gold diamond at each diagonal.
static void draw_ornament(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    dl->AddCircle(ImVec2(u.cx, u.cy), u.R + 6.0f * sc, col(kGold, 0.18f, fade), 128, fmaxf(1.0f, 1.2f * sc));
    dl->AddCircle(ImVec2(u.cx, u.cy), u.r - 4.0f * sc, col(kGold, 0.12f, fade), 96, fmaxf(1.0f, 1.0f * sc));
    for (int k = 0; k < 72; k++) {
        float deg = (float)k * 5.0f;
        float off = fabsf(fmodf(deg + 22.5f, 45.0f) - 22.5f);   // distance to the nearest multiple of 45 degrees
        if (off < 14.0f) continue;
        float a = deg * (3.14159265358979323846f / 180.0f);
        float c = cosf(a), s = sinf(a);
        dl->AddLine(ImVec2(u.cx + c * (u.R + 6.0f * sc), u.cy + s * (u.R + 6.0f * sc)),
                    ImVec2(u.cx + c * (u.R + 11.0f * sc), u.cy + s * (u.R + 11.0f * sc)), col(kGold, 0.18f, fade),
                    fmaxf(1.0f, 1.1f * sc));
    }
    for (int k = 0; k < 4; k++) {
        float a = (45.0f + 90.0f * (float)k) * (3.14159265358979323846f / 180.0f);
        float x = u.cx + cosf(a) * (u.R + 6.0f * sc), y = u.cy + sinf(a) * (u.R + 6.0f * sc);
        float r = 4.8f * sc;
        dl->AddQuadFilled(ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImVec2(x - r, y), col(kGold, 0.59f, fade));
    }
}

// A filled annular sector with a radial colour gradient (colour at r -> colour at R), built as a triangle strip so
// every vertex carries its own colour. Vector prims use the font atlas's white pixel, like AddConvexPolyFilled.
static void add_wedge_fill(ImDrawList *dl, float cx, float cy, float r0, float r1, float a0, float a1, ImU32 c0, ImU32 c1,
                           int segs) {
    if (!((c0 | c1) & IM_COL32_A_MASK)) return;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();   // the white pixel of the bound font atlas
    dl->PrimReserve(segs * 6, (segs + 1) * 2);
    const unsigned int base = dl->_VtxCurrentIdx;
    for (int i = 0; i <= segs; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)segs;
        float c = cosf(a), s = sinf(a);
        dl->PrimWriteVtx(ImVec2(cx + c * r0, cy + s * r0), uv, c0);
        dl->PrimWriteVtx(ImVec2(cx + c * r1, cy + s * r1), uv, c1);
    }
    for (int i = 0; i < segs; i++) {
        ImDrawIdx v = (ImDrawIdx)(base + (unsigned int)i * 2u);
        dl->PrimWriteIdx(v);
        dl->PrimWriteIdx((ImDrawIdx)(v + 1));
        dl->PrimWriteIdx((ImDrawIdx)(v + 2));
        dl->PrimWriteIdx((ImDrawIdx)(v + 2));
        dl->PrimWriteIdx((ImDrawIdx)(v + 1));
        dl->PrimWriteIdx((ImDrawIdx)(v + 3));
    }
}

static void add_arc_stroke(ImDrawList *dl, float cx, float cy, float radius, float a0, float a1, ImU32 c, float thickness) {
    if ((c & IM_COL32_A_MASK) == 0) return;
    dl->PathArcTo(ImVec2(cx, cy), radius, a0, a1, 40);
    dl->PathStroke(c, 0, thickness);
}

// A soft glow around an arc: several strokes of decreasing width and increasing alpha, the cheap ImGui equivalent of
// a blurred stroke. Drawn before the wedge body so only the part outside the rim shows.
static void add_glow_arc(ImDrawList *dl, float cx, float cy, float radius, float a0, float a1, Rgb rgb, float strength,
                         float fade, float width) {
    static const float kW[5] = {3.6f, 2.8f, 2.1f, 1.5f, 1.0f};
    static const float kA[5] = {0.07f, 0.11f, 0.17f, 0.26f, 0.40f};
    for (int k = 0; k < 5; k++)
        add_arc_stroke(dl, cx, cy, radius, a0, a1, col(rgb, kA[k] * strength, fade), width * kW[k]);
}

// Vector medallion used when the atlas is missing or failed to upload: an element-tinted disc with the sage's
// initial, a rim and (for a ready sage) glow rings. Keeps the screen readable without any game-derived texture.
static void add_fallback_emblem(const Ui &u, int i, int state, float x, float y, float cell, float fade, float pulse) {
    ImDrawList *dl = u.dl;
    const Rgb colour = kSages[i].colour;
    const float rad = cell * 0.30f;
    const float ring_w = fmaxf(1.2f, cell * 0.016f);
    if (state == SAGE_READY) {
        float pa = 0.85f + 0.15f * pulse;
        dl->AddCircleFilled(ImVec2(x, y), rad * 1.30f, col(mix(kGoldBright, colour, 0.30f), 0.10f * pa, fade), 48);
        dl->AddCircleFilled(ImVec2(x, y), rad * 1.14f, col(mix(kGoldBright, colour, 0.30f), 0.18f * pa, fade), 48);
    }
    Rgb inner, rim;
    if (state == SAGE_LOCKED) {
        inner = kLockedOut;
        rim = kSlateText;
    } else if (state == SAGE_UNLOCKED) {
        inner = mix(kInk, colour, 0.22f);
        rim = mix(colour, kCream, 0.34f);
    } else {
        inner = mix(kInk, colour, 0.42f);
        rim = kGoldBright;
    }
    dl->AddCircleFilled(ImVec2(x, y), rad, col(inner, 0.96f, fade), 48);
    dl->AddCircle(ImVec2(x, y), rad, col(rim, state == SAGE_LOCKED ? 0.55f : 0.90f, fade), 48, ring_w);
    dl->AddCircle(ImVec2(x, y), rad * 0.74f, col(rim, 0.30f, fade), 40, fmaxf(1.0f, cell * 0.008f));
    if (state == SAGE_READY) {
        float halo = 0.55f + 0.35f * pulse;
        dl->AddCircle(ImVec2(x, y), rad * 1.18f, col(kGoldBright, halo, fade), 56, fmaxf(1.0f, cell * 0.011f));
    }
    const char *txt = menu_text(kSages[i].name);
    const char *end = txt + utf8_len(txt);
    float fs = cell * 0.44f;
    ImVec2 sz = u.font->CalcTextSizeA(fs, FLT_MAX, 0.0f, txt, end);
    ImU32 tc = state == SAGE_LOCKED ? col(kSlateText, 0.95f, fade) : col(kCream, 0.96f, fade);
    dl->AddText(u.font, fs, ImVec2(x - sz.x * 0.5f, y - sz.y * 0.5f), tc, txt, end);
}

// One wedge: glow, radial fill, rims and ornament arcs, halo rings and the atlas cell (or the vector medallion).
static void draw_wedge(const Ui &u, int i, float fade, float pulse, bool compact) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const SageSlotState &slot = u.slot[i];
    const int state = atlas_row(slot);
    const bool on_cooldown = cooling(slot);
    const Rgb colour = kSages[i].colour;
    const float mid = kDirAngle[i] * (3.14159265358979323846f / 180.0f);
    const float half = 41.0f * (3.14159265358979323846f / 180.0f);   // 82 degree span, 4 degree gap each side
    const float a0 = mid - half, a1 = mid + half;

    Rgb c_in, c_out, rim;
    float fill_a, rim_a, outer_w;
    if (state == SAGE_LOCKED) {
        c_in = kLockedIn;
        c_out = kLockedOut;
        fill_a = 0.91f;
        rim = mix(kSlate, kDarkRim, 0.25f);
        rim_a = 0.59f;
        outer_w = 2.0f * sc;
    } else if (state == SAGE_UNLOCKED) {
        c_in = mix(kInk, colour, 0.08f);
        c_out = mix(kInk, colour, 0.28f);
        fill_a = 0.89f;
        rim = mix(colour, kCream, 0.34f);
        rim_a = 0.75f;
        outer_w = 2.0f * sc;
    } else {
        c_in = mix(kInk, colour, 0.36f);
        c_out = mix(colour, kInk, 0.08f);
        fill_a = 0.96f;
        rim = kGoldBright;
        rim_a = 0.80f + 0.20f * pulse;
        outer_w = 3.2f * sc;
    }
    const bool casting = u.flash == i && state == SAGE_READY;

    if (state == SAGE_READY) {
        Rgb glow = casting ? kGoldBright : mix(kGoldBright, colour, 0.30f);
        float strength = casting ? 1.0f : 0.85f + 0.15f * pulse;
        add_glow_arc(dl, u.cx, u.cy, u.R + 2.0f * sc, a0, a1, glow, strength, fade, 9.0f * sc);
        add_arc_stroke(dl, u.cx, u.cy, u.r + 3.0f * sc, a0 + 2.0f * (3.14159265358979323846f / 180.0f),
                       a1 - 2.0f * (3.14159265358979323846f / 180.0f),
                       col(mix(kGoldBright, colour, 0.30f), 0.59f * strength, fade), 4.0f * sc);
    }

    add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, a0, a1, col(c_in, fill_a, fade), col(c_out, fill_a, fade), 32);
    if (on_cooldown) {
        // The dark sector shrinks clockwise, revealing the element colour. Its outer arc is also visible
        // on the small Map-slot badge, where there is no room for a numeric timer.
        const float edge = a1 - (a1 - a0) * clamp01(slot.remaining_fraction);
        rim = mix(kCooldownOut, kCooldownEdge, 0.42f);
        if (edge < a1) {
            add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, edge, a1, col(kCooldownIn, 1, fade), col(kCooldownOut, 1, fade), 32);
            const float width = (compact ? 13.0f : 7.0f) * sc;
            add_arc_stroke(dl, u.cx, u.cy, u.R - width, edge, a1, col(kCooldownEdge, 1, fade), width);
        }
    }
    if (casting) {
        // A little gold lift over the fill so the cast direction reads brighter without leaving its state.
        add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, a0, a1, col(kGoldBright, 0.05f, fade), col(kGoldBright, 0.08f, fade), 32);
        rim_a = fmaxf(rim_a, 0.95f);
    }

    // Rims: outer arc, the two radial edges, the inner arc, and the fine ornament arc just inside the outer one.
    add_arc_stroke(dl, u.cx, u.cy, u.R, a0, a1, col(rim, rim_a, fade), outer_w);
    dl->AddLine(ImVec2(u.cx + cosf(a0) * u.r, u.cy + sinf(a0) * u.r), ImVec2(u.cx + cosf(a0) * u.R, u.cy + sinf(a0) * u.R),
                col(rim, rim_a, fade), outer_w);
    dl->AddLine(ImVec2(u.cx + cosf(a1) * u.r, u.cy + sinf(a1) * u.r), ImVec2(u.cx + cosf(a1) * u.R, u.cy + sinf(a1) * u.R),
                col(rim, rim_a, fade), outer_w);
    add_arc_stroke(dl, u.cx, u.cy, u.r, a0, a1, col(rim, rim_a * 0.55f, fade), 1.6f * sc);
    if (!on_cooldown)
        add_arc_stroke(dl, u.cx, u.cy, u.R - 7.0f * sc, a0, a1, col(state == SAGE_LOCKED ? kSlate : kGold,
                                                                   state == SAGE_READY ? 0.51f : 0.24f, fade),
                       1.1f * sc);
    if (casting) add_arc_stroke(dl, u.cx, u.cy, u.R + 1.5f * sc, a0, a1, col(kGoldBright, 0.92f, fade), fmaxf(2.0f, 4.0f * sc));

    // Halo rings and the icon cell at the middle of the wedge radius.
    const float icon_radius = compact ? u.R * 0.58f : (u.R + u.r) * 0.5f - 7.0f * sc;
    const float ix = u.cx + cosf(mid) * icon_radius;
    const float cy = u.cy + sinf(mid) * icon_radius;
    const bool timer = on_cooldown && !compact;
    const float iy = cy - (timer ? 22.0f * sc : 0.0f);
    float cell = (state == SAGE_READY ? 198.0f : 170.0f) * sc;
    if (compact) cell = u.R * 0.92f;
    if (timer) cell = 144.0f * sc;
    if (!compact && state == SAGE_READY) {
        float hr = cell * (160.0f / 192.0f) * 0.62f;
        dl->AddCircle(ImVec2(ix, iy), hr, col(kGoldBright, 0.55f + 0.35f * pulse, fade), 64, fmaxf(1.0f, 1.8f * sc));
        dl->AddCircle(ImVec2(ix, iy), hr + 6.0f * sc, col(colour, 0.35f, fade), 64, fmaxf(1.0f, 1.2f * sc));
        cell *= 1.0f + 0.02f * pulse;   // the emblem breathes 1.00 -> 1.02
    }
    if (u.atlas && u.atlas_tex) {
        const float u0 = (float)i / (float)SAGE_ATLAS_COLS;
        const float v0 = (float)state / (float)SAGE_ATLAS_ROWS;
        const ImVec2 uv_min(u0, v0);
        const ImVec2 uv_max(u0 + 1.0f / (float)SAGE_ATLAS_COLS, v0 + 1.0f / (float)SAGE_ATLAS_ROWS);
        const float half_cell = cell * 0.5f;
        dl->AddImage(u.atlas_tex, ImVec2(ix - half_cell, iy - half_cell), ImVec2(ix + half_cell, iy + half_cell), uv_min,
                     uv_max, IM_COL32(255, 255, 255, (int)(255.0f * fade + 0.5f)));
    } else {
        add_fallback_emblem(u, i, state, ix, iy, cell, fade, pulse);
    }
    if (timer) {
        char seconds[24];
        snprintf(seconds, sizeof seconds, menu_text(UI_SAGE_SECONDS), ceilf(slot.cooldown));
        tracked_centered(dl, u.font, 36.0f * sc, ix, cy + 30.0f * sc, seconds, col(kCooldownText, 1, fade), 0, 126 * sc);
    }
}

// The hub: a calm default or the sage of the flashed direction, with its tag, name, title and four element dots.
static void draw_hub(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const float hx = u.cx, hy = u.cy;
    dl->AddCircle(ImVec2(hx, hy), u.hub + 7.0f * sc, col(kGold, 0.27f, fade), 96, fmaxf(1.0f, 1.2f * sc));
    dl->AddCircleFilled(ImVec2(hx, hy), u.hub, col(kInk, 0.96f, fade), 96);
    dl->AddCircle(ImVec2(hx, hy), u.hub, col(kGold, 0.88f, fade), 96, fmaxf(1.5f, 2.4f * sc));
    dl->AddCircle(ImVec2(hx, hy), u.hub - 6.0f * sc, col(kGold, 0.27f, fade), 96, fmaxf(1.0f, 1.0f * sc));

    const bool target = u.flash >= 0 && u.flash < SAGE_COUNT;
    const int state = target ? atlas_row(u.slot[u.flash]) : -1;
    const bool locked = target && state == SAGE_LOCKED;
    const Rgb colour = target ? (locked ? kSlate : kSages[u.flash].colour) : kGold;

    const char *tag, *name, *title;
    float tag_fs, tag_tr, name_fs, name_tr, title_fs, title_tr;
    Rgb name_rgb, title_rgb;
    if (target) {
        tag = state == SAGE_READY ? menu_text(UI_SAGE_SELECTED) : status_label(u.slot[u.flash]);
        name = menu_text(kSages[u.flash].name);
        if (locked) {
            title = menu_text(UI_SAGE_NO_VOW);
            title_fs = (u.cjk ? 13.5f : 13.0f) * sc;
            title_tr = (u.cjk ? 0.8f : 0.4f) * sc;
        } else {
            title = menu_text(kSages[u.flash].title);
            title_fs = (u.cjk ? 17.4f : 14.0f) * sc;
            title_tr = (u.cjk ? 2.64f : 1.6f) * sc;
        }
        name_fs = (u.cjk ? 39.6f : 34.0f) * sc;
        name_tr = (u.cjk ? 3.6f : 1.2f) * sc;
        name_rgb = locked ? kSlateText : kCream;
        title_rgb = locked ? kSlateText : mix(kGold, kCream, 0.45f);
    } else {
        tag = menu_text(UI_SAGE_TITLE);
        name = menu_text(UI_SAGE_CHOOSE);
        title = menu_text(UI_SAGE_HINT);
        name_fs = (u.cjk ? 32.0f : 20.0f) * sc;
        name_tr = (u.cjk ? 3.0f : 0.4f) * sc;
        title_fs = (u.cjk ? 17.4f : 13.0f) * sc;
        title_tr = (u.cjk ? 2.64f : 2.2f) * sc;
        name_rgb = kCream;
        title_rgb = mix(kGold, kCream, 0.45f);
    }
    tag_fs = (u.cjk ? 15.0f : 12.0f) * sc;
    tag_tr = (u.cjk ? 2.4f : 2.8f) * sc;

    tracked_centered(dl, u.font, tag_fs, hx, hy - 69.6f * sc, tag, col(locked ? kSlateText : kGoldBright, 0.92f, fade), tag_tr, 144 * sc);
    dl->AddLine(ImVec2(hx - 31.2f * sc, hy - 40.8f * sc), ImVec2(hx + 31.2f * sc, hy - 40.8f * sc),
                col(colour, locked ? 0.5f : 0.75f, fade), fmaxf(1.0f, 1.68f * sc));
    tracked_centered(dl, u.font, name_fs, hx, hy - 32.4f * sc, name, col(name_rgb, 1.0f, fade), name_tr, 186 * sc);
    tracked_centered(dl, u.font, title_fs, hx, hy + 26.4f * sc, title, col(title_rgb, 0.92f, fade), title_tr, 166 * sc);
    for (int i = 0; i < SAGE_COUNT; i++) {
        float x = hx + ((float)i - 1.5f) * 15.6f * sc;
        float r = 3.12f * sc;
        bool on = target && i == u.flash && !locked;
        dl->AddCircleFilled(ImVec2(x, hy + 62.4f * sc), r, col(kSages[i].colour, on ? 1.0f : 0.37f, fade), 16);
    }
}

// Each caption pairs the direction and name with the current skill status.
static void draw_captions(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const float sub_fs = (u.cjk ? 23.0f : 21.0f) * sc, sub_tr = (u.cjk ? 1.8f : 0.5f) * sc;
    const float arrow_s = 9.0f * sc, gap = 10.8f * sc;
    const float deg = 3.14159265358979323846f / 180.0f;
    for (int i = 0; i < SAGE_COUNT; i++) {
        const SageSlotState &slot = u.slot[i];
        const bool locked = !slot.unlocked;
        const Rgb colour = kSages[i].colour;
        const char *name = menu_text(kSages[i].name);
        const char *status = status_label(slot);
        const float a = kDirAngle[i] * deg;
        const float r_cap = u.R + ((i == 0 || i == 2) ? 55.0f : 91.0f) * sc;
        const float cxp = u.cx + cosf(a) * r_cap, cyp = u.cy + sinf(a) * r_cap;
        const float width = tracked_width(u.font, 34.8f * sc, name, 2.4f * sc);
        const float fit = fminf(1.0f, 138 * sc / width);
        const float name_fs = 34.8f * sc * fit, name_tr = 2.4f * sc * fit;
        const float name_w = width * fit;
        const float total = arrow_s * 2.0f + gap + name_w;
        const ImU32 name_col = col(locked ? kSlateText : kTextBright, 1.0f, fade);
        Rgb status_colour = kSlateText;
        if (cooling(slot)) status_colour = kCooldownText;
        if (atlas_row(slot) == SAGE_READY) status_colour = mix(colour, kCream, 0.48f);
        const ImU32 arrow_col = col(locked ? kSlate : colour, 0.94f, fade);
        const float x0 = cxp - total * 0.5f;
        add_arrow(dl, x0 + arrow_s, cyp - 17.0f * sc, i, arrow_s, arrow_col);
        tracked_draw(dl, u.font, name_fs, x0 + arrow_s * 2.0f + gap,
                     cyp - 17.4f * sc - name_fs * 0.5f, name, name_col, name_tr);
        tracked_centered(dl, u.font, sub_fs, cxp, cyp + 9.0f * sc, status, col(status_colour, 1, fade), sub_tr, 162 * sc);
    }
}

// The editorial header: the title, its subtitle and a gold rule with a centre diamond. Kept compact at
// the top so the up caption of the centred wheel clears it at every height.
static void draw_header(const Ui &u, float scale, float fade) {
    ImDrawList *dl = u.dl;
    tracked_centered(dl, u.font, (u.cjk ? 60 : 42) * scale, u.cx, (u.cjk ? 12 : 20) * scale,
                     menu_text(UI_SAGE_TITLE), col(kCream, 0.97f, fade), (u.cjk ? 14 : 8) * scale, 770 * scale);
    tracked_centered(dl, u.font, 13.5f * scale, u.cx, (u.cjk ? 68 : 72) * scale, menu_text(UI_SAGE_SUBTITLE),
                     col(mix(kGold, kCream, 0.35f), 0.92f, fade), (u.cjk ? 6.4f : 5.0f) * scale, 470 * scale);
    const float ry = 94.0f * scale, near_x = 52.0f * scale, far_x = 240.0f * scale;
    dl->AddLine(ImVec2(u.cx - far_x, ry), ImVec2(u.cx - near_x, ry), col(kGold, 0.37f, fade), fmaxf(1.0f, 1.0f * scale));
    dl->AddLine(ImVec2(u.cx + near_x, ry), ImVec2(u.cx + far_x, ry), col(kGold, 0.37f, fade), fmaxf(1.0f, 1.0f * scale));
    const float dr = 4.0f * scale;
    dl->AddQuadFilled(ImVec2(u.cx, ry - dr), ImVec2(u.cx + dr, ry), ImVec2(u.cx, ry + dr), ImVec2(u.cx - dr, ry),
                      col(kGold, 0.80f, fade));
}

// The bottom hints: the D-pad glyph + "方向键 发动" (or "D-pad: cast"), a separator dot, and the B badge + "返回".
static void draw_prompts(const Ui &u, float scale, float fade) {
    ImDrawList *dl = u.dl;
    ImFont *font = u.font;
    const float fs = 22.0f * scale, tr = 1.8f * scale;
    const char *a = menu_text(UI_SAGE_DPAD);
    const char *b = menu_text(UI_SAGE_CAST);
    const char *c = menu_text(UI_SAGE_BACK);
    const float w_dpad = 40.8f * scale, w_badge = 36.0f * scale;
    const float gap = 10.8f * scale, gap2 = 9.6f * scale, big = 57.6f * scale;
    const float wa = tracked_width(font, fs, a, tr), wb = tracked_width(font, fs, b, tr), wc = tracked_width(font, fs, c, tr);
    const float total = w_dpad + gap + wa + gap2 + wb + big + w_badge + gap2 + wc;
    const float y = 1018.0f * scale;
    float x = u.cx - total * 0.5f;
    add_dpad(dl, x + w_dpad * 0.5f, y + 15.6f * scale, 12.6f * scale, col(kGold, 0.96f, fade), col(kInk, 0.96f, fade));
    x += w_dpad + gap;
    tracked_draw(dl, font, fs, x, y, a, col(kCream, 0.98f, fade), tr);
    x += wa + gap2;
    tracked_draw(dl, font, fs, x, y, b, col(kGoldBright, 0.98f, fade), tr);
    x += wb + big * 0.5f;
    tracked_centered(dl, font, fs, x, y, "·", col(kGold, 0.55f, fade), 0.0f);
    x += big * 0.5f;
    add_b_badge(dl, font, x + w_badge * 0.5f, y + 16.8f * scale, 15.6f * scale, col(kCream, 0.99f, fade), col(kKeyInk, 1.0f, fade));
    x += w_badge + gap2;
    tracked_draw(dl, font, fs, x, y, c, col(kCream, 0.98f, fade), tr);
}

// The 1.4.3 wheel sits 90 pixels above centre at 1080p. Selection moves the Map icon another seven pixels
// towards the upper left. Match the game picture rectangle even in a letterboxed or high-DPI window.
static void draw_badge(Ui u, const MenuTarget *t, bool selected) {
    int rect[4];
    gfx_fit_rect(t->image_w, t->image_h, t->width, t->height, rect);
    const float sy = rect[3] / 1080.0f;
    const float sx = t->image_w > 0 ? rect[2] * (float)t->image_h / (1080.0f * t->image_w) : sy;
    const float offset = selected ? 136.0f : 129.0f;
    u.cx -= offset * sx;
    u.cy -= (90.0f + offset) * sy;
    u.R = (selected ? 55.0f : 51.0f) * sy;
    u.r = u.R * 0.06f;
    u.scale = u.R / 200.0f;
    u.flash = -1;
    u.dl->AddCircleFilled(ImVec2(u.cx, u.cy), u.R + 2.0f * sy, col(kInk, 1, 1), 64);
    const float pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 5.34f);
    for (int i = 0; i < SAGE_COUNT; ++i) draw_wedge(u, i, 1, pulse, true);
    if (!selected) return;

    const float cx = t->width * 0.5f, cy = t->height * 0.5f + 201.0f * sy;
    const float half = (u.cjk ? 98.0f : 135.0f) * sy;
    u.dl->AddRectFilled(ImVec2(cx - half, cy - 22 * sy), ImVec2(cx + half, cy + 22 * sy),
                        col(kInk, 1, 1), 22 * sy);
    tracked_centered(u.dl, u.font, 30 * sy, cx, cy - 15 * sy, menu_text(UI_SAGE_TITLE),
                     col(kCream, 1, 1), 2 * sy, 2 * half - 26 * sy);
}

extern "C" void sage_wheel_frame(const MenuTarget *t) {
    if (!t || !t->device || !t->width || !t->height) return;
    const bool expanded = sage_covenant_ui_active();
    const int badge = sage_covenant_badge_visible();
    if (!expanded && !badge) return;
    const float scale = fminf(t->height / 1080.0f, t->width / 1100.0f);

    // File access and ASTC decoding run off the render thread. Missing icons fall back until a backend reset.
    if (g_atlas_worker && plat_thread_join_ns(g_atlas_worker, 0)) {
        g_atlas_worker = nullptr;
        if (g_atlas_result && !atlas_texture_up(t, g_atlas_result)) g_atlas_retry_ns = plat_now_ns() + 5000000000ull;
        free(g_atlas_result);
        g_atlas_result = nullptr;
    } else if (!g_set && !g_atlas_worker && plat_now_ns() >= g_atlas_retry_ns) {
        g_atlas_retry_ns = UINT64_MAX;
        g_atlas_worker = plat_thread_new(atlas_load_worker, nullptr, "sage icons");
    }

    // Opening: 120 ms ease-out scale 0.94 -> 1.0 and alpha 0 -> 1; the captions, hub, title and hints follow 40 ms
    // later. The ink veil is at full strength from the first frame so the native wheel underneath never shows during
    // the wheel's fade-in.
    const float secs = sage_covenant_ui_seconds();
    const float open = ease_out_cubic(secs / 0.12f);
    const float cap = ease_out_cubic((secs - 0.04f) / 0.12f);
    const float veil = 1.0f;
    const float pulse = 0.5f + 0.5f * sinf(secs * (2.0f * 3.14159265358979323846f * 0.85f));   // ready pulse: 0.85 Hz
    const float sc = scale * (0.94f + 0.06f * open);

    Ui u = {};
    u.dl = ImGui::GetForegroundDrawList();
    u.font = ImGui::GetFont();
    u.scale = sc;
    u.cx = (float)t->width * 0.5f;
    u.cy = (float)t->height * 0.5f;
    u.R = 330.0f * sc;
    u.r = 138.0f * sc;
    u.hub = 110.0f * sc;
    u.screen_w = (float)t->width;
    u.screen_h = (float)t->height;
    const char *lang = menu_text_lang();
    u.cjk = !strcmp(lang, "zh-Hans") || !strcmp(lang, "ja") || !strcmp(lang, "ko");
    u.atlas = g_set != VK_NULL_HANDLE;
    u.atlas_tex = (ImTextureID)(uintptr_t)g_set;
    const int dir = sage_covenant_ui_dir();
    u.flash = dir >= SAGE_DIR_UP && dir <= SAGE_DIR_LEFT ? dir - 1 : -1;
    sage_covenant_slots(u.slot);
    // Smooth arcs and fills for the whole frame (the perf overlay and toasts drawn after share this list).
    u.dl->Flags |= ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedFill;
    if (!expanded) {
        draw_badge(u, t, badge == 2);
        return;
    }

    draw_backdrop(u, veil);
    draw_ornament(u, open);
    for (int i = 0; i < SAGE_COUNT; i++) draw_wedge(u, i, open, pulse, false);
    draw_hub(u, cap);
    draw_captions(u, cap);
    draw_header(u, scale, cap);
    draw_prompts(u, scale, cap);
}
