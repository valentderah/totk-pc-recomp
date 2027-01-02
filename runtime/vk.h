// Vulkan-internal header of the graphics layer. Host code only; the guest never sees it.
#pragma once
#include <vulkan/vulkan.h>
#include <stdint.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "vk_mem_alloc.h"
#pragma clang diagnostic pop
#include "nvn_obj.h"   // pool_t, tex_t, view_t, samp_par, NVNcopyRegion (memory and textures block)
#include "gfx.h"       // GfxShader, GfxShaderRes, GfxShaderAnswers (pipelines block)
#include "vk_ahead.h"  // TOTK_SYNC_AHEAD=check hooks (vk_ahead_on)

// Required (device choice fails without them): Vulkan 1.3; VK_KHR_swapchain, VK_KHR_push_descriptor,
// VK_EXT_depth_clip_control; features timelineSemaphore, dynamicRendering,
// synchronization2, shaderStorageImageWriteWithoutFormat, depthClipControl, samplerAnisotropy,
// independentBlend, geometryShader, textureCompressionBC. shaderInt64 is not among them: neither the shader translator
// nor runtime/shaders emits 64-bit integers, and some Intel GPUs lack it (Ice Lake's Iris Plus on Windows).
// Optional (flag set in VkCtx when enabled): the has_* members.
typedef struct VkCtx {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem_props;
    uint32_t gfx_family;                    // graphics + compute + presentation on win32
    uint32_t xfer_family;                   // a transfer-only family when the GPU has one, else gfx_family
    VkQueue gfx_queue;                      // graphics + present
    VkQueue xfer_queue;                     // equals gfx_queue when xfer_shared
    int xfer_shared;                        // 1: no separate queue; serialise with gfx_queue
    VmaAllocator vma;
    VkSemaphore timeline;                   // one timeline semaphore; values are issued by vk_sync.c
    VkDebugUtilsMessengerEXT messenger;
    volatile int32_t validation_errors;        // errors seen by the messenger (TOTK_VK_VALIDATION=1)
    int validation;                         // layer active
    int has_custom_border_color, has_eds, has_eds2, has_eds3, has_vertex_input_dynamic_state,
        has_conditional_rendering, has_transform_feedback, has_provoking_vertex, has_device_fault, has_memory_budget,
        has_robustness2, has_buffer_device_address, has_fragment_shader_interlock, has_buffer_marker,
        has_nv_checkpoints,                 // VK_NV_device_diagnostic_checkpoints (TOTK_PASS_CRUMBS=1, vk_crumbs.c)
        has_astc_ldr,                       // textureCompressionASTC_LDR (enabled when reported)
        has_calibrated,                     // VK_KHR/EXT_calibrated_timestamps (GPU idle split in the perf line)
        has_hdr_metadata,                   // VK_EXT_hdr_metadata (vk_hdr.c vk_hdr_metadata)
        has_nv_reflex,                      // VK_NV_low_latency2 (NVIDIA Reflex Low Latency)
        has_amd_antilag;                    // VK_AMD_anti_lag (AMD Anti-Lag 2)
    // Feedback loops (maxwell.md 1.9, vk_exec_draw.c feedback_prepare): a draw samples a target of its open pass that
    // an earlier draw of the pass wrote. TOTK_FEEDBACK=0: VK_FEEDBACK_OFF (sampled in GENERAL without a barrier, the
    // old behaviour); VK_FEEDBACK_LAYOUT with VK_EXT_attachment_feedback_loop_layout and dynamicRenderingLocalRead
    // (attachable images get feedback usage, a by-region barrier inside the pass); else (or TOTK_FEEDBACK=restart)
    // VK_FEEDBACK_RESTART (the pass ends and restarts behind the full barrier).
    int feedback;                           // VK_FEEDBACK_*
    int fb_general;                         // adreno_direct (vk_device.c): VK_FEEDBACK_LAYOUT without the layout extension,
                                            // sampled targets stay in GENERAL, the barrier in the pass by local_read
    VkImageLayout fb_layout;                // the layout of a sampled target of the open pass
    int feedback_bounds;                    // TOTK_FEEDBACK_BOUNDS after the device checks (vk_device.c), 0 off
    int has_external_memory_host;           // VK_EXT_external_memory_host; without it CPU-visible pools get shadow
                                            // storage (vk_memory.c mirror_mode), as under Wine
    int has_sparse_queue;                   // gfx_family supports VK_QUEUE_SPARSE_BINDING_BIT
    uint32_t min_imported_host_alignment;   // VK_EXT_external_memory_host
    VkDeviceSize vma_block;                 // VMA's block size for heaps over 1 GiB (TOTK_VMA_BLOCK_MIB, vk_device.c)
    int device_index;                       // index in vkEnumeratePhysicalDevices
} VkCtx;
enum { VK_FEEDBACK_OFF, VK_FEEDBACK_RESTART, VK_FEEDBACK_LAYOUT };
// VkCtx.feedback_bounds beside rt_knob's 0, 1 and 2 (ab).
enum { VK_BOUNDS_CHECK = 3, VK_BOUNDS_FORCE = 4 };

// vk_caps.c: fallbacks for GPUs other than the RX 9070, decided at device creation.
typedef struct {
    int float64;                       // shaderFloat64 enabled; 0: shaders are translated with softfloat64
    uint32_t sbuf_align;               // nonzero: storage buffers bind at their address rounded down to this
    uint32_t sg_size;                  // requiredSubgroupSize on sg_pin_stages (32)
    VkShaderStageFlags sg_pin_stages;  // 0: no pin, stages run at the device's subgroupSize
    int gpl;                           // VK_EXT_graphics_pipeline_library enabled with fast linking (TOTK_GPL=0: off)
    int amd;                           // an AMD GPU (vendor 0x1002), any driver
    int amd_sc;                        // AMD's Windows driver branch for RDNA 1 and 2 ("AMD proprietary shader compiler")
    int amd_prop;                      // AMD's own driver (VK_DRIVER_ID_AMD_PROPRIETARY: Windows), any branch
    int mesa;                          // a Mesa driver the game runs on: RADV, ANV or NVK
    int anv_discrete;                  // Mesa's Intel driver (ANV, Linux) on a discrete GPU (Arc)
    int anv_preempt_bug;               // Mesa ANV iGPU before 26.2.8 / 26.3.2 (Gfx11 3DPRIMITIVE preemption fix)
    int intel_igpu_win;                // Intel's Windows driver on an integrated GPU (UHD, Iris Xe, Core Ultra graphics)
    int qualcomm_win;                  // Qualcomm's proprietary Windows driver (Adreno)
    int demote;                        // shaderDemoteToHelperInvocation enabled: modules may use OpDemoteToHelperInvocation
    int null_attach;                   // TOTK_NULL_ATTACH=auto/0/1: empty colour slots get a dummy attachment (vk_exec.c null_attach_view)
    int maintenance5;                  // VK_KHR_maintenance5 advertised by the device
    int sparse_buf;                    // sparseBinding + sparseResidencyBuffer + sparse queue
    VkDeviceSize fill_limit;           // nonzero: vkCmdFillBuffer writes only below this buffer offset (vk_cmd_fill)
} VkCaps;
extern VkCaps vk_caps;
void vk_caps_driver(VkPhysicalDevice p);             // first, before choosing device extensions: vk_caps.amd, amd_sc, amd_prop, mesa, anv_discrete, anv_preempt_bug, intel_igpu_win, qualcomm_win, fill_limit
// vkCmdFillBuffer of [off, off + size) of b (size a multiple of 4, never VK_WHOLE_SIZE) that keeps to vk_caps.fill_limit:
// the part at or past it is filled by copies from a buffer holding the value (vk_memory.c). Every runtime fill goes
// through it; the FidelityFX SDK's own clears (vk_fsr3.cpp) are of its small resources.
void vk_cmd_fill(VkCommandBuffer cb, VkBuffer b, VkDeviceSize off, VkDeviceSize size, uint32_t value);
void vk_caps_features(VkPhysicalDeviceFeatures *f);   // before vkCreateDevice (TOTK_VK_NO_FLOAT64 clears shaderFloat64)
// Before vkCreateDevice, with the driver's graphics pipeline library feature and properties: sets vk_caps.gpl,
// 1 = enable the extensions (VK_KHR_pipeline_library, VK_EXT_graphics_pipeline_library) and the feature.
int vk_caps_gpl(const VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT *f,
                const VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT *p);
void vk_caps_init(VkCtx *c);                          // after it: pretend limits, fallbacks, the boot report

VkCtx *vk_ctx(void);                        // NULL until vk_init() succeeded
// The instance and physical device before vk_ctx() exists: the upscalers' required-extension and required-feature
// queries run while the device is being made (vk_xess.c), after create_instance and pick_device.
VkInstance vk_instance(void);
VkPhysicalDevice vk_phys(void);
int vk_init(void);                          // idempotent; 1 on success, 0 on failure (reason logged with rt_log)
void vk_shutdown(void);
int vk_selftest(void);                      // 0 on success
// Call with the result of a failed queue submit, present or wait before stopping on it: VK_ERROR_DEVICE_LOST logs
// what VK_EXT_device_fault reports (description, faulting addresses with their precision, vendor codes) once per
// process, after the GPU breadcrumbs (vk_crumbs_report). Any other result returns at once.
void vk_device_fault_report(VkResult r);

// ---- GPU breadcrumbs (vk_crumbs.c): with VK_AMD_buffer_marker, each crumb has the GPU write its code into host memory
// twice, when the command processor reaches it and when all work before it has finished. After a lost device the two
// codes bracket the work that hung. Without the extension every call returns at once.
enum { VK_CRUMB_SUBMIT = 1, VK_CRUMB_SUBMIT_END, VK_CRUMB_UPLOAD, VK_CRUMB_UPLOAD_END, VK_CRUMB_ASTC, VK_CRUMB_PRESENT,
       VK_CRUMB_PRESENT_END };
void vk_crumbs_init(VkCtx *c);       // after the allocator exists
void vk_crumbs_release(void);
// Records crumb kind with number n (a timeline value, a batch number; the low 28 bits are kept) into cb. Only the
// thread that records cb may call it: never into a replay part while the recorder thread owns it (vk_rec.h).
void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n);
void vk_crumbs_report(void);         // logs the two codes and what they name

