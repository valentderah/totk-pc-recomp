# Architecture

How the Switch build of *Tears of the Kingdom* becomes a native Windows x86-64 program. The upstream projects it builds on are listed under Credits in the [README](../README.md).

## Starting points

Two MIT projects cover different halves of the problem:

| | LAS Recomp | MacNativeGames |
|---|---|---|
| Game | *Link's Awakening* | *Tears of the Kingdom* 1.0.0–1.4.3 |
| CPU | ARM64 lifted to C, runs on x86-64 | Original ARM64 code runs directly on Apple silicon |
| OS boundary | IPC services and SVCs | ~163 `nn::*` SDK functions replaced by symbol, 38 SVCs |
| Graphics | Own NVN layer on Vulkan, own Maxwell translator | NVN front end + Metal 4 back end, Ryujinx translator |
| Useful to us | Lifter, NEON-to-C lowering, Windows memory layer, tests | Everything TotK-specific: host behaviour, NVN front end, version tables, patches, shader list |

MacNativeGames cannot run on x86-64 as is: its CPU path executes ARM64 code natively. LAS Recomp's host only covers what *Link's Awakening* calls. The port takes the CPU half from LAS Recomp and the game half from MacNativeGames, and writes the parts neither has: a lifter that scales to TotK, and a Vulkan back end for the NVN front end.

## Pipeline

### 1. Input

- Base 1.0.0 (`0100F2C0115B6000`) and one cumulative update (`0100F2C0115B6800`), NSP or XCI, plus the keys of the user's console.
- ExeFS and RomFS extraction: MacNativeGames' Python extractor (Python 3.14 for `compression.zstd`, `.venv-py314`).
- Update merging: hactool at `1d64a83` with MacNativeGames' BKTR patches, built by `tools/build_hactool.py`.
- Verification: MacNativeGames' `expected-v*.json` hashes of ExeFS, RomFS and fonts.
- Primary version: 1.4.3, the last update; performance work targets it. It replaced all three modules of the earlier updates (new SDK 20.5.22, RELR relocations, audio renderer REV15) and builds with `--version v143`, `recomp/patches-v143.txt`. 1.2.1 is a second target on the same build path; 1.0.0, 1.1.2 and 1.2.1 share `sdk`, `subsdk0` and `rtld` byte for byte, so only `main` differs among them. Saves load on either.
- Windows driver: `tools/extract.py` runs the vendored extractors (`tools/vendor/macnativegames/`) and identifies the update by the SHA-256 of its `main`. hactool has no Darwin `funopen` here, so the base Program NCA is copied out of the NSP before the BKTR merge (about 17 GB of temporary space).

### 2. CPU: lift ARM64 to C

- Modules: `main`, `sdk`, `subsdk0`. `rtld` is dropped and linking is done by the host, as MacNativeGames does.
- Base: LAS Recomp's hand-written decoder (`lifter.py`) and NEON/FP lowering (`simd_c.py`, `simd.h`), MIT. Output: one C function per guest function, direct calls for `BL`, an address-keyed table for indirect branches.
- Rewritten for TotK scale:
  - generator runs in parallel processes, with bounded memory per worker;
  - jump tables resolved by our own symbolic pass instead of Unicorn, which keeps GPL code out of the shipped generator;
  - `LDXP`/`STXP` (128-bit exclusive pairs) supported;
  - no 64 MB limit on `main`; `subsdk*` loaded;
  - NZCV and the six most used general registers of each function kept in C locals instead of the `Cpu`
    (`recomp/flags.py`, `recomp/regs.py`): registers are stored back where they changed, before calls, SVCs and
    exits, and reloaded after them. A call reloads only X0-X18 and X30, as AAPCS64 has the callee preserve X19-X29 and
    SP; `gen.py --no-callee-saved-trust` reloads those too.
  - `gen.py --v-locals K` keeps the K most used V registers of each function in a local `u128 vr[32]` that clang
    holds in XMM registers (`recomp/vlocals.py`, the `RT_VLOCALS` accessors of `runtime/simd.h`): loaded at entry,
    stored where they may have changed before calls and exits, reloaded after calls; `--v-trust` does not reload
    V8-V15, whose low halves AAPCS64 has the callee preserve. K is 8 by default; K = 0 keeps every V register in the `Cpu`.
- Coverage oracle: MacNativeGames' NSO rewriter lists every site where game code touches the OS (SVCs, TLS reads, counter reads, `x18`, exclusive windows, jump tables): 68,968 sites in 1.4.3 `main`. The lifter must handle every one.
- Memory: guest address equals host address, all below 2^39 (IPC encodes 39-bit addresses). The heap, stacks and the alias region are reserved with `MEM_WRITE_WATCH`, so the graphics back end can ask which pages the CPU wrote since the last upload (`runtime/memory.c`).
- Indirect branches go through `rt_dispatch` (`runtime/dispatch.c`), which looks the target up in the address table and tail-calls it.
- Testing: LAS Recomp's differential harness, every lifted instruction class checked against Unicorn (test-only, never linked into the game).

