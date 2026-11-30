# diagnostics Specification

## Purpose
What `totk.exe` tells a player, a contributor or an agent about a run: the command-line modes (`--selftest`, the
`--probe-*` modes) and their exit codes, the log file, the `[host]` log prefix and `TOTK_TRACE`, the crash report and
the fatal-error path, the flight recorder, frame dumps, RenderDoc captures and the system-info text. What each probe
checks inside its subsystem belongs to that subsystem's capability (`host-runtime`, `vulkan-renderer`,
`shader-pipeline`, `mods`, `settings`); the version line at the top of the log is `game-versions`'s; the loading
window that shows a fatal error is `display`'s; perf lines and measuring tools are `frame-rate-and-performance`'s; the
menu buttons that copy system info or open the log folder are `settings-ui`'s; how settings are read is `settings`'s.

## Requirements

### Requirement: Mode selection from the command line
`totk.exe` MUST run the one mode named by its first unrecognised `--` argument (`--selftest`, a `--probe-*` mode,
`--prepare-shaders`, `--warm-shaders`, `--boot`, `--plugin-init DIR`) and exit with the value that mode returns, and
run the game when no mode is given.

#### Scenario: Probe run
- **WHEN** `totk.exe --probe-kernel` runs
- **THEN** the kernel probe runs instead of the game and its return value is the process exit code

#### Scenario: Paths on the command line
- **WHEN** `totk.exe --exefs DIR --romfs DIR --probe-fs` runs
- **THEN** the probe uses those folders in place of `TOTK_EXEFS` and `TOTK_ROMFS`, the folders next to `totk.exe` and the paths baked in at build time

### Requirement: Usage errors exit with code 2
`totk.exe` MUST print a usage line on stderr and exit with code 2 when a mode is not known, an option lacks its
value, a second mode or any non-option argument is given, `--seconds` is not a number in (0, 1e6], `--shot` comes
without `--seconds`, or `--seconds` is combined with a mode.

#### Scenario: Unknown mode
- **WHEN** `totk.exe --probe-nothing` runs
- **THEN** it prints a `usage: ...` line on stderr and exits 2

#### Scenario: Screenshot without a run length
- **WHEN** `totk.exe --shot out.png` runs without `--seconds`
- **THEN** it exits 2 without starting the game

### Requirement: Invalid graphics back end exits with code 2
`totk.exe` MUST exit with code 2 before parsing its mode when `TOTK_GPU` (the environment variable or its totk.ini
key) has a value other than `null` or `vulkan`.

#### Scenario: Misspelt back end
- **WHEN** `TOTK_GPU=vk` is set and `totk.exe --selftest` runs
- **THEN** stderr has a line saying TOTK_GPU must be null or vulkan, naming `vk`, and the exit code is 2

### Requirement: Self-test
`--selftest` MUST check, without game files, the CPU instruction level, the module layout, the dispatch table of every
linked function start, a registered host function, kernel-region allocation and the memory SVCs, print `FAIL` lines
for failed checks and `selftest: passed (0 failures)` or `selftest: FAILED (<n> failures)`, and exit 0 or 1.

#### Scenario: Healthy build
- **WHEN** `build/<ver>/totk.exe --selftest` runs on a CPU with the instruction level the build targets
- **THEN** stdout has the layout, dispatch and memory lines and `selftest: passed (0 failures)`, and the exit code is 0

#### Scenario: Broken dispatch table
- **WHEN** a function start does not dispatch to its own function
- **THEN** a `FAIL:` line names the module and address, the summary says `FAILED` and the exit code is 1

