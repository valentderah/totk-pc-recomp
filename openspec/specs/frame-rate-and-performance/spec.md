# frame-rate-and-performance Specification

## Purpose
The frame limit and the present pacer, the real-time frame step and the frame-rate patch sets that depend on it, the
world clock, the timing lines of the log (frame-time summary, `TOTK_TRACE=perf`), the performance overlay's numbers,
the A/B switch, the critical-path and sampling-profile recordings, and the measuring tools (run_game.py, perf_summary,
ab_summary, crit_path, prof_report). The settings file, precedence and the device profiles' values are `settings`'s;
the overlay as UI is `settings-ui`'s; frame generation itself is `image-quality`'s; the patch-file format is
`recompiler`'s; the pull request measurement rules are `contribution-workflow`'s; scripted input timing is `input`'s;
the log file, its `[host] ` prefix, the fatal path and other probe modes are `diagnostics`'; the factory's locks are
`factory`'s. Quoted log lines are the text after the `[host] ` prefix.

## Requirements

### Requirement: Frame limit values
The runtime SHALL read the frame limit from TOTK_FPS_LIMIT as a whole number from 30 to 240 or `display`, take 240 for a whole number above 240 and 60 for any other value, and log a `frame rate:` line for each of the two corrections.

#### Scenario: Limit above the ceiling
- **GIVEN** a build with the real-time step on
- **WHEN** the game starts with TOTK_FPS_LIMIT=300
- **THEN** the log has a line `frame rate: TOTK_FPS_LIMIT=300 is above 240, where the game's physics runs out of memory; 240`
- **AND** the log has a line `frame rate: limit 240 fps`

#### Scenario: Value outside the range
- **WHEN** the game starts with TOTK_FPS_LIMIT=25
- **THEN** the log has a line `frame rate: TOTK_FPS_LIMIT=25 is not 30..240 or display; 60`
- **AND** the log has a line `frame rate: limit 60 fps`

#### Scenario: Any whole rate in range
- **GIVEN** a build with the real-time step on
- **WHEN** the game starts with TOTK_FPS_LIMIT=75
- **THEN** the log has a line `frame rate: limit 75 fps`

