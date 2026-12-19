# vulkan-renderer Specification

## Purpose
The Vulkan 1.3 back end behind the NVN front end: device choice and validation, how the game's memory pools reach the
GPU (host import, VRAM mirrors, shadow storage), the replay of submissions (asynchronous, chunked, recorder thread,
uniform snapshot and overlays), frame-ahead (`sync_ahead`) and its write-back helpers, textures and ASTC, and counter
reports. Upscalers, HDR and FXAA are `image-quality`'s and `display`'s; shaders, pipeline libraries and pipeline
skip/wait are `shader-pipeline`'s; reading `totk.ini` and the defaults table are `settings`'s; frame dumps, the flight
recorder, probe modes and the fatal path (`rt_fatal`, its lines and exit code) are `diagnostics`'s; game versions are
`game-versions`'s.

## Requirements

### Requirement: Device choice
The back end MUST use a device with Vulkan 1.3, `VK_KHR_swapchain`, `VK_KHR_push_descriptor`,
`VK_EXT_depth_clip_control` and a graphics and compute queue family that can present to the window, preferring a
discrete GPU to an integrated one and an integrated one to any other type, the first enumerated winning a tie.

#### Scenario: Discrete GPU beside an integrated one
- **GIVEN** an integrated GPU enumerated first and a usable discrete GPU second, with `gpu_index` and `gpu_name` unset
- **WHEN** the device starts
- **THEN** the log has a line `vk: gpu <n>: ...` for each device and `vk: using gpu 1: <name of the discrete GPU>`

#### Scenario: A device that lacks a requirement
- **WHEN** a device reports a Vulkan version below 1.3
- **THEN** the log has `vk: gpu <n> skipped: Vulkan below 1.3` and that device is not used

### Requirement: GPU override
When `gpu_index` (`TOTK_GPU_INDEX`) or `TOTK_GPU_NAME` is set, the back end MUST consider only the device of that index
or the devices whose name contains that text (case-insensitive), and still apply the requirements of the device choice
to them.

#### Scenario: An index that names an unusable device
- **GIVEN** `TOTK_GPU_INDEX` names a Vulkan 1.3 device that has `VK_KHR_swapchain` but not `VK_KHR_push_descriptor`
- **WHEN** the device starts
- **THEN** the log has `vk: gpu <n> skipped: missing extension VK_KHR_push_descriptor`
- **AND** the log has `vk: TOTK_GPU_INDEX=<n> is not usable (see above)` and no device is created

#### Scenario: A name filter
- **WHEN** `TOTK_GPU_NAME=rtx` is set on a machine with an RTX card and an integrated GPU
- **THEN** only the devices whose name contains "rtx" in any case are candidates

### Requirement: No usable device stops the game
With the Vulkan back end (`TOTK_GPU` unset or `vulkan`) and no device passing the device choice, the back end's first
GPU call MUST stop the run through the fatal path (diagnostics) with the message `vk: no usable Vulkan device ...`.

#### Scenario: No Vulkan 1.3 driver
- **GIVEN** the only device reports Vulkan 1.2 and `TOTK_GPU` is unset
- **WHEN** the game starts
- **THEN** the log has `vk: gpu 0 skipped: Vulkan below 1.3`
- **AND** the run stops through the fatal path (diagnostics) with the message `vk: no usable Vulkan device (see the vk: lines above; TOTK_GPU=null runs without a GPU)`

#### Scenario: The window start comes first
- **WHEN** the window start runs before any other GPU call of the back end, as `--probe-window` does, with no usable device
- **THEN** the run stops through the fatal path (diagnostics) with the message `gfx: no usable Vulkan device (see the vk: lines above)`

### Requirement: Validation layer
With `vk_validation = 1` (`TOTK_VK_VALIDATION`, default 0) and `VK_LAYER_KHRONOS_validation` installed, the back end
MUST enable that layer and write the first 500 warnings and errors of the run to the log as `vk validation warning: ...`
or `vk validation error: ...`.

#### Scenario: Layer installed
- **GIVEN** the Vulkan SDK's validation layer is installed and `vk_validation = 1`
- **WHEN** the driver reports a validation error
- **THEN** the log has a line `vk validation error: ...`

#### Scenario: Layer missing
- **GIVEN** `vk_validation = 1` and no validation layer installed
- **WHEN** the device starts
- **THEN** the log has `vk: TOTK_VK_VALIDATION set but VK_LAYER_KHRONOS_validation is not installed; continuing without`
- **AND** the game runs without the layer