### Requirement: Self-test checks the build's CPU level
The self-test MUST require AVX2, FMA and BMI2 in a build compiled for x86-64-v3 and SSE4.2 and POPCNT in a build
compiled for x86-64-v2 (`RT_CPU_LEVEL`, from `native-build`'s `--cpu`).

#### Scenario: v3 build on a CPU without AVX2
- **WHEN** the self-test of a default (x86-64-v3) build reaches its CPU check on a CPU without AVX2
- **THEN** it prints `cpu: x86-64-v3 (AVX2, FMA, BMI2) MISSING`, counts a failure and exits 1

### Requirement: DPI probe on Windows only
`--probe-dpi` MUST be a mode only in Windows builds; elsewhere it is an unknown mode.

#### Scenario: Linux build
- **WHEN** `totk --probe-dpi` runs on Linux
- **THEN** it prints the usage line and exits 2

### Requirement: Probes without their data skip successfully
`--probe-movie` without a RomFS image or a movie in it (once its checks that need no game data passed) and
`--probe-discord` without a Discord client MUST print that they skipped and exit 0.

#### Scenario: No RomFS
- **WHEN** `--probe-movie` runs, its frame-fit check passes and the RomFS image is absent
- **THEN** it prints `probe-movie: skipped: no RomFS image at ...` and exits 0

#### Scenario: No Discord client
- **WHEN** `--probe-discord` runs and no `discord-ipc-0..9` endpoint answers
- **THEN** stderr has `discord: probe skipped: no client on discord-ipc-0..9` and the exit code is 0

### Requirement: Crash-report probes
`--probe-crash-call` and `--probe-crash-null` MUST fault on purpose (inside the C runtime library, and through a null
function pointer) so the crash report runs, and exit 1 after printing `probe-crash: still running, the crash did not
happen` if no fault occurred.

#### Scenario: Fault in a library
- **WHEN** `totk.exe --probe-crash-call` runs
- **THEN** the log has a `FATAL:` line naming the C runtime library and the process exits 71
- **AND** on Windows the report lists the host frames in `totk.exe` that called it

#### Scenario: Null call
- **WHEN** `totk.exe --probe-crash-null` runs
- **THEN** the `FATAL:` line says the address is outside every module and the process exits 71

### Requirement: Log file of a game run
A game run (no mode) whose stderr is not a disk file MUST also write its log to `logs/totk.log` in the folder of
`totk.exe`, including the lines logged before the file opened (up to 32 KiB), and log `[host] log: <path>`.

#### Scenario: Started from Explorer or a shortcut
- **WHEN** the player starts `totk.exe` without redirecting stderr
- **THEN** `logs/totk.log` next to `totk.exe` holds the run's log, and the log has a `[host]` line `log: <path>`

#### Scenario: stderr already a file
- **WHEN** a tool starts `totk.exe` with stderr redirected to a file (`tools/run_game.py`, `2> file`)
- **THEN** no `logs/totk.log` is written and the log goes to that file only

#### Scenario: Probe or self-test
- **WHEN** `totk.exe` runs any mode
- **THEN** it writes no log file and logs to stderr only

### Requirement: Log rotation
Each game run that opens the log file MUST first move `totk.log` to `totk.1.log` and each `totk.<n>.log` to
`totk.<n+1>.log` up to `totk.4.log`, keeping five logs.

#### Scenario: Crash then restart
- **GIVEN** a run that crashed and left `logs/totk.log`
- **WHEN** the player starts the game again
- **THEN** the crashed run's log is `logs/totk.1.log` and the new run writes a new `logs/totk.log`

### Requirement: Log file size cap
The log file MUST stop growing at 64 MiB, with one line `[host] log: the file reached 64 MiB, the rest of this run goes
to stderr only`, while stderr keeps receiving every line.

#### Scenario: Heavy tracing
- **WHEN** a game run with `TOTK_TRACE=all` logs more than 64 MiB
- **THEN** the file ends its growth at that line and later lines appear on stderr only

### Requirement: Host log line prefix
Lines the runtime logs through `rt_log` MUST start with `[host] ` and end with a newline, while `rt_logf` and the
`FATAL:` lines are written without that prefix.

#### Scenario: Runtime message
- **WHEN** the runtime logs the power setting at start
- **THEN** the log line reads `[host] power: ...`

### Requirement: Trace switches
`TOTK_TRACE` MUST take a comma-separated list of `svc`, `host`, `ipc`, `fs`, `gfx`, `perf`, `sched`, `audio`, `present`
and `all`, switch on each named trace, and log each unknown item with the list of known ones.

#### Scenario: Two traces
- **WHEN** `TOTK_TRACE=perf,sched` is set
- **THEN** the perf and scheduler traces are on and the others stay off

#### Scenario: Typo
- **WHEN** `TOTK_TRACE=perf,shed` is set
- **THEN** the log has a `[host]` line naming the unknown item `shed` and the known items, and perf tracing is on

### Requirement: Crash report
On a crash the runtime MUST write a report to the log that starts with a `FATAL: <exception> (<code>) at host
<address> (<module>+<offset>)` line and goes on with the memory commit and, where they apply, the lifted function,
host and guest registers, host and guest frames and the memory at the register values, and then end the process with
exit code 71 (in a game run whose loading window is open, once the player closes it).

#### Scenario: Fault in lifted code
- **WHEN** a guest thread faults inside a lifted function
- **THEN** the log has the `FATAL:` line, `  in lifted function f_<addr>`, the host registers and code bytes around rip, the guest registers `x0` to `x30`, `sp`, `pc`, `lr` and the guest frame chain
- **AND** the process exit code is 71

#### Scenario: Fault outside a guest thread
- **WHEN** a host-only thread faults
- **THEN** the report has `  not on a guest thread` in place of the guest registers

#### Scenario: Second fault while reporting
- **WHEN** another thread crashes while the report is being written
- **THEN** that thread ends the process with exit code 71 at once

### Requirement: Crash sources on Windows
On Windows the crash report MUST run for access violations, illegal or privileged instructions, integer division by
zero, stack overflows and in-page errors in `totk.exe`, for heap corruption anywhere, for any exception no other
handler took (C++ exceptions with their type, and `what()` for a `std::exception`), for `abort()` and for invalid C
runtime parameters.

#### Scenario: Driver thread fault
- **WHEN** a GPU driver's own thread faults and no handler takes the exception
- **THEN** the report names the driver module by its export name and lists up to 12 frames in other modules plus the frames in `totk.exe`

#### Scenario: Assertion
- **WHEN** host code calls `abort()`
- **THEN** the report has `FATAL: abort` and the host frames in `totk.exe` from the caller of `abort`

### Requirement: Crash sources on Linux
On Linux the crash report MUST run for SIGSEGV, SIGBUS, SIGILL and SIGFPE in the executable or any library, except a
SIGSEGV write fault that the memory write hook (which sees every SIGSEGV write fault first) takes and retries.

#### Scenario: Fault in a library
- **WHEN** a Mesa library faults with SIGSEGV
- **THEN** the report names the library file and the access kind and address

### Requirement: Fatal error path
`rt_fatal` MUST log `FATAL: <message>`, then a `[host]` line `fatal: memory commit: this process <n> MB, the system <n> of <n> MB`, then, in a game run without `--seconds` whose loading window is open, show the message there and wait until the player closes it, and end the process with exit code 70.

#### Scenario: Unknown service
- **WHEN** guest code calls a service the runtime does not implement and the runtime calls `rt_fatal`
- **THEN** the log has `FATAL: ` with the message and the memory commit line, and the exit code is 70, as the IPC, NVN and overlay probes check in child processes

#### Scenario: Fatal before the game window
- **GIVEN** a game run without a mode or `--seconds` whose loading window is still open
- **WHEN** the runtime calls `rt_fatal`
- **THEN** the loading window shows the message and the process exits with code 70 after the player closes it

#### Scenario: Fatal in a probe or scripted run
- **WHEN** `rt_fatal` runs during `--boot`, `--seconds` or a probe
- **THEN** the process exits with code 70 without waiting for a window

### Requirement: free_cores note on crashes
When the experimental `free_cores = 1` mode is on, both the crash report and `rt_fatal` MUST add a line saying the game
crashes in that mode and to set `free_cores = 0` before reporting the crash.

#### Scenario: Crash with free_cores on
- **GIVEN** `free_cores = 1` in `totk.ini`
- **WHEN** the game crashes
- **THEN** the log has a `[host]` line `fatal: free_cores = 1 was on: ...` after the report

### Requirement: Flight recorder ring
With `TOTK_FLIGHT=1` the runtime MUST keep one record per present (interval, render-thread blocked time per kind,
event counts) for the last `TOTK_FLIGHT_FRAMES` presents (default 600, clamped to 64..7200) and, unless
`TOTK_FLIGHT_THUMBS=0`, a 320x180 thumbnail each.

#### Scenario: Recorder on
- **WHEN** a game run starts with `TOTK_FLIGHT=1`
- **THEN** the log has a `[host]` line `flight: on: last 600 frames, thumbnails 320x180; ...` naming the dump folder

#### Scenario: Recorder off
- **WHEN** `TOTK_FLIGHT` is unset or `0`
- **THEN** no records are kept and no dump is ever written

### Requirement: Flight recorder triggers
The flight recorder MUST start a dump on an F8 press in the game window, at each frame listed in `TOTK_FLIGHT_AT` (up
to 16), and
on a frame interval over `TOTK_FLIGHT_SPIKE_MS` (default 100, 0 turns it off) after the first 30 presents at most once
per 10 s, holding one pending dump at a time.

#### Scenario: Hitch
- **GIVEN** the recorder is on with the default spike threshold and has recorded more than 30 presents
- **WHEN** a frame takes 150 ms
- **THEN** a dump with reason `spike` is written, and another spike within 10 s starts none

#### Scenario: Frame number
- **WHEN** `TOTK_FLIGHT_AT=5000` is set
- **THEN** a dump with reason `TOTK_FLIGHT_AT` covers frame 5000

### Requirement: Flight recorder dump contents
A flight dump MUST go to `<dir>/<YYYYMMDD-HHMMSS>-f<frame>/` under `TOTK_FLIGHT_DIR` (default `flight` beside the
folder of `totk.exe`), hold in `frames.tsv` the ring's records up to 30 presents (at most a quarter of the ring) after
the trigger and one `f<frame>.png` (frame number padded to six digits) per thumbnail read back, and be written by a
background thread.

#### Scenario: Dump written
- **WHEN** a dump completes
- **THEN** the log has a `[host]` line `flight: dump <dir>: <reason> at frame <n> ...` and `tools/flight_view.py <dir>` reads the folder

#### Scenario: Folder not writable
- **WHEN** the dump folder cannot be created
- **THEN** the log has a `[host]` line `flight: cannot create <dir>` and the game goes on

### Requirement: Frame dump
With `TOTK_DUMP=<frame>` the Vulkan back end MUST write, for that frame, a PNG per render-pass target and storage image
written by a dispatch (up to 400 passes and 2 GiB of PNGs), plus `passes.txt` and `images.txt`, into `TOTK_DUMP_DIR` (default `dump`), and stop with
`rt_fatal` when it cannot open those text files.

#### Scenario: Dump of one frame
- **WHEN** a run with `TOTK_DUMP=1200` presents frame 1200
- **THEN** the log has a `[host]` line `vk_dump: frame 1200: <n> passes and dispatches, about <m> MB of PNGs in dump`

#### Scenario: Dump folder unwritable
- **WHEN** `passes.txt` or `images.txt` cannot be created in the dump folder
- **THEN** the log has `FATAL: vk_dump: cannot write to <dir>` and the exit code is 70

### Requirement: RenderDoc capture
With `TOTK_RDOC=<frame>[,<frame>...]` (up to 64 frames) the runtime MUST load the RenderDoc library before creating the
Vulkan instance and capture each listed frame from the end of the previous present to the end of its own, into
`TOTK_RDOC_DIR` (default `build/captures`).

#### Scenario: Library missing
- **WHEN** `TOTK_RDOC=300` is set and the library cannot be loaded from `TOTK_RDOC_DLL` or its default path
- **THEN** the log has a `[host]` line `rdoc: cannot load <path>; set TOTK_RDOC_DLL` and the game runs without captures

#### Scenario: Capture taken
- **WHEN** RenderDoc is loaded and frame 300 is presented
- **THEN** the log has a `[host]` line `rdoc: frame 300 captured: <file>`, or a line saying the capture of frame 300 failed when RenderDoc reports none

### Requirement: System information text
The system-info text MUST list the OS, the CPU name and logical processor count, the RAM total, in use and used by
the game (when the OS reports it), the Vulkan device
with vendor and device ids, device-local memory and driver version (or `GPU: no Vulkan device yet`), and every
setting that has a value, marking those that come from the environment.

#### Scenario: Copy for a bug report
- **WHEN** the player uses the menu action that copies system info
- **THEN** the clipboard holds `TotK Recomp system info` followed by those lines and `Settings with a value:` with `  none` when no setting is set

### Requirement: Log folder lookup
The folder the runtime names as the log folder MUST be the folder of the open log file, else of the file stderr is
redirected to, else of `totk.exe`.

#### Scenario: Run with redirected stderr
- **WHEN** a run's stderr goes to `build/<ver>/logs/run.log` and the menu asks for the log folder
- **THEN** the folder is `build/<ver>/logs`

## Open Questions
- The mode list at the top of `runtime/main.c`, which `docs/building.md`, `docs/agents/running.md` and
  `CONTRIBUTING.md` name as the list of probes, leaves out `--probe-cfg`, `--probe-vkdevice`, `--probe-crash-call`,
  `--probe-crash-null`, `--prepare-shaders`, `--warm-shaders` and `--plugin-init`, and does not say `--probe-dpi` is
  Windows only; the `usage` line leaves out `--probe-vkdevice` although `main` dispatches it. Should both lists match
  the dispatch in `main`?
- RenderDoc: `docs/controls.md` ("RenderDoc capture (blocked)") cites `runtime/rdoc_win.c`, which does not exist (the
  code is `runtime/rdoc.c`, `rdoc_init`); `docs/agents/running.md` and the header of `runtime/vk_dump.c` say RenderDoc
  cannot capture this renderer, `docs/architecture.md` says pools get shadow storage under it, while `rdoc_init` sets
  RenderDoc's AllowUnsupportedVendorExtensions option to keep `VK_EXT_external_memory_host` and `docs/settings.md`
  (`rdoc`) says captures are written. Which describes today's behaviour?
- `docs/agents/running.md` places the crash report "at the end of the log"; `crash_handler` does not stop other
  threads, which can log after the report until the process ends, and `rt_fatal` writes more lines after its `FATAL:`
  line. Should the doc say the log has the report instead?
- The frame dump folder (`TOTK_DUMP_DIR`, default `dump`) and the RenderDoc folder (default `build/captures`) are
  relative to the working directory, while the flight recorder's default is relative to the folder of `totk.exe`
  (`flight_init`); is that difference intended?
- Lines logged before `log_open` beyond the 32 KiB early buffer (`g_log_early` in `runtime/main.c`) reach stderr but
  are silently missing from `logs/totk.log`; is a note in the file wanted?
- On Linux the crash report covers only the four fault signals (`fault_install`); `abort()` is reported on Windows
  (`plat_crash_hook`) but not on Linux. Intended?
- `tools/build_game.py` compiles the runtime, `runtime/main.c` included, with the same `-march` as the lifted code
  (`RT_FLAGS`, `set_cpu`), so code that runs before `check_cpu` (`mem_init`, `cfg_init`, the power and log setup in
  `main`) may already use AVX2 on a CPU without it and end in the crash report (exit 71) instead of the `MISSING`
  line. Is the self-test's CPU check meant to be reachable on such a CPU?
