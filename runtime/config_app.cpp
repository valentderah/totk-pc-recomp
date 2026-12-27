// totk --config: the settings menu (ui/menu.cpp) in its own window, before the game boots.
// Shares the same menu UI, option rows, search, translations and cfg.c save path as the in-game F1 overlay.
// Initializes Vulkan in resilient SDR mode (ignoring TOTK_HDR, TOTK_VK_VALIDATION, and unavailable GPU overrides)
// so players can always open the configurator and recover from broken display/GPU settings.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include "imgui.h"

extern "C" {
#include "cfg.h"
#include "config_app.h"
#include "gfx.h"
#ifdef _WIN32
#include "input_win.h"
#else
#include "input_sdl.h"
void folder_pick_set_sdl_window(SDL_Window *win);
#endif
#include "mod_settings.h"
#include "mods.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "vk_present_features.h"
void gfx_window_set_refresh(double hz);
void vk_queue_lock(void);
void vk_queue_unlock(void);
}

enum { CFG_IMAGES = 8 };

struct Gpu {
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swap = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D ext = {};
    uint32_t nimg = 0;
    VkImage images[CFG_IMAGES] = {};
    VkImageView views[CFG_IMAGES] = {};
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkSemaphore rendered[CFG_IMAGES] = {};
    VkFence fence = VK_NULL_HANDLE;
    uint8_t seen[CFG_IMAGES] = {};
};

static void tell(SDL_Window *win, const char *why) {
    rt_log("config: %s", why);
    if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "TotK Recomp", why, win);
#ifdef _WIN32
    else MessageBoxA(NULL, why, "TotK Recomp", MB_OK | MB_ICONERROR);
#else
    else fprintf(stderr, "totk: %s\n", why);
#endif
}

static void note_display(SDL_Window *win) {
    float scale = SDL_GetWindowDisplayScale(win);
    if (scale > 0) gfx_window_note_dpi((unsigned)(scale * 96.0f + 0.5f));
    SDL_DisplayID id = SDL_GetDisplayForWindow(win);
    const SDL_DisplayMode *m = id ? SDL_GetCurrentDisplayMode(id) : NULL;
    if (!m) return;
    float pd = m->pixel_density > 0 ? m->pixel_density : 1;
    gfx_window_set_monitor((int)(m->w * pd + 0.5f), (int)(m->h * pd + 0.5f));
    double hz = m->refresh_rate_denominator ? (double)m->refresh_rate_numerator / m->refresh_rate_denominator
                                             : m->refresh_rate;
    gfx_window_set_refresh(hz);
}

static void destroy_swapchain(Gpu *g) {
    if (!g->dev) return;
    vkDeviceWaitIdle(g->dev);
    if (g->fence) vkDestroyFence(g->dev, g->fence, NULL);
    if (g->acquired) vkDestroySemaphore(g->dev, g->acquired, NULL);
    for (VkSemaphore sem : g->rendered)
        if (sem) vkDestroySemaphore(g->dev, sem, NULL);
    g->fence = VK_NULL_HANDLE;
    g->acquired = VK_NULL_HANDLE;
    memset(g->rendered, 0, sizeof g->rendered);
    for (uint32_t i = 0; i < g->nimg; i++)
        if (g->views[i]) vkDestroyImageView(g->dev, g->views[i], NULL);
    memset(g->views, 0, sizeof g->views);
    memset(g->images, 0, sizeof g->images);
    g->nimg = 0;
    if (g->swap) vkDestroySwapchainKHR(g->dev, g->swap, NULL);
    g->swap = VK_NULL_HANDLE;
    memset(g->seen, 0, sizeof g->seen);
}

static void destroy_gpu(Gpu *g) {
    if (g->dev) {
        vk_queue_lock();
        vkDeviceWaitIdle(g->dev);
        vk_queue_unlock();
    }
    menu_vk_release();
    if (g->dev) {
        destroy_swapchain(g);
        if (g->pool) vkDestroyCommandPool(g->dev, g->pool, NULL);
        vkDestroyDevice(g->dev, NULL);
    }
    if (g->inst && g->surface) vkDestroySurfaceKHR(g->inst, g->surface, NULL);
    if (g->inst) vkDestroyInstance(g->inst, NULL);
    memset(g, 0, sizeof *g);
}

