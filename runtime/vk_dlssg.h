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

// PC latency markers (sl::PCLMarker: 0 simulation start .. 5 present end) and the Reflex sleep, for frame id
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
// vk_dlaa.c vk_dlaa_frame, once per present: counts and the summary line.
void vk_dlssg_frame(void);
void vk_dlssg_shutdown(void);
// gfx_present.c gfx_window_closed, after the saves: while Streamline is up the process ends without unloading the DLLs
// (ExitProcess runs Streamline's DLL detach while its present threads still run, which crashes in _nvngx.dll).
void vk_dlssg_exit(int code);

#ifdef __cplusplus
}
#endif
