# diagnostics Specification

## Purpose
What `totk.exe` tells a player, a contributor or an agent about a run: the command-line modes and their exit codes,
the log file, `TOTK_TRACE`, the crash report, the flight recorder, frame dumps, RenderDoc captures and the system-info
text. It owns the `[host] ` prefix that `rt_log` writes (other specs quote the text after it) and the fatal path:
`rt_fatal`'s lines, exit code 70, and the loading-window wait only in a player run without `--seconds`. What each probe
checks is its subsystem's (`host-runtime`, `vulkan-renderer`, `shader-pipeline`, `mods`, `settings`); the version line
is `game-versions`'s; the loading window itself is `display`'s; perf lines are `frame-rate-and-performance`'s; the
menu buttons are `settings-ui`'s.

## Requirements

### Requirement: Mode selection from the command line
`totk.exe` MUST run the one mode named by its first `--` argument that is not a path or run-length option
(`--selftest`, a `--probe-*` mode, `--prepare-shaders`, `--warm-shaders`, `--boot`, `--plugin-init DIR`), exit with
the value that mode returns, and run the game when no mode is given.

#### Scenario: Probe run
- **WHEN** `totk.exe --probe-kernel` runs and the probe returns
- **THEN** the kernel probe runs instead of the game and its return value is the process exit code

#### Scenario: Paths on the command line
- **WHEN** `totk.exe --exefs DIR --romfs DIR --probe-fs` runs
- **THEN** the probe uses those folders in place of `TOTK_EXEFS` and `TOTK_ROMFS`, the folders next to `totk.exe` and the paths baked in at build time

### Requirement: Unknown or extra arguments exit with code 2
`totk.exe` MUST print a `usage: ...` line on stderr and exit with code 2 when its mode is not known, an option lacks
its value, or a second mode or a non-option argument is given.

#### Scenario: Unknown mode
- **WHEN** `totk.exe --probe-nothing` runs
- **THEN** stderr has a `usage: ...` line and the exit code is 2

#### Scenario: Two modes
- **WHEN** `totk.exe --selftest --probe-kernel` runs
- **THEN** stderr has a `usage: ...` line, the exit code is 2 and neither mode runs

### Requirement: Run-length options checked
`totk.exe` MUST print the usage line and exit with code 2 when `--seconds` is not a number in (0, 1e6], when `--shot`
comes without `--seconds`, or when `--seconds` is combined with a mode.

#### Scenario: Screenshot without a run length
- **WHEN** `totk.exe --shot out.png` runs without `--seconds`
- **THEN** it exits 2 without starting the game

#### Scenario: Zero seconds
- **WHEN** `totk.exe --seconds 0` runs
- **THEN** it exits 2 without starting the game

### Requirement: Invalid graphics back end exits with code 2
`totk.exe` MUST exit with code 2 before parsing its mode when `TOTK_GPU` (the environment variable or its totk.ini
key) has a value other than `null` or `vulkan`.

#### Scenario: Misspelt back end
- **WHEN** `TOTK_GPU=vk` is set and `totk.exe --selftest` runs
- **THEN** stderr has the line `TOTK_GPU must be null or vulkan, not 'vk'` and the exit code is 2

### Requirement: Self-test
`--selftest` MUST run its checks without game files (CPU level, module layout, dispatch table, a host function,
kernel-region allocation, memory SVCs) and print `selftest: passed (0 failures)` and exit 0 when none failed, else
`selftest: FAILED (<n> failures)` and exit 1.

#### Scenario: Healthy build
- **WHEN** `build/<ver>/totk.exe --selftest` runs on a CPU with the instruction level the build targets
- **THEN** stdout has the layout, dispatch and memory lines and `selftest: passed (0 failures)`, and the exit code is 0

#### Scenario: Broken dispatch table
- **WHEN** a function start does not dispatch to its own function
- **THEN** a `  FAIL: ...` line names the module and address, the summary says `FAILED` and the exit code is 1