### Requirement: Host memory import is optional
The back end MUST enable `VK_EXT_external_memory_host` when the device has it and `TOTK_VK_NO_HOST_IMPORT` is unset or
0, and without it give every CPU-visible pool shadow storage whatever `shadow` says.

#### Scenario: Device without the extension
- **GIVEN** a device without `VK_EXT_external_memory_host` on native Windows, `shadow` unset
- **WHEN** the device starts
- **THEN** the log has `mem: no host import (VK_EXT_external_memory_host): shadow storage`
- **AND** the log has `mem: shadow storage: CPU-visible pools are host-visible copies of guest memory, not imports`

#### Scenario: Import turned off for a test
- **WHEN** `TOTK_VK_NO_HOST_IMPORT=1` is set on a device that has the extension
- **THEN** the extension is not enabled and the pools get shadow storage as above

### Requirement: Memory mode
With `memory = auto` (the default) the back end MUST use mirror mode when the device's memory class is discrete (a
discrete GPU with a device-local heap of at least 1 GiB and a heap that is not device-local) and import mode otherwise,
while `memory = import`, `mirror` or `verify` force that mode.

#### Scenario: Discrete GPU
- **WHEN** a discrete GPU with its own VRAM starts with `memory` unset
- **THEN** the log has `mem: mode mirror (auto, discrete gpu): pools used as buffers get a device-local mirror`

#### Scenario: Integrated GPU
- **WHEN** an integrated GPU starts with `memory` unset
- **THEN** the log has `mem: mode import (auto, uma): every CPU-visible pool is imported host memory`

#### Scenario: Import forced on a discrete GPU
- **WHEN** `memory = import` is set on a device of the discrete class
- **THEN** the log has a line `mem: warning: import on a discrete GPU: ...`

#### Scenario: Unknown value
- **WHEN** `memory = fast` is set
- **THEN** the log has `mem: TOTK_MEMORY=fast is not import, mirror, verify or auto: auto` and the auto rule applies

### Requirement: VRAM mirror on first buffer use
In mirror mode, an imported pool (not one with shadow storage) that the replay first uses as a vertex, index, uniform,
storage or indirect buffer MUST get a device-local mirror that its buffer bindings use from then on.

#### Scenario: First use as a vertex buffer
- **GIVEN** mirror mode and an imported pool not used as a buffer yet
- **WHEN** a draw binds the pool as a vertex buffer
- **THEN** the pool gets a device-local mirror of its range and the draw's binding reads the mirror at the same offset

#### Scenario: A mirror that cannot be made
- **WHEN** a pool's mirror would not fit the VRAM budget, its range is not write-watched, it overlaps another pool or
  the allocation fails
- **THEN** the pool stays imported and its bindings read host memory
- **AND** for the first four refusals of each reason the log has `mem: pool <address>+<size> (<flags>) stays imported: <reason>`

### Requirement: CPU writes reach the VRAM mirror
In mirror mode, the pages of a mirrored pool that the CPU wrote since its last sync, and the ranges flushed with
`nvnMemoryPoolFlushMappedRange`, MUST be copied into the mirror in a prologue command buffer submitted right before the
part of a submission that first accesses the pool.

#### Scenario: Vertex data rewritten by the CPU
- **GIVEN** mirror mode and a pool already mirrored
- **WHEN** the game writes vertices into the pool and submits a draw that reads them
- **THEN** the written pages are copied into the mirror before the draw's part runs, and the draw reads the new vertices

### Requirement: GPU writes into a mirror return to guest memory
In mirror mode, the byte ranges the replay writes into a mirror (storage writes, buffer copies and fills, uniform
updates, texture-to-buffer copies) MUST be copied back into guest memory at the end of their submission, before its
fence signals.

#### Scenario: A compute result read by the CPU
- **GIVEN** mirror mode
- **WHEN** a dispatch writes a storage buffer in a mirrored pool and the game waits for that submission's fence
- **THEN** guest memory holds the dispatch's bytes when the wait returns

### Requirement: Shadow storage default per platform
On a device with host import, CPU-visible pools MUST get shadow storage (host-visible copies of guest memory that the
GPU reads) when `shadow` is set to a value other than 0, or when it is unset on Linux or under Wine, and be imported
when it is 0, or unset on native Windows.