### 3. Host

- Portable C from MacNativeGames: threads and synchronisation, IPC, memory services, fs/RomFS, time, account, applet, audio renderer and effects. The Apple pieces (mach VM, CommonCrypto, AudioToolbox, GameController) are replaced with Win32 and SDL3.
- SDK boundary at the `nn::*` function level, matching MacNativeGames. Only `audren:u` and `sm:` are real IPC services.
- Window, keyboard and mouse: Win32 (`gfx_window.c`, `input_win.c`). Gamepad and audio output: SDL3. Voice: libopus (BSD). Movies: the SDK's `movie::Decoder` is replaced by a host VP9 decoder over libvpx (BSD, static; `runtime/ov_movie.c`), because FFmpeg from MSYS2 is a GPL build.
- zstd: most RomFS files of 1.4.3 are zstd frames. The patch set `zstd` sends the game's two decoder entry points to
  libzstd on the host (`ov_zstd.c`, `TOTK_ZSTD_NATIVE`); the lifted decoder took almost three times as long.
- Settings and menu: every key with its default is in one table (`cfg.c`), read from `totk.ini` and `TOTK_*`
  variables and written back when the in-game menu changes it. The menu and the performance overlay are Dear ImGui,
  drawn into the swapchain image (`runtime/ui/`); their text is in `ui_text.c` (English, Russian, Brazilian Portuguese,
  Simplified Chinese, German, French, Spanish, Italian, Dutch, Japanese, Korean,
  Vietnamese). The Chinese, Japanese and Korean glyphs
  come from a system font (`plat_font_path`) merged into the font atlas.
- Loading window (`loadwin.c`, `loadwin_win.c`). A game run shows a panel in the middle of the screen from the start
  until the game window opens: a row of twelve hearts filling a quarter at a time with the share of the whole start (the
  next quarter sweeps in between; the one being filled beats; a white flash runs along the row when the game window
  opens), the stage, the counted work of the boot prewarm (shaders, pipelines) and of the mods' files' size-table pass,
  the time left, and about how long until the game starts. The share and that time come from the recent starts'
  timeline, when each stage began and ended (`<profile>/loading-time.txt`, the mean of the last start and the one kept
  before): a stage slower than then moves the end later, so the hearts keep filling ever more slowly while it runs and
  catch up when it ends (`loadwin.c` `time_left`); without the file, fixed shares of the stages fill the hearts.
  `tests/loadwin_pace.c` runs the estimator and the hearts through emulated starts. The panel's Details button shows the
  run's log live. A run that Windows gave a console of its own (started from Explorer or a shortcut) leaves it, so the
  console window closes; `console = 1` keeps the console and opens no panel. A fatal error or a crash before the game
  window keeps the panel open with the log until the player closes it.
- OS calls the host makes go through `runtime/platform/` (`platform.h`, `win32.c`), so a Linux or macOS host adds one file instead of touching the rest. The split is not finished: `tools/check_platform.py` lists the Win32 uses left in the other files.

#### Threads and cores

Every guest thread is a host thread. TotK assumes Horizon's scheduler: three application cores, a thread runs only on a core in its affinity mask, and a higher-priority thread takes a core from a lower-priority one. The game keeps per-core data without locks and relies on that, so the host models it (`runtime/kernel.c`):

- Three virtual cores. A guest thread runs guest code only while it holds a core; the others wait in a priority-ordered list.
- Preemption. When a waiting thread has a better priority than a holder on a core it may use, exactly one holder is flagged. The holder checks the flag at its next SVC and at every indirect call (`rt_dispatch`: two loads when nobody waits), checks again under the kernel lock that a better thread still waits, and only then hands its core over. The indirect-call check comes from SavageWindRecomp's BotW port; checking only at SVCs left a better thread waiting up to 26 ms.
- Asynchronous preemption (from MacNativeGames 8bf0893, on unless `TOTK_ASYNC_PREEMPT=0`). Game code can run for
  milliseconds with neither (`TOTK_CORE_DIAG=1` measures it): a waiter that has spun 250 us suspends the holder and,
  if its host rip is in lifted code at host depth 0 (not inside a host call or SVC), moves it to `kern_ap_stub`, which
  saves the volatile registers and gives the core up there. A holder of a guest mutex counts at the priority of its
  best waiter, and one inside an SDK spin lock (TLR+0x100 `disable_count`) is not preempted: its interrupt flag is set
  and the switch happens at SVC 0x36. `TOTK_ASYNC_PREEMPT=2` keeps those two without interrupting. The interruption is
  Win32 (SuspendThread, SetThreadContext); another host needs a signal handler there, as MacNativeGames has.