### Requirement: Frame limit when unset
With TOTK_FPS_LIMIT unset or empty and no device-profile value for it (the profiles are `settings`'), the runtime SHALL use a frame limit of 30 when TOTK_FPS60 is `0` and 60 otherwise.

#### Scenario: Older key
- **GIVEN** the desktop device profile and TOTK_FPS_LIMIT not set
- **WHEN** the game starts with TOTK_FPS60=0
- **THEN** the log has a line `frame rate: limit 30 fps`

#### Scenario: Nothing set
- **GIVEN** the desktop device profile
- **WHEN** the game starts with neither TOTK_FPS_LIMIT nor TOTK_FPS60 set
- **THEN** the log has a line `frame rate: limit 60 fps`

### Requirement: The limit switches the set fps60
In a build with a patch table, the runtime SHALL switch the patch set fps60 off at a frame limit of 30 and on at any other limit, at start and again at the next present after a settings change gives a new limit.

#### Scenario: Limit lowered in the menu
- **GIVEN** the game runs at a limit of 60 with fps60 on
- **WHEN** the player sets the limit to 30
- **THEN** fps60 is off from the next present on

#### Scenario: Limit raised again
- **WHEN** the player then sets the limit to 45
- **THEN** fps60 is on again from the next present on

### Requirement: No more than 60 fps without the real-time step
Without the real-time step (TOTK_REALTIME=0, or a build without a patch table), the pacer SHALL use the game's own present interval in 60 Hz ticks as its period, whatever the frame limit.

#### Scenario: High limit without the step
- **WHEN** the game starts with TOTK_REALTIME=0 and TOTK_FPS_LIMIT=144
- **THEN** the log has a line `frame rate: limits above 60 need the real-time step (TOTK_REALTIME=1); 60 fps`
- **AND** a present with the game's interval 1 gets a display slot 1/60 s after the previous slot, not 1/144 s

### Requirement: Pacing to the frame limit
With the real-time step on, the pacer SHALL give each present a display time one period (1 / frame limit) after the previous one, show a frame late by less than a period at once while keeping that phase, and restart the phase at a frame a period or more behind.

#### Scenario: Early frame
- **GIVEN** a frame limit of 120
- **WHEN** a frame is presented 3 ms after the previous display time
- **THEN** its display time is 1/120 s after the previous one

#### Scenario: Slightly late frame
- **WHEN** a frame arrives 2 ms after its slot
- **THEN** its display time is its present time, and the next slot is one period after the missed slot

#### Scenario: Far behind
- **WHEN** a frame arrives two periods after its slot
- **THEN** its display time is its present time and the next slot is one period after it, with no catch-up slots

### Requirement: Display-rate limit
With TOTK_FPS_LIMIT=display and the real-time step on, the pacer SHALL use the refresh rate of the window's monitor as the limit, at most 240, and 60 while the window has not measured a rate of at least 30.

#### Scenario: Known monitor rate
- **WHEN** the game runs with TOTK_FPS_LIMIT=display on a 144 Hz monitor
- **THEN** the pacer period is 1/144 s

#### Scenario: Rate not measured yet
- **WHEN** the first frames are presented before the window reports its refresh rate
- **THEN** the pacer period is 1/60 s

### Requirement: Drawn rate under frame generation
With the real-time step on and while the last frame went out with a generated picture, the pacer SHALL use half the frame limit, but no less than 30 per second, as the rate of the frames the game draws.

#### Scenario: Generator active
- **GIVEN** frame generation is on and a frame limit of 120
- **WHEN** the last frame went out with a generated picture
- **THEN** the pacer period is 1/60 s

#### Scenario: Low limit
- **GIVEN** frame generation is on and a frame limit of 40
- **WHEN** the last frame went out with a generated picture
- **THEN** the pacer period is 1/30 s

#### Scenario: Menu without a generated picture
- **WHEN** the last frame went out without a generated picture (a menu or a fade)
- **THEN** the pacer period is 1/120 s at a limit of 120

### Requirement: Frame queue
With TOTK_FRAME_QUEUE=1, the runtime SHALL let the game acquire a presented image again from its display time instead of one pacer period after that time.

#### Scenario: Frame queue on
- **GIVEN** TOTK_FRAME_QUEUE=1
- **WHEN** a frame is presented and the game asks for that image again
- **THEN** the acquire waits only until the presented frame's display time

#### Scenario: Default
- **WHEN** TOTK_FRAME_QUEUE is unset
- **THEN** the acquire of that image waits until one period after its display time

### Requirement: Real-time frame step
With the patch set realtime on, the runtime SHALL write at each present a frame step, the mean of the last 5 display intervals each counted as at most 1/15 s and not less than 1/240 s, into the patch page as the 30 Hz ratio (step x 30), the step in seconds and the step x 60.

#### Scenario: Steady frame rate
- **WHEN** frames are displayed steadily 1/144 s apart
- **THEN** the patch page holds a step of 1/144 s and a ratio of 30/144

#### Scenario: One slow frame
- **WHEN** one display interval among the last five is 100 ms
- **THEN** that interval counts as 1/15 s in the mean

#### Scenario: Very short intervals
- **WHEN** the mean of the last five intervals is below 1/240 s
- **THEN** the step written is 1/240 s

#### Scenario: Start value
- **WHEN** the runtime starts with realtime on
- **THEN** the patch page holds a step of 1/60 s until the first average is taken

### Requirement: Step average restarts after a gap
With the real-time step on, the runtime SHALL drop the samples of the average and leave the previous step in the patch page when a display interval is longer than 0.25 s or shorter than 1 ms.

#### Scenario: Loading pause
- **WHEN** two presents are 2 s apart
- **THEN** the step stays what it was and the next average starts from the following interval alone

### Requirement: Sets that need the real-time step
In a build with a patch table and the set realtime off, the runtime SHALL switch the sets cloth and climb off at start and log one `frame rate:` line for each of them that was on.

#### Scenario: Real-time step switched off
- **WHEN** the game starts with TOTK_REALTIME=0 and TOTK_CLOTH_REALTIME and TOTK_CLIMB_FIX at their defaults
- **THEN** the log has a line `frame rate: cloth clock off, it needs the real-time step (TOTK_REALTIME=0)`
- **AND** the log has a line `frame rate: climb speed fix off, it needs the real-time step (TOTK_REALTIME=0)`

### Requirement: High frame-rate fix sets
The switch TOTK_HIGHFPS_FIX (default 1, read at start) SHALL control the patch set bounce on 1.1.0, 1.2.1 and 1.4.3, the sets cursor and gears on 1.1.0 and 1.2.1, and the set fade on 1.4.3.

#### Scenario: Fixes off on 1.4.3
- **WHEN** a 1.4.3 build starts with TOTK_HIGHFPS_FIX=0
- **THEN** the log's line `patches: ...` lists `bounce off` and `fade off`

#### Scenario: Defaults on 1.2.1
- **WHEN** a 1.2.1 build starts without the switch
- **THEN** the log's line `patches: ...` lists `bounce on`, `cursor on` and `gears on`

### Requirement: Climb, shutter and lightning fix sets
The switches TOTK_CLIMB_FIX, TOTK_SHUTTER_FIX and TOTK_LIGHTNING_FIX (each default 1, read at start) SHALL control the patch sets climb (1.1.0, 1.2.1, 1.4.3), shutter (1.4.3 alone) and lightning (1.1.0, 1.2.1, 1.4.3).

#### Scenario: Lightning fix off
- **WHEN** a 1.1.0 build starts with TOTK_LIGHTNING_FIX=0
- **THEN** the log's line `patches: ...` lists `lightning off`

#### Scenario: Shutter on another version
- **WHEN** a 1.2.1 build starts with TOTK_SHUTTER_FIX=1
- **THEN** the log's line `patches: ...` has no set shutter

### Requirement: World clock start
The runtime SHALL start the world clock at 0 at the first present that finds the player actor with |x| + |z| of at least 1 (away from the origin where the title screen keeps it), and report -1 as the world time before that present.

#### Scenario: After the first save load
- **WHEN** the first save finishes loading and the player stands in the world
- **THEN** the log has a line `frame step: world clock starts at present <n>, <s> s after the guest started (the player at <x> <y> <z>)`
- **AND** the world time counts from 0 at that present

#### Scenario: Title screen
- **WHEN** the game shows the title screen
- **THEN** the world time reads -1

### Requirement: World clock advance
After the world clock starts, the runtime SHALL advance it at each present by the frame step that present computes with the real-time step on (nothing at a present that restarts the average), and by the display interval counted as at most 1/15 s without it.

#### Scenario: Steady play
- **GIVEN** the real-time step on and the world clock started
- **WHEN** presents are displayed 1/120 s apart, after at least five such intervals
- **THEN** each present advances the world clock by 8333 microseconds (the step rounded to whole microseconds)

#### Scenario: Long pause
- **WHEN** two presents are 2 s apart with the real-time step on
- **THEN** the world clock does not advance for that gap

#### Scenario: Whole-vsync steps
- **WHEN** two presents are 2 s apart with TOTK_REALTIME=0
- **THEN** the world clock advances by 1/15 s for that gap

### Requirement: Frame-time summary every minute
With the Vulkan back end and independent of TOTK_TRACE, the runtime SHALL log a `frametime: 60 s:` line with frame count, mean fps, 1% low fps and the frames over 25, 50 and 100 ms at the first present 60 s or more after the period began, and start a new period there.

#### Scenario: One minute of play
- **WHEN** the game has presented frames for 60 s without TOTK_TRACE
- **THEN** the log has a line `frametime: 60 s: <n> frames in <s> s, mean <f> fps, 1% low <f> fps, over 25 ms <a>, 50 ms <b>, 100 ms <c>`

### Requirement: Frame-time summary at exit
The runtime SHALL log a `frametime: exit:` line for the period since the last summary when the process exits through the profile writer (the end of a --seconds run, the guest's ExitProcess, a closed window, a started cheats rebuild) or the C library's atexit handlers, and that period holds a frame interval.

#### Scenario: End of a timed run
- **WHEN** a --seconds run ends after its world clock reached S seconds
- **THEN** the log has a line `frametime: exit: <n> frames in <s> s, mean ...`

#### Scenario: Window closed
- **WHEN** the player closes the game window during play
- **THEN** the log has a line `frametime: exit: ...` after the line `gfx: window closed; exiting`

### Requirement: Worst frames in the frame-time summary
After each `frametime:` summary line, the runtime SHALL log one `worst frame` line for each of the period's up to five slowest frames longer than 25 ms, slowest first, with the render thread's waits in that frame.

#### Scenario: Slow frames in the period
- **WHEN** a summary period holds frames of 30, 40 and 80 ms and the rest under 25 ms
- **THEN** the summary line is followed by three lines `frametime:   worst frame <n>: <ms> ms; shader translation ...`, the 80 ms frame first
- **AND** each has the shader translation, pipeline build, texture upload (astc), replay, fence/present wait and pacing times

#### Scenario: No slow frame
- **WHEN** no frame of the period is longer than 25 ms
- **THEN** the summary line has no `worst frame` line after it

### Requirement: Perf window line
With TOTK_TRACE naming perf (or `all`) and the Vulkan back end, the runtime SHALL log at each present whose frame number is a multiple of 60 a line with the window's mean and max frame interval and fps, the render thread's blocked shares, pipeline and texture counts, render busy and replay time, the window's B frames and the world clock.

#### Scenario: Trace on
- **WHEN** the game runs with TOTK_TRACE=perf
- **THEN** at frame 120 the log has a line `perf: frame 120: interval avg <ms> ms max <ms> ms (<fps> fps); render thread blocked: ...`
- **AND** that line has `; ab <b>/<n>; world <s> s` at its end

#### Scenario: Trace off
- **WHEN** TOTK_TRACE does not name perf or all
- **THEN** the log has no line `perf: frame <n>: interval avg ...`

### Requirement: Perf GPU line
After each perf window line, the runtime SHALL log a second line for the same frame with the GPU time per frame (or `gpu avg n/a` without GPU timestamps), the fence waits per frame, VRAM, the process working set and private memory, and the `bound:` field.

#### Scenario: Window without GPU timestamps
- **WHEN** a perf window ends at frame 60 without GPU timestamps
- **THEN** the log has a line `perf: frame 60: gpu avg n/a; fence wait per frame: render thread <ms> ms, other threads <ms> ms; ...` that ends with `bound: <pace|gpu|cpu>`

### Requirement: Bound classification
The perf GPU line's `bound:` field SHALL read `pace` when the render thread waited for pacing for at least 15% of the window, else `gpu` when GPU timestamps put the GPU's busy time at 80% of the frame interval or more (without timestamps: fence waits of half the interval or more), else `cpu`.

#### Scenario: Frame limit holds the game
- **WHEN** the render thread waits for pacing 40% of the window
- **THEN** the line has `bound: pace`

#### Scenario: GPU busy
- **WHEN** pacing waits are 5% of the window and the timed GPU work takes 15 ms of a 16.7 ms frame
- **THEN** the line has `bound: gpu`

#### Scenario: Neither
- **WHEN** pacing waits are 5% of the window and the timed GPU work takes 5 ms of a 16.7 ms frame
- **THEN** the line has `bound: cpu`

### Requirement: Slow frame lines
With TOTK_TRACE naming perf (or `all`) and the Vulkan back end, the runtime SHALL log a `perf: slow frame` line for each frame interval of at least TOTK_PERF_SLOW_MS milliseconds (50 when unset or not a positive number) with the render thread's blocked times in that frame.

#### Scenario: Default threshold
- **WHEN** a frame takes 70 ms with TOTK_TRACE=perf and TOTK_PERF_SLOW_MS unset
- **THEN** the log has a line `perf: slow frame <n>: 70.0 ms; blocked pipeline <ms> xlate <ms> texture <ms> astc <ms> fence <ms> pacing <ms>`

#### Scenario: Higher threshold
- **WHEN** the same frame occurs with TOTK_PERF_SLOW_MS=100
- **THEN** the log has no `perf: slow frame` line for it

### Requirement: Overlay frame numbers
While the performance overlay is on, the runtime SHALL give it the fps and the mean and longest frame time of the last second, and the fps of the slowest 1% and 0.1% of frames over the last ten seconds, which read -1 until those seconds hold 100 frames.

#### Scenario: Overlay just turned on
- **WHEN** the player turns the overlay on and fewer than 100 frames have been counted
- **THEN** the 1% and 0.1% lows read -1 while fps and frame times are given

#### Scenario: Overlay turned off and on
- **WHEN** the overlay is turned off and on again
- **THEN** its frame graph, lows and counter window start empty

### Requirement: Full overlay sampling
While the overlay is `full`, the runtime SHALL sample CPU, memory and GPU load twice a second on a thread of its own, and read GPU temperature, power and clock from NVML on NVIDIA or, in Windows builds, from ADL's PM log on AMD, leaving each number it cannot get at -1.

#### Scenario: NVIDIA GPU
- **WHEN** the overlay is set to full on an NVIDIA GPU whose NVML name matches the Vulkan device
- **THEN** the log has a line `perfmon: NVML found the rendering GPU` and the overlay gets temperature, power and clock

#### Scenario: No vendor library
- **WHEN** the overlay is set to full on a machine with neither NVML nor ADL
- **THEN** temperature, power and clock read -1

### Requirement: Full overlay event counts
The runtime SHALL take event counts while the overlay is `full`, TOTK_TRACE names perf or the flight recorder is on, and GPU timestamps while the overlay is `full` or TOTK_TRACE names perf.

#### Scenario: Leaving full
- **GIVEN** neither TOTK_TRACE=perf nor the flight recorder
- **WHEN** the overlay changes from full to fps
- **THEN** the sampling thread stops and neither event counts nor GPU timestamps are taken

#### Scenario: Flight recorder alone
- **GIVEN** the flight recorder on and TOTK_TRACE without perf
- **WHEN** the overlay changes from full to fps
- **THEN** event counts are still taken and GPU timestamps are not

### Requirement: A/B blocks
With TOTK_AB=<seconds>, the runtime SHALL split the world clock into blocks of that many seconds in the order A B B A, repeated, so that a switch set to `ab` is on in the B blocks and off in the A blocks and before the world clock starts.

#### Scenario: Five-second blocks
- **GIVEN** TOTK_AB=5 and TOTK_ONE_PER_CORE=ab on a CPU with two logical processors per core
- **WHEN** the world clock runs from 0 to 20 s
- **THEN** the switch is off from 0 to 5 s, on from 5 to 15 s and off from 15 to 20 s

#### Scenario: Without TOTK_AB
- **WHEN** a switch is set to `ab` and TOTK_AB is unset
- **THEN** the switch stays off

### Requirement: Critical-path recording
With TOTK_TRACE naming sched and a valid TOTK_CRIT (`<first>-<last>` frames or `w<lo>-<hi>` world seconds), the runtime SHALL record each state change and wake of the guest threads and each present over that range, up to 4194304 events, and write the file at its last frame.

#### Scenario: World-second window
- **WHEN** the game runs with TOTK_TRACE=sched and TOTK_CRIT=w10-12
- **THEN** the log has a line `crit: recording world seconds 10-12`
- **AND** at the first present past 12 s of world clock the log has a line `crit: <n> events, <t> threads, frames <lo>-<hi>` and the file holds the recording

#### Scenario: Without sched tracing
- **WHEN** TOTK_CRIT is set but TOTK_TRACE does not name sched or all
- **THEN** no `crit:` line is written and no file is written

### Requirement: Critical-path output file
The runtime SHALL write the critical-path recording to TOTK_CRIT_OUT, or to crit.bin in the working directory when that is unset or empty.

#### Scenario: Default file
- **WHEN** a recording ends with TOTK_CRIT_OUT unset
- **THEN** crit.bin in the working directory holds it, starting with `CRIT`

#### Scenario: File cannot be opened
- **WHEN** TOTK_CRIT_OUT names a file in a folder that does not exist
- **THEN** the log has a line `crit: cannot write <path>`

### Requirement: Critical-path report
tools/crit_path.py (Python with numpy) SHALL walk back from each recorded present to the previous one along the chain of waits and wakers and print the mean critical-path time per frame by thread and state, then by kind and by thread.

#### Scenario: Report of a recording
- **WHEN** `python tools/crit_path.py crit.bin --top 10` runs on a recording of 120 presents
- **THEN** it prints `119 frames, mean interval <ms> ms; critical path per frame (ms, share):` and at most ten thread and state rows
- **AND** then a `by kind:` and a `by thread:` line

### Requirement: Critical-path report needs two presents
tools/crit_path.py SHALL stop with the message `fewer than two presents recorded` and exit status 1 when the recording holds fewer than two presents.

#### Scenario: One present
- **WHEN** crit_path.py runs on a recording with one present
- **THEN** it prints `fewer than two presents recorded` to standard error and exits with 1

### Requirement: Sampling profiler
In a Windows build with TOTK_PROFILE=<path> not empty, the runtime SHALL sample the instruction pointers of its other threads every 1 ms and write the profile as text (`totk-prof 1`, the image base, per-thread counts, modules, the top addresses) to that path when it exits through the profile writer or atexit.

#### Scenario: Profile written
- **WHEN** a --seconds run on Windows ends with TOTK_PROFILE=prof.txt
- **THEN** prof.txt starts with `totk-prof 1` and has `base`, `samples`, `thread`, `module` and `rip` lines
- **AND** the log has a line `prof: <n> samples, <k> Rips -> prof.txt`

#### Scenario: Path cannot be written
- **WHEN** the run ends with TOTK_PROFILE naming a file in a folder that does not exist
- **THEN** the log has a line `prof: cannot write <path>`

### Requirement: Profile sampling filters
In a Windows build with the sampling profiler on, the runtime SHALL sample only within TOTK_PROFILE_FRAMES (`<lo>-<hi>` frames or `w<lo>-<hi>` world seconds, hi excluded), only the render thread when TOTK_PROFILE_RENDER is set, else only the main thread when TOTK_PROFILE_MAIN is set, and take call chains with either.

#### Scenario: Render thread only
- **WHEN** a Windows run ends with TOTK_PROFILE=prof.txt and TOTK_PROFILE_RENDER=1
- **THEN** only the render thread's `thread` line in prof.txt has a sample count above 0

#### Scenario: Frame window
- **WHEN** a Windows run has TOTK_PROFILE_FRAMES=1000-1100
- **THEN** samples are taken only while the back end's frame number is from 1000 to 1099

### Requirement: No sampling profiler off Windows
In a build that is not for Windows, the runtime SHALL log that it has no sampling profiler when TOTK_PROFILE is set, and write no profile.

#### Scenario: Linux build
- **WHEN** a Linux build starts with TOTK_PROFILE=prof.txt
- **THEN** the log has a line `prof: TOTK_PROFILE: no sampling profiler on this OS` and no prof.txt is written

### Requirement: Profile report
tools/prof_report.py SHALL name each sampled address inside the exe by the nearest symbol at or below it in the given lld map and any other by module and offset, and print the split between guest code (`f_*`), runtime code and outside modules, counting ntdll, win32u and KERNELBASE samples as blocked threads.

#### Scenario: Report with a map
- **WHEN** `python tools/prof_report.py prof.txt build/v143/totk.map` runs
- **THEN** it prints the sample count, the category split as shares of all and of running samples, the top functions and the busiest threads

#### Scenario: Profile with call chains
- **WHEN** the profile holds `stack` lines
- **THEN** the report adds the inclusive time per function and, per outside module, the exe functions that call into it

### Requirement: Run on a profile copy
On Windows, tools/run_game.py SHALL run the game on a fresh copy of build/profile at `<exe dir>/prof-<tag>`, leave build/profile unwritten, and remove the copy after the game process has ended.

#### Scenario: Normal run
- **WHEN** `python tools/run_game.py build/v143 --save town --seconds 15 --tag idle` finishes
- **THEN** build/v143/prof-idle no longer exists and build/profile is unchanged

#### Scenario: Interrupted run
- **WHEN** the run is interrupted while the game runs
- **THEN** the game process is terminated, and killed when it has not exited after 5 s, before the copy is removed

### Requirement: Save backup in the profile copy
With --save <name>, tools/run_game.py SHALL replace the one user folder under the copy's save folder by build/save-backup/<name>, and stop with exit status 1 when that save folder does not hold exactly one user folder.

#### Scenario: Two user folders
- **WHEN** build/profile/save holds two user folders and run_game.py runs with --save town
- **THEN** it exits with 1 and the message `run_game: expected one save directory in <copy>/save, found 2` before the game starts

### Requirement: Run argument checks
tools/run_game.py SHALL stop with exit code 2, before creating folders or taking locks, when --tag holds a path separator or when the build folder's profile copy would overlap build/profile.

#### Scenario: Path-like tag
- **WHEN** run_game.py is called with `--tag ../escape`
- **THEN** it exits with code 2 and no folder or lock was touched

### Requirement: Quiet runs
On Windows with --quiet, tools/run_game.py SHALL hold the machine-wide lock build/.gpu-run.lock for the run, waiting while another process holds it, and then wait until no other totk.exe or ninja.exe process runs before it starts the game.

#### Scenario: Lock held by another run
- **WHEN** a second quiet run starts while a first one holds the lock
- **THEN** it prints `run_game: --quiet waits for the GPU run lock held by pid <pid>, build <exe dir>` and starts the game after the first run released the lock

### Requirement: Run launch environment
On Windows, tools/run_game.py SHALL start `<exe dir>/totk.exe` with --profile and --seconds, TOTK_ASSUME_FOCUS=1, TOTK_INPUT=none, TOTK_INPUT_SCRIPT (tools/input/load_save.txt by default) and the --env pairs, and with TOTK_BACKGROUND_WINDOW=1 unless --show is given.

#### Scenario: Default launch
- **WHEN** run_game.py runs without --script, --show or --env
- **THEN** the game gets TOTK_INPUT_SCRIPT naming tools/input/load_save.txt and TOTK_BACKGROUND_WINDOW=1

#### Scenario: Extra environment
- **WHEN** run_game.py runs with `--env TOTK_TRACE=perf`
- **THEN** the game gets TOTK_TRACE=perf

### Requirement: Run log and exit code
On Windows, tools/run_game.py SHALL write the game's output to `<exe dir>/logs/<tag>.log` (or --log) between a line on the other totk.exe and ninja.exe processes before and one with the result after, and exit with the game's exit code.

#### Scenario: Log of a run
- **WHEN** a run with --tag fight ends
- **THEN** `<exe dir>/logs/fight.log` starts with a line `run_game: others running before: totk.exe <n>, ninja.exe <m>`
- **AND** it has a line `run_game: rc=<code> wall=<s>s; others running after: totk.exe <n>, ninja.exe <m>`
- **AND** run_game.py prints `<log>: rc=<code>` and exits with that code

### Requirement: Timed runs end by game time
A game started with --seconds S SHALL exit with code 0 at the first present at which the world clock has reached S seconds, so runs at different frame rates cover the same game time.

#### Scenario: Run at a high limit
- **WHEN** a run with `--seconds 60` and TOTK_FPS_LIMIT=120 is compared with one at TOTK_FPS_LIMIT=60
- **THEN** both exit with code 0 at the first present whose world time is at least 60 s

#### Scenario: No save loaded
- **WHEN** a --seconds run never leaves the title screen
- **THEN** the world clock stays -1 and the --seconds limit does not end the run

### Requirement: Perf log summary
tools/perf_summary.py SHALL report for the perf windows with a frame number above <lo> (default 1560) and at most <hi> (no bound by default) the mean fps as total frames over total time, weighting each window by the frame count of its `ab` field (60 when absent), with the lowest window fps and the longest frame.

#### Scenario: Unequal windows
- **WHEN** the log has two 60-frame windows at 100 and 25 fps inside the range
- **THEN** the summary has `mean fps 40.0, min window fps 25.0`

#### Scenario: Range bounds
- **WHEN** perf_summary.py runs with the bounds 60 and 180 on windows ending at frames 60, 120, 180 and 240
- **THEN** only the windows of frames 120 and 180 count

### Requirement: A/B summary
tools/ab_summary.py SHALL compare the A and B sides of a TOTK_AB run by the mean frame interval and replay time per frame, using perf windows wholly inside one side and at least --skip seconds (default 10) into the world clock, weighting windows by their frames.

#### Scenario: Both sides present
- **WHEN** the log has whole A and B windows after 10 s of world clock
- **THEN** it prints an `A:` and a `B:` line and a line `B - A: interval <ms> ms (<pct>%), replay ...`, and exits with 0

### Requirement: A/B summary without both sides
tools/ab_summary.py SHALL print `no whole A and B windows (TOTK_AB unset, or the run too short)` and exit with 1 when the log has no qualifying window on one of the sides.

#### Scenario: Missing side
- **WHEN** the log has no whole B window
- **THEN** it prints `no whole A and B windows (TOTK_AB unset, or the run too short)` and exits with 1

## Open Questions
- CONTRIBUTING.md ("Performance measurements") asks for runs with `TOTK_FPS_LIMIT=360`, but runtime/frame_rate.c `limit_parse` turns any limit above 240 into 240 with a log line; is 360 meant as "no limit" knowingly, or should the rule say 240?
- Without the real-time step, a limit between 31 and 59 (40 or 45, which the settings table lists) is logged as `frame rate: limit 40 fps` and returned by `frame_step_limit_hz` (overlay, Reflex), but `present_period` in runtime/nvn_api_obj.c paces by the game's interval alone, so such a limit has no effect; is that intended?
- The settings table row for FPS_LIMIT in runtime/cfg.c lists `30|40|45|60|90|120|144|display`, while `limit_parse` accepts any whole number from 30 to 240 (as totk.ini.example says); should the row's accepted values say so?
- totk.ini.example says lightning_fix acts on games 1.2.1 and 1.4.3, while recomp/patches-v110.txt also has the set lightning and docs/settings.md names 1.1.0 too; the comment looks stale.
- tools/ab_summary.py's docstring places `rt_ab` in runtime/prof_win.c; it is in runtime/perf.c.
- tools/run_game.py `take_slot` calls `msvcrt.locking` and `count` runs `tasklist` without an OS check on every run, while `try_lock` has a POSIX branch; is run_game.py meant to work off Windows?
- tools/prof_report.py's docstring says `TOTK_PROFILE_RENDER=1`, but runtime/prof_win.c `prof_sampler_start` turns render-only sampling on for any value of TOTK_PROFILE_RENDER, `0` included.
- The set fps60 also has its own switch TOTK_FPS60 in the patch files (runtime/patches.c `rt_patches_init`), but runtime/frame_rate.c `frame_limit_live` overrides it from the frame limit at start, so TOTK_FPS60=0 with TOTK_FPS_LIMIT=60 still runs fps60 on; is the patch-file switch meant to have any effect?
- tools/run_game.py removes the profile copy in a `finally` that starts after `profile_copy`, so a run that stops in `profile_copy` (the --save check) leaves `<exe dir>/prof-<tag>` behind until the next run with that tag; is that intended?