// ---- pass marks (vk_crumbs.c): the replay (vk_exec.c vk_exec_pass_begin / vk_exec_pass_end, vk_exec_draw.c
// op_dispatch) marks where each render pass and dispatch starts and where it ends, so that a device loss names the
// pass the GPU was in. A mark is a number; a ring of VK_PASS_MARKS records keeps what it was. With
// VK_AMD_buffer_marker the GPU writes the number of the last mark it started (TOP_OF_PIPE, before vkCmdBeginRendering
// or the dispatch) and of the last it finished (BOTTOM_OF_PIPE, after vkCmdEndRendering or the dispatch) into the
// breadcrumb buffer; with VK_NV_device_diagnostic_checkpoints the same two points are checkpoints, read with
// vkGetQueueCheckpointData(2)NV after the loss. Without a marker on the driver the ring is filled host-side only and
// the loss report names the last fully recorded pass. TOTK_PASS_CRUMBS: unset, AMD buffer marks, host-side recording
// elsewhere; 1, also NVIDIA checkpoints (the extension is enabled at device creation); 0, none.
#define VK_PASS_MARKS 4096   // power of two
enum { VK_MARK_PASS = 1, VK_MARK_DISPATCH };
typedef struct {
    uint32_t id;                        // the mark this record belongs to (0: never written)
    uint8_t kind;                       // VK_MARK_*
    uint8_t ncolor;                     // colour attachments
    uint32_t step;                      // index of the pass, or of the dispatch, within its submission, from 0
    uint32_t w, h, d;                   // render area and layers; a dispatch: group counts (0 0 0: indirect)
    uint32_t draws;                     // draws recorded in the pass; UINT32_MAX until its end is recorded
    uint64_t fence;                     // the submission: the timeline value it signals
    VkFormat color[8], depth;           // attachment formats (VK_FORMAT_UNDEFINED: none)
    const GfxShader *first[2], *last[2];// vertex and fragment shader of the first and last draw; a dispatch: first[0]
} VkPassMark;
// Pass marks wanted and possible (TOTK_PASS_CRUMBS and the extensions): set by vk_crumbs_init.
extern int vk_pass_marks_on;
// vk_device.c create_device, before vkCreateDevice: 1 when TOTK_PASS_CRUMBS asks for NVIDIA checkpoints.
int vk_pass_marks_want_nv(void);
// The next mark: records its start into cb (through the recorder thread when it owns cb) and returns its ring record,
// id, kind and fence set, for the caller to fill. NULL when pass marks are off. Without a GPU marker on the driver
// the record is filled host-side only and cb gets no commands. Replay thread only.
VkPassMark *vk_pass_mark_begin(VkCommandBuffer cb, int kind, uint64_t fence);
void vk_pass_mark_end(VkCommandBuffer cb, const VkPassMark *m);   // records the end of mark m into cb
// The recorder thread's side of both (vk_rec.c): the marker and checkpoint commands themselves.
void vk_pass_mark_cmd(VkCommandBuffer cb, uint32_t id, int end);
// AMD only: the last mark the GPU started and the last it finished (0: none); 0 without buffer marks.
int vk_pass_marks_read(uint32_t *started, uint32_t *finished);
const VkPassMark *vk_pass_mark_record(uint32_t id);   // the ring record of mark id; NULL once a later mark took its slot
// The report's text for a started and a finished mark, three lines without a trailing newline: which marks (source:
// the extension they came from), then each with its ring record. vk_pass_marks_report logs it; the probe checks it.
void vk_pass_marks_format(const char *source, uint32_t started, uint32_t finished, char *o, size_t size);
void vk_pass_marks_report(void);    // vk_device_fault_report: the AMD words and the NVIDIA checkpoints, formatted

// ---- window and present (gfx_present.c). Host threads only.
// vk_present_image: blits the crop rectangle {x, y, w, h} of src (NULL, or w/h <= 0: the whole w x h image), scaled
// to the swapchain extent, into the acquired swapchain image and presents it. src is in layout, which is
// VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL (its writes made visible to the transfer stage by the caller's barrier) or
// VK_IMAGE_LAYOUT_GENERAL (vk_texture.c images: the present makes earlier writes visible and orders later writes after
// the blit). All its writes must be submitted to gfx_queue before the call (queue order does the rest). Starts the
// window on first use. A minimised window or a lost swapchain skips the frame. Calls serialise on an internal lock.
void vk_present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]);
// vk_present_image split in two: vk_present_blit submits the blit and leaves the present waiting, vk_present_flip
// queues it. The next blit or a swapchain rebuild queues a waiting present first.
void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]);
// Frame generation's pair: the blit of gen (gen_fmt: RGBA8, or RGBA16F with HDR output; GENERAL, the size of
// src), then of src, both left waiting, oldest first; each vk_present_flip presents one. 0: gen was not blitted (src
// went alone, one flip).
int vk_present_blit_pair(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4]);
// Tagged variants for asynchronous flip pacing (TOTK_FG_ASYNC_FLIP): blits append to the flip ring without flushing
// earlier frames' waiting flips, and vk_present_flip_tag pops only the matching tag so a swapchain rebuild never
// leaves a stale flip popping a newer frame's image.
void vk_present_blit_tag(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4], uint64_t tag);
int vk_present_blit_pair_tag(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4],
                             uint64_t tag0, uint64_t tag1);
void vk_present_flip_tag(uint64_t tag);
int vk_present_can_async_flip(void);
// FSR 1 on the present (vk_fsr.c): records EASU (+ RCAS) of src's crop rectangle {x, y, w, h} into the rectangle out
// {x, y, w, h} of dst, a swapchain image in TRANSFER_DST; src is in GENERAL and fmt its format. 0 = nothing recorded
// (the setting says bilinear, no upscale is needed, or FSR is not available): the caller blits.
int vk_fsr_record(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, int sw, int sh, const int crop[4],
                  VkImage dst, const int out[4]);
void vk_fsr_release(void);   // before the device goes away
void vk_reflex_submit_frame(uint64_t id);   // this thread's submissions belong to frame id (0: the game's current one)
uint64_t vk_reflex_submit_id(void);
void vk_reflex_present_frame(uint64_t id);  // the present thread, before the blit of frame id
int vk_has_reflex(void);
// Colour adjustment on the present (vk_color.c): with TOTK_COLOR_* away from their defaults, records a pass that writes
// src's crop rectangle {x, y, w, h}, adjusted, into an RGBA16F image of that size in GENERAL and returns it (the caller
// scales that one instead, crop {0, 0, w, h}); VK_NULL_HANDLE = nothing recorded. src is in GENERAL, fmt its format.
VkImage vk_color_record(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]);
void vk_color_release(void);   // before the device goes away
// HDR output (vk_hdr.c). vk_hdr_wanted: TOTK_HDR, read once. vk_hdr_surface_format: the HDR10 surface format when wanted
// and offered (1). vk_hdr_set_active: gfx_present.c says whether the swapchain is HDR10 (vk_hdr_active). vk_hdr_encode:
// like vk_color_record, src's crop as PQ code values (RGBA16F, crop {0, 0, w, h}). vk_hdr_ui_target / vk_hdr_ui_compose:
// the in-game menu's RGBA8 target, then blended onto the swapchain image. vk_hdr_to_srgb8: 10-bit PQ pixels to sRGB bytes.
int vk_hdr_wanted(void);
void vk_hdr_off(void);   // probes that read back 8-bit swapchain pixels: SDR whatever the setting
int vk_hdr_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *out);
void vk_hdr_metadata(VkSwapchainKHR sc, int new_sc);
void vk_hdr_set_active(int on);
int vk_hdr_active(void);
VkImage vk_hdr_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]);
VkImageView vk_hdr_ui_target(VkCommandBuffer cb, uint32_t w, uint32_t h);
void vk_hdr_ui_compose(VkCommandBuffer cb, VkImageView dst_view, VkFormat fmt, uint32_t w, uint32_t h);
void vk_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, int a2r);
void vk_hdr_release(void);   // before the device goes away
// The support buffer's HDR parameters (vk_exec_draw.c support_fill, read by shaders/hdr_tonemap.frag).
void vk_hdr_support(float out[4]);
// vk_contact.c: screen-space contact shadows on the game's composed scene colour (TOTK_CONTACT_SHADOWS)
int vk_contact_strength(void);   // percent, 0 = off
void vk_contact_release(void);   // before the device goes away
void vk_reshade_release(void);   // the same, reshade_depth's image and pipeline (vk_reshade.c)
void vk_present_flip(void);
int vk_present_is_immediate(void);   // the swapchain's actual mode after any fallback
// 1 when a present submission whose blit may still run reads img (its fence not yet waited for and the timeline short
// of the value after it); *frame gets that present's frame. Lock-free: vk_texture.c destroy_tex asks it.
int vk_present_reads(VkImage img, uint64_t *frame);
void vk_present_fault_log(void);   // vk_device_fault_report: the present slots' sources and fences, lock-free
void vk_sync_stall_log(void);      // vk_device_fault_report: how long the timeline made no progress
// Every submission to ctx->gfx_queue (and xfer_queue when shared) takes this lock; vk_present_image and the swapchain
// rebuild do. Recursive.
void vk_queue_lock(void);
void vk_queue_unlock(void);
// Copy of the last presented swapchain image, for probes: on, the next presents read the image back into a host buffer
// and wait for the GPU. *px stays valid until the next present; the format is the swapchain's. Returns 0 with no frame.
// The rectangle {x, y, w, h} of a dw x dh swapchain image a cw x ch picture is presented in (gfx_present.c,
// TOTK_ASPECT); the rest is black.
void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]);
void vk_present_capture(int on);
int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *fmt);

// The window system's part of device creation (gfx_window_win.c with Win32, gfx_window_sdl.c with SDL): the instance
// extensions a surface needs (their count, at most max), and whether a queue family of pd can present to it.
int gfx_window_vk_extensions(const char **out, int max);
int gfx_window_vk_presentable(VkInstance inst, VkPhysicalDevice pd, uint32_t family);
void gfx_window_resize(int client_w, int client_h);   // programmatic resize; returns after the swapchain is rebuilt
void gfx_vsync_bind_counter(volatile int32_t *counter);  // host-side stand-in for a bound event: incremented per tick
unsigned gfx_window_focus_messages(void);          // OE_MSG_FOCUS_STATE_CHANGED pushes made by the window thread
void gfx_window_release_vk(void);                  // vk_shutdown calls it first: destroys swapchain, surface, present objects
// Probe summary for a count or delta, including after shutdown. A zero needs a live validation callback.
void vk_validation_summary(char out[64], long errors);
long vk_validation_errors_total(void);             // validation errors since the first vk_init, across vk_shutdown

// ---- memory and textures (vk_memory.c, vk_texture.c)
// Guest or host threads; every call needs vk_init(). The first nine have the GfxBackend signatures of gfx.h; vk_backend.c builds
// gfx_vulkan_backend from them.
int  vk_pool_init(pool_t *p);              // CPU-visible: guest storage imported (VK_EXT_external_memory_host) as one
                                           // VkBuffer, or its shadow copy (vk_memory.c mirror_mode); physical:
                                           // device-local memory; virtual: a 64 KiB page table
void vk_pool_fini(pool_t *p);              // drops images cut from the pool; waits for the GPU if it used the pool
// TOTK_REPLAY_ASYNC teardown (vk_backend.c vk_be_pool_fini): the game thread marks the record dying (0: no record), the
// replay thread finishes it in queue order without waiting for the GPU; lookups that found a dying record, run total.
int  vk_pool_fini_begin(const pool_t *p, uint64_t *lo, uint64_t *size, int *phys);
void vk_pool_fini_queued(const pool_t *key);
uint64_t vk_mem_dying_resolves(void);
int  vk_pool_map_virtual(pool_t *v, int n, const void *requests);   // nvn_mapping_t[n], checked by the front end
void vk_texture_register(int id, const tex_t *t, const view_t *v);  // texture descriptor slot (copied)
void vk_sampler_register(int id, const samp_par *s);                // sampler descriptor slot (copied)
void vk_texture_release(const tex_t *t);   // TextureFinalize: the image stays for slots that still name its storage
void vk_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img);
void vk_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img);
// TOTK_REPLAY_ASYNC WriteTexels (vk_backend.c vk_be_write_texels): the game thread writes guest memory and stages the
// image write (NULL: none; *bytes: the staging it holds), the replay thread records it in queue order and frees it.
typedef struct VkTexWrite VkTexWrite;
VkTexWrite *vk_write_texels_begin(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src,
                                  uint64_t row, uint64_t img, uint64_t *bytes);