#### Scenario: Native Windows
- **WHEN** the game starts on native Windows with `shadow` unset and a device with host import
- **THEN** the log has no `mem: shadow storage:` line and the pools are imported

#### Scenario: Linux
- **WHEN** the game starts on Linux with `shadow` unset
- **THEN** the log has `mem: shadow storage: CPU-visible pools are host-visible copies of guest memory, not imports`

#### Scenario: Forced on Windows
- **WHEN** `shadow = 1` is set on native Windows
- **THEN** the log has `mem: shadow storage: CPU-visible pools are host-visible copies of guest memory, not imports (TOTK_SHADOW)`

### Requirement: Frame ahead
With frame-ahead in effect (`sync_ahead` on and not refused), the game's per-frame `nvnSyncWait` (its known return
address, a nonzero timeout) for a value of the frame presented last, made while the GPU has not finished it, MUST wait
for the frame presented before it instead, or in place up to a newer value whose result the game reads at once.

#### Scenario: Default on 1.4.3 with shadow storage
- **GIVEN** game version 1.4.3 on Linux with the settings unset
- **WHEN** the game makes its first frame wait
- **THEN** the log has `nvn: TOTK_SYNC_AHEAD: a wait for the frame presented last waits for the frame before it (shadow storage)`
- **AND** while the GPU is behind, that wait returns once the frame before the last presented one is done

#### Scenario: Another wait
- **WHEN** the game calls `nvnSyncWait` from another site, or with a timeout of 0
- **THEN** the call waits for the sync's own fence value

#### Scenario: Switch off
- **WHEN** `sync_ahead = 0` is set on 1.4.3
- **THEN** every frame wait is exact and the `qstamp` patch set is switched off

### Requirement: Wait on a sync never fenced
`nvnSyncWait` on a sync that no fence was queued for MUST return `NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED` at once.

#### Scenario: A sync never fenced
- **WHEN** the game waits on a sync that no fence was queued for, with any timeout
- **THEN** `nvnSyncWait` returns `NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED` without waiting

### Requirement: Frame ahead refused
When `sync_ahead` is on but the run has neither shadow storage nor VRAM mirrors, frame-ahead MUST be refused, the frame
wait staying exact and the `qstamp` patch set switched off as with `sync_ahead = 0`.

#### Scenario: Import memory without shadow storage
- **GIVEN** `memory = import` on native Windows with host import and `shadow` unset
- **WHEN** the device starts
- **THEN** the log has a line `nvn: TOTK_SYNC_AHEAD needs shadow storage or the VRAM mirrors ...`
- **AND** the game waits for the GPU as with `sync_ahead = 0`

### Requirement: Frame-ahead check mode
With `sync_ahead = check`, the frame wait MUST stay exact while the back end measures what a one-frame-late wait without
shadow storage would race and writes it to the log in `sync-ahead check:` lines.

#### Scenario: Check run
- **WHEN** a run on 1.1.0, 1.2.1 or 1.4.3 starts with `sync_ahead = check`
- **THEN** the log has a line `sync-ahead check: the frame wait stays exact; logging what a one-frame-late wait without shadow storage would race ...`
- **AND** no shadow update is deferred and the `qstamp` patch set is off

### Requirement: In-place frame-ahead guards
With frame-ahead in effect and no shadow storage, the back end MUST turn on its in-place guards, each switched by
`TOTK_SYNC_AHEAD_<NAME>` (MSYNC, WBMERGE, DESWZ, READS and ONESHOT default 1, QUERIES default 0), and write their state
to the log at start and their waits at a normal exit.

#### Scenario: Discrete GPU on native Windows
- **GIVEN** mirror mode, `shadow` unset on native Windows and `sync_ahead` on 1.4.3
- **WHEN** the device starts
- **THEN** the log has a line `sync-ahead: in place (no shadow storage), memory mirror; guards: ...`
- **AND** at a normal exit the log has lines `mem: sync-ahead in place: ...` and `sync-ahead: frame waits made exact up to a one-off value: ...`

#### Scenario: One guard off
- **WHEN** `TOTK_SYNC_AHEAD_DESWZ=0` is set in the same run
- **THEN** the start line reports `deswizzle of rewritten textures on the CPU 0`