### Requirement: Self-test checks the build's CPU level
The self-test MUST require AVX2, FMA and BMI2 in a build compiled for x86-64-v3 and SSE4.2 and POPCNT in a build
compiled for x86-64-v2 (`RT_CPU_LEVEL`, from `native-build`'s `--cpu`).

#### Scenario: v3 build on a CPU without AVX2
- **WHEN** the self-test of a default (x86-64-v3) build reaches its CPU check on a CPU without AVX2
- **THEN** it prints `cpu: x86-64-v3 (AVX2, FMA, BMI2) MISSING`, counts a failure and exits 1

### Requirement: DPI probe on Windows only
`--probe-dpi` MUST be a mode in Windows builds only, and an unknown mode in other builds.

#### Scenario: Linux build
- **WHEN** `totk --probe-dpi` runs on Linux
- **THEN** it prints the usage line and exits 2

### Requirement: Movie probe skips without game data
Once its frame-fit check passed, `--probe-movie` MUST print a `probe-movie: skipped: ...` line on stdout and exit 0
when the RomFS image is absent or the RomFS index lists no movie.

#### Scenario: No RomFS
- **WHEN** `--probe-movie` runs, its frame-fit check passes and `<romfs>/romfs.bin` is absent
- **THEN** stdout has `probe-movie: skipped: no RomFS image at <romfs>/romfs.bin (game data absent; extract it with tools/extract.py)` and the exit code is 0

### Requirement: Discord probe skips without a client
`--probe-discord` MUST print `discord: probe skipped: no client on discord-ipc-0..9` on stderr and exit 0 when none of
the endpoints `discord-ipc-0` to `discord-ipc-9` answers the handshake with a Ready frame within 2 s.

#### Scenario: No Discord client
- **WHEN** `--probe-discord` runs and no Discord client is running
- **THEN** stderr has `discord: probe skipped: no client on discord-ipc-0..9` and the exit code is 0

### Requirement: Crash-report probes
`--probe-crash-call` (a fault inside the C runtime library) and `--probe-crash-null` (a call through a null function
pointer) MUST fault on purpose so that the crash report runs and ends the process with exit code 71.

#### Scenario: Fault in a library
- **WHEN** `totk.exe --probe-crash-call` runs
- **THEN** stderr has a `FATAL: ...` line naming the C runtime library and the exit code is 71
- **AND** on Windows the report lists the host frames in `totk.exe` that called it

#### Scenario: Null call
- **WHEN** `totk.exe --probe-crash-null` runs
- **THEN** the `FATAL: ...` line has `(outside every module)` and the exit code is 71

### Requirement: Log file of a game run
A game run (no mode) whose stderr is not a disk file MUST also write its log to `logs/totk.log` in the folder of
`totk.exe`, with the lines logged before the file opened (up to 32 KiB), and log a line `log: <path>`.

#### Scenario: Started from Explorer or a shortcut
- **WHEN** the player starts `totk.exe` without redirecting stderr
- **THEN** `logs/totk.log` next to `totk.exe` holds the run's log, and the log has a line `log: <path>`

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
The log file MUST stop growing at 64 MiB, with one line `log: the file reached 64 MiB, the rest of this run goes to
stderr only`, while stderr keeps receiving every line.

#### Scenario: Heavy tracing
- **WHEN** a game run with `TOTK_TRACE=all` logs more than 64 MiB
- **THEN** the file's last line is `[host] log: the file reached 64 MiB, the rest of this run goes to stderr only` and later lines appear on stderr only

### Requirement: Host log line prefix
Each line the runtime logs through `rt_log` MUST be written as `[host] ` followed by the message and a newline.

#### Scenario: Runtime message
- **WHEN** the runtime logs the power setting at start
- **THEN** the log line reads `[host] power: ...`

### Requirement: Trace switches
`TOTK_TRACE` MUST take a comma-separated list of `svc`, `host`, `ipc`, `fs`, `gfx`, `perf`, `sched`, `audio`, `present`
and `all`, and switch on each named trace (`all`: every one).

#### Scenario: Two traces
- **WHEN** `TOTK_TRACE=perf,sched` is set
- **THEN** the perf and scheduler traces are on and the others stay off

### Requirement: Unknown trace item logged
`TOTK_TRACE` MUST log each item it does not know with the list of known items, and still switch on the known ones.

#### Scenario: Typo
- **WHEN** `TOTK_TRACE=perf,shed` is set
- **THEN** the log has a line `TOTK_TRACE: unknown item 'shed' (svc, host, ipc, fs, gfx, perf, sched, audio, present, all)` and perf tracing is on

### Requirement: Crash report first lines
On a crash the runtime MUST write, without the `[host] ` prefix, `FATAL: <what> (<code>) at host <address> (<module>+<offset>)...`
and then `  memory commit: this process <n> MB, the system <n> of <n> MB`, and end the process with exit code 71.

#### Scenario: Fault in totk.exe
- **WHEN** host code in `totk.exe` reads an unmapped address
- **THEN** the log has `FATAL: access violation (<code>) at host <address> (totk+<offset>), reading address <addr>` and the memory commit line
- **AND** the exit code is 71

### Requirement: Crash report guest state
When the crash happens on a guest thread, the crash report MUST add the guest registers `x0` to `x30`, `sp`, `pc`,
`lr` and the guest frame chain, and the line `  not on a guest thread` in their place otherwise.

#### Scenario: Fault in lifted code
- **WHEN** a guest thread faults inside a lifted function
- **THEN** the log has `  in lifted function f_<addr> = ...`, the guest registers and `  guest frame ...` lines

#### Scenario: Fault outside a guest thread
- **WHEN** a host-only thread faults
- **THEN** the report has `  not on a guest thread` in place of the guest registers

### Requirement: Crash report host registers
For a fault (not `abort` or an invalid C runtime parameter on Windows), the crash report MUST add the 16 host
general-purpose registers and the machine code bytes around the faulting instruction.

#### Scenario: Fault with a context
- **WHEN** a thread faults with an access violation
- **THEN** the report has the `rax` to `r15` values and a `  host code at rip-<n>: ...` line

### Requirement: Second crash while reporting
A thread that crashes while the crash report is being written MUST end the process with exit code 71 at once.

#### Scenario: Second fault
- **WHEN** another thread crashes while the report is being written
- **THEN** the process exits with code 71 without a second `FATAL: ...` line

### Requirement: Crash sources on Windows for faults in totk.exe
On Windows the crash report MUST run, as the fault happens, for an access violation, illegal or privileged
instruction, integer division by zero, stack overflow or in-page error whose instruction is in `totk.exe`, except an
access violation that the memory fault hook (registered first) takes and retries.

#### Scenario: Division by zero
- **WHEN** host code in `totk.exe` divides an integer by zero
- **THEN** the log has `FATAL: integer division by zero (0xc0000094) at host ...` and the exit code is 71

### Requirement: Crash sources on Windows for unhandled exceptions
On Windows the crash report MUST run for any exception that no handler took, in any module, naming the module by
its export name and, for a C++ exception, its type and, for a `std::exception`, `what()`.

#### Scenario: Driver thread fault
- **WHEN** a GPU driver's own thread faults and no handler takes the exception
- **THEN** the report names the driver module by its export name and lists up to 12 frames in other modules plus the frames in `totk.exe`

### Requirement: Heap corruption on Windows
On Windows the crash report MUST run for a heap corruption (`0xc0000374`) raised in any module.

#### Scenario: Corrupt heap
- **WHEN** the heap manager raises a heap corruption
- **THEN** the log has a `FATAL: ... (0xc0000374) ...` line and the exit code is 71

### Requirement: Crash sources on Windows for abort and invalid parameters
On Windows the crash report MUST run for `abort()` and for an invalid parameter to a C runtime function, listing the
host frames in `totk.exe` from the caller.

#### Scenario: Assertion
- **WHEN** host code calls `abort()`
- **THEN** the report has `FATAL: abort (0x16) at host <address> (totk+<offset>)` and the host frames in `totk.exe`

### Requirement: Crash sources on Linux
On Linux the crash report MUST run for SIGSEGV, SIGBUS, SIGILL and SIGFPE in the executable or any library, except a
SIGSEGV write fault that the memory write hook (which sees every SIGSEGV write fault first) takes and retries.

#### Scenario: Fault in a library
- **WHEN** a Mesa library faults with SIGSEGV
- **THEN** the report names the library file and the access kind and address

### Requirement: Fatal error path
`rt_fatal` MUST write `FATAL: <message>` without the `[host] ` prefix, then a line `fatal: memory commit: this process
<n> MB, the system <n> of <n> MB`, and end the process with exit code 70.

#### Scenario: Fatal in a probe
- **WHEN** the runtime calls `rt_fatal` during a probe
- **THEN** stderr has `FATAL: <message>`, then `[host] fatal: memory commit: ...`, and the exit code is 70

#### Scenario: Fatal in a scripted run
- **WHEN** `rt_fatal` runs during a `--seconds` run
- **THEN** the process exits with code 70 without waiting for a window

### Requirement: Fatal report waits for the loading window in a player run
In a game run without `--seconds` whose loading window (`display`'s) is still open, `rt_fatal` and the crash report
MUST show the message in that window and end the process only after the player closes it.

#### Scenario: Fatal before the game window
- **GIVEN** a game run without a mode or `--seconds` whose loading window is still open
- **WHEN** the runtime calls `rt_fatal`
- **THEN** the loading window shows the message and the process exits with code 70 after the player closes it

#### Scenario: Crash before the game window
- **GIVEN** the same run
- **WHEN** a thread other than the loading window's own crashes
- **THEN** the process exits with code 71 after the player closes the loading window

### Requirement: free_cores note on crashes
In a run whose kernel started with the experimental `free_cores = 1`, the crash report and `rt_fatal` MUST add a
line saying the game crashes in that mode and to set `free_cores = 0` before reporting the crash.

#### Scenario: Crash with free_cores on
- **GIVEN** `free_cores = 1` in `totk.ini`
- **WHEN** the game crashes
- **THEN** the log has a line `fatal: free_cores = 1 was on: the game crashes in this experimental mode; set free_cores = 0 in totk.ini before reporting this crash`

### Requirement: Flight recorder ring
With `TOTK_FLIGHT=1` the runtime MUST keep one record per present of the Vulkan back end for the last
`TOTK_FLIGHT_FRAMES` presents (default 600, clamped to 64..7200) and, unless `TOTK_FLIGHT_THUMBS=0`, a 320x180
thumbnail each.

#### Scenario: Recorder on
- **WHEN** a game run starts with `TOTK_FLIGHT=1` and no other flight setting
- **THEN** the log has a line `flight: on: last 600 frames, thumbnails 320x180; dump on F8, on a frame over 100 ms (one per 10 s), to <dir>`

#### Scenario: Ring size clamped
- **WHEN** a run starts with `TOTK_FLIGHT=1` and `TOTK_FLIGHT_FRAMES=10`
- **THEN** the log has a line `flight: on: last 64 frames, ...`

#### Scenario: Recorder off
- **WHEN** `TOTK_FLIGHT` is unset or `0`
- **THEN** no `flight: ...` line is logged and no flight dump is written

### Requirement: Flight dump on F8 and listed frames
The flight recorder MUST start a dump on an F8 press while the game window has the focus and at each frame listed in
`TOTK_FLIGHT_AT` (up to 16 numbers).

#### Scenario: Frame number
- **WHEN** `TOTK_FLIGHT=1` and `TOTK_FLIGHT_AT=5000` are set and no other dump is pending at frame 5000
- **THEN** a dump with reason `TOTK_FLIGHT_AT` and trigger frame 5000 is written

### Requirement: Flight dump on a spike
The flight recorder MUST start a dump on a frame interval over `TOTK_FLIGHT_SPIKE_MS` (default 100, 0 turns it off)
once more than 30 presents were recorded, at most once per 10 s.

#### Scenario: Hitch
- **GIVEN** the recorder is on with the default spike threshold and has recorded more than 30 presents
- **WHEN** a frame takes 150 ms
- **THEN** a dump with reason `spike` is written, and another frame over 100 ms within 10 s starts none

### Requirement: One pending flight dump
While a flight dump is pending, the flight recorder MUST ignore further triggers.

#### Scenario: Two listed frames close together
- **GIVEN** `TOTK_FLIGHT=1` with the default ring of 600, `TOTK_FLIGHT_SPIKE_MS=0` and no F8 press
- **WHEN** `TOTK_FLIGHT_AT=1000,1010` is set
- **THEN** one dump with trigger frame 1000 is written and none for frame 1010

### Requirement: Flight dump folder
A flight dump MUST go to `<dir>/<YYYYMMDD-HHMMSS>-f<frame>/`, where `<dir>` is `TOTK_FLIGHT_DIR` or, by default,
`flight` beside the folder of `totk.exe`.

#### Scenario: Default folder
- **WHEN** `build/v121/totk.exe` writes a dump triggered at frame 5000
- **THEN** it is in `build/flight/<YYYYMMDD-HHMMSS>-f5000/`

#### Scenario: Folder not writable
- **WHEN** the dump folder cannot be created
- **THEN** the log has a line `flight: cannot create <dir>` and the game goes on

### Requirement: Flight dump files
A flight dump MUST hold `frames.tsv` with the ring's records up to `min(30, ring/4)` presents after the trigger frame,
and one `f<frame>.png` (frame number padded to six digits) per thumbnail it could read back.

#### Scenario: Dump written
- **WHEN** a dump completes
- **THEN** the log has a line `flight: dump <dir>: <reason> at frame <n> ...`, the folder has `frames.tsv`, and `tools/flight_view.py <dir>` reads it

### Requirement: Frame dump
With `TOTK_DUMP=<frame>` the Vulkan back end MUST write, for that frame, a PNG per render-pass target and storage image
written by a dispatch (up to 400 passes and 2 GiB of PNGs) plus `passes.txt` and `images.txt` into `TOTK_DUMP_DIR`
(default `dump`).

#### Scenario: Dump of one frame
- **WHEN** a run with `TOTK_DUMP=1200` presents frame 1200
- **THEN** the log has a line `vk_dump: frame 1200: <n> passes and dispatches, about <m> MB of PNGs in dump`

### Requirement: Frame dump folder not writable
When `passes.txt` or `images.txt` cannot be created in the dump folder, the frame dump MUST stop the game through
`rt_fatal` with `vk_dump: cannot write to <dir>`.

#### Scenario: Dump folder unwritable
- **WHEN** a run with `TOTK_DUMP` set cannot create `passes.txt` in the dump folder
- **THEN** the log has `FATAL: vk_dump: cannot write to <dir>` and the exit code is 70

### Requirement: RenderDoc library load
With `TOTK_RDOC=<frame>[,<frame>...]` (up to 64 frames) the Vulkan back end MUST load the RenderDoc library from
`TOTK_RDOC_DLL` or its default path before creating the Vulkan instance, and go on without captures when it cannot.

#### Scenario: Library missing
- **WHEN** `TOTK_RDOC=300` is set and the library cannot be loaded
- **THEN** the log has a line `rdoc: cannot load <path>; set TOTK_RDOC_DLL` and the game runs without captures

### Requirement: RenderDoc capture
With RenderDoc loaded, the runtime MUST capture each listed frame from the end of the previous present to the end of
its own into `TOTK_RDOC_DIR` (default `build/captures`).

#### Scenario: Capture taken
- **WHEN** RenderDoc is loaded and frame 300 is presented
- **THEN** the log has a line `rdoc: frame 300 captured: <file>`, or `rdoc: frame 300 capture failed` when RenderDoc reports no capture

### Requirement: System information text
The system-info text MUST list the OS, the CPU name and logical processor count, the RAM (when the OS reports it), the
Vulkan device with its ids, memory and driver (or `GPU: no Vulkan device yet`), and each setting that has a value,
marking those from the environment.

#### Scenario: Copy for a bug report
- **WHEN** the player uses the menu action that copies system info
- **THEN** the clipboard holds `TotK Recomp system info` followed by those lines and `Settings with a value:` with `  none` when no setting is set

#### Scenario: Setting from the environment
- **WHEN** `TOTK_FPS_LIMIT=30` is set in the environment
- **THEN** the settings list has the line `  TOTK_FPS_LIMIT=30 (environment)`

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
- `probe_crash` prints `probe-crash: still running, the crash did not happen` and returns 1 when the fault did not
  happen; nothing checks that path. Is it meant as a documented result?