void vk_write_texels_queued(VkTexWrite *w);
void vk_guest_written(uint64_t addr, uint64_t size);   // a host write write-watch may miss: textures there re-upload

// GPU address -> backing (section 3.1). avail: bytes from offset that stay contiguous in buffer. alloc/alloc_offset:
// the device-local memory behind physical and (through the page table) virtual pool addresses, NULL for imported pools.
// cls: the pool class of the backing (VK_MCLS_*), for the traffic census.
typedef struct {
    VkBuffer buffer;
    VkDeviceSize offset, avail;
    VmaAllocation alloc;
    VkDeviceSize alloc_offset;
    int cls;
    void *pool;   // the imported pool record behind the span (NULL for device memory), for VK_MEM_BOUND
} VkMemSpan;
// Traffic census (vk_memory.c vk_mem_census): bytes the replay binds or copies, by pool class and use. Imported pools by
// their CPU access flag; DEVICE is physical memory (directly or through a virtual pool); SCRATCH the replay's transient
// copies. CPU_READ counts bytes host code reads from pool storage in place of the GPU (misaligned binds, byte indices,
// counter words); GPU_WRITE what copies, fills, counter reports and uniform updates write.
enum { VK_MCLS_NONE, VK_MCLS_HOST_NOACC, VK_MCLS_HOST_UNC, VK_MCLS_HOST_CACHED, VK_MCLS_DEVICE, VK_MCLS_SCRATCH, VK_MCLS_N };
enum { VK_MUSE_VB, VK_MUSE_IB, VK_MUSE_UBO, VK_MUSE_SSBO, VK_MUSE_IND, VK_MUSE_COPY_SRC, VK_MUSE_GPU_WRITE,
       VK_MUSE_CPU_READ, VK_MUSE_N };
// vk_mem_count adds only while vk_mem_counting is set: TOTK_DRAWCUT on clears it (vk_exec_draw.c vk_exec_drawcut_begin),
// since only the census line reads the table and the replay calls it about ten times a draw.
extern int vk_mem_counting;
void vk_mem_count_add(int cls, int use, uint64_t bytes);
static inline void vk_mem_count(int cls, int use, uint64_t bytes) {
    if (vk_mem_counting) vk_mem_count_add(cls, use, bytes);
}
// A thread recording a chunk of a submission (vk_exec.c) counts into its own acc from vk_mem_count_local(acc) on, until
// vk_mem_count_local(NULL); vk_mem_count_flush adds acc into the census and clears it.
void vk_mem_count_local(int64_t (*acc)[VK_MUSE_N]);
void vk_mem_count_flush(int64_t (*acc)[VK_MUSE_N]);
// TOTK_TRACE=perf dirty census (vk_memory.c): the replay notes each imported pool it binds as a vertex, index, uniform,
// storage or indirect buffer; at the start of every submit the pages the CPU wrote in such pools since the previous
// submit are counted from the shared page generations and logged as `mem: dirty` every 60 frames. Nothing when tracing
// is off: VK_MEM_BOUND is one flag test at the call site. vk_mem_census_on: tracing perf, no mirror, and
// TOTK_PERF_CENSUS not 0 (set at device selection). The census queries the write watch at every submit, which costs
// the replay thread 3.5-5 ms a frame on a Steam Deck (#946), so measurements of the frame turn it off.
extern int vk_mem_census_on;
void vk_mem_bound_note(void *pool);
#define VK_MEM_BOUND(sp) do { if (vk_mem_census_on && (sp).pool) vk_mem_bound_note((sp).pool); } while (0)
void vk_mem_dirty_submit(void);                   // vk_sync_submit, under its lock, before the replay
// VRAM mirror of buffer-bound pools (vk_memory.c). vk_mirror_on: TOTK_MEMORY=mirror|verify, or the device class is
// discrete (or an AMD integrated GPU on native Windows with 12 GiB of memory or more) and TOTK_MEMORY is unset or auto;
// set at device selection. The replay (submitting thread under vk_sync_submit's lock) calls:
// - VK_MEM_USE(sp, n) at a vertex, index, uniform, storage or indirect binding of a span vk_mem_resolve returned: the
//   pool's mirror is created on first use and sp.buffer becomes it (same offsets); a pool that stays imported keeps its
//   buffer. n: the bytes from sp.offset the GPU may read (sp.avail when the command does not bound them), the bytes a
//   lazy mirror (TOTK_MIRROR_LAZY) then keeps; every range the binding's commands touch must lie inside it.
// - VK_MEM_PICK(sp, n) where a copy, fill or update reads or writes n bytes of a span: the mirror if the pool has one,
//   never a new one.
// - vk_mem_gpu_wrote after recording a GPU write of [sp.offset, sp.offset + size) into sp.buffer: a mirror's bytes go
//   back to guest memory at the end of the submission. No-op for imported buffers.
// - vk_mem_mirror_begin at the start of a submission's recording, vk_mem_mirror_end (records the write-backs; returns
//   the commands recorded) after its last barrier.
// vk_sync.c records the copies the mirrors' first accesses queued (vk_mem_mirror_pending) into a prologue command
// buffer with vk_mem_mirror_prologue and submits it right before each part.
extern int vk_mirror_on;
void vk_mem_use(VkMemSpan *sp, uint64_t n);
void vk_mem_pick(VkMemSpan *sp, uint64_t n);
#define VK_MEM_USE(sp, n) do { if (vk_mirror_on && (sp).pool) vk_mem_use(&(sp), (n)); } while (0)
#define VK_MEM_PICK(sp, n) do { if (vk_mirror_on && (sp).pool) vk_mem_pick(&(sp), (n)); } while (0)
// TOTK_SYNC_AHEAD=check (vk_ahead.c): VK_AHEAD_READ after VK_MEM_USE / VK_MEM_PICK notes a binding or copy of
// [addr, addr+size) that the GPU reads (use: VK_MUSE_*; GPU_WRITE for a write) in place in guest memory: an imported
// pool without a mirror or shadow. One test of vk_ahead_on when the mode is off.
void vk_ahead_span(const VkMemSpan *sp, uint64_t addr, uint64_t size, int use);
#define VK_AHEAD_READ(sp, addr, size, use) \
    do { if (__builtin_expect(vk_ahead_on, 0)) vk_ahead_span(&(sp), (addr), (size), (use)); } while (0)
// 1: the span is guest memory itself (no mirror, no shadow, no device memory); 2: an imported pool's VRAM mirror; else 0
int vk_mem_span_inplace(const VkMemSpan *sp);
// The write watch over the ranges: every write made so far stamped into the page generations; untracked[i] 1 where
// range i has no write watch. Returns the newest generation.
uint32_t vk_mem_ahead_observe(const uint64_t (*iv)[2], int n, uint8_t *untracked);
// Bytes of [lo, hi) in pages stamped after generation since; fn (may be NULL) gets each such page's part of the range,
// in address order.
uint64_t vk_mem_ahead_written(uint64_t lo, uint64_t hi, uint32_t since, void (*fn)(uint64_t, uint64_t, void *),
                              void *arg);
int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored);   // 0: no pool
void vk_mem_ahead_log(void);   // TOTK_SYNC_AHEAD=1 in place: the guards' waits and copies over the run, at exit
int vk_mem_ahead_selftest(void);   // --probe-vkmem: the in-place form's pending-write list; 0 passed
int vk_mem_merge_selftest(void);   // --probe-vkmem: the merge shader's change-mask modes on the GPU; 0 passed
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size);
// A shader's storage-buffer write: goes back through the write-back merge (vk_memory.c), which keeps the words the GPU
// did not change.
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size);
// Uniform blocks as of the submit call (vk_usnap.c): vk_exec_record copies the uniform ranges a submission binds before
// it records, ubo bindings take the copy (0: not copied, bind memory), GPU writes of the replay drop the copies they touch.
// The sequential replay prepares the VRAM mirrors and the snapshot together (TOTK_USNAP_WORKER: on two threads); chunked
// replay prepares the mirrors itself and calls vk_usnap_begin for the snapshot alone.
void vk_usnap_prepare(const uint64_t *handles, int n, uint64_t fence);
void vk_usnap_begin(const uint64_t *handles, int n, uint64_t fence);
void vk_usnap_end(uint64_t fence);
// at: the copies dropped at or before it are not found (vk_usnap_drop_at); UINT32_MAX outside a chunked replay.
// hits: the caller's own counter of found copies, a plain add (vk_usnap_hits_add brings it into the summary line);
// NULL: counted here with an atomic add, for callers outside the per-draw path.
int vk_usnap_find(uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out, uint64_t *hits);
void vk_usnap_hits_add(uint64_t n);
// TOTK_USNAP_BINDS (vk_usnap.c, default 1): a snapshot built by TOTK_USNAP_FAST from the submit's uniform bind list also
// gets the region of each bind, in op order, from its direct index, the one vk_usnap_find would probe for that address
// during the replay. vk_usnap_binds: that list for the submission being replayed (0, n 0: none); mode, set either way:
// 0 off, 1 on, 3 check, this submission's side; serial: numbers the submissions (every vk_usnap_begin, the list built
// or not), so a region taken in an older one is never used.
typedef struct { const uint64_t *addr; const int32_t *reg; uint32_t n; int mode; uint64_t serial; } VkUsnapBinds;
int vk_usnap_binds(VkUsnapBinds *b);
// vk_usnap_find from a region of the list above instead of the index probe; the same answer for the same address.
int vk_usnap_find_reg(int32_t reg, uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out,
                      uint64_t *hits);