### Requirement: Deferred shadow updates
With shadow storage, `sync_ahead` set to a value other than 0 and `check`, and `shadow_defer` on (`TOTK_SHADOW_DEFER`,
default 1), a shadow update that would overwrite bytes an unfinished submission reads MUST be queued as a GPU copy in
the prologue of the part submitted next instead of waiting for the GPU.

#### Scenario: Default on Linux
- **WHEN** the game starts on Linux with the settings unset
- **THEN** the log has `mem: TOTK_SHADOW_DEFER: shadow updates that wait for a reader are queued for the GPU instead`

#### Scenario: Defer off
- **WHEN** `shadow_defer = 0` is set with shadow storage and frame-ahead
- **THEN** that line is absent and the replay thread waits for the reader before it updates the shadow

### Requirement: Invalidate waits for a pending GPU write
With shadow storage and frame-ahead in effect, an `nvnMemoryPoolInvalidateMappedRange` of a range with a pending GPU
write, not invalidated with the same address and size within the last 64 issued fence values, MUST wait until the GPU
finished the newest value the game was told is done.

#### Scenario: A pixel read through a fresh buffer
- **GIVEN** shadow storage and frame-ahead on
- **WHEN** the game invalidates a readback buffer the GPU writes in a frame not done yet and that it did not read lately
- **THEN** the call returns after that write landed
- **AND** at a normal exit the log has a line `mem: the game waited for a GPU write it reads <n> times, ...`

### Requirement: Fence write-back of small targets
When a fence wait of the game completes, the back end MUST write back, in the order the GPU wrote them, the rendered
textures in CPU-written pool storage whose rendering value is done, whose storage the CPU did not rewrite since, and
that are at most `wb_fence_limit` (default 65536) bytes or were not drawn in each of the last 16 frames.

#### Scenario: A one-off target
- **WHEN** the GPU renders a 4x4 target in CPU-written storage and the game then waits for that frame's fence
- **THEN** the target's storage holds the rendered texels when the wait returns

#### Scenario: A large target drawn every frame
- **WHEN** a 1 MiB target is drawn in each of the last 16 frames and `wb_fence_limit` is unset
- **THEN** the fence wait does not write it back

### Requirement: Eager snapshot of written-back targets
With frame-ahead in effect and `wb_eager` not 0 (default 1), the submission that renders a target in CPU-written storage
that was written back within the last 64 timeline values MUST also copy it into host-visible staging.

#### Scenario: Default run with frame-ahead
- **GIVEN** frame-ahead in effect and `wb_eager` unset
- **WHEN** the game exits normally after small targets were written back
- **THEN** the log has a line `vk: fence write-backs waited for the GPU <n> times, ... (wb_eager 1)`
- **AND** the log has a line `vk: wb_eager: <n> snapshots, <n> taken without a wait, ...`

#### Scenario: Compare mode
- **WHEN** `wb_eager = check` is set with frame-ahead in effect
- **THEN** each write-back is also read the blocking way and at a normal exit the log has a line `vk: wb_eager check: <n> compared, <m> differ`

### Requirement: Eager write-back uses a snapshot
With eager snapshots on, a fence write-back MUST take a target's texels from its staging snapshot without waiting for
the GPU only when the snapshot is of the value that last rendered the target, no write to the image was recorded since and the GPU finished
that value.

#### Scenario: Snapshot of an older value
- **GIVEN** frame-ahead in effect and `wb_eager` unset
- **WHEN** a target's snapshot is of a value older than the one that rendered it last and the game waits for a fence that writes it back
- **THEN** the write-back reads the image the blocking way
- **AND** at a normal exit the log has a line `vk: wb_eager: fell back because of: ...` whose `snapshot of another value` count includes it

### Requirement: Eager write-back needs frame-ahead
When frame-ahead is not in effect (`sync_ahead` 0, `check` or refused), `wb_eager` MUST act as 0, no eager snapshot
being taken.

#### Scenario: Frame-ahead off
- **GIVEN** `sync_ahead = 0` and `wb_eager` unset
- **WHEN** the GPU renders the first small target in CPU-written storage
- **THEN** the log has `vk: wb_eager: off, frame-ahead (sync_ahead) is not in effect`
- **AND** the write-back reads the image when it runs, and no `vk: fence write-backs waited for the GPU` line is written at exit

### Requirement: Mirrored texture uploads
A texture in CPU-written pool storage that the GPU has not rendered MUST be uploaded from its storage when first used and
again when a use finds its storage pages written since the last upload or not tracked by the write watch.

