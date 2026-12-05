// NVIDIA DLSS Frame Generation (frame_gen = dlssg, vk_dlssg.cpp) through NVIDIA Streamline. Plain C interface: the
// Streamline headers are C++.
//
// Streamline is loaded at run time (sl.interposer.dll beside the executable) only with frame_gen = dlssg; the Vulkan
// calls it intercepts go through vk_sl, so its vkCreateInstance / vkCreateDevice proxies add the extensions and queues
// DLSS-G needs and its vkQueuePresentKHR shows the generated frames, paced by the driver. The runtime gives it, per game frame, the scene depth and the camera
// motion vectors (vk_dlaa.c fg_motion, the point FSR 3's prepare runs at), the camera constants, and the PC latency
// markers of that frame under the frame's Reflex ID (gfx_present.c). The port's own Reflex (VK_NV_low_latency2) stays
// off while DLSS-G runs: Streamline's Reflex takes its place, as DLSS-G requires.
#pragma once

#include <stdint.h>
#include <vulkan/vulkan.h>

#include "vk_fg.h"

#ifdef __cplusplus
extern "C" {
#endif

// The Vulkan calls Streamline intercepts (sl_hooks.h): the loader's functions, or the interposer's proxies once
// DLSS-G is up (vk_dlssg_preinit, _instance_ready, _device_ready). Code that calls one of these goes through vk_sl, so DLSS-G sees the swapchain and the presents.
typedef struct VkSlCalls {
    PFN_vkCreateInstance CreateInstance;
    PFN_vkCreateDevice CreateDevice;
    PFN_vkDeviceWaitIdle DeviceWaitIdle;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR;
    PFN_vkVoidFunction CreateWin32SurfaceKHR;   // NULL: the loader's (gfx_window_win.c)
} VkSlCalls;
extern VkSlCalls vk_sl;

// frame_gen = dlssg at start (the setting is read once: Streamline must be up before the first Vulkan call).
int vk_dlssg_wanted(void);
// vk_device.c vk_init, before any other Vulkan call: slInit with DLSS-G, Reflex and PCL. 0: not wanted or failed.
int vk_dlssg_preinit(void);
// vk_device.c, after the instance exists: Streamline's vkCreateDevice and surface calls into vk_sl.
void vk_dlssg_instance_ready(VkInstance inst);
// vk_device.c, after the device exists: Streamline's swapchain and present calls into vk_sl, the support check and
// Reflex's options.
void vk_dlssg_device_ready(VkPhysicalDevice phys, VkDevice dev);
// 1 while Streamline is up and DLSS-G is supported on the device.
int vk_dlssg_available(void);
// 1 once a game frame was tagged (the game's screens are there to read).
int vk_dlssg_live(void);
// Maximum output frames per rendered frame, or 0 until Streamline reports the capability.
unsigned vk_dlssg_max_multiplier(void);
// Rendered-frame interval for dlssg_fps while generating, or 0 when the game runs at its normal limit.
uint64_t vk_dlssg_frame_period_ns(void);
// For the performance overlay (read from any thread; counted only while it is on): the pictures Streamline presented
// beyond the game's own since the start, and 1 while the last game present came out as more than one picture.
uint64_t vk_dlssg_extra_presented(void);
int vk_dlssg_generating(void);

// PC latency markers (sl::PCLMarker: 0 simulation start .. 5 present end) and the Reflex sleep, for frame id. The
// markers use the swapchain, which Vulkan wants externally synchronised with the acquire and the present: the caller
// holds gfx_present.c's swapchain lock (vk_reflex_marker).
void vk_dlssg_marker(int marker, uint64_t frame_id);
void vk_dlssg_sleep(uint64_t frame_id);
// gfx_present.c, the present thread before each present of a game frame: the options when they changed (menus turn
// generation off) and the frame's PRESENT markers are set by the caller around the present.
void vk_dlssg_before_present(uint32_t sc_w, uint32_t sc_h, VkFormat sc_fmt);
// vk_dlaa.c vk_dlaa_game_present (the game's thread): 1 while a menu or fade is open.
void vk_dlssg_menu(int open);

// vk_dlaa.c fg_motion, the replay thread at the scene's end: the constants of frame frame_id and the tags of its depth
// and motion vectors (copied by Streamline into cb now: eOnlyValidNow). rows: the scene camera block's rows 0-10
// (view 3x4, view-projection, projection; NULL: none), minus_w: NVN depth mode -w..w. 1: tagged.
int vk_dlssg_tag(VkCommandBuffer cb, uint64_t frame_id, const VkFgScene *s, VkImageView depth_view, VkImageView mv_view,
                 const float *rows, int minus_w, float jitter_x, float jitter_y);
// The HUD-less picture DLSS-G compares with the back buffer to keep the HUD off its motion (ProgrammingGuideDLSS_G.md,
// "Hudless": the back buffer's size, colour space and post-processing, without the HUD).
// 1. vk_dlaa.c vk_dlaa_hud, the replay thread before the HUD's first draw: the picture so far (src level, layer, w x h
//    in fmt, GENERAL) copied for frame frame_id, as FSR 3's vk_fg_hudless copies it. 1: copied.
int vk_dlssg_hudless_capture(VkCommandBuffer cb, uint64_t frame_id, VkImage src, VkFormat fmt, uint32_t level,
                             uint32_t layer, uint32_t w, uint32_t h);
// 2. gfx_present.c present_image, the present thread recording the blit of frame frame_id, which shows a w x h picture
//    in fmt: frame_id's copy in fmt (the 8-bit window texture's picture is sRGB-encoded as the game's copy encodes it),
//    or 0 when that frame has none (a loading screen, a menu, a size change).
int vk_dlssg_hudless_source(VkCommandBuffer cb, uint64_t frame_id, VkFormat fmt, uint32_t w, uint32_t h, VkImage *img);
// 3. The back buffer's twin (w x h in fmt, TRANSFER_DST_OPTIMAL, old content dropped) the present makes the picture
//    from 2 into as it makes the back buffer; VK_NULL_HANDLE without memory.
VkImage vk_dlssg_hudless_target(VkCommandBuffer cb, uint32_t w, uint32_t h, VkFormat fmt);
// 4. The twin tagged for frame_id (Streamline copies it in cb: eOnlyValidNow), or with target VK_NULL_HANDLE no HUD-less
//    picture for that frame (a null tag, so an older one is not compared with this frame).
void vk_dlssg_hudless_tag(VkCommandBuffer cb, uint64_t frame_id, VkImage target);
VkImageView vk_dlssg_ui_alpha_begin(VkCommandBuffer cb, uint64_t frame_id, uint32_t w, uint32_t h);
void vk_dlssg_ui_alpha_finish(uint64_t frame_id);
void vk_dlssg_ui_alpha_tag(VkCommandBuffer cb, uint64_t frame_id, uint32_t w, uint32_t h, const int rect[4],
                          const int to[4], uint32_t target_w, uint32_t target_h, int has_hudless);
// vk_dlaa.c vk_dlaa_frame, once per present: counts and the summary line.
void vk_dlssg_frame(void);
void vk_dlssg_shutdown(void);
// plat_exit's hook (platform.h plat_exit_hook) while Streamline is up, so every way out (the window closed, --seconds,
// the menu's quit, rt_fatal) ends the process without unloading the DLLs: ExitProcess runs Streamline's DLL detach
// while its present threads still run, which crashes in _nvngx.dll.
void vk_dlssg_exit(int code);

#ifdef __cplusplus
}
#endif