// The same answer with no counter touched (TOTK_USNAP_BINDS=check compares it with vk_usnap_find).
int vk_usnap_peek_reg(int32_t reg, uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out);
// TOTK_DRAWPLAN_CHECK: lookups compared with the binary search over the run, and those that differed
void vk_usnap_check_counts(uint64_t *finds, uint64_t *bad);
// vk_memory.c, TOTK_DRAWPLAN_CHECK: resolve cache lookups, hits, hits that differ from the index; pool_gen bumps by cause
void vk_mem_resolve_check_counts(uint64_t *lookups, uint64_t *hits, uint64_t *bad, uint64_t bumps[5]);
void vk_drawplan_check_log(void);   // vk_exec_draw.c: the TOTK_DRAWPLAN_CHECK counts, once at exit (gfx_exit_log)
// TOTK_DRAWREST (1 default, 0, ab), the side of the submission being recorded (vk_exec_draw.c vk_exec_drawcut_begin):
// vk_mem_resolve's cache by pool range and region instead of by page, the replay's paired shader lookups and memo
// prefetches, the pipeline's copies of its bindings' reflection entries and set ranges.
extern int vk_drawrest;
// The snapshot's host copy of [addr, addr+n) when bound is exactly its descriptor (TOTK_FEEDBACK_BOUNDS), else NULL.
const float *vk_usnap_bound_floats(uint64_t addr, uint64_t n, const VkDescriptorBufferInfo *bound);
const uint8_t *vk_usnap_bytes(uint64_t addr, uint64_t n);   // the copy of [addr, addr+n) as of the submit, NULL: none
void vk_usnap_drop(uint64_t addr, uint64_t n);   // the replay makes the GPU write [addr, addr+n) of guest memory
void vk_usnap_drop_ub(uint64_t addr, uint64_t n);   // the same by an UpdateUniformBuffer outside a chunked replay
// The copy of [addr, addr+n) as of the submit when only vk_usnap_drop_ub dropped it, NULL: none; *host 1: host memory
const uint8_t *vk_usnap_bytes_ub(uint64_t addr, uint64_t n, int *host);
// The state scan of a chunked replay (vk_exec.c): the op that writes [addr, addr+n) is the at-th that may; the chunks
// pass at with the ops they record (VkExec.drop_n) and find the copies only before it.
void vk_usnap_drop_at(uint64_t addr, uint64_t n, uint32_t at);
uint64_t vk_usnap_gen(void);                      // changes whenever a binding may resolve differently
// TOTK_BIND_FAST (vk_exec_draw.c bi_gens): bumped after every change of a generation the replay's bi_gt and bi_gb read
// from another module: texture slots, samplers and the submit epoch (vk_texture.c), pools and mirrors (vk_memory.c),
// uniform snapshots (vk_usnap.c) and DLSS's swap (vk_dlaa.c). The bump comes after the generation's own store (release),
// so a reader that loads the epoch (acquire) before those generations and finds the same epoch later knows that every
// change it could miss was still in flight. Always bumped (a few hundred times a frame), whatever the switch says. A
// cache line of its own: game threads write it, and the replay's hot statics must not share the line.
typedef struct { uint64_t v __attribute__((aligned(64))); uint8_t pad[56]; } VkBindEpoch;
extern VkBindEpoch vk_bind_epoch;
static inline void vk_bind_epoch_bump(void) { __atomic_add_fetch(&vk_bind_epoch.v, 1, __ATOMIC_RELEASE); }
void vk_usnap_shutdown(void);
// At exit: vk_usnap_begin's time per snapshot and the fast path's counts (TOTK_USNAP_FAST), and its check's mismatches.
void vk_usnap_exit_log(void);                     // vk_exec_draw_shutdown: frees the arenas
// The replay drew into the scene depth (vk_mvprev.c): with the per-object motion, this submission's arena is kept as
// the last-frame copy until the next scene submission's fence.
void vk_usnap_scene(void);
// [addr, addr+n) in the last scene submission's snapshot (last frame's blocks for the per-object motion): a descriptor
// (offset a multiple of align) and its bytes in host memory; 0: not in it.
int vk_usnap_prev(uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out, const uint8_t **bytes);
// vk_mvprev.c: last frame's copy of the scene's object (c7) and bone (c5) blocks, for per-object motion vectors.
// vk_mvprev_step: the distance of the game's other copy of a vertex-stage block the snapshot also copies, 0: none.
// vk_mvprev_find: last frame's block of that object (prev, its address; how, MVPREV_*), 0: none.
enum { MVPREV_NONE, MVPREV_SELF, MVPREV_SIDE, MVPREV_NEARER };
uint64_t vk_mvprev_step(int stage, int index, uint64_t size);
int vk_mvprev_on(void);
int vk_mvprev_checking(void);   // TOTK_MVPREV_CHECK on: the snapshot also copies the blocks' neighbours
int vk_mvprev_kept(int index);  // a vertex-stage binding index whose blocks the per-object motion compares
void vk_mvprev_want(uint32_t index_mask);   // also keep these binding indices' last-frame copies (bit n: index n)   // DLAA on and TOTK_DLAA_OBJMV not 0, as of the last present
int vk_mvprev_find(int index, uint64_t addr, uint64_t size, uint64_t *prev, int *how);
void vk_mvprev_frame(void);   // each present, beside vk_dlaa_frame
// The table slot of a uniform block address (the caller masks it) for the tables the per-object motion reads for
// every scene draw: blocks 256 bytes apart get slots next to each other, and each MiB of addresses starts at a place
// of its own. The game writes the blocks of the objects it draws in a row next to each other (one frame at the Great
// Sky Island: 2202 blocks, 57 % within 1 KiB of the one before in their bank), so the tables are read in address order.
// A hash of the whole address sent each read to a cache line of its own: on a Steam Deck (4 MiB of L3 cache) the code
// that reads them took 1.6 ms a frame, and 1.0 ms with the slots in address order. TOTK_MVOBJ_ADDR_SLOT=0
// (vk_mv_addr_slot, read once) keeps that hash.
static inline uint32_t vk_mv_slot(uint64_t addr) {
    return (uint32_t)(addr >> 8) + (uint32_t)((addr >> 20) * 0x9E3779B97F4A7C15ull >> 40);
}
int vk_mv_addr_slot(void);
void vk_mem_mirror_begin(void);
int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t fence);
// At a split (vk_exec.c maybe_split), before vk_sync_split, outside a render pass: merge mirror writes into guest
// memory and make directly written imports or shadows visible to host readers. Returns the commands recorded.
int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t fence);
int vk_mem_mirror_chunk_has_wb(int chunk);   // chunk has mirror writes (snl/wbl) to merge or copy at its part end
int vk_mem_mirror_chunk_end(VkCommandBuffer cb, uint64_t fence, uint64_t seq, int chunk);
int vk_mem_parts_on(void);   // the part being recorded is tracked: its writes count as landing at its end
void vk_mem_mirror_seal(int chunk);   // before vk_mem_shadow_sync: the copies the next vk_mem_mirror_prologue takes
int vk_mem_mirror_pending(int chunk);
void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t fence, int chunk);   // fence: the value of the part it precedes
int vk_mem_sparse_pending(void);
int vk_mem_sparse_flush(VkSemaphore *out_sem, uint64_t *out_val);  // binds pending sparse pages; returns 1 with timeline signal to wait on
void vk_mem_sparse_configure(void);  // enables TOTK_MIRROR_SPARSE after vk_caps.sparse_buf is probed
void vk_mem_sparse_release(void);    // frees sparse mirror device-local slabs and semaphore before vkDestroyDevice
// Shadow storage (vk_memory.c): vk_sync.c calls vk_mem_shadow_sync right before each submit; the replay notes every GPU
// write into CPU-visible memory at record time (vk_mem_gpu_pending) and reports it at the fence with vk_gpu_written,
// which copies the bytes back into guest memory before telling the texture cache (vk_guest_written). An
// invalidate can already have copied a single writer's result at its part signal; the callback then retires it.
void vk_mem_shadow_sync(uint64_t fence);   // fence: the value of the part about to be submitted (0 untracked)
// TOTK_SHADOW_DEFER: shadow updates that may not be written by the CPU while the GPU still reads the shadow are queued
// by vk_mem_shadow_sync as ranges of guest memory. vk_mem_shadow_deferred says whether there are any;
// vk_mem_shadow_prologue records the copies (staging -> shadow buffers) into the prologue command buffer, before
// vk_mem_mirror_prologue's copies, which read the shadow.
int vk_mem_shadow_deferred(void);
void vk_mem_shadow_prologue(VkCommandBuffer cb, uint64_t fence);
void vk_mem_shadow_read_log(void);   // at exit, with TOTK_SYNC_AHEAD: the run total of vk_mem_shadow_read's waits
void vk_mem_verify_log(void);       // at exit, with TOTK_MEMORY=verify: the run total of the mirror verify counts
int vk_mem_gpu_pending(uint64_t addr, uint64_t size);
int vk_mem_is_readback_pool(uint64_t addr, uint64_t size);
void vk_gpu_written(uint64_t addr, uint64_t size);
int vk_mem_flush_add_probe(void);        // --probe-vkexec: the flush range list; 0 or the number of the failed check
uint64_t vk_mem_mirror_uploaded(void);   // --probe-vkexec: bytes copied into mirrors since the last summary line
// --probe-vkexec: the pool at addr gets its mirror as on a first buffer use of n bytes (0: to the pool's end); 1 when
// it has one. vk_mem_mirror_lazy: 1 when mirrors keep only the granules used (TOTK_MIRROR_LAZY).
int vk_mem_mirror_probe(uint64_t addr, uint64_t n);
int vk_mem_mirror_lazy(void);
// --probe-vkexec: stage 0 refuses the mirror of the pool at addr for room, as an over-budget first use would (1: it is
// refused and waits for a retry); stage 1 runs the retry pass with the pool's backoff over (2: it got its mirror).
// 0: not done (import mode, TOTK_MEM_MIRROR_RETRY=0, or the pool was not in that state).
int vk_mem_mirror_retry_probe(uint64_t addr, int stage);
void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m,
                      int host_import);   // once; host_import: VK_EXT_external_memory_host is enabled
int vk_mem_class_of(uint64_t addr);               // VK_MCLS_* of the pool at addr (NONE when unbacked)
void vk_mem_census(uint64_t frame);               // at each present: pool census and traffic, logged at frame 1800 and,
                                                  // with TOTK_TRACE=perf, every 1800 frames
// VRAM in use and its budget, summed over the DEVICE_LOCAL heaps. exact 1: VK_EXT_memory_budget (the whole process),
// 0: this allocator's own allocations against the heap sizes. 0 when unknown. Where device memory takes host memory
// (vk_mem_host_room) the budget is at most the use plus that room.
int vk_mem_vram(uint64_t *used, uint64_t *budget, int *exact);
// Bytes the system can still give device memory beyond a reserve (TOTK_MEM_RESERVE_MIB) where device memory takes host
// memory: a UMA GPU (commit and physical memory), or a discrete GPU whose device-local memory took process commit in
// vk_mem_host_probe (commit). UINT64_MAX elsewhere.
uint64_t vk_mem_host_room(void);
void vk_mem_host_probe(void);                 // vk_device.c, after the device: measures that for a discrete GPU, once
int vk_mem_uma(void);                         // 1: the device class is uma (vk_mem_class_log), its memory is RAM
// VRAM headroom (vk_headroom.c): the VMA callbacks that see new device memory, and the thread that allocates the next
// block of each memory type in use ahead of the render thread.
const VmaDeviceMemoryCallbacks *vk_headroom_callbacks(void);
void vk_headroom_start(void);
void vk_headroom_stop(void);   // before vmaDestroyAllocator
// The texture pool (vk_memory.c vk_texture_image) gets its next block ahead too; pool NULL frees the anchor in it.
void vk_headroom_pool(VmaPool pool, uint32_t type, VkDeviceSize block);
void vk_headroom_release(void);   // after a failed allocation: frees the spare blocks and keeps none for a while;
                                 // any thread that holds no VMA lock (takes only the headroom lock)