#### Scenario: Texture rewritten by the CPU
- **GIVEN** a texture in a CPU-visible pool that was sampled once
- **WHEN** the game rewrites its texels in guest memory and a later draw samples it
- **THEN** the draw samples the new texels

### Requirement: Asynchronous replay
With `replay_async = 1` (`TOTK_REPLAY_ASYNC`, default 0), `nvnQueueSubmitCommands` and `nvnQueuePresentTexture` MUST
queue their work for a replay thread instead of replaying it, queueing present N only after that thread has handled
present N-1.

#### Scenario: Default
- **WHEN** the game's first submission or present reaches the back end with `replay_async` unset
- **THEN** the log has `vk: replay on the submitting thread (TOTK_REPLAY_ASYNC=0, TOTK_REPLAY_QUEUE_POOL_FINI=0, TOTK_REPLAY_QUEUE_WRITE_TEXELS=0)`

#### Scenario: On
- **WHEN** `replay_async = 1` is set with the queue switches unset
- **THEN** the log has `vk: replay on its own thread, at most one frame behind the game (TOTK_REPLAY_ASYNC=1, TOTK_REPLAY_QUEUE_POOL_FINI=1, TOTK_REPLAY_QUEUE_WRITE_TEXELS=1)`
- **AND** a present call waits until the replay thread has handled the previous present before it queues its own

### Requirement: Queued pool teardown
With the replay asynchronous and `replay_queue_pool_fini` at 1 (default), `nvnMemoryPoolFinalize` MUST queue the pool's
teardown in replay order instead of draining the replay queue.

#### Scenario: Pool teardown while frames are queued
- **GIVEN** `replay_async = 1` and the queue switches unset
- **WHEN** the game finalizes a memory pool while submissions are still queued
- **THEN** the call returns without waiting for them and the pool is torn down after them in queue order

#### Scenario: Switch without asynchronous replay
- **WHEN** `replay_queue_pool_fini = 1` is set and `replay_async` is 0
- **THEN** the switch changes nothing and the startup line reports `TOTK_REPLAY_QUEUE_POOL_FINI=0`

### Requirement: Queued texel writes
With the replay asynchronous and `replay_queue_write_texels` at 1 (default), the image half of `nvnTextureWriteTexels`
MUST be queued in replay order, draining the queue first only when queued writes exceed their staging cap or the
texture lies over a queued pool teardown.

#### Scenario: Texture over a queued teardown
- **GIVEN** `replay_async = 1`, the queue switches unset and a queued teardown of a pool
- **WHEN** the game writes texels of a texture in that pool's range
- **THEN** the call drains the replay queue before it queues the image write

#### Scenario: Switch off
- **WHEN** `replay_queue_write_texels = 0` is set with `replay_async = 1`
- **THEN** each texel write drains the replay queue first and the startup line reports `TOTK_REPLAY_QUEUE_WRITE_TEXELS=0`

### Requirement: Chunked replay
With `replay_workers` above 0 (default 0) and no frame dump armed, a submission of at least twice `replay_chunk_draws`
(default 128) draws MUST be recorded in up to `replay_chunks` chunks (twice the workers when 0, none when 1) by
`replay_workers` threads and submitted to the queue in order.

#### Scenario: Four workers
- **WHEN** `replay_workers = 4` is set
- **THEN** the log has `vk: replay in up to 8 chunks per submission of at least 128 draws each, 4 recording threads`
- **AND** a submission of 2000 draws is recorded in chunks whose command buffers are submitted in order

#### Scenario: Small submission
- **WHEN** a submission has fewer than 256 draws with the defaults and `replay_workers = 4`
- **THEN** it is replayed sequentially

### Requirement: Recorder thread
Unless `TOTK_VK_RECORDER` is 0 or the recorder thread cannot be created, the Vulkan commands the replay records into its
own command buffer MUST be made by a recorder thread on any GPU vendor, with `TOTK_VK_RECORDER=ab` only in the B blocks
of `TOTK_AB`.

#### Scenario: Default on an AMD GPU
- **WHEN** a run on an AMD GPU replays its first submission with `vk_recorder` unset
- **THEN** the log has `vk_rec: the replay's Vulkan commands are made by a recorder thread`