static int make_swapchain(Gpu *g, SDL_Window *win) {
    destroy_swapchain(g);
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(win, &pw, &ph);
    if (pw < 1 || ph < 1) return 2;
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g->phys, g->surface, &caps) != VK_SUCCESS) return 0;
    VkExtent2D ext = caps.currentExtent;
    if (ext.width == 0xFFFFFFFF) {
        ext.width = (uint32_t)pw;
        ext.height = (uint32_t)ph;
        if (ext.width < caps.minImageExtent.width) ext.width = caps.minImageExtent.width;
        if (ext.height < caps.minImageExtent.height) ext.height = caps.minImageExtent.height;
        if (ext.width > caps.maxImageExtent.width) ext.width = caps.maxImageExtent.width;
        if (ext.height > caps.maxImageExtent.height) ext.height = caps.maxImageExtent.height;
    }
    if (!ext.width || !ext.height) return 2;
    uint32_t nf = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(g->phys, g->surface, &nf, NULL) != VK_SUCCESS || !nf) return 0;
    VkSurfaceFormatKHR *formats = (VkSurfaceFormatKHR *)malloc(nf * sizeof *formats);
    if (!formats) return 0;
    VkResult fr = vkGetPhysicalDeviceSurfaceFormatsKHR(g->phys, g->surface, &nf, formats);
    if ((fr != VK_SUCCESS && fr != VK_INCOMPLETE) || !nf) {
        free(formats);
        return 0;
    }
    VkSurfaceFormatKHR pick = formats[0];
    for (uint32_t i = 0; i < nf; i++)
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            pick = formats[i];
            if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) break;
        }
    free(formats);
    uint32_t count = caps.minImageCount < 2 ? 2 : caps.minImageCount;
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > CFG_IMAGES) count = CFG_IMAGES;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    VkCompositeAlphaFlagsKHR bits = caps.supportedCompositeAlpha;
    if (!(bits & alpha))
        alpha = bits & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
              : bits & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR
                                                                 : VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    VkSwapchainCreateInfoKHR sci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = g->surface;
    sci.minImageCount = count;
    sci.imageFormat = pick.format;
    sci.imageColorSpace = pick.colorSpace;
    sci.imageExtent = ext;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = alpha;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(g->dev, &sci, NULL, &g->swap) != VK_SUCCESS) return 0;
    g->format = pick.format;
    g->ext = ext;
    count = CFG_IMAGES;
    if (vkGetSwapchainImagesKHR(g->dev, g->swap, &count, g->images) != VK_SUCCESS || !count) return 0;
    g->nimg = count;
    for (uint32_t i = 0; i < g->nimg; i++) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = g->images[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = g->format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(g->dev, &vi, NULL, &g->views[i]) != VK_SUCCESS) return 0;
    }
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT};
    for (uint32_t i = 0; i < g->nimg; i++)
        if (vkCreateSemaphore(g->dev, &si, NULL, &g->rendered[i]) != VK_SUCCESS) return 0;
    if (vkCreateSemaphore(g->dev, &si, NULL, &g->acquired) != VK_SUCCESS ||
        vkCreateFence(g->dev, &fi, NULL, &g->fence) != VK_SUCCESS)
        return 0;
    return 1;
}

static int pick_device(Gpu *g) {
    uint32_t n = 0;
    if (vkEnumeratePhysicalDevices(g->inst, &n, NULL) != VK_SUCCESS || !n) return 0;
    if (n > 16) n = 16;
    VkPhysicalDevice devs[16];
    vkEnumeratePhysicalDevices(g->inst, &n, devs);
    VkPhysicalDevice best = VK_NULL_HANDLE;
    uint32_t best_family = 0;
    int best_discrete = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, NULL);
        if (nq > 16) nq = 16;
        VkQueueFamilyProperties qf[16];
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, qf);
        for (uint32_t q = 0; q < nq; q++) {
            VkBool32 present = VK_FALSE;
            if (!(qf[q].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (vkGetPhysicalDeviceSurfaceSupportKHR(devs[i], q, g->surface, &present) != VK_SUCCESS || !present)
                continue;
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(devs[i], &props);
            if (props.apiVersion < VK_API_VERSION_1_3) continue;
            VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
            vkGetPhysicalDeviceFeatures2(devs[i], &f2);
            if (vk_missing_present_feature(&f13)) continue;
            int discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if (!best || (discrete && !best_discrete)) {
                best = devs[i];
                best_family = q;
                best_discrete = discrete;
            }
            break;
        }
    }
    if (!best) return 0;
    g->phys = best;
    g->family = best_family;
    float pri = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = best_family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &pri;
    const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkPhysicalDeviceVulkan13Features enable13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    enable13.dynamicRendering = VK_TRUE;
    enable13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 enable = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &enable13};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &enable};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = &ext;
    if (vkCreateDevice(best, &di, NULL, &g->dev) != VK_SUCCESS) return 0;
    vkGetDeviceQueue(g->dev, best_family, 0, &g->queue);
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL,
                                  VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, best_family};
    if (vkCreateCommandPool(g->dev, &pi, NULL, &g->pool) != VK_SUCCESS) return 0;
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g->pool,
                                      VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    return vkAllocateCommandBuffers(g->dev, &ai, &g->cb) == VK_SUCCESS;
}