int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *out);   // 1 when all of [addr, addr+size) is backed
// vk_mem_resolve with the caller's one-entry cache (zeroed before the first use) in front of the per-thread one: a
// caller that resolves many ranges in address order (vk_usnap_begin's merge) finds the previous range's pool there with
// one compare, before the per-thread cache's set lookup. The answer is vk_mem_resolve's: the entry is a copy of a
// per-thread cache entry and counts only at the pool generation it was cached at.
typedef struct { uint64_t gen, lo, hi, base, end; VkBuffer buf; VmaAllocation alloc; int cls; void *pool; } VkResolveMemo;
int vk_mem_resolve_memo(uint64_t addr, uint64_t size, VkMemSpan *out, VkResolveMemo *m);
// Changes whenever vk_mem_resolve plus VK_MEM_USE may give another span for an address: a pool added, finalized or
// mapped, a mirror created, refused or forgotten, a submission started.
uint64_t vk_mem_gen(void);
// Page write generations over guest memory (mem_written_pages plus vk_guest_written). Returns 1 when a page of the
// range was written after generation `since`, 0 when not, -1 when the range is not write-watched (treat as written);
// *now is the generation to pass next time.
int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now);
// The same answer from per-epoch write-watch snapshots of 2 MiB regions: no system call once the regions were queried in
// this epoch (a guest submission). For checks that may see writes made during the epoch one epoch late.
int vk_mem_changed_snap(uint64_t addr, uint64_t size, uint32_t since, uint32_t epoch, uint32_t *now);
void vk_mem_snap_stats(uint64_t *checks, uint64_t *calls, uint64_t *untracked);   // since the last call
// TOTK_TEXCHK_PUSH: without the lock, whether the 2 MiB regions r0 .. r0+n-1 (address >> 21) were snapped in epoch,
// are write-watched and have no page stamped after generation since (VK_SNAP_CLEAN), else the first reason found.
enum { VK_SNAP_CLEAN, VK_SNAP_UNSNAPPED, VK_SNAP_UNTRACKED, VK_SNAP_WRITTEN };
int vk_mem_snap_clean(uint32_t r0, uint32_t n, uint32_t since, uint32_t epoch);
uint32_t vk_mem_gen_now(void);                        // the newest page generation handed out, without the lock
uint32_t vk_mem_newest(uint64_t addr, uint64_t size);   // the newest generation stamped on a page of the range (0 none)

// Upload batch: one command buffer on gfx_queue that texture uploads and texel copies record into. begin/end bracket
// the recording (recursive lock); vk_staging (between them) returns a mapped host buffer that lives until the batch
// completes, or, with alloc non-NULL, until the caller's vmaDestroyBuffer after vk_upload_flush(1). The replay calls
// vk_upload_flush(0) before each submission that may read uploaded images; queue order and the batch's closing
// barrier make the uploads visible to it. Returns the batch sequence number; wait=1 blocks until it completed.
// TOTK_FIX_ZERO (default 1): physical pools are zeroed once at creation and GPU-only images with memory of their own
// are cleared when created; 0 leaves both as the driver hands them out.
int vk_fix_zero(void);
VkCommandBuffer vk_upload_begin(void);
void vk_upload_end(void);
void *vk_staging(VkDeviceSize size, VkBuffer *buf, VmaAllocation *alloc);
uint64_t vk_upload_flush(int wait);
// Deferred destruction: freed once the upload batches recorded so far and the timeline value last noted have completed.
void vk_defer_image(VkImage img, VmaAllocation alloc);   // alloc NULL: vkDestroyImage only
void vk_defer_view(VkImageView view);
void vk_exec_image_gone(VkImage image);   // destroy_tex, texture lock held: the replay's views of image go with it
void vk_defer_buffer(VkBuffer buf, VmaAllocation alloc);
// free(p) once the GPU is past the submission being recorded, like the deferrals above: host records that a recording
// may still read through a pointer taken before another thread dropped them (vk_texture.c destroy_tex).
void vk_defer_free(void *p);
// Device-local scratch for the upload batch (storage, transfer src and dst), from a pool of its own (vk_memory.c).
VkResult vk_scratch_buffer(VkDeviceSize size, VkBuffer *buf, VmaAllocation *alloc);
// A game texture's image with memory of its own: the texture pool, or a dedicated allocation (vk_memory.c).
VkResult vk_texture_image(const VkImageCreateInfo *ci, VkImage *img, VmaAllocation *alloc);
// Fallback texture allocation when vk_texture_image and a retry after vk_oom_release() are still out of memory:
// first bypasses the 64 MiB texture pool (AUTO_PREFER_DEVICE), then falls back to AUTO_PREFER_HOST (vk_memory.c).
VkResult vk_texture_image_fallback(const VkImageCreateInfo *ci, VkImage *img, VmaAllocation *alloc, int *in_host);
// Staging and scratch bytes the open upload batch holds until it completes. Large texture loads submit the batch early
// (vk_texture.c UPLOAD_HELD_MAX) so the GPU starts on it and its buffers come back before the pools need new blocks.
VkDeviceSize vk_upload_held(void);
void vk_upload_pools_init(void);   // vk_device.c, after the allocator: the staging and scratch pools and their blocks
void vk_defer_buffer_until(VkBuffer buf, VmaAllocation alloc, uint64_t tl);   // also not before the GPU reached value tl
// ---- ASTC (vk_astc.c). TOTK_ASTC = auto | gpu | native | cpu | check; see vk_astc.c.
enum { VK_ASTC_CPU, VK_ASTC_GPU, VK_ASTC_NATIVE, VK_ASTC_CHECK };
int vk_astc_mode(void);                 // decided once per device (logged); VK_ASTC_CPU before vk_init
int vk_astc_native(VkFormat astc_fmt);  // 1: images of this ASTC format are created as such and get the raw blocks
int vk_astc_gpu(void);                  // 1: ASTC images decoded to RGBA8 by the compute decoder (vk_astc_record)
int vk_astc_bc(void);                   // 1: those images are BC3 instead, encoded after the decode (TOTK_ASTC_BC=1)
// One image region decoded from raw blocks: tight rows of 16-byte blocks at byte src of the source buffer (slices one
// after the other), w x h texels and slices deep, written at offset of level / layer.
typedef struct { VkDeviceSize src; uint32_t w, h, slices, level, layer; VkOffset3D offset; } VkAstcRegion;
// Records into cb, the open upload batch (between vk_upload_begin and vk_upload_end): src (TRANSFER_SRC, src_size
// bytes of blocks) goes to a device-local scratch buffer, a dispatch per region decodes it, and the texels are copied
// into img (VK_IMAGE_LAYOUT_GENERAL). The caller records its usual barriers around an image copy before and after the
// call. readback (optional, host-visible, TRANSFER_DST): also gets the decoded texels, the regions one after the other.
// bc: img is BC3 (TexVkFormat.astc_bc); the texels are encoded to BC3 blocks before the copy, and readback is ignored.
// 0 when the decoder is unavailable or the scratch buffer cannot be allocated (nothing recorded).
int vk_astc_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_size, const VkAstcRegion *rg, int n, uint32_t bw,
                   uint32_t bh, int srgb, int bc, VkImage img, VkImageAspectFlags aspect, VkBuffer readback);
void vk_astc_stats(uint64_t *dispatches, uint64_t *texels);   // since start
// TOTK_ASTC_TIME=1: GPU timestamps around each vk_astc_record's dispatches (logged per footprint and the largest one)
void vk_astc_time_enable(int on);
int vk_astc_time_get(uint32_t bw, uint32_t bh, uint64_t *texels, uint64_t *calls, double *us);   // totals so far
void vk_astc_time_summary(void);        // logs the totals
void vk_astc_release(void);             // vk_device.c, before the device goes: frees the decoder's objects
// ---- Block-linear deswizzle on the GPU (vk_deswizzle.c). TOTK_DESWIZZLE = auto | gpu | cpu | check.
enum { VK_DESWZ_CPU, VK_DESWZ_GPU, VK_DESWZ_CHECK };
int vk_deswz_mode(void);                // decided once per device (logged); VK_DESWZ_CPU before vk_init
// One level and layer: its storage starts at byte src of the bound source range and covers segs 16-byte segments
// (whole blocks, cut at the storage end); its linear copy goes to byte dst of the destination, rows of pitch16 segments,
// rows x slices of them. th, td, gobs_x, blocks_y: as tex_deswizzle.c nvn_bl_offset.
typedef struct {
    VkDeviceSize src, dst;
    uint32_t segs, pitch16, rows, slices, th, td, gobs_x, blocks_y;
} VkDeswzRegion;
// Records into cb a dispatch per region reading [src_off, src_off + src_size) of src (a storage buffer) and writing
// dst (device-local, dst_size bytes). The caller records the barriers around it. 0 when nothing was recorded: no
// pipeline, src_off not 16-byte aligned, a range over the device's storage-buffer limit, a region outside the ranges.
int vk_deswz_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_off, VkDeviceSize src_size, VkBuffer dst,
                    VkDeviceSize dst_size, const VkDeswzRegion *rg, int n);
// 1 when vk_deswz_record will take these regions (their dst offsets aside) with destinations of up to max_dst bytes.
int vk_deswz_fits(VkDeviceSize src_off, VkDeviceSize src_size, const VkDeswzRegion *rg, int n, VkDeviceSize max_dst);
void vk_deswz_release(void);            // vk_device.c, before the device goes
// 1 when sp (from vk_mem_resolve) is an imported pool's buffer over guest memory itself, so a GPU read in a submission
// sees every CPU write made before the submit; 0 for device memory and shadow storage (synced after the upload batch).
int vk_mem_span_live(const VkMemSpan *sp);
// The mirror submission serial of a synced mirror over a CPU-written vertex or index range; 0 when its bytes cannot be
// trusted (vk_memory.c vk_mem_geometry_source).
uint32_t vk_mem_geometry_source(void *pool, VkBuffer buf, uint64_t off, uint64_t addr, uint64_t size);
// Returns the pool's unique nonzero id when [addr, addr + size) lies in a CPU-imported pool without shadow storage,
// write-back or recorded GPU writes, so host reads plus write-watch track the bytes the GPU sees (vk_memory.c vk_mem_host_source).
uint64_t vk_mem_host_source(void *pool, uint64_t addr, uint64_t size);
// vk_sync.c, when it starts recording the submission that will signal ctx->timeline with this value: objects destroyed
// from then on are freed once the timeline reaches it.
void vk_mem_note_fence(uint64_t timeline_value);
void vk_mem_fault_log(void);   // vk_device_fault_report: the deferred-free state, lock-free
// vk_device_fault_report: the last descriptor pool events (vk_exec_draw.c journal: CbRes made, pools handed out and
// reset), lock-free.
void vk_exec_pool_journal_log(void);
// TOTK_DESCWRITE=check, any thread, lock-free: 1 when CbRes serial holds descriptor pool `pool` in the journal and the
// pool's reset has not begun; 0 when not (*owner: the CbRes the journal names, 0 for none or a destroyed pool); -1 when
// the journal does not know the pool (its owner table filled up).
int vk_exec_pool_held(uint64_t pool, uint64_t serial, uint64_t *owner);
void vk_mem_collect(void);                         // frees what has completed
// The completion thread's collect: up to max finished deferred objects destroyed outside cmd_lock; 1 when more are left.
int vk_mem_reap(int max);
// on: the completion thread reaps (vk_mem_reap), and the upload flush retires its batches without the deferred frees.
void vk_mem_reaper(int on);
// After a failed allocation, on a thread that may hold the texture lock and the upload lock (cmd_lock) but no VMA
// lock: frees the headroom blocks and the completed upload batches and deferred objects, and requests the release
// of released textures at the next submit (rt_oom_request).
void vk_oom_release(void);
typedef struct { uint64_t imported_pools, physical_pools, virtual_pools, import_failures, upload_batches; } VkMemStats;
void vk_mem_stats(VkMemStats *s);
void vk_mem_shutdown(void);                        // before vk_shutdown: waits idle, frees every memory and texture object