- Host work gives the core back. Queue submits, presents, GPU waits, shader translation, `nn::fs` calls and NVN memory pool setup run without a core (`NVN_BLOCKING`, `kern_core_away`), as the Switch blocks those threads in IPC, so a thread blocked in the driver or on a file does not hold up guest threads.
- Spin waits. Loops that only another thread can end (857 in 1.4.3, 864 in 1.2.1, found by `tools/spin_waits.py`, the
  nxnative search) send their back-edges through `rt_spin_gate`, which pauses the core once per pass and hands it to a
  waiter after 50 us of polling (`TOTK_SPIN`, `TOTK_SPIN_HANDOFF_US`).
- `free_cores = 1` (`TOTK_FREE_CORES=1`) turns the gate off, for experiments only: the game crashes or hangs, usually
  at start, because its job workers all report core 0 and share per-core memory (#212).

### 4. Graphics

- NVN front end from MacNativeGames (`nvn_api_*.c`, `nvn_obj.h`, texture layout and deswizzle). The game records command buffers through it; nothing reaches the GPU until the game submits.
- Vulkan 1.3 back end in place of MacNativeGames' Metal one. At `QueueSubmitCommands` the recorded NVN commands are replayed into Vulkan command buffers (`vk_exec*.c`).
- Memory pools. Apple's unified memory let MacNativeGames use the game's pools zero-copy. The back end imports the pools as host memory (`VK_EXT_external_memory_host`); under Wine, or on a GPU without the extension, CPU-visible pools get shadow storage instead (host-visible copies, `vk_memory.c` `mirror_mode`). On a discrete GPU, pools bound as buffers are mirrored in device-local memory and the pages the CPU wrote (write watch, above) are uploaded before a replay. With `TOTK_MIRROR_LAZY=1` (off by default: a reader that declares fewer bytes than the GPU reads would get stale VRAM; `poison` fills new mirrors with a pattern that shows such reads) a mirror keeps only the 64 KiB granules a binding, copy or fill has touched: each is copied whole on its first use, and later uploads skip the others (`vk_memory.c` `mirror_touch`). A mirror that fits free space in a device-local block VMA already holds is tested against the blocks' allocations, not their whole size, since it adds no device memory (`vk_memory.c` `mirror_fits`, `mirror_in_block`). A pool whose mirror does not fit the VRAM budget or the system memory above `mem_mirror_floor_mib` stays imported; every 30 frames up to four of those whose mirror fits again get it at the start of a submission, so each submission records the pool against one buffer (`vk_memory.c` `mirror_retry_pass`, `TOTK_MEM_MIRROR_RETRY`), and the new mirror (or, lazy, each of its granules) is copied on its first use on the GPU queue after the writes the pool took while imported; idle pool regions are made read-only so the write-watch queries skip them (`vk_memory.c`). GPU-rendered textures are written back when the CPU reads them: on a pool invalidate, on a CPU copy, and for small targets once the CPU waits for a fence (`vk_texture.c`).
- Replay thread. `TOTK_REPLAY_ASYNC=1` moves the replay off the submitting thread onto a queue at most one frame behind the game; reads of GPU results wait for the newest writer instead of draining the queue (`vk_backend.c`). It is off by default. Where the game waits for the GPU it overlaps the replay with the game threads (a GTX 1650 in the Depths, issue #88), a gain measured only there; while it was the default, a GTX 1660 Ti at the 60 fps cap with the GPU at 26 % reported uneven motion (#659). It adds up to a frame of latency; `replay_async = 1` turns it on. With it on, `nvnMemoryPoolFinalize` and the image half of `nvnTextureWriteTexels` are queued too instead of draining the queue: the guest-memory work happens at once, the pool teardown and the image copy in queue order, and the game-thread calls whose range overlaps a queued one (a new pool there, texel reads, CPU write-backs) drain first. `TOTK_REPLAY_QUEUE_POOL_FINI=0` and `TOTK_REPLAY_QUEUE_WRITE_TEXELS=0` bring back the drain of each (both default to 1).
- Chunked replay. A large submission is recorded in chunks by several threads (`TOTK_REPLAY_WORKERS`, 0 by default: the sequential replay; 4 is a good value from 8 logical processors) and the chunks go to the queue in order (`vk_exec.c`). A sequential scan keeps a copy of the queue state where each chunk starts and lists what a chunk would otherwise learn from the chunks before it: inline uniform updates, conditions, contact shadow marches, uniform drops. It also makes render targets live in replay order and notes the op, since a chunk can sample a storage before the chunk that renders it got there or after the scan went past a later target there: a chunk's texture slots resolve as of its own op, and the chunks after a texture with no entry yet wait for the chunk that makes it. DLSS's decisions (the G-buffer, the light target, the end of the scene, the scaling pass) are the scan's too, and its copy of the lit scene and its evaluation are records of the chunk that holds the op; a chunk's draws are jittered while they come before the scan's end of the scene. The evaluation waits until the chunks before it are recorded, as it reads what their draws noted (the camera block, the jitter, the per-object motion list, which chunks add to under one lock), and the chunks after it wait for it, as they sample its output. `TOTK_REPLAY_STATE_CHECK=1` compares the state after the last chunk with the scan's.
- Draw runs (`draw_runs`, `TOTK_DRAW_RUNS`). In the sequential replay `vk_exec_draw.c` `vk_exec_op_draw` goes on through the following draw, bind and uniform update records while a rendering pass stays open, instead of returning to `vk_exec.c` `walk` for each: `walk` splits only between passes (`maybe_split`), so its check after each record found nothing to do. Each record still gets its own handler and counters. Calls, jumps and every other op go back to `walk`; chunked replay, planned jobs and a walk with an end take one record per call, as they need every record's position. `tests/replay_runs_check.py` replays random record lists both ways and compares the state at every record.
- Present pacing. The game's present call gets a display slot from the frame limit (`nvn_api_obj.c` `pace`). The present thread (`vk_backend.c` `present_main`) submits the blit and waits until that slot before queuing the present with the blit semaphore. Experimental `TOTK_PRESENT_READY=1` also waits for the GPU blit on the CPU in Immediate mode. A late blit can delay its own present. The next frame keeps its original slot, which also feeds the game's real-time step. `TOTK_TRACE=perf` reports call intervals, estimated show intervals, GPU end intervals and the game step per 120 presents. `TOTK_TRACE=present` reports the original slot's lateness and the CPU wait for blit readiness per present.
- Frame ahead. `TOTK_SYNC_AHEAD=1` (`sync_ahead`, on by default) makes the one `nvnSyncWait` per frame that waits for the frame presented last wait for the frame before it, so the game builds the next frame while the GPU still runs the previous one (`nvn_api_core.c`, `nvnSyncWait`). The game then writes memory that in-flight work still reads. Two forms guard that. With shadow storage (`vk_memory.c`, the CPU-visible pools are host-visible copies of guest memory, on by default on Linux and Wine, `shadow = 1` (`TOTK_SHADOW=1`) on native Windows) a CPU write reaches the GPU only through the shadow copy made before each submit (`vk_mem_shadow_sync`), and a copy that would overwrite bytes an unfinished submission reads is queued as a GPU copy in the prologue command buffer of the part submitted next (`vk_mem_shadow_prologue`, `TOTK_SHADOW_DEFER=1`, the default with the feature) or, with `=0`, waited for on the replay thread (`shadow_reader_wait`). Only that one wait lags (identified by its call site, known for 1.1.0, 1.2.1 and 1.4.3). GPU writes into pool storage come back with their fence, so a buffer the game reads back every frame after that wait holds the result of the frame before; a buffer it has not read lately holds none, and its `nvnMemoryPoolInvalidateMappedRange` waits for the write (`vk_mem_shadow_read`): TotK reads single pixels through a buffer per request, and in the Depths zeros in one of them put Link in gloom. The exit line `mem: the game waited for a GPU write it reads` counts these waits and their time. On 1.4.3 the patch set `qstamp` (`recomp/patches-v143.txt`) lets the game take its depth query results one frame older; it follows the switch and is off when the switch is refused. The fence write-back of small render targets (`vk_texture.c`, `write_back_n`) does not wait for the GPU with `TOTK_WB_EAGER=1` (`wb_eager`, the default, but only while frame-ahead is in effect: with `sync_ahead` off or refused the setting does nothing and the write-back reads the image when it runs): `vk_sync_submit` has `vk_texture_eager_record` copy the targets that value rendered into staging buffers inside the same command buffer, so once the value has passed the write-back only copies from staging into the target's storage. Only a target that was written back within the last 64 timeline values is copied (the first write-back of a target takes the blocking path), and the staging of a target past that window, no longer wanted or released goes through the deferred free (`vk_defer_buffer_until`). A snapshot is used only when its value is the one that last rendered the target, nothing recorded a write to the image since (`wr_fence`) and the GPU has finished it; otherwise the write-back reads the image as before, and the exit line `vk: wb_eager:` counts the reasons. With frame-ahead in effect the exit line `vk: fence write-backs waited for the GPU` counts the write-backs that waited for a copy and the time they waited, for every value of the setting. `check` also reads the old way and compares.
- Frame ahead in place. Without shadow storage the GPU reads the game's own memory, as in Savage Wind's overlap, and `vk_ahead_init` (`runtime/vk_ahead.c`) turns on guards for what the GPU reads or writes there after the recording, each with a switch `TOTK_SYNC_AHEAD_<NAME>` (1 by default unless noted) for A/B runs. `MSYNC`: the VRAM mirrors' sync copies take the synced pages from a staging copy the replay thread makes at submit (`vk_memory.c` `stage_ranges`), not from guest memory when the GPU runs them; the frame wait returns only after the replay submitted the asked value, so those are that frame's bytes. A synced range that an earlier value still writes back into waits for that value first, or the copy would drop its GPU words. `WBMERGE`: every GPU write into a mirror goes back through the word merge (`wb_merge_record`), so a write-back that lands after the game wrote the range for the next frame puts back only the words the GPU changed. `DESWZ`: a texture the CPU rewrote after its last upload is deswizzled on the CPU (`upload_gpu`, reason `frame ahead`). `READS`: GPU writes into CPU-visible memory are listed with their value until it completes (bounded, `aw_add`), and an invalidate of a range not read lately waits for the writer's own value (`ahead_read`). `PARTS`: every part of a submission (`vk_sync_split`) also signals a second timeline semaphore, the mirror ranges a part's shaders wrote are merged back at its end (`vk_mem_mirror_part_end`), and those reads and the staged syncs wait for the part that wrote their range, not for the whole value; in a 4K fight on the 7900X the game's waits fell from 0.73 s to 2 ms a run. `MASK`: a word merge also sets a bit per word it wrote in its value's change mask (four slots per mirrored pool, one bit per 4 bytes, made on the pool's first merge), and a staged sync of a range that only such merges of one earlier value still write back into does not wait: the prologue copies it into the mirror with the merge shader, past the words the mask marks, and syncs the range again once that value completes, for a word the CPU wrote after the merge landed (`stage_ranges`, exit line `mem: sync-ahead masked syncs`). A range whose writing parts the GPU is already past at submit (`vk_sync_part_done`) is copied plainly: its merges are in guest memory. Writes of a value before the newest writer are waited for first (the whole value before it, which the GPU finishes before any part of the newest); a plain write-back or a reused slot keeps the wait for the writer. `ONESHOT`: the frame wait waits up to the value that rendered a dirty small target not written back within the last 16 frames (Savage Wind's one-off rule, `vk_texture_oneshot`), so a photo or a pick reads its own frame, while targets read every frame or in turns get the frame before. `QUERIES` (0 by default): the same for samples-passed reports; TotK reads those two updates after it asks (1.2.1 `f_70010c3298`). With import memory (`TOTK_MEMORY=import`, the integrated-GPU mode) the GPU reads vertex, index and storage data in place, which no guard covers (a check run saw the game rewrite about 10 KiB of them a frame after the wait, particles mostly), so the switch is refused there without shadow storage. The exit lines `mem: sync-ahead in place` and `sync-ahead: frame waits made exact` give the guards' waits and copies. `TOTK_SYNC_AHEAD_CHECK=1` runs the detector below with the late wait itself.
- Grass cut map. With in-place frame ahead and default eager write-back, replay can record a new render before the CPU receives the previous one. Keeping only the newest copy starved the game of grass updates and forced an exact wait every 17th frame. For consecutive renders of the linear RGBA8 cut map, `vk_texture.c` `eager_rotate_grass` keeps two staging copies. At a lagged wait, `write_previous_grass` returns the completed copy covered by the fence if storage is tracked, unchanged and unaliased. It leaves the newer render pending. Only a successful copy refreshes the 16-frame history. `wb_grass_lag = 0` (`TOTK_WB_GRASS_LAG=0`) restores the single copy for comparison. `wb_eager=check` compares the current render only.
- GPU time. A part's prologue (the shadow and mirror copies) is recorded after the part's command buffer but runs first. `vk_sync.c` `ts_submit_times` registers the reads of both timestamp pairs when the two are submitted, the prologue's first, so the completion thread reads them in GPU order: the prologue counts as GPU work, not as a gap between command buffers, and the part's interval is not dropped as an overlap. The recorder takes the pair indices with the submission, and `vk_sync_stamp_submit` stamps the CPU time under the queue lock, also when another thread records. `tests/gpu_timing_check.py` runs a part and its later-recorded prologue through the reader.
- Frame-ahead check. `TOTK_SYNC_AHEAD=check` keeps the frame wait exact and measures what a one-frame-late wait without shadow storage would race (`runtime/vk_ahead.c`). The replay notes, with each submission's value, every access of guest memory the GPU makes after the recording: in-place bindings of imported pools without a VRAM mirror (`VK_AHEAD_READ`), the mirror's sync copies (`vk_mem_mirror_prologue`), GPU deswizzle sources (`vk_texture.c` `upload_gpu`) and the mirror write-backs (`vk_mem_mirror_end`). At the frame wait for value A, whose late form would have waited for L, the notes of values in (L, A] form the frame's read set: merged per class, gap-joined into at most 512 write-watch queries that stamp the writes made so far into the shared page generations (`vk_mem_ahead_observe`). At the next frame-wait entry the queries run again, and every page of the set stamped since is a CPU write the late wait would have raced; memory without a write watch is compared by page hashes. GPU writes into CPU-visible memory and reports are listed with their value: an invalidate of a range written by a value in (L, A] of the last frame wait, and the fence write-back of a small target rendered by one, count as stale readbacks. One line `sync-ahead check:` per second of host time and a run summary with the largest offenders by pool at exit. `--probe-vkmem` checks the detector on a watched pool (`vk_ahead_selftest`); `tests/sync_ahead_check.py` checks that the wait stays exact.
- Recorder thread. The Vulkan calls the replay makes into its command buffer are made by a thread of their own (`vk_rec.c`, after Savage Wind Recomp and LAS Recomp): each `vkCmd*` copies its arguments into a packet of a ring and the recorder makes the calls in order; calls into other command buffers are made at once; the recorder also ends the command buffer, and the submit waits until it has. In the town on an RX 9070 the replay takes 17% less time on the submitting thread. It is off by default on AMD GPUs, where the driver loses the device or hangs the GPU at startup with it (`TOTK_VK_RECORDER=1` forces it on, `=0` makes every call on the submitting thread).
- Uniform snapshot. The game rewrites per-object uniform blocks on other threads soon after it submits the frame
  that reads them, while the replay still records it. At the start of a submission's replay every uniform range it
  binds from CPU-written pools is copied, and the draws bind the copy (`vk_usnap.c`, after MacNativeGames'
  `TOTK_UBO_SNAPSHOT`); without it, late draws read another object's matrix.
- Snapshot worker (`usnap_worker`). In the sequential replay `vk_usnap.c` `vk_usnap_prepare` hands `vk_mem_mirror_begin` to one more thread while the submitting thread builds the uniform snapshot; the two are independent, as in chunked replay (`vk_exec.c` `prep_run`). Without VRAM mirrors (`vk_mirror_on` 0) the submitting thread calls it itself, as it has nothing to do, and the switch defaults to off: the worker would only split the copy of a large snapshot. The worker asks for the P-cores of a hybrid CPU (`perf_core_thread`), as the replay waits for it. On a large fast snapshot the worker then copies a prefix of the merged, disjoint ranges while the submitting thread copies the rest and builds the lookup tables. The submitting thread keeps the bind list and the tables, and waits for the worker before it flushes the arena and before the replay, also when the submission has no snapshot. The worker fences its stores (the arena can be a write-combined mapping) before it signals. `tests/usnap_worker_check.py` checks the hand-off with and without mirrors, the shutdown and the fallback when the thread cannot start.
- Uniform updates. `nvnCommandBufferUpdateUniformBuffer` between the draws of a pass is replayed as an overlay: the
  bytes go to scratch memory, later bindings of the range bind them, and the copies into the game's buffers are
  recorded behind one barrier when the pass ends (`vk_exec_draw.c` `op_update_ub`, `TOTK_UB_OVERLAY`). A copy at the
  update itself would end the pass with a full barrier, which the terrain paid before most of its draws.
- Uniform-only updates (`ubo_lean`). In the sequential replay `vk_exec_draw.c` `bind_draw` asks `bind_fast_ok` again with the uniform slots ignored when it fails on them. `bind_uniforms` then takes each changed scalar uniform binding from the submission's snapshot (`vk_usnap_peek_reg`), only when its whole range is there and no inline update overlaps it, gathers every answer before it changes a descriptor, discards them if a texture or buffer generation moved meanwhile, and records the sets through `bind_sets`, the push, allocation and reuse step it shares with the full build. Any other case takes `bind_resources`. `c0_graphics` keeps the vertex and fragment driver constant banks of the recording by base instance and storage table: the bytes are immutable for the life of the recording's scratch, and no indirect dispatch patches graphics banks (compute keeps its own range per dispatch). With both, a change of base instance alone passes `bind_fast_ok` and updates just the c0 bindings. `tests/ubo_lean_check.py` and `tests/c0_cache_check.py` cover the fallbacks and the bank reuse.
- Driver data. The NVN driver keeps a per-stage constant bank (c0) that shaders read for things like point size, dispatch size and base instance. The back end fills it the way the driver does.
- Shaders: the Ryujinx translator 1.3.2 with MacNativeGames' patches and ours (`tools/xlate/patches/`), built with .NET 10 NativeAOT as `totk_xlate.exe` and run as a separate process. Its SPIR-V goes to Vulkan directly. `tools/prepare_shaders.py` and `totk.exe --prepare-shaders` translate and compile the variants of MacNativeGames' shared list ahead of play (29,587 for 1.4.3); the rest are translated on first use and cached on disk.
- Pipelines: `VK_EXT_graphics_pipeline_library` where the driver has it. Shader stages are compiled ahead into libraries; a draw that meets a new state links them at once (fast link), and an optimised pipeline replaces the linked one when a background thread finishes it. Pipeline keys seen in play are saved and built at boot. A draw whose pipeline is not ready is skipped when one of its pass's targets was rendered in the previous frame, and waits otherwise, so one-shot passes are never lost; a full-screen draw is skipped as well rather than waiting (`TOTK_PIPE_SKIP`); the stage libraries a waiting draw needs are built on idle workers in parallel (`TOTK_PIPE_WAIT`). Without the extension, a missing pipeline is built on a worker and the draw waits or is skipped by the same rule.
- Pipeline lookup (`pipe_ways`, `TOTK_PIPE_WAYS`). Each replay context keeps 2,048 graphics pipelines by draw state (`vk_exec_draw.c`, `PipeCache`), in groups of four that `pc_slot` replaces in turn, so states whose hashes share a group do not evict each other. `pc_match` compares the whole state before `prepare_draw` reuses a pipeline or its vertex input: the hash only picks the candidate and may differ between CPUs. The table takes about 0.73 MiB per context, plus the vertex inputs built on demand. `tests/pipe_cache_check.py` forces tag collisions and checks the replacement order.
- Resolution. Patch sets make the game read its output, swapchain and scene sizes from the patch page
  (MacNativeGames' sites); `resolution.c` sets them from `output_res` and `render_scale` and grows the texture heap
  and the application pool to match. When the window is larger than the output, `vk_fsr.c` runs AMD FSR 1 (EASU,
  RCAS) on the present. An `output_res` that is not 16:9 (more than 1% off, `res_is_16x9`) also switches on the
  `aspect` patch set, which hands the output's ratio to the camera, and `romfs.c` `overlay_init` loads the
  `romfs-patches-<w>x<h>` overlay for it when it exists (`tools/make_romfs_patches.py --aspect`, laid out by
  `tools/ultrawide_layout.py`; installer/steps.py Shapes builds one canonical folder per needed display/output shape,
  chosen by installer/screens.py). A wider layout moves the HUD to the
  screen's corners (`hud_width = 21:9` or `16:9` keeps it in the middle of the screen instead, from the `-hud21x9` or
  `-hud16x9` variant of the folder), a narrower one to its top and bottom edges. Shapes generates a capped variant
  only when selected, alongside the full layout and selected button prompts. `romfs.c` `shaped_name` checks the exact
  size then its canonical shape; a missing cap falls back to full, while the menu still offers preparation for the cap.
  Without any matching layout the output falls back to 16:9. The `aspect` setting (`fit`, the default; `stretch`) decides what the present does
  when the window's shape differs from the output's: `fit` letterboxes, where a 16:9 game in a wider window used to be
  stretched.
- HDR (`hdr = 1`, `vk_hdr.c`). The game tonemaps its scene into an r11g11b10f target, upscales it and draws the HUD
  into another float target, and a last draw copies that into the 8-bit sRGB window texture it presents. With HDR on,
  the tonemap's fragment shader (recognised by its constants and resource names, not a hash) runs as
  `shaders/hdr_tonemap.frag`, which keeps highlights up to the display's peak; the present reads the float target the
  window texture was copied from (any other last draw into it, such as a menu or a movie, leaves the window texture,
  shown at the HUD's white); a compute pass turns the picture into PQ code values in Rec. 2020 for an HDR10
  swapchain, which FSR 1 or the blit then scale; the in-game menu is drawn into an RGBA8 image and blended on at the
  HUD's white. Without an HDR10 surface format (Windows with "Use HDR" off, a compositor without colour management)
  the swapchain stays SDR. `TOTK_SHOTS` reads the window texture, so its pictures clip highlights in HDR. Frame
  generation (`frame_gen = fsr3`, `vk_fg.cpp`) stays off with HDR output until it is tested on an HDR display
  (`vk_fg_wanted`); its HDR path interpolates that float target instead of the window texture: the
  FidelityFX SDK takes it as scRGB, the picture before the HUD is a copy of the same target taken before the HUD's
  first draw, and the generated frame is an RGBA16F image the same compute pass encodes.
- DLAA (`vk_dlaa.c`, `dlaa`, off by default). NVIDIA DLSS at the scene's own size, through the driver's NGX core loaded
  at run time (no SDK code compiled in). It runs on the R11G11B10F light target right before the bloom chain's first
  pass, so post effects and the HUD read the anti-aliased picture. The scene's draws get a sub-pixel Halton viewport
  jitter; camera motion vectors are reprojected from the scene depth through this and last frame's view-projection of
  the scene camera block (constant bank c4), in double precision on the CPU. Per-object motion (`dlaa_objmv`,
  `vk_mvprev.c`, the per-object section of `vk_exec_draw.c`, translator patch 0015): solid scene draws whose position
  reads an object's own uniform blocks (bones c5, place c7, c6) are drawn a second time with a vertex shader variant
  that computes last frame's position from last frame's blocks (the game writes them into two copies that take turns;
  the uniform snapshot keeps both) and writes the difference into the motion image. `TOTK_MV_CHECK` measures the
  vectors against the picture, `TOTK_DLAA_TIMES` times the passes on the GPU. `fxaa` switches the game's own FXAA pass.
- AMD FSR (`scene_upscaler = fsr3` or `fsr4`). The same frame, jitter and motion vectors (with the per-object pass)
  go to AMD's FSR instead of DLSS: `vk_dlaa.c` `evaluate` calls `fsr_evaluate` where it would call NGX, and everything
  around it is shared, including the texture bias (AMD's log2(scene / output) - 1), `fsr_sharpness` (FSR's own RCAS in
  place of the FXAA's sharpening), the skip of the game's FXAA and of its copy of the scene onto itself, and the dynamic
  resolution held at 100 %. The camera's planes and field of view come from the scene camera block (`vk_fg.cpp`
  `vk_fg_camera`). FSR 3.1 (`vk_fsr3.cpp`) is compiled from the FidelityFX SDK 1.1.4 sources and runs on any GPU. FSR 4
  (`vk_ffx.c`, Windows) is AMD's FSR SDK 2.4 signed libraries: `amd_fidelityfx_loader_vk.dll` is loaded at run time from
  the executable's folder and finds `amd_fidelityfx_upscaler_vk.dll` next to it; only the descriptor layouts of
  `ffx_api_min.h` are compiled in. At start the upscaler versions the libraries offer for the device are listed and the
  newest FSR 4 is pinned; without one the scene upscaler stays off (no FSR 3 from the libraries). `vk_device.c` enables
  `VK_KHR_cooperative_matrix` and `VK_EXT_shader_float8` with their features when FSR 4 is picked and the device has
  them. Both hold one context per output size, made again when it changes.
- Occlusion queries never block the CPU; a result that is not ready counts as visible.
- ASTC textures are uploaded as they are where the device reports `textureCompressionASTC_LDR`, and decoded by a compute shader everywhere else (`vk_astc.c`, `TOTK_ASTC`). The CPU decoder (`tex_astc*.c`) is the fallback and the test oracle.
- Draw state. A draw whose program, bound state and textures repeat reuses the previous draw's shaders and skips rebuilding its descriptor sets; descriptor sets are written through update templates (`vk_exec_draw.c`, `vk_pipeline.c`).
- Allocation: Vulkan Memory Allocator. Debugging: Vulkan validation layers, per-pass frame dumps (`TOTK_DUMP`, `vk_dump.c`) and a flight recorder (`TOTK_FLIGHT`). RenderDoc hides `VK_EXT_external_memory_host` from the application, so under it CPU-visible pools get shadow storage, as on any GPU without the extension; captures on that path are untested.

Maxwell behaviour the back end has to match, and the TotK bugs other ports fixed: [maxwell.md](maxwell.md).

Why Vulkan rather than D3D12 or wgpu:

- The translator emits SPIR-V, which Vulkan consumes as is. D3D12 would add a SPIR-V to DXIL step; wgpu would add SPIR-V to WGSL through Naga and drop features the game uses (bindless textures, some atomics).
- LAS Recomp's Vulkan back end is a working reference on Windows.
- The same back end runs on Linux.

### 5. Toolchain

- Generated C: MSYS2 UCRT64 Clang + LLD. The generated code uses GNU extensions (`__int128`, `musttail`, vector types) that `cl.exe` cannot compile.
- Host code: the same Clang, C11.
- Builds: `tools/build_game.py` writes a Ninja file and runs MSYS2 Ninja. Every object is hashed before linking, because a faulty RAM module once flipped bits in stored objects.
- Analysis: Ghidra with the Switch loader, Capstone, `llvm-objdump`.
- Players: the installer ([installer.md](installer.md)) builds the game code on the player's machine with a bundled llvm-mingw, so no recompiled code is ever distributed.