static int make_gpu(Gpu *g, SDL_Window *win) {
    if (!SDL_Vulkan_LoadLibrary(NULL)) return 0;
    Uint32 ne = 0;
    const char *const *ext = SDL_Vulkan_GetInstanceExtensions(&ne);
    if (!ext || !ne) return 0;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "TotK Recomp";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ii.pApplicationInfo = &app;
    ii.enabledExtensionCount = ne;
    ii.ppEnabledExtensionNames = ext;
    if (vkCreateInstance(&ii, NULL, &g->inst) != VK_SUCCESS) return 0;
    if (!SDL_Vulkan_CreateSurface(win, g->inst, NULL, &g->surface) || !g->surface) return 0;
    if (!pick_device(g)) return 0;
    return make_swapchain(g, win) != 0;
}

static int record(Gpu *g, uint32_t idx, int draw) {
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    if (vkResetCommandBuffer(g->cb, 0) != VK_SUCCESS || vkBeginCommandBuffer(g->cb, &bi) != VK_SUCCESS) return 0;
    VkImageMemoryBarrier2 to_color = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    to_color.srcQueueFamilyIndex = to_color.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_color.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    to_color.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    to_color.oldLayout = g->seen[idx] ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
    to_color.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    g->seen[idx] = 1;
    to_color.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_color.image = g->images[idx];
    to_color.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &to_color;
    vkCmdPipelineBarrier2(g->cb, &dep);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = g->views[idx];
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color.float32[0] = 0.071f;
    ca.clearValue.color.float32[1] = 0.067f;
    ca.clearValue.color.float32[2] = 0.063f;
    ca.clearValue.color.float32[3] = 1;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea.extent = g->ext;
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(g->cb, &ri);
    if (draw) menu_overlay_draw(g->cb);
    vkCmdEndRendering(g->cb);
    VkImageMemoryBarrier2 to_present = to_color;
    to_present.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    to_present.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    to_present.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    dep.pImageMemoryBarriers = &to_present;
    vkCmdPipelineBarrier2(g->cb, &dep);
    return vkEndCommandBuffer(g->cb) == VK_SUCCESS;
}

static ImGuiKey key_of(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return ImGuiKey_Enter;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_A: return ImGuiKey_A;
    case SDL_SCANCODE_C: return ImGuiKey_C;
    case SDL_SCANCODE_F: return ImGuiKey_F;
    case SDL_SCANCODE_Q: return ImGuiKey_Q;
    case SDL_SCANCODE_E: return ImGuiKey_E;
    case SDL_SCANCODE_V: return ImGuiKey_V;
    case SDL_SCANCODE_X: return ImGuiKey_X;
    case SDL_SCANCODE_Z: return ImGuiKey_Z;
    default: return ImGuiKey_None;
    }
}