// Textures. Images are keyed by storage GPU address plus descriptor and stay in VK_IMAGE_LAYOUT_GENERAL. A mirrored
// texture (CPU-written pool storage, MNG tex_mirrored) is uploaded on first use and again when its storage pages were
// written; once the GPU wrote it (vk_texture_gpu_written) the image is its content. A returned pointer stays valid
// until the next call that may drop textures (release, pool fini); copy what outlives that.
typedef struct {
    VkImage image;
    VkFormat format;               // after the fallbacks of tex_vk_format (ASTC -> RGBA8, RGB -> RGBA)
    VkImageType type;
    VkImageViewType view_type;     // view of the whole image
    VkImageAspectFlags aspect;
    VkImageUsageFlags usage;
    uint32_t width, height, depth, levels, layers, samples;
    uint64_t addr;                 // storage GPU address
    uint8_t alpha_one;             // X format: sample alpha as 1 through the view swizzle
    uint8_t chan[4];               // TexVkFormat.chan: component order of a stand-in format, applied by the view swizzle
    uint8_t mirrored, gpu_owned;
    uint8_t bound;                 // aliases physical-pool memory (physical and virtual pools)
    uint8_t block_views;           // BC image that renders through uncompressed views of its blocks (BLOCK_TEXEL_VIEW_
                                   // COMPATIBLE + EXTENDED_USAGE: only those views may use COLOR_ATTACHMENT)
    uint8_t swz[4];               // NVN texture swizzle selectors (nvnTextureBuilderSetSwizzle); a view swizzle replaces them
    uint8_t fb_usage;              // created with ATTACHMENT_FEEDBACK_LOOP usage (VK_FEEDBACK_LAYOUT, attachable images)
    uint8_t fb_learned;            // a draw sampled it while it was a written attachment of the open pass: its passes
                                   // attach it in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT (vk_exec.c vk_exec_pass_begin)
    uint8_t scale;                 // 1, or TOTK_SHADOW_SCALE for a shadow map made larger than the game's (vk_texture.c
                                   // shadow_scale_of): width and height above are the larger ones, the game's regions
                                   // are multiplied by it
    uint8_t fmt_list;              // created with VkImageFormatListCreateInfo (TOTK_RT_FMT_LIST)
    VkFormat fmt_alt;              // second format in the list (UNORM/SRGB twin), or VK_FORMAT_UNDEFINED
    uint8_t gone;                  // the entry was dropped (vk_texture.c destroy_tex, under the texture lock): image and
                                   // record live until the submission being recorded is done, and nothing may be cached
                                   // by its image handle, which the driver can hand out again after that
} VkTexImage;
// The window texture the backend presents (vk_backend.c): *image and *format become the float picture the game copied
// into it, when the last draw into it was that copy and the swapchain is HDR10.
void vk_hdr_present_source(const VkTexImage *win, VkImage *image, VkFormat *format);
// 1 with *src and *fmt when vk_hdr_present_source would now swap win for that float picture (the replay's thread, after
// the draws so far: frame generation asks at the end of the submission that drew win).
int vk_hdr_copy_source(VkImage win, VkImage *src, VkFormat *fmt);
void vk_hdr_image_gone(VkImage image);
// vk_caps.null_attach: empty colour slots of a pass get a dummy VK_EXEC_NULL_ATTACH_FMT attachment, and the pipelines
// name that format for them with writes masked off (vk_exec.c null_attach_view, vk_pipeline.c gkey_fill).
#define VK_EXEC_NULL_ATTACH_FMT VK_FORMAT_R8_UNORM
void vk_exec_null_attach_release(void);   // vk_device.c, before the device goes: frees the dummy attachments
void vk_fbs_release(void);                // vk_device.c, before the allocator goes: frees cached split index buffers
void vk_fbs_exit_log(void);               // vk_backend.c: logs decal split counts at exit
// A render target remembered across frames. No texture pin or image pointer survives in this reference.
typedef struct { uint64_t addr, use_seq; } VkTextureRef;
VkTextureRef vk_texture_ref(const VkTexImage *img);
const VkTexImage *vk_texture_resolve_locked(VkTextureRef ref);   // only while holding the texture lock
const VkTexImage *vk_texture_get(const tex_t *t);   // created and made current; NULL for BUFFER or unmapped formats
const VkTexImage *vk_texture_revive(const tex_t *t, uint32_t pos);  // the entry vk_texture_get would return if it exists, made live at op pos
// A texture slot; a slot whose texture was finalized follows the live texture at the same storage (hle_nvn.c).
const VkTexImage *vk_texture_by_id(int id, view_t *view, int *has_view);
// The replay looks up many slots per draw: it takes the texture lock once around them (vk_texture_lock) and uses the
// _locked lookups; vk_texture_slots_gen changes whenever a slot may resolve to another image or view.
void vk_texture_lock(void);
void vk_texture_unlock(void);
const VkTexImage *vk_texture_by_id_locked(int id, view_t *view, int *has_view);
// 1 when slot id's entry had its freshness check in this submission, so vk_texture_by_id_locked would only look it up.
// No lock: a context of a chunked replay asks before taking the texture lock.
int vk_texture_slot_checked(int id);
// TOTK_TEXCHK_PUSH (vk_exec_draw.c tex_info_lookup), texture lock held, right after the vk_texture_by_id_locked that
// returned img and ran its storage check: whether a descriptor memo of it may skip its later storage checks.
// VK_TEXCHK_NONE: the check does nothing for it (not mirrored, or GPU-owned, which is never undone).
// VK_TEXCHK_REGIONS: mirrored, CPU-owned and uploaded: a later check finds a change only on a page of
//   [*addr, *addr + *size) stamped after *wg (the entry's write generation, which only grows).
// VK_TEXCHK_PULL: never uploaded, or its upload was refused: every first binding in a submission checks.
enum { VK_TEXCHK_PULL, VK_TEXCHK_REGIONS, VK_TEXCHK_NONE };
int vk_texture_push_base(const VkTexImage *img, uint32_t *wg, uint64_t *addr, uint64_t *size);
uint32_t vk_texture_uploads_here(void);   // uploads the calling thread made so far (TOTK_TEXCHK_PUSH=check)
// 1 when the state scan revived a texture at the slot's storage in this submission: the slot's answer depends on the op
// a chunk records, so no memo holds it (vk_exec_draw.c); a chunk sees every revival up to its last op.
int vk_texture_slot_moves(int id);
VkSampler vk_sampler_by_id_locked(int id);
// The slot's sampler with nearest filtering and no anisotropy: a depth texture read without a compare lands on one texel
// on the Switch although the game binds a linear sampler, and MacNativeGames samples it the same way. VK_NULL_HANDLE
// for an empty slot.
VkSampler vk_sampler_point_by_id_locked(int id);
uint32_t vk_texture_slots_gen(void);
// TOTK_BIND_INC=check: keep the last 64 slot registrations (vk_texture_registers); off unless set.
void vk_texture_note_registers(int on);
// The kept registrations that moved the slot generation past since, as text (slot id, the generation it published, the
// registering thread); the length written. Takes the texture lock.
size_t vk_texture_registers(char *buf, size_t n, uint32_t since);
// What vk_texture_by_id(id) returns can change only when this does: the slot is registered again, or a texture entry at
// its storage address is created, dropped, released or taken back into use. Unlocked; read it before the lookup it
// guards (a lookup may create an entry). 0 when the slot was never registered: nothing is kept under 0. A change moves
// the token before vk_texture_slots_gen, so a token read after the generation is at least as new as it.
uint64_t vk_texture_slot_token(int id);
void vk_sampler_dlss_bias(float bias);           // texture LOD bias added for DLSS upscaling (material samplers)
uint32_t vk_sampler_gen(void);                      // changes whenever a sampler slot is registered
void vk_texture_gpu_written(const tex_t *t);        // rendered or copied into by the GPU: no re-upload from storage
void vk_texture_storage_bound_locked(const VkTexImage *img);   // bound as a storage image in the recording submission
void vk_texture_storage_written(const VkTexImage *img);        // the same without the texture lock held
uint64_t vk_texture_last_write(const tex_t *t);    // timeline value of the newest submission recorded to write it; 0: none
size_t vk_texture_texel_span(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img);   // bytes ReadTexels spans; 0 for a bad region
int vk_texture_small_dirty(void);                   // a small mirrored target holds GPU texels its storage lacks
void vk_texture_write_back_small(uint64_t fence);   // writes those rendered by work up to fence back to storage
// TOTK_SYNC_AHEAD=1 in place: the newest value in (lo, hi] that rendered a dirty small target not written back in the
// last 16 frames (a one-off read), else 0
uint64_t vk_texture_oneshot(uint64_t lo, uint64_t hi);
// vk_sync_submit, after the replay recorded value fence into cb (no render pass open, cb the recorder's part): copies
// the small targets that value rendered into staging so their write-back later needs no GPU wait (TOTK_WB_EAGER).
// cb VK_NULL_HANDLE: the value recorded no part, the candidates for it are dropped.
void vk_texture_eager_record(VkCommandBuffer cb, uint64_t fence);
void vk_texture_eager_log(void);                     // once at exit: TOTK_WB_EAGER counts
void vk_texture_debug(const VkTexImage *img, uint32_t *uploads, int *last_change, int *pages_written);   // vk_dump
int vk_texture_slot_swz(int id, uint8_t swz[4]);    // vk_dump: swizzle of the descriptor in slot id
int vk_texture_read_image(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row,
                          uint64_t img);            // always from the image (GPU copy, waited for); 0 on failure
int vk_texture_cpu_stale(uint64_t addr, uint64_t size);    // a GPU-written mirrored texture there has stale storage
uint64_t vk_texture_dirty_fence(uint64_t addr, uint64_t size);   // newest recorded writer of such a texture; 0: none
void vk_texture_write_back(uint64_t addr, uint64_t size);   // writes those images back into their storage (waits)
void vk_texture_range_gone(uint64_t lo, uint64_t size, VmaAllocation alloc);   // vk_pool_fini: drop the images there
// Waits until every deswizzle upload deferred to helper threads (TOTK_TEX_ASYNC) has written its staging buffer;
// vk_upload_flush calls it before submitting the batch. Any thread.
void vk_texture_jobs_wait(void);
void vk_texture_stats(uint64_t *images, uint64_t *uploads, uint64_t *reuploads);
// Entries now, live and released (TextureFinalize, kept until sweep_released), with the bytes of their own memory
// (images not bound into pool memory).
typedef struct { uint64_t live, released, own_live, own_released, bytes_live, bytes_released; } VkTexCensus;
void vk_texture_census(VkTexCensus *s);
void vk_texture_released_log(uint64_t frame);       // mem: released lines of vram_log
void vk_texture_shutdown(void);                     // vk_mem_shutdown calls it
void vk_texture_new_submit(void);                   // a queue submit starts: draw bindings check storage again
uint32_t vk_texture_epoch(void);                    // the write-watch snapshot epoch vk_texture_new_submit started
VkSampler vk_sampler_by_id(int id);                 // VK_NULL_HANDLE for an empty slot
VkSampler vk_sampler_for(const samp_par *s);        // cached by content
int vk_sampler_params(int id, samp_par *out);       // parameters of a sampler slot; 0 for an empty slot

