# host-runtime Specification

## Purpose
The host side of the Horizon process the lifted game runs in: the kernel (guest threads, three virtual cores,
preemption, the spin gate, waits and wakes), the SVC entry and its fatal paths, in-process IPC, the guest address
space and memory SVCs, out-of-memory waits, module loading and the boot check, save and RomFS file access, the zstd
offload and the resource size table rules. Setting defaults and their table are `settings`'s; the log file, crash
report, the fatal path (`rt_fatal`'s lines and exit code), the free_cores note on crashes and the `--probe-*` modes are
`diagnostics`'s; RomFS overlays, mod plugins and the merged size table are `mods`'s; `romfs_config.h` and a build
without a RomFS (`ROMFS_MISSING`) are `game-extraction`'s; spin-wait detection and the patch-file format are
`recompiler`'s; the loading window is `display`'s.

## Requirements

### Requirement: Virtual core gate
With `TOTK_FREE_CORES` at 0 (the default), a guest thread SHALL run guest code only while it holds one of three virtual
cores allowed by its affinity mask, giving the core up while it blocks, sleeps, exits or is in a blocking host call.

#### Scenario: Fourth ready thread waits
- **GIVEN** `free_cores` is 0 (the default) and three guest threads with mask 7 hold cores 0, 1 and 2
- **WHEN** a fourth thread with mask 7 becomes ready
- **THEN** it runs no guest code until one of the three gives its core up

#### Scenario: Processor number is the held core
- **WHEN** a thread that holds core 1 calls GetCurrentProcessorNumber (SVC 0x10)
- **THEN** it reads 1

### Requirement: Core choice
A guest thread that needs a virtual core SHALL take its ideal core when that core is free and allowed by its mask, else
the lowest-numbered free core its mask allows, else wait for one.

#### Scenario: Ideal core taken
- **GIVEN** a thread with ideal core 1 and mask 7, core 1 held, cores 0 and 2 free
- **WHEN** the thread needs a core
- **THEN** it takes core 0

### Requirement: Core mask without an application core
A guest thread whose core mask has none of bits 0 to 2 SHALL stop the run through the fatal path (diagnostics) when it
needs a virtual core.

#### Scenario: Mask of core 3 only
- **WHEN** a thread whose core mask is 8 needs a core
- **THEN** the run stops through the fatal path (diagnostics) with the message `kernel: thread <handle> core mask <mask> has no application core`, handle and mask in hex

### Requirement: Core grant order
A freed virtual core SHALL go to the waiting thread allowed on it with the best (lowest) effective priority value, and
among equal priorities to the one that started waiting first.

#### Scenario: Better waiter first
- **GIVEN** threads of priority 44 and 28 wait for core 0, the 44 one first
- **WHEN** core 0 is freed
- **THEN** the thread of priority 28 gets core 0

#### Scenario: Waiter not allowed on the core
- **GIVEN** the only waiting thread has mask 1
- **WHEN** core 2 is freed
- **THEN** core 2 stays free and the thread keeps waiting

### Requirement: Preempt requests
When threads wait for a virtual core, the kernel SHALL flag at most one holder per waiter: waiters best first each claim the holder with the worst priority among those strictly worse than the waiter on cores the waiter may use that no better waiter claimed.

#### Scenario: One holder flagged for one waiter
- **GIVEN** holders of priority 40, 50 and 59 on cores 0 to 2 and one waiter of priority 30 with mask 7
- **WHEN** the waiter starts waiting
- **THEN** only the holder of priority 59 gets a preempt request

#### Scenario: Equal priority is not preempted
- **GIVEN** every holder has priority 44
- **WHEN** a thread of priority 44 waits for a core
- **THEN** no holder gets a preempt request

### Requirement: Preempt checkpoint
A holder with a pending preempt request SHALL give its core up at its next SVC or indirect call only if a thread better than it still waits for that core, and with no such thread drop the request and keep the core.

#### Scenario: Request honoured at an indirect call
- **GIVEN** a holder has a preempt request and the better waiter still waits for its core
- **WHEN** the holder reaches an indirect call (rt_dispatch) with preemption not disabled
- **THEN** the core goes to the waiter and the holder waits for a core again

#### Scenario: Stale request
- **GIVEN** the waiter that caused the request got another core meanwhile
- **WHEN** the holder reaches its next SVC
- **THEN** the request is cleared and the holder keeps its core

### Requirement: Holder interruption
With `TOTK_ASYNC_PREEMPT` at 1 (the default, or any value but 0 and 2) and no host code in the lifted code range, a
waiter that claimed a holder SHALL, after spinning `TOTK_AP_FIRST_US` (default 250, clamped to 10..1000) microseconds,
move the holder to `kern_ap_stub` when its host rip is in lifted code, its host depth is 0 and its TLR+0x100 is 0.

#### Scenario: Holder in game code is interrupted
- **GIVEN** the default settings and a holder running lifted game code at host depth 0 with disable_count 0
- **WHEN** a better waiter that claimed it has no core after its 250 us spin
- **THEN** the holder is stopped, resumes in `kern_ap_stub` and gives the core to the waiter if it still waits

#### Scenario: Start log
- **WHEN** the kernel reads the setting at its first core use with the defaults
- **THEN** the log has a line `kernel: asynchronous preemption of virtual cores on (first after 250 us, ...`

### Requirement: Interruption retry
With holder interruption on, a waiter whose claimed holder was not moved to `kern_ap_stub` SHALL try again after a
millisecond, stopping the same holder at most once per millisecond.

#### Scenario: Holder inside a host call
- **GIVEN** the default settings and a claimed holder inside a host call or SVC
- **WHEN** the waiter tries to interrupt it
- **THEN** the holder is not redirected and the waiter tries again a millisecond later

### Requirement: Host code in the lifted code range
When no lifted module is linked or one of the kernel's entry points lies between the first and last lifted function
start, the kernel SHALL keep priority inheritance, the disable_count deferral and the host-call-return checkpoints off
and move no holder to `kern_ap_stub`.

#### Scenario: Entry point inside the range
- **WHEN** the start check finds `rt_svc` between the first and last lifted function start
- **THEN** the log has a line `kernel: asynchronous preemption off: the lifted code range <lo>-<hi> holds host code`
- **AND** a mutex owner counts at its own priority and no holder is moved to `kern_ap_stub`

### Requirement: Asynchronous preemption off
With `TOTK_ASYNC_PREEMPT=0` the virtual cores SHALL go by raw thread priorities with no interruption of holders, no deferral by disable_count, no switch at SVC 0x36 and no checkpoint at host call returns.

#### Scenario: Mutex owner not boosted
- **GIVEN** `TOTK_ASYNC_PREEMPT=0`, a priority 59 thread holding core 0 and owning a guest mutex a priority 28 thread blocks on
- **WHEN** a priority 44 thread with mask 1 waits for a core
- **THEN** the owner counts at priority 59 and gets a preempt request

#### Scenario: Disable count ignored
- **GIVEN** `TOTK_ASYNC_PREEMPT=0` and a flagged holder with TLR+0x100 nonzero
- **WHEN** it reaches a checkpoint while a better thread waits
- **THEN** it gives its core up there

### Requirement: Asynchronous preemption without interruption
With `TOTK_ASYNC_PREEMPT=2` and no host code in the lifted code range, the kernel SHALL keep priority inheritance, the
disable_count deferral and the host-call-return checkpoints without moving any holder to `kern_ap_stub`.

#### Scenario: Waiter waits instead of interrupting
- **GIVEN** `TOTK_ASYNC_PREEMPT=2`
- **WHEN** a better thread waits for a core held by a thread running game code with disable_count 0
- **THEN** the holder is never moved to `kern_ap_stub` and gives the core up at its next SVC or indirect call if the waiter still waits

### Requirement: Priority inheritance
With `TOTK_ASYNC_PREEMPT` other than 0 and no host code inside the lifted code range, a thread that owns a guest mutex SHALL count, for core grants, preempt requests, checkpoints and yields, at the best priority among the threads blocked on that mutex, the owner being read from the mutex word.

#### Scenario: Owner boosted
- **GIVEN** the default setting, a priority 59 thread holding core 0 and owning a mutex a priority 28 thread blocks on
- **WHEN** a priority 44 thread with mask 1 waits for a core
- **THEN** the owner counts at priority 28 and gets no preempt request for that waiter

### Requirement: Preemption disable deferral
With `TOTK_ASYNC_PREEMPT` other than 0 and no host code inside the lifted code range, a flagged holder whose TLR+0x100 (disable_count) is nonzero SHALL keep its core at a checkpoint, get TLR+0x102 (interrupt_flag) set, and give the core up at its SVC 0x36 if a better thread still waits.

#### Scenario: Switch at SVC 0x36
- **GIVEN** the default setting and a flagged holder inside an SDK spin lock (disable_count nonzero)
- **WHEN** it reaches a checkpoint, then clears disable_count and calls SVC 0x36 while the better thread still waits
- **THEN** the checkpoint keeps its core and sets interrupt_flag
- **AND** SVC 0x36 clears interrupt_flag and hands the core to the waiter

### Requirement: Host call return checkpoint
With `TOTK_ASYNC_PREEMPT` other than 0, no host code inside the lifted code range and `TOTK_HOST_CHECKPOINT` other than 0 (default 1), a holder with a pending preempt request SHALL run the preempt checkpoint when a tracked host call or SVC returns it to host depth 0.

#### Scenario: Core given up after a host call
- **GIVEN** the defaults and a holder that got a preempt request while inside a host call
- **WHEN** the host call returns to game code
- **THEN** the holder gives its core up there if a better thread still waits, without waiting for its next SVC or indirect call

### Requirement: Spin gate handoff
A pass of a recompiled spin-wait loop (rt_spin_gate) SHALL pause the host core once and, when `TOTK_SPIN` is not 0, the thread holds a core, passes through the same loop head at most 20 us apart have run for at least `TOTK_SPIN_HANDOFF_US` (default 50) and any thread waits for a core, also give its core up, yield the host CPU and take a core again.

#### Scenario: Long poll with a waiter
- **GIVEN** the defaults and a guest thread polling one loop for 60 us while a thread of any priority waits for a core
- **WHEN** the next pass runs
- **THEN** its core is freed and granted by the core grant order, the poller yields the host CPU and waits for a core again

#### Scenario: Short poll keeps the core
- **WHEN** a pass comes less than 50 us after the first pass of its wait
- **THEN** the thread keeps its core and only pauses

#### Scenario: Gate off
- **GIVEN** `TOTK_SPIN=0`
- **WHEN** a thread polls for any time while others wait for a core
- **THEN** it keeps its core

### Requirement: Wait poll before sleeping
Before a guest wait, or a wait for a core that does not spin for an asynchronous interruption, sleeps on its condition variable, the thread SHALL poll for `TOTK_KSPIN_US` (default 20) microseconds with the kernel lock released, except when the value is 0 or below or the process may run on fewer than 6 logical processors.

#### Scenario: Poll off on a small CPU set
- **GIVEN** the process affinity allows 4 logical processors and `TOTK_KSPIN_US` is unset
- **WHEN** the kernel reads the setting at its first wait
- **THEN** the log has `kernel: waits poll 0 us before they sleep (TOTK_KSPIN_US, 4 logical processors)`

#### Scenario: Poll only in B blocks
- **GIVEN** `TOTK_KSPIN_US=ab`
- **WHEN** a wait happens outside a B block of `TOTK_AB`
- **THEN** the thread does not poll before it sleeps

### Requirement: Free cores mode
With `TOTK_FREE_CORES` set to a value other than 0 (default 0), guest threads SHALL run guest code without holding a virtual core.

#### Scenario: Start warning
- **WHEN** the kernel reads `free_cores = 1` at the first core use
- **THEN** the log has a line `kernel: WARNING: free_cores = 1 (TOTK_FREE_CORES) turns the virtual core gate off. ...`

#### Scenario: Processor number without a core
- **WHEN** a thread calls GetCurrentProcessorNumber in this mode
- **THEN** it reads its ideal core

### Requirement: SleepThread
SleepThread (SVC 0x0B) SHALL give the virtual core up for a positive duration and take one again afterwards, and for a duration of 0 or less hand the core to a waiting thread of equal or better priority allowed on it, yielding the host CPU with the core kept when there is none.

#### Scenario: Short sleep spins on the clock
- **WHEN** a thread sleeps for a duration up to twice PLAT_WAIT_LATE_NS (1 ms on Windows, 120 us on Linux)
- **THEN** it spins on the clock without its core instead of using the OS timer

#### Scenario: Yield to an equal priority
- **GIVEN** a thread of priority 44 waits for core 0, which a priority 44 thread holds
- **WHEN** the holder calls SleepThread(0)
- **THEN** core 0 goes to the waiter and the caller takes a free allowed core or waits for one

### Requirement: Kernel wake order
Lock hand-offs (ArbitrateUnlock), condition variable signals (SignalProcessWideKey) and address arbiter signals (SignalToAddress) SHALL wake waiters by lowest priority value first and, among equal priorities, in the order they started waiting.

#### Scenario: Lock hand-off
- **GIVEN** three threads wait on one guest mutex: priority 40, then two of priority 30
- **WHEN** the owner calls ArbitrateUnlock
- **THEN** the first of the two priority 30 waiters gets the lock word with its tag and the waiters bit set

### Requirement: WaitSynchronization order
Before it blocks, WaitSynchronization (SVC 0x18) SHALL return 0xFA01 for a handle count outside 0..64 or a null list
with a nonzero count, else 0xE401 for an invalid handle met before a signalled one, else the index of the first
signalled handle, else 0xEA01 for a timeout of 0, else 0xEC01 for a pending CancelSynchronization.

#### Scenario: Poll of an unsignalled event
- **WHEN** a thread waits on one unsignalled readable event with timeout 0
- **THEN** the call returns 0xEA01 at once and the thread keeps its core

#### Scenario: Cancel pending
- **GIVEN** CancelSynchronization was called for the thread while it did not wait
- **WHEN** it waits on an unsignalled event with a nonzero timeout
- **THEN** the call returns 0xEC01 and the cancel is cleared

#### Scenario: Invalid handle
- **WHEN** a handle in the list is neither a thread, a readable event nor the current-thread pseudo handle and no handle before it is signalled
- **THEN** the call returns 0xE401

### Requirement: Unimplemented SVC fatal
An SVC that no handler of the runtime serves, a GetInfo id the runtime does not know and a Break whose reason has bit
31 clear SHALL write a line `FATAL: svc #<number> <name> at <caller>: <reason>`, the registers x0 to x3 and the guest
backtrace, and stop the run through the fatal path (diagnostics).

#### Scenario: Unknown SVC
- **WHEN** guest code calls an SVC number the runtime does not handle
- **THEN** the log has `FATAL: svc #<number> <name> at <caller>: not implemented` (name `unknown` for numbers outside the runtime's list of unimplemented SVCs)
- **AND** the run stops through the fatal path (diagnostics) with the message `svc #<number> <name> is not implemented`

#### Scenario: SDK abort
- **WHEN** guest code calls Break with bit 31 of the reason clear
- **THEN** the log has a line `guest Break reason <reason> result <result> at <caller>`, then `FATAL: svc #0x26 unknown at <caller>: Break (the SDK aborted)`
- **AND** the run stops through the fatal path (diagnostics)

#### Scenario: Break as a notification
- **WHEN** guest code calls Break with bit 31 of the reason set
- **THEN** the log has a line `guest Break reason <reason> result <result> at <caller>` and the call returns 0

### Requirement: In-process IPC services
In-process IPC SHALL serve the port `sm:` and, through its GetServiceHandle, the services `audren:u` and `nfp:user`, and
stop the run through the fatal path (diagnostics) for any other port or service name.

#### Scenario: Served service
- **WHEN** guest code asks sm: for `audren:u`
- **THEN** it gets a session handle and the log has `ipc: opened service audren:u`

#### Scenario: Unknown service
- **WHEN** guest code asks sm: for a service named `lm`
- **THEN** the run stops through the fatal path (diagnostics) with the message `sm: service "lm" is not implemented`

#### Scenario: Other named port
- **WHEN** guest code calls ConnectToNamedPort with a name other than `sm:`
- **THEN** the run stops through the fatal path (diagnostics) with the message `ConnectToNamedPort("<name>"): only sm: is served`

### Requirement: Address space reservation
At start the runtime SHALL reserve the guest module window, kernel region and host-function window at their fixed addresses and a stack and heap block and a 64 GiB alias region below the module window, and start the process again with `TOTK_REEXEC` counted up when one of them is taken.

#### Scenario: Region taken
- **GIVEN** `TOTK_REEXEC` is unset and a DLL occupies the module window
- **WHEN** the process starts
- **THEN** it runs itself again with `TOTK_REEXEC=1`

#### Scenario: Retries exhausted
- **WHEN** a region is taken and `TOTK_REEXEC` is 20 or more
- **THEN** the start stops through the fatal path (diagnostics) with the message `memory: <region> is not free after <n> attempts`

### Requirement: Lazy heap commit
On Windows with `TOTK_HEAP_LAZY` set to a nonzero number (default off), heap pages that SetHeapSize adds SHALL stay reserved until first touched, when the 1 MiB chunk holding the touched page is committed and the access retried.

#### Scenario: First touch
- **GIVEN** `TOTK_HEAP_LAZY=1` on Windows and a heap grown by SetHeapSize
- **WHEN** guest code first reads or writes a page of the new part
- **THEN** that page's 1 MiB chunk is committed and the access completes, reading zeros

#### Scenario: File read into an untouched buffer
- **WHEN** a RomFS or save read targets untouched heap pages in this mode
- **THEN** the chunks of the buffer are committed before the read

#### Scenario: Linux
- **WHEN** `TOTK_HEAP_LAZY=1` is set on Linux
- **THEN** SetHeapSize commits the heap it adds at once as without the setting

### Requirement: Commit failure wait
A refused commit of guest memory SHALL ask the Vulkan back end to release memory and retry every 10 ms for up to 30
seconds before the run stops through the fatal path (diagnostics) with the message `memory: commit <what> <address>+<size> failed`.

#### Scenario: Memory returns in time
- **GIVEN** this is one of the first 8 out-of-memory waits of the run
- **WHEN** a commit is refused and a retry succeeds within 30 seconds
- **THEN** the log has a line `memory: commit of <what> at <address> of <n> bytes failed (memory commit: ...); waiting up to 30 s for memory`
- **AND** then a line `memory: commit of <what> at <address> of <n> bytes succeeded after <ms> ms`, and the game goes on

#### Scenario: Memory never returns
- **WHEN** every retry for 30 seconds is refused
- **THEN** the log has a line `memory: commit of <what> at <address> of <n> bytes still failed after 30 s (memory commit: ...)`
- **AND** the run stops through the fatal path (diagnostics) with the message `memory: commit <what> <address>+<size> failed`

### Requirement: Game module hash check
The loader SHALL check the SHA-256 of main.npdm and of each game ExeFS module against the hashes the build recorded
before it uses them, and stop the start through the fatal path (diagnostics) when a file is missing or differs.

#### Scenario: Missing file
- **WHEN** the ExeFS folder has `main.npdm` but lacks `main`
- **THEN** the start stops through the fatal path (diagnostics) with the message `loader: cannot read <path> (extract the game first: tools/extract.py)`

#### Scenario: Different file
- **WHEN** an ExeFS file's bytes differ from the build's
- **THEN** the start stops through the fatal path (diagnostics) with the message `loader: <path> has SHA-256 <actual>, expected <expected>`

### Requirement: Boot checkpoint
In `--boot` and `--seconds` runs, the game's SetFocusHandlingMode call SHALL be checked to come from its per-version
return address in main after the module constructors ran, with every game module's constructor flag at 2 (sdk's at 1
when a mod plugin ran first).

#### Scenario: Checkpoint passes
- **WHEN** `totk --boot` runs on a matching build and game files
- **THEN** the output has a line `boot: checkpoint SetFocusHandlingMode from main+<offset>`

#### Scenario: Checkpoint from elsewhere
- **WHEN** the checkpoint is reached from another return address
- **THEN** the run stops through the fatal path (diagnostics) with the message `boot: checkpoint SetFocusHandlingMode reached from <caller>, expected main+<offset>`

### Requirement: Boot ends at the first NVN call
`totk --boot` SHALL exit with code 0 at the first nvnBootstrapLoader call when it comes after the checkpoint from its
per-version return address in main (a `--seconds` run goes on past that call after the same check).

#### Scenario: Boot passes
- **WHEN** `totk --boot` runs on a matching build and game files
- **THEN** the output has `boot: first NVN call nvnBootstrapLoader("<name>") from main+<offset>` and a line `boot: passed (<n> SVCs, <m> threads...`
- **AND** the process exits with code 0

#### Scenario: Seconds run
- **WHEN** the game runs with `--seconds S`
- **THEN** the same checks run and the run goes on past the first nvnBootstrapLoader call

#### Scenario: NVN call from elsewhere
- **WHEN** the first nvnBootstrapLoader call comes from another return address
- **THEN** the run stops through the fatal path (diagnostics) with the message `boot: first NVN call nvnBootstrapLoader("<name>") from <caller>, expected main+<offset>`

### Requirement: Journaled save data
Changes through the game's save mount SHALL go to a working copy under `<profile>/save-tx/work` and become the committed save `<profile>/save/<uid>` only at Commit, which moves the replaced save to `<profile>/save-backup/<UTC time>` and keeps the newest three backups.

#### Scenario: Commit
- **WHEN** the game changes a slot's files and calls Commit
- **THEN** Commit returns 0 once the copy is queued, a background thread copies the working copy to a staging folder (files equal to the newest save as hard links) and renames it in as the committed save
- **AND** the log has a line `fs commit save: <n> files, <m> changed (...`

#### Scenario: Unmount without Commit
- **WHEN** the game unmounts the save after changes and no Commit
- **THEN** the log has `fs: save unmounted without Commit; changes discarded` and the committed save is unchanged

#### Scenario: Committed save in use
- **GIVEN** on Windows another process holds a file of the committed save open
- **WHEN** a Commit tries to replace it
- **THEN** the finished commit waits in `<profile>/save-tx/ready-<n>` as the newest save and the next Commit or start retries the swap

### Requirement: Save recovery at start
At the first storage use of a run, the runtime SHALL finish or roll back a Commit the last run left unfinished and delete the last run's working copy before any save mount, logging `host save recovery: <what it did>`.

#### Scenario: Finished commit waiting
- **GIVEN** `<profile>/save-tx/ready-<n>` folders exist
- **WHEN** the game first uses storage
- **THEN** the others are deleted and the highest one is swapped in as the committed save when the committed save can be replaced, else it stays the newest save

#### Scenario: Unfinished staging copy
- **GIVEN** `<profile>/save-tx/new` and the committed save both exist and no `ready-<n>` or `old` folder does
- **WHEN** the game first uses storage
- **THEN** `new` is deleted and the log has `host save recovery: rolled back an unfinished commit`

#### Scenario: Changes after the last Commit
- **GIVEN** the last run ended with a working copy and nothing else to recover
- **WHEN** the game first uses storage
- **THEN** the working copy is deleted and the log has `host save recovery: deleted the last run's working copy (changes after its last Commit)`

### Requirement: RomFS start checks
On a build with a RomFS, the first RomFS use SHALL check `romfs-index.bin` (next to the executable, or
`TOTK_ROMFS_INDEX`) against the SHA-256 the build expects and the size of `<romfs>/romfs.bin` against the size the
build recorded, and stop the start through the fatal path (diagnostics) when either is missing or differs.

#### Scenario: Index missing
- **WHEN** `romfs-index.bin` is not where the runtime looks for it
- **THEN** the start stops through the fatal path (diagnostics) with the message `RomFS index <path> missing (tools/build_game.py writes it next to totk.exe)`

#### Scenario: Index from another build
- **WHEN** the index's SHA-256 differs from the build's
- **THEN** the start stops through the fatal path (diagnostics) with the message `RomFS index <path> has SHA-256 <actual>, this build expects <expected> (rebuild with tools/build_game.py)`

#### Scenario: Image missing
- **WHEN** `romfs.bin` is not in the RomFS folder
- **THEN** the start stops through the fatal path (diagnostics) with the message `RomFS image <path> missing; put romfs.bin into the romfs folder next to totk or set TOTK_ROMFS`

#### Scenario: Image of another size
- **WHEN** `romfs.bin` has another size than the index was built for
- **THEN** the start stops through the fatal path (diagnostics) with the message `RomFS image <path> has <n> bytes, the index was built for <m>`

### Requirement: RomFS full hash on request
The runtime SHALL hash the whole RomFS image at start only with `TOTK_ROMFS_VERIFY=force`, or with `TOTK_ROMFS_VERIFY=full` when no proof file written by an earlier successful hash matches the image's volume, file id, size and times.

#### Scenario: Proof matches
- **GIVEN** `TOTK_ROMFS_VERIFY=full` and a matching `.romfs-verified-v1` next to the index (or in `TOTK_ROMFS_PROOF_DIR`)
- **WHEN** the RomFS starts
- **THEN** the log has `RomFS unchanged since its full SHA-256 check (<proof path>)` and no hash runs

#### Scenario: Hash differs
- **WHEN** the full hash of the image differs from the one the extraction recorded
- **THEN** the start stops through the fatal path (diagnostics) with the message `RomFS image <path> has SHA-256 <actual>, the extraction recorded <expected> (extract it again)`

### Requirement: Host zstd decoding
On game version 1.4.3 with `TOTK_ZSTD_NATIVE` other than 0 (default 1), the game's ZSTD_decompressMultiFrame and
ZSTD_decompress_usingDDict calls at the `zstd` patch set's sites SHALL decode with the host's libzstd.

#### Scenario: Large input
- **WHEN** a call decodes an input of at least 64 KiB on the host
- **THEN** the thread gives its virtual core up while it decodes and takes one again before it returns

### Requirement: Host zstd fallback
A host zstd call whose input lies inside its output buffer, whose inputs the host cannot take, or that libzstd answers
with an error SHALL run the game's own decoder, whose result goes back to the game.

#### Scenario: libzstd error
- **WHEN** libzstd returns an error for a call
- **THEN** the game's decoder runs the same call and its result goes back to the game
- **AND** when it is one of the first 8 fallbacks of the run, the log has a line `zstd: <n> bytes at <address> go to the guest decoder: <reason>`

#### Scenario: Input inside the output buffer
- **WHEN** a call's input lies inside its output buffer
- **THEN** the game's decoder runs the call

### Requirement: Host zstd check mode
With `TOTK_ZSTD_CHECK=1`, each host zstd call whose input is not inside its output buffer SHALL decode both ways and
return the game decoder's result.

#### Scenario: Results differ
- **GIVEN** `TOTK_ZSTD_CHECK=1`
- **WHEN** libzstd and the game's decoder give different bytes for a call
- **THEN** the game gets the game decoder's bytes and, for the first 8 such calls, the log has a line `zstd check: MISMATCH <n> bytes from <address> ...`

### Requirement: Resource size estimate
restbl_estimate SHALL size a resource size table entry as the file's decompressed size times its type's factor (bfres 1.5, bkres 2.05, bgyml 3.85, asb 1.4, bstar 1.2, bphsc 1.1, other listed types 1.0, unlisted types 1.5) rounded up, plus 8 KiB, rounded up to 4 KiB, and give 0 for bwav and webm.

#### Scenario: Model file
- **WHEN** the estimate of `a.bfres` of 100000 bytes is asked
- **THEN** it is 159744

#### Scenario: Stream
- **WHEN** the estimate of a `.bwav` file is asked
- **THEN** it is 0

## Open Questions
- `kernel.c` `ap_init`: when the lifted-code range check fails it logs `asynchronous preemption off` and sets `g_ap = 0`, but `g_ap_int` keeps its value, so `core_take` still spins `ap_first_us` and `ap_try` still stops holders every millisecond (never redirecting, as `g_gen_lo`/`g_gen_hi` stay 0), and the summary line `ap_init` writes right after reports the interruption as on. Is that intended?
- `docs/architecture.md` ("Threads and cores") says the interruption is Win32 and another host needs a signal handler; `runtime/platform/linux.c` `plat_intr_stop` already stops threads with a real-time signal. Is the doc stale?
- `docs/architecture.md` ("Host") says only `audren:u` and `sm:` are real IPC services; `runtime/ipc.c` `services[]` also serves `nfp:user`. Is the doc stale?
- `kernel.c` `rt_spin_gate` calls `cfg_bool("TOTK_SPIN")` when `TOTK_SPIN` is set; for an empty value `cfg.c` `cfg_value` looks for a table row, and `spin` has none (nor do `spin_handoff_us`, `kspin_us`, `ap_first_us`, `heap_lazy`, which `docs/settings.md` lists with defaults), so it stops with `cfg: TOTK_SPIN has no row in the settings table`. Should an empty value mean the default instead?
- `kernel.c` SVC 0x0B treats every duration of 0 or less as a yield to equal or better threads, while its comment names 0, -1 and -2, which Horizon treats as different yield kinds. Is one behaviour for all intended?
- `kernel.c` SVC 0x18 returns 0xFA01 (KERN_R_BAD_STATE) for a handle count outside 0..64; does that match the result the public Horizon kernel returns there, as the file header says its semantics follow it?
- `kernel.c` `ap_init` treats any `TOTK_ASYNC_PREEMPT` value other than `0` and `2` like `1`, and `cfg.c` `cfg_value` does not check a value against the row's `0|1|2` (only the menu reads that list). Should another value be logged and read as the default?