static void on_event(SDL_Window *win, const SDL_Event *e, int *quit, int *rebuild) {
#ifdef _WIN32
    if (e->type == SDL_EVENT_WINDOW_FOCUS_GAINED || e->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        input_config_window(e->type == SDL_EVENT_WINDOW_FOCUS_GAINED ? hwnd : NULL);
    }
#else
    if (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP ||
        e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP ||
        e->type == SDL_EVENT_WINDOW_FOCUS_GAINED || e->type == SDL_EVENT_WINDOW_FOCUS_LOST)
        input_sdl_event(e);
#endif
    float d = SDL_GetWindowPixelDensity(win);
    if (!(d > 0)) d = 1;
    switch (e->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        *quit = 1;
        return;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        *rebuild = 1;
        note_display(win);
        return;
    case SDL_EVENT_KEY_DOWN:
        if (!e->key.repeat && (e->key.scancode == SDL_SCANCODE_F1 ||
                               (e->key.scancode == SDL_SCANCODE_ESCAPE && !menu_is_open()))) {
            menu_toggle();
            return;
        }
        if (e->key.scancode == SDL_SCANCODE_F10) {
            if (!e->key.repeat) menu_perf_cycle();
            return;
        }
        [[fallthrough]];
    case SDL_EVENT_KEY_UP:
        if (menu_is_open())
            if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, e->type == SDL_EVENT_KEY_DOWN);
        return;
    case SDL_EVENT_TEXT_INPUT:
        if (menu_is_open() && e->text.text) menu_event_text(e->text.text);
        return;
    case SDL_EVENT_MOUSE_MOTION:
        if (menu_is_open()) menu_event_mouse_pos(e->motion.x * d, e->motion.y * d);
        return;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (!menu_is_open()) return;
        int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1
              : e->button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
        if (b < 0) return;
        menu_event_mouse_pos(e->button.x * d, e->button.y * d);
        menu_event_mouse_button(b, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        return;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        if (menu_is_open()) menu_event_wheel(e->wheel.x, e->wheel.y);
        return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        menu_event_focus(e->type == SDL_EVENT_WINDOW_FOCUS_GAINED);
        return;
    default:
        return;
    }
}

static bool save_settings(SDL_Window *win) {
    while (!menu_config_flush()) {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, menu_text(UI_CONFIG_RETRY)},
            {0, 0, menu_text(UI_CONFIG_DISCARD)},
        };
        SDL_MessageBoxData dialog = {SDL_MESSAGEBOX_ERROR, win, "TotK Recomp", menu_text(UI_MENU_SAVE_FAILED),
                                     2, buttons, nullptr};
        int choice = -1;
        if (!SDL_ShowMessageBox(&dialog, &choice)) {
            tell(win, menu_text(UI_MENU_SAVE_FAILED));
            return false;
        }
        if (choice == 0) return false;
    }
    return true;
}

static bool launch_game(int argc, char **argv) {
    char exe[PLAT_PATH_MAX];
    if (!plat_exe_path(exe, sizeof exe)) return false;
    const char *args[64];
    int k = 0;
    args[k++] = exe;
    for (int i = 1; i < argc && k < 63; i++) {
        if (!strcmp(argv[i], "--config")) continue;
        if (!strcmp(argv[i], "--tab")) { i++; continue; }
        if (!strncmp(argv[i], "--tab=", 6)) continue;
        args[k++] = argv[i];
    }
    args[k] = NULL;
    char dir[PLAT_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", exe);
    char *cut = plat_last_sep(dir);
    if (cut) {
#ifdef _WIN32
        if (cut == dir + 2 && dir[1] == ':') cut[1] = 0;
        else *cut = 0;
#else
        if (cut == dir) cut[1] = 0;
        else *cut = 0;
#endif
    }
    return plat_spawn(args, cut ? dir : NULL);
}

extern "C" int config_main(int argc, char **argv) {
    cfg_init();
    int paths = config_prepare_paths(argc, argv);
    if (paths) return paths;
    const char *tab_arg = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--tab") && i + 1 < argc) tab_arg = argv[++i];
        else if (!strncmp(argv[i], "--tab=", 6)) tab_arg = argv[i] + 6;
    }
    mods_scan();
    mods_scan_romfs_conflicts();
    mod_settings_list();
    SDL_SetHint(SDL_HINT_APP_ID, "totk-recomp");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        tell(NULL, "The settings window could not start.");
        return 1;
    }
    SDL_DisplayID id = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode = id ? SDL_GetCurrentDisplayMode(id) : NULL;
    int dw = 1920, dh = 1080;
    if (mode) {
        float pd = mode->pixel_density > 0 ? mode->pixel_density : 1;
        dw = (int)(mode->w * pd + 0.5f);
        dh = (int)(mode->h * pd + 0.5f);
    }
    int ww = dw * 88 / 100, wh = dh * 88 / 100;
    if (ww < 1) ww = dw;
    if (wh < 1) wh = dh;
    SDL_WindowFlags wflags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    const char *bg = cfg_get("TOTK_BACKGROUND_WINDOW");
    if (bg && *bg && strcmp(bg, "0") != 0) wflags |= SDL_WINDOW_NOT_FOCUSABLE;
    SDL_Window *win = SDL_CreateWindow("TotK Recomp", ww, wh, wflags);
    if (!win) {
        tell(NULL, "The settings window could not open.");
        SDL_Quit();
        return 1;
    }