// 8-bit RGBA PNG with stored deflate blocks (boot.c); stops with rt_fatal when the file cannot be written.
void rt_write_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);

// ---- submission, synchronisation, completion (vk_sync.c, vk_backend.c)
// Fence values are ctx->timeline values: each submission signals the next one, in submit order. A value counts as done
// once the GPU reached it and the completion thread ran its side effects. Guest or host threads.
int vk_sync_feedback_bounds(void);          // TOTK_FEEDBACK_BOUNDS for the submission being recorded: 0 off, 3 check
void vk_sync_feedback_draws(uint64_t n);    // feedback draws of the submission just recorded, for the timing decision
void vk_sync_start(void);                  // vk_init (fatal without a device) and the completion thread; idempotent
uint64_t vk_sync_submit(const uint64_t *handles, int n);   // records with vk_exec_record, submits; returns the value
// Retries vkQueueSubmit / vkQueueSubmit2 on VK_ERROR_OUT_OF_DEVICE_MEMORY / VK_ERROR_OUT_OF_HOST_MEMORY up to 5 s.
// Returns 1 when the caller should unlock the queue, sleep 20 ms, re-lock and retry.
int vk_submit_should_retry(VkResult r, int *waited_ms);
uint64_t vk_sync_reserve(void);            // asynchronous replay: the value the next queued submission signals
int vk_sync_fence_wait(uint64_t value, uint64_t timeout_ns);   // 1 when done; 0 on timeout or a value never submitted
uint64_t vk_sync_fence_done(void);         // highest done value
uint64_t vk_sync_issued(void);             // newest submitted value (the one being recorded is this + 1)
void vk_sync_finish(void);                 // every submitted value done
void vk_sync_shutdown(void);               // finish, stop the completion thread, free the command buffers
// Until the GPU has finished everything submitted to the queue before the call, without holding the queue lock through
// the wait: an empty submission signals a timeline value of its own under the lock, and the wait for it runs after the
// unlock. A signal's first synchronization scope is every command earlier in submission order, so it waits for what
// vkQueueWaitIdle would have waited for at that moment. A failed wait is a lost device (fatal).
void vk_queue_marker_wait(void);
// Wait counters for one `waits:` log line every 1800 frames and one at exit (vk_sync.c vk_waits_log): count, sum and
// longest, kept with atomics. Each counter is one kind of wait a stall study needs sized in player logs.
enum {
    VKW_PUBLISH,    // completion thread: from vkWaitSemaphores returning to the `done` store (callbacks + collect)
    VKW_LATE,       // fence waits that slept: n of them, ns the part after the GPU had reached their value
    VKW_FINI,       // nvnMemoryPoolFinalize of a used pool: the GPU drain (marker or vkQueueWaitIdle, with the flush)
    VKW_QL,         // vk_queue_lock taken while another thread held it: the wait
    VKW_QL_FINI,    // the same, when a pool teardown held the queue lock at the start of the wait
    VKW_TEX,        // vk_texture_register / vk_texture_release: the wait for a texture lock another thread held
    VKW_PCOPY,      // pipeline cache saves: the vkGetPipelineCacheData copy
    VKW_PBUILD,     // pipeline builds that waited for cache_use (a save's copy held it)
    VKW_CB,         // completion thread: the callbacks of one wait return (side effects and the frees queued as callbacks)
    VKW_COLLECT,    // completion thread: one vk_mem_collect pass (the cmd_lock wait and the deferred frees)
    VKW_UPLOCK,     // vk_upload_begin taken while another thread held cmd_lock: the wait
    VKW_GENLOCK,    // vk_guest_written (completion callbacks: GPU writes into guest memory) waiting for gen_lock
    VKW_OQ_READ,    // occlusion query callback: vkGetQueryPoolResults and the host reset of one segment
    VKW_OQ_WRITE,   // occlusion query callback: the counter's write into guest memory (a frozen page faults)
    VKW_N
};
void vk_wait_note(int which, uint64_t ns);
void vk_waits_log(uint64_t frame, int final);   // final: the run totals, once (gfx_exit_log)
void vk_queue_fini_hold(int on);   // gfx_present.c: a pool teardown holds the queue lock (VKW_QL_FINI)
// The op-stream replay (vk_exec.c): records the command handles of one submission into cb, which the caller has
// begun and ends. fence is the value this submission will signal. Returns the number of commands recorded into the
// command buffer it holds at the end (0: that one stays empty and is not submitted). A weak vk_sync.c version accepts
// empty streams only.
int vk_exec_record(VkCommandBuffer cb, const uint64_t *handles, int n, uint64_t fence);
// Inside vk_exec_record, outside a render pass: ends the command buffer recorded so far, submits it (after the upload
// batch) without a signal, and returns a new begun one for the rest of the submission. The submission's timeline value
// is signalled by its last part, whose signal covers every earlier part in submission order.
VkCommandBuffer vk_sync_split(void);
// Part signals: each part of a submission also signals a part number on a second timeline semaphore.
// vk_sync_part_seq: the number the part being recorded will signal, 0 when parts are not tracked (no semaphore, or a
// chunked submission after vk_sync_parts_untracked). vk_sync_last_part: the number of a recent value's last part, 0
// not known. vk_sync_part_wait: until the GPU is past part seq or value fence (0: the part alone), whichever comes
// first; seq 0 waits for the value; 0 returned: the wait failed.
uint64_t vk_sync_part_seq(void);
uint64_t vk_sync_part_base(void);   // part_sem value the next submitted part (or chunk 0) will signal, 0 if no part_sem
void vk_sync_parts_untracked(void);
uint64_t vk_sync_last_part(uint64_t fence);
int vk_sync_part_wait(uint64_t seq, uint64_t fence);
// vk_sync_part_done: the highest part number the GPU is past (0: parts not tracked or the query failed).
uint64_t vk_sync_part_done(void);
int vk_sync_part_reached(uint64_t seq, uint64_t fence);
void vk_sync_note_readback_part(uint64_t fence, uint64_t seq);
uint64_t vk_sync_readback_part(uint64_t fence);
// Inside vk_exec_record: submits cb, a part recorded and ended on another thread, after the upload batch and the
// mirror copies queued so far, with any chunk mirror write-back epilogue and a part_sem signal (submitting thread).
void vk_sync_part(VkCommandBuffer cb, int pair, int chunk);
// GPU time of a part recorded on another thread (vk_sync.c "GPU time"): the start timestamp after vkBeginCommandBuffer,
// the pair or -1; the end before vkEndCommandBuffer.
int vk_sync_ts_open(VkCommandBuffer cb);
void vk_sync_ts_close(VkCommandBuffer cb, int pair);
// Runs fn(arg) on the completion thread once fence is done on the GPU (event writes, counter reports, sync state).
// Callbacks run in the order they were added, after those of earlier values; a value already done runs at once there.
void vk_completion_add(uint64_t fence, void (*fn)(void *), void *arg);
// The same for a callback that only frees what the GPU no longer uses (no state another thread reads once the value is
// done): with TOTK_DONE_FIRST it runs after `done` is published, so fence waiters do not wait for the free.
void vk_completion_add_free(uint64_t fence, void (*fn)(void *), void *arg);
// Completion thread only: the GPU end of the newest timed submission part read so far, on the kern_now_ns clock; 0
// without calibrated timestamps (TOTK_TRACE=perf or the full overlay turns the timing on).
uint64_t vk_gpu_last_end_ns(void);
// Callbacks of a part recorded on another thread: between vk_completion_defer(d) and vk_completion_defer(NULL) the
// calling thread's vk_completion_add calls collect in d, and vk_completion_flush adds them, in their order, when the
// part takes its place in the submission (vk_exec.c record_chunks).
typedef struct { void *items; int n, cap; } VkDeferred;
void vk_completion_defer(VkDeferred *d);
void vk_completion_flush(VkDeferred *d);
// gfx_vulkan_backend (vk_backend.c): presents go to a present thread and run after the submissions made before them.
void rdoc_init(void);                     // runtime/rdoc.c: TOTK_RDOC debug capture; before vkCreateInstance
int rdoc_active(void);
void rdoc_after_present(uint64_t frame);
void vk_present_drain(void);               // returns once every present queued before the call was submitted to gfx_queue
int vk_replay_async(void);                 // TOTK_REPLAY_ASYNC (default 0): submissions replay on the replay thread
void vk_program_release(const prog_t *p);  // GfxBackend.program_release: vk_pipeline.c; weak no-op in vk_backend.c
void vk_backend_shutdown(void);            // presents, vk_sync_shutdown, vk_mem_shutdown, vk_shutdown in that order

// ---- pipelines (vk_pipeline.c)
// Binding model (comment block at the top of vk_pipeline.c): one descriptor set, set 0, per pipeline. Binding 0 is
// Ryujinx's support buffer (a uniform buffer every stage shares); the vertex stage keeps its own bindings, the fragment
// stage's follow them (its SPIR-V is renumbered). Set 0 is a push-descriptor set unless the pipeline needs more than
// maxPushDescriptors (32 here) descriptors; VkPipeInfo.bindings says what goes where. No push constants.
// Everything a graphics pipeline depends on, as the op stream carries it. Fields covered by dynamic state are read by
// vk_pipeline_set_dynamic only and left out of the pipeline key.
typedef struct VkPipeState {
    const GfxShader *vs, *fs;              // gfx_shader_get results; fs NULL: no fragment stage (depth only)
    int32_t color_fmt[8];                  // NVNformat of colour target i (OP_SET_RT), 0 none
    int32_t depth_fmt;                     // NVNformat of the depth/stencil target, 0 none
    uint8_t samples;                       // sample count of the targets; 0 or 1 single-sampled
    uint8_t prim;                          // NVN_DRAW_PRIMITIVE_* of the draw
    uint8_t depth_minus_w;                 // nvn_depth_minus_w(): clip-space depth is -w..w
    uint8_t depth_clamp, raster_discard;   // OP_DEPTH_CLAMP, OP_RASTER_DISCARD
    uint8_t y_flip;                        // the replay's viewports have negative heights (upper-left origin): the
                                           // front face is not mirrored
    uint8_t prim_restart;                  // the draw's indices restart its strip or fan at the all-ones value
                                           // (OP_PRIM_RESTART, set by op_draw_idx); dynamic state only
    uint8_t feedback;                      // the fragment shader samples an attachment of the pass in the feedback
                                           // layout: 1 colour, 2 depth/stencil (VK_PIPELINE_CREATE_*_FEEDBACK_LOOP_BIT_EXT)
    uint8_t grass_fade;                    // the draw's base instance is a fade word (vk_pipeline.c spirv_grass_fade)
    blend_st blend[8];                    // OP_BIND_STATE kind 0, indexed by blend_st.target
    color_st color;                        // kinds 1-5
    chmask_st chmask;
    ms_st ms;
    poly_st poly;
    ds_st ds;
    uint32_t vattr[16];                    // OP_BIND_VATTR: va_st words; attribute i feeds vertex shader Location i
    vs_st vstream[16];                     // OP_BIND_VSTREAM
} VkPipeState;
void vk_pipe_state_defaults(VkPipeState *s);   // NVN defaults of every state object (shaders and formats left 0)
enum { VK_PIPE_SUPPORT = GFX_RES_KINDS };      // VkPipeBinding.kind of the support buffer
#define VK_PIPE_ZERO_BINDING 16                // vertex binding of shader inputs without an attribute: bind a zeroed
                                               // buffer of at least 16 bytes there (stride 0)