#### Scenario: A/B mode
- **WHEN** `TOTK_VK_RECORDER=ab` is set
- **THEN** the log has `vk_rec: the replay's Vulkan commands are made by a recorder thread in the B blocks (TOTK_AB)`
- **AND** the parts recorded in the A blocks are made by the submitting thread

#### Scenario: Turned off
- **WHEN** `vk_recorder = 0` is set
- **THEN** no recorder thread starts and the log has no `vk_rec: a part the recorder records` line

#### Scenario: No thread
- **WHEN** the recorder thread cannot be created
- **THEN** the log has `vk_rec: no recorder thread: the replay makes its Vulkan calls itself`

### Requirement: Recorder owns its parts
With the recorder on and `rec_end` at 1 (default), a part the recorder records MUST be begun, ended and submitted by the
recorder, and with `rec_end = 0` by the submitting thread.

#### Scenario: Default
- **WHEN** the recorder records its first part with `rec_end` unset
- **THEN** the log has `vk_rec: a part the recorder records is begun, ended and submitted by the recorder (TOTK_REC_END=1)`

#### Scenario: Old split
- **WHEN** `rec_end = 0` is set
- **THEN** the log has `vk_rec: a part the recorder records is begun, ended and submitted by the submitting thread (TOTK_REC_END=0)`

### Requirement: Uniform snapshot
Unless `TOTK_UBO_SNAPSHOT` is 0 (with `ab` only in the B blocks), the uniform bindings of a submission MUST read a copy,
taken when its replay starts, of the ranges it binds from imported pools, at most 64 KiB from each bound address,
leaving out ranges that a GPU write in flight or earlier in the submission touches.

#### Scenario: Game rewrites a block after submitting
- **GIVEN** `ubo_snapshot` unset
- **WHEN** another game thread rewrites a per-object uniform block while the replay still records the submission that
  binds it
- **THEN** the draws of that submission read the bytes the block held when its replay started

#### Scenario: Snapshot off
- **WHEN** `ubo_snapshot = 0` is set
- **THEN** uniform bindings read live memory

### Requirement: Uniform updates inside a pass
With `ub_overlay` on (default 1), the replay not chunked and room in the submission's overlay list, an
`nvnCommandBufferUpdateUniformBuffer` inside a render pass MUST be replayed as an overlay that later bindings of the
range read, its copy into the game's buffer recorded at the next full barrier, instead of ending the pass.

#### Scenario: Updates between terrain draws
- **WHEN** a pass updates a uniform block between two draws with `ub_overlay` unset
- **THEN** the second draw reads the new bytes, the first the old ones, and the pass is not ended by the update

#### Scenario: Off
- **WHEN** `ub_overlay = 0` is set
- **THEN** each such update is copied into its buffer at once, ending the pass with a full barrier

### Requirement: Samples-passed counters
With the device's `hostQueryReset` feature and its occlusion query pool created, samples-passed counter reports MUST be
counted with Vulkan occlusion queries whose results the completion thread writes into guest memory after the
submission's fence, a query still unavailable then counting as one sample.

#### Scenario: Occlusion test of a proxy
- **WHEN** the game resets the samples-passed counter, draws a proxy, reports the counter and waits for the fence
- **THEN** the report's counter word holds the samples that passed the proxy's draws

#### Scenario: Unavailable result
- **WHEN** a query of a completed submission reports no result
- **THEN** it counts as one sample and the log has, once per run, `vk: occlusion query slot <n> not available after its fence, counted as visible`

### Requirement: Samples-passed counters without host query reset
Without the device's `hostQueryReset` feature, or when the occlusion query pool cannot be created, every samples-passed
report to CPU-visible memory MUST write a counter of 0.

#### Scenario: No host query reset
- **WHEN** the device lacks the `hostQueryReset` feature and the game reports a samples-passed counter
- **THEN** the log has `vk: no hostQueryReset: samples-passed counters report 0` and the report's counter word is 0

#### Scenario: Query pool creation fails
- **WHEN** the occlusion query pool cannot be created
- **THEN** the log has a line `vk: occlusion query pool creation failed (<result>): samples-passed counters report 0`

### Requirement: Conditional rendering on the CPU
A conditional render MUST be decided when its op is recorded, from the two counter words in guest memory, rendering
when a word cannot be read or comes from a samples-passed report whose submission is not done.

#### Scenario: Pending samples-passed report
- **WHEN** a draw is conditioned on a samples-passed report of a submission the GPU has not finished
- **THEN** the draw is recorded