#ifndef _WIN32
    folder_pick_set_sdl_window(win);
#endif
    float density = SDL_GetWindowPixelDensity(win);
    if (!(density > 0)) density = 1;
    ww = (int)(ww / density + 0.5f);
    wh = (int)(wh / density + 0.5f);
    SDL_SetWindowMinimumSize(win, ww < 900 ? ww : 900, wh < 520 ? wh : 520);
    SDL_SetWindowSize(win, ww, wh);
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_StartTextInput(win);
    note_display(win);
    Gpu gpu;
    if (!make_gpu(&gpu, win)) {
        tell(win, "The settings window could not start Vulkan.");
        destroy_gpu(&gpu);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    menu_set_mode(MENU_CONFIG);
    if (tab_arg) menu_request_tab_name(tab_arg);
    menu_toggle();
    int quit = 0, rebuild = !gpu.swap, saw = 0, failed = 0;
    uint64_t frame = 1;
    while (!quit && !gfx_window_user_close()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) on_event(win, &e, &quit, &rebuild);
        if (quit || gfx_window_user_close() || !menu_is_open()) break;
        note_display(win);
        if (rebuild || !gpu.swap) {
            int swap = make_swapchain(&gpu, win);
            if (!swap) {
                failed = 1;
                break;
            }
            if (swap == 2) {
                SDL_Delay(16);
                continue;
            }
            rebuild = 0;
        }
        MenuTarget t = {};
        t.instance = gpu.inst;
        t.phys = gpu.phys;
        t.device = gpu.dev;
        t.queue_family = gpu.family;
        t.queue = gpu.queue;
        t.format = gpu.format;
        t.width = gpu.ext.width;
        t.height = gpu.ext.height;
        t.image_w = (int)gpu.ext.width;
        t.image_h = (int)gpu.ext.height;
        const char *shot = NULL;
        int draw = menu_overlay_frame(frame++, &t, &shot);
        if (!menu_is_open() || gfx_window_user_close()) {
            if (!draw && !saw && !gfx_window_user_close()) failed = 1;
            break;
        }
        if (vkWaitForFences(gpu.dev, 1, &gpu.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
            failed = 1;
            break;
        }
        vkResetFences(gpu.dev, 1, &gpu.fence);
        uint32_t idx = 0;
        VkResult ar = vkAcquireNextImageKHR(gpu.dev, gpu.swap, UINT64_MAX, gpu.acquired, VK_NULL_HANDLE, &idx);
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) {
            rebuild = 1;
            continue;
        }
        if (ar < 0) {
            failed = 1;
            break;
        }
        if (!record(&gpu, idx, draw)) {
            failed = 1;
            break;
        }
        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo sub = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.waitSemaphoreCount = 1;
        sub.pWaitSemaphores = &gpu.acquired;
        sub.pWaitDstStageMask = &wait_stage;
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &gpu.cb;
        sub.signalSemaphoreCount = 1;
        sub.pSignalSemaphores = &gpu.rendered[idx];
        vk_queue_lock();
        VkResult sr = vkQueueSubmit(gpu.queue, 1, &sub, gpu.fence);
        vk_queue_unlock();
        if (sr != VK_SUCCESS) {
            failed = 1;
            break;
        }
        VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &gpu.rendered[idx];
        pi.swapchainCount = 1;
        pi.pSwapchains = &gpu.swap;
        pi.pImageIndices = &idx;
        vk_queue_lock();
        VkResult pr = vkQueuePresentKHR(gpu.queue, &pi);
        vk_queue_unlock();
        if (!saw) rt_log("config: %ux%u", gpu.ext.width, gpu.ext.height);
        saw = 1;
        if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR || ar == VK_SUBOPTIMAL_KHR) rebuild = 1;
        else if (pr < 0) {
            failed = 1;
            break;
        }
    }
    int restart = gfx_window_restart_pending();
    if (!saw || !save_settings(win)) restart = 0;
#ifndef _WIN32
    folder_pick_set_sdl_window(NULL);
#endif
    SDL_StopTextInput(win);
    destroy_gpu(&gpu);
    SDL_DestroyWindow(win);
    SDL_Quit();
    if (failed) tell(NULL, saw ? "The settings window stopped." : "The settings window could not draw.");
    else if (restart && !launch_game(argc, argv)) {
        tell(NULL, "Could not start the game.");
        return 1;
    }
    return failed ? 1 : 0;
}