#define VK_PIPE_ALL_BINDINGS 0x1ffffu          // every vertex binding, streams 0-15 and the zero binding
typedef struct {
    uint16_t binding;                      // in its set
    uint8_t stage;                         // GFX_STAGE_* that declared it (support buffer: the first stage)
    uint8_t kind;                          // GFX_RES_* or VK_PIPE_SUPPORT
    VkDescriptorType type;
    uint16_t count;
    VkShaderStageFlags stages;
    const GfxShaderRes *res;               // the stage's reflection entry; NULL for the support buffer
    uint8_t set;                           // descriptor set: 0, or 1 for the fragment stage with independent layouts
    // A copy of *res (zero for the support buffer), made with the pipeline: the replay's per-draw loop
    // (vk_exec_draw.c bind_resources) reads the slot, flags and handles from the bindings array it walks anyway
    // instead of from the shader's reflection elsewhere in memory, a dependent load per binding of every draw.
    GfxShaderRes rc;
} VkPipeBinding;
typedef struct VkPipeInfo {
    VkPipeline pipeline;                   // VK_NULL_HANDLE when creation failed
    VkPipelineLayout layout;
    VkDescriptorSetLayout set_layout;      // set 0
    int push;                              // 1: write set 0 with vkCmdPushDescriptorSetKHR; 0: allocate and bind a set
    VkPipelineBindPoint bind_point;
    uint32_t n_bindings;
    const VkPipeBinding *bindings;
    uint32_t vs_inputs;                    // Locations the vertex shader reads
    // Independent layouts (vk_caps.gpl): set 0 holds the vertex stage's bindings, set 1 the fragment stage's; bindings
    // are ordered by set. One of the two sets at most is a push set. n_sets 1: everything in set 0 (TOTK_GPL=0, TOTK_GPL_PUSH or compute).
    VkDescriptorSetLayout set_layout1;
    int push1;
    uint32_t n_sets;
    // Descriptor update template per set (vk_pipeline.c make_tpl): reads one VkDescSlot per descriptor, in binding order,
    // from the start of the set's descriptors. VK_NULL_HANDLE: the set is written with VkWriteDescriptorSet structs.
    VkDescriptorUpdateTemplate tpl[2];
    // Bindings [set_lo[s], set_hi[s]) are set s's (bindings are ordered by set), filled with the pipeline for
    // bind_resources; set 1 empty when n_sets is 1.
    uint32_t set_lo[2], set_hi[2];
    // Bit i: binding i (of the first 32) is a sampled texture whose descriptor tex_info looks up in its memo
    // (vk_exec_draw.c bind_resources fetches those memo entries ahead), filled with the pipeline.
    uint32_t tex_mask;
    // TOTK_GPL_PUSH: the finished pipeline when its build took the single-push-set layout, with that layout's own
    // binding plan; NULL until then. Published once (vk_pipeline.c build_optimized); both records live until shutdown.
    const struct VkPipeInfo *packed;
} VkPipeInfo;
// The pipeline to bind for *info, switching *info to the finished single-push-set build once it is published, so the
// handle, layout and descriptor plan a draw uses always belong together.
static inline VkPipeline vk_pipe_current(const VkPipeInfo **info) {
    const VkPipeInfo *packed = __atomic_load_n(&(*info)->packed, __ATOMIC_ACQUIRE);
    if (packed) *info = packed;
    return __atomic_load_n(&(*info)->pipeline, __ATOMIC_ACQUIRE);
}
// One descriptor of the packed array a descriptor update template reads (VkPipeInfo.tpl), 24 bytes for every type; the
// bytes a type leaves unused are zero, so equal descriptors compare equal byte for byte.
typedef union { VkDescriptorImageInfo image; VkDescriptorBufferInfo buffer; VkBufferView view; uint64_t w[3]; } VkDescSlot;
// Each set's bindings [lo, hi) from the bindings' set numbers (VkPipeInfo.set_lo, set_hi; TOTK_DRAWPLAN_CHECK again).
void vk_pipe_set_ranges(const VkPipeInfo *info, uint32_t lo[2], uint32_t hi[2]);
uint32_t vk_pipe_tex_mask(const VkPipeInfo *info);   // VkPipeInfo.tex_mask from the bindings
// Both return the cached pipeline (created on first use; failures are cached and logged once). info: may be NULL.
// Valid until vk_pipeline_shutdown; thread-safe.
VkPipeline vk_pipeline_graphics(const VkPipeState *s, const VkPipeInfo **info);
// The replay's variant: after vk_pipeline_async_enable a missing pipeline is built by background workers and this
// returns VK_NULL_HANDLE with *pending 1 until it is ready (the draw is skipped); otherwise as vk_pipeline_graphics.
// wait_ms > 0 waits up to that long for a pending pipeline first. Pipelines built in a run are recorded to
// pipeline-keys.bin next to the pipeline cache and prebuilt at the next boot (TOTK_PIPE_PREBUILD=0: not).
VkPipeline vk_pipeline_graphics_async(const VkPipeState *s, const VkPipeInfo **info, int *pending, uint32_t wait_ms);
// rt_boot calls it unless --shot is given; TOTK_PIPE_SYNC=1 makes it a no-op. Probes never call it.
void vk_pipeline_async_enable(void);
int vk_pipeline_async_on(void);   // 1 after vk_pipeline_async_enable: graphics shaders are translated in the background too
// Boot prewarm, before the guest runs (rt_boot): loads the shaders pipeline-keys.bin names, translating the ones not
// cached under the current translator from their stored inputs, and builds every recorded pipeline, on all cores.
// No-op without vk_pipeline_async_enable, with TOTK_PIPE_PREBUILD=0 or with TOTK_GPU=null.
void vk_pipeline_prewarm(void);
VkPipeline vk_pipeline_compute(const GfxShader *cs, const VkPipeInfo **info);
// Records every dynamic state that VkPipeState determines, after binding a graphics pipeline: cull mode, front face,
// topology, depth and stencil tests and ops, depth bias enable, rasterizer discard, vertex input, and, where the GPU
// has them dynamic, depth clamp, polygon mode, blend enables, equations, write masks and alpha to coverage. The replay
// sets the rest: vkCmdSetViewportWithCount, vkCmdSetScissorWithCount, depth bias, blend constants, stencil compare and
// write masks and references; vertex buffers with vkCmdBindVertexBuffers2 (strides NULL when
// vk_pipeline_vertex_input_dynamic(), else from VkPipeState.vstream). Returns the vertex bindings (bit per binding) the
// state's vertex input reads, whether set here or made into the pipeline.
uint32_t vk_pipeline_set_dynamic(VkCommandBuffer cb, const VkPipeState *s);
// The replay's variant (one thread, TOTK_DYN_DELTA): valid 1 says every graphics pipeline bound in cb since the last call
// was one of vk_pipeline_graphics*'s, which all declare the same dynamic states, and nothing else set them, so cb still
// holds what that call recorded (Vulkan keeps dynamic state across such binds for the life of the command buffer);
// then only the commands whose values differ are recorded. valid 0 (a new command buffer, or one whose state another
// recorder changed) records everything. *cmds: the commands recorded (valid 0: 1). Returns as vk_pipeline_set_dynamic.
// vi (may be NULL): the vertex input kept with the caller's pipeline instance, whose vertex shader, attribute and
// stream states equal s's (vk_exec_draw.c PipeCache.vi). When the vertex input is due and *vi holds one for s->vs, it
// is recorded from there instead of built; when *vi is NULL the built one is kept into it (malloc, the caller frees).
// vi_check: build it anyway, compare, count a difference and record the built one.
typedef struct VkVtxIn VkVtxIn;
uint32_t vk_pipeline_set_dynamic_delta(VkCommandBuffer cb, const VkPipeState *s, int valid, VkVtxIn **vi, int vi_check,
                                       uint32_t *cmds);
void vk_pipeline_vi_log(void);   // vi_check's counts, every 600 calls of the caller's census (vk_exec_draw.c)
int vk_pipeline_vertex_input_dynamic(void);    // 1: vertex input is VK_EXT_vertex_input_dynamic_state
// Translator answers from the bound state: attr_type from the vertex attribute formats (vs), frag_out_type from the
// colour target formats (fs). Other fields are left as they are; either pointer may be NULL.
void vk_pipeline_answers(const VkPipeState *s, GfxShaderAnswers *vs, GfxShaderAnswers *fs);
int vk_pipeline_tex_type(int nvn_target);      // NVN_TEXTURE_TARGET_* -> GFX_TEX_* (GfxShaderAnswers.tex_type)
uint32_t vk_pipeline_target_wmask(const VkPipeState *s, int i);   // colour write mask of target i the pipeline uses
int vk_pipeline_depth_first(VkCommandBuffer cb, const VkPipeState *s, int step);   // a draw's states, depth first
// The sign of the depth bias a volume mask draw gets (vk_pipeline.c, see there), -1 toward smaller depth, 1 toward
// larger, 0 for any other draw. vk_pipeline_set_dynamic enables the bias for it; vk_exec_draw.c prepare_draw decides it
// where the draw's state changes and record_fixed sets the values, VOLUME_BIAS_UNITS and VOLUME_BIAS_SLOPE times the
// sign.
int vk_pipeline_volume_bias(const VkPipeState *s);
#define VOLUME_BIAS_UNITS 16.0f
#define VOLUME_BIAS_SLOPE 1.0f
VkPrimitiveTopology vk_pipeline_topology(int nvn_prim);   // quads -> triangle list, line loop -> strip: the replay
                                                          // rewrites those draws; polygon -> fan
VkFormat vk_vertex_format(int nvn_format, int *type);     // attribute format (supported fallback), GFX_TYPE_* in *type
PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void);  // after the first vk_pipeline_* call
// Descriptor update templates (after the first vk_pipeline_* call): NULL when templates are off (TOTK_DESC_TEMPLATE=0,
// a device below Vulkan 1.1) or, for the push variant, vkCmdPushDescriptorSetWithTemplateKHR is missing.
PFN_vkCmdPushDescriptorSetWithTemplateKHR vk_pipeline_push_tpl_fn(void);
PFN_vkUpdateDescriptorSetWithTemplate vk_pipeline_update_tpl_fn(void);
// Probe only: 1 selects stage-independent layouts for pipelines looked up from now on, 0 the shared set 0; returns
// the previous mode. 1 needs vk_caps.gpl (the independent-sets flag comes with the extension).
int vk_pipeline_set_indep(int on);
typedef struct { uint64_t graphics, compute, failures, hits, layouts, push_layouts, async_built, pending_skips; } VkPipeStats;
void vk_pipeline_stats(VkPipeStats *s);
void vk_pipeline_save(void);               // writes the VkPipelineCache to pipeline-cache.bin next to totk.exe
void vk_pipeline_autosave(void);           // vk_pipeline_save in the background, about every 30 min (autosave_once)
void vk_pipeline_shutdown(void);           // waits for background builds, saves, destroys pipelines, layouts and the
                                           // cache; before vk_shutdown
int vk_pipeline_selftest(void);            // one graphics and one compute pipeline from census shaders; 0 on success

#include "vk_rec.h"   // last: its macros route the vkCmd* calls of every file that includes vk.h