#### Scenario: Unreadable counters
- **WHEN** the condition's address lies in no pool
- **THEN** the draw is recorded and the log has a line containing `are not readable: rendering`

### Requirement: ASTC texture path
With `astc = auto` (default), ASTC textures MUST be uploaded as they are where the device reports
`textureCompressionASTC_LDR` and decoded by the compute decoder elsewhere, a compute decoder that cannot be built
sending the decodes to the CPU.

#### Scenario: Device without ASTC
- **WHEN** a desktop GPU without `textureCompressionASTC_LDR` starts with `astc` unset and the compute decoder builds
- **THEN** the log has `vk: ASTC textures: gpu (textureCompressionASTC_LDR 0)`

#### Scenario: Native asked on a device without it
- **WHEN** `astc = native` is set on such a device
- **THEN** the log has `vk: TOTK_ASTC=native: the device lacks textureCompressionASTC_LDR; gpu`

#### Scenario: Decoder pipeline fails
- **WHEN** the compute decoder's pipeline cannot be created and the path is gpu
- **THEN** the log has `vk: ASTC compute decoder unavailable on <device name>: ASTC decodes on the CPU` and ASTC decodes on the CPU

### Requirement: ASTC re-encoded to BC3
On the compute-decoder path (`gpu`), decoded ASTC textures MUST be re-encoded to BC3 when the device samples BC3 and
either `astc_bc` is set to a value not starting with 0, or it is unset and the largest device-local heap is under 5 GiB
or the memory class is uma.

#### Scenario: 4 GiB GPU
- **GIVEN** a GPU with a 4 GiB device-local heap that samples BC3 and has no ASTC support
- **WHEN** its first ASTC texture is used with `astc` and `astc_bc` unset
- **THEN** the log has a line `vk: TOTK_ASTC_BC unset: BC3 on (largest device-local heap ...`
- **AND** the log has `vk: ASTC textures are encoded to BC3 after the decode (TOTK_ASTC_BC)`

#### Scenario: Native path
- **WHEN** the device uploads ASTC natively
- **THEN** no BC3 encoder is built

## Open Questions
- docs/architecture.md section 4 ("Recorder thread") says the recorder is off by default on AMD GPUs; the code turns it
  on on every GPU (runtime/vk_rec.c `rec_begin`, `rt_knob("VK_RECORDER", "1")`, with a comment saying it is on again for
  AMD), and totk.ini.example agrees with the code. Should the architecture text be updated?
- totk.ini.example says `astc_bc` defaults to on when the GPU has less than 5 GB of video memory; runtime/vk_astc.c
  `create_bc_pipeline` also turns it on for any device of the uma memory class. Is the example file meant to say so?
- runtime/vk_texture.c `wb_eager_init` runs only from `eager_candidate`, i.e. when the first small target in CPU-written
  storage is rendered; until then `wb_count_blocks` is 0, so a run that never renders one writes neither the
  "wb_eager: off" line nor the exit line `vk: fence write-backs waited for the GPU`, which docs/architecture.md says is
  written with frame-ahead in effect for every value of the setting. Intended?
- runtime/vk_memory.c `mirror_mode` turns shadow deferral on from the raw `sync_ahead` value, not from
  `nvn_sync_ahead_on`; on a game version without a known frame-wait site (runtime/nvn_api_core.c `frame_wait_lr`, which
  knows 1.1.0, 1.2.1 and 1.4.3) the log would then announce deferred shadow updates while frame-ahead is refused.
  Intended?
- docs/architecture.md says an occlusion result that is not ready counts as visible; without `hostQueryReset`
  runtime/vk_exec_xfer.c (`oq_ready`, `counter_cb`) writes 0 for every samples-passed report, which the same file's
  header says makes the game cull what the query tested. Is a 0 intended there rather than a visible count?
- `sync_ahead` treats any value other than `0` and `check` as on (runtime/nvn_api_core.c `sync_mode`), while the
  settings table lists `0|1|check`; should an unknown value be logged and read as the default instead?
- runtime/vk_rec.c `rec_own` passes `TOTK_REC_END=ab` through as on in every block (it does not test the A/B block as
  `RT_KNOB_ON` does), and the line `vk_rec: a part the recorder records ...` then reports `TOTK_REC_END=2`. Is `ab` meant
  to be supported there?
