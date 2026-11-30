# recompiler Specification

## Purpose
The ahead-of-time lift of the game's ARM64 ExeFS modules to C: recomp/gen.py with its module loader, layout, lifter,
jump-table resolver and function-local flags and registers, the code patch table format of recomp/patches.py, the
spin wait search of tools/spin_waits.py, and the differential and unit tests of that code. What the runtime does at
rt_dispatch, rt_spin_gate and FN_ENTER is `host-runtime`'s and `diagnostics`'s; switching patch sets at run time and
the mods' patch sets and plugins (tools/exefs_patches.py, tools/exefs_plugins.py, runtime/patches.c) are `mods`'s;
which sets each game version has is `game-versions`'s; compiling the generated C is `native-build`'s; the generated-code
marker and what may be tracked are `content-boundary`'s; tests/run_all.py and per-area PR checks are
`contribution-workflow`'s.

## Requirements

### Requirement: Module bases follow the load order
recomp/layout.py SHALL place the ExeFS modules present in the order main, subsdk0 to subsdk9, sdk, followed by each `--plugins` NSO as plugin0, plugin1 and so on, the first at 0x7000000000 and each next one at the end of the one before aligned up to 2 MiB.

#### Scenario: Game modules only
- **WHEN** gen.py runs on an ExeFS folder holding main, subsdk0 and sdk without `--plugins`
- **THEN** layout.json lists main at 0x7000000000, then subsdk0 and sdk, each at the 2 MiB-aligned end of the module before it
- **AND** layout.h defines `MOD_<NAME>_BASE` and `MOD_<NAME>_SIZE` for each module, `MOD_COUNT` and `MOD_LIST(X)`

#### Scenario: A plugin follows sdk
- **GIVEN** `--plugins` names one NSO
- **WHEN** gen.py runs
- **THEN** the plugin is plugin0, placed after sdk, and main, subsdk0 and sdk keep the bases they have without it
- **AND** its layout.json entry carries the NSO's absolute path as "file" and its SHA-256 as "sha256"

### Requirement: Module layout stays below 2^39
recomp/layout.py SHALL refuse a layout whose aligned end lies above 2^39, the limit of the addresses IPC buffers can encode.

#### Scenario: Modules too large
- **WHEN** the 2 MiB-aligned end of the last module is above 1 << 39
- **THEN** layout() raises ValueError "modules end at <address>, above 2^39" and gen.py lifts nothing

### Requirement: Function start seeds
gen.py SHALL take as function starts the module's seeds that lie in .text: .eh_frame_hdr entries, defined FUNC symbols and R_AARCH64_RELATIVE targets, and for a plugin module also its DT_INIT and DT_INIT_ARRAY entries and its `stub` and `seed` offsets.

#### Scenario: A defined function symbol
- **WHEN** a module's symbol table has a defined FUNC symbol whose address lies in .text
- **THEN** that address is a function start, listed in `<mod>_fn_addrs` of `<mod>/<mod>_table.c`

#### Scenario: Init functions of a plugin
- **WHEN** a `--plugins` module has DT_INIT_ARRAY entries pointing into its .text
- **THEN** each entry's target is a function start of that plugin

### Requirement: Branch and address targets become function starts
gen.py SHALL add as function starts every BL target in .text and every aligned .text address an ADR, or an ADRP followed within 8 instructions by an unshifted 64-bit ADD immediate of the same register, materialises, except the ADR anchors of jump tables.

#### Scenario: A BL target
- **WHEN** a module's .text has a BL whose target lies in .text
- **THEN** the target is a function start

#### Scenario: A jump table anchor is no start
- **WHEN** an ADR has a `br` within its next 16 instructions, or an ADD (shifted or extended register) within its next 4 instructions uses its register as base
- **THEN** the ADR's target does not become a function start

### Requirement: Entry lines add function starts
For each `entry` offset of the patch table, gen.py SHALL make the offset a function start and, when it lies inside an existing function, also every resolved jump-table target of that function.

#### Scenario: An entry inside a function with a table
- **WHEN** an `entry` offset lies inside a function whose computed `br` the resolver proves
- **THEN** the entry and each target of that table are function starts

#### Scenario: An entry outside .text
- **WHEN** an `entry` line names an offset outside the module's .text
- **THEN** gen.py stops with "<module>: the entry <address> is outside its .text"

### Requirement: Function bounds close over direct branches
gen.py, treating a function as the range from its start to the next start (or the end of .text), SHALL repeat discovery until no direct branch (B, B.cond, CBZ/CBNZ, TBZ/TBNZ) targets an address of the module's .text outside its own function that is not a start.

#### Scenario: A branch into another function's middle
- **WHEN** a B in one function targets an address inside another function that is no start
- **THEN** that address becomes a function start, splitting the other function
- **AND** `<mod>/manifest.json` records the discovery rounds under stats "rounds"

### Requirement: Generator output files
gen.py SHALL write under `--out` the files layout.h, layout.json and patches.h, and for each lifted module the chunk files `<mod>/<mod>_NNNN.c` holding one `void f_<address>(Cpu *c)` per guest function, `<mod>/<mod>_table.c`, `<mod>/manifest.json` and `<mod>/folded.txt`, deleting chunk files an earlier run numbered at or past this run's count.

#### Scenario: A lift
- **WHEN** gen.py finishes on main, subsdk0 and sdk
- **THEN** each `<mod>_table.c` defines `<mod>_fn_addrs[]` sorted ascending, `<mod>_fn_ptrs[]` and `<mod>_fn_count` over the module's emitted functions
- **AND** chunk and table files start with a comment carrying the generated-code marker of tools/check_content.py

#### Scenario: No patch table
- **WHEN** gen.py runs without `--patches`
- **THEN** patches.h defines `RT_PATCH_COUNT 0` and an empty `RT_PATCH_SETS(X)`

#### Scenario: Fewer chunks than before
- **GIVEN** an earlier lift into the same folder wrote more chunks of a module
- **WHEN** gen.py runs again
- **THEN** the chunk files numbered at or past the new count are deleted and the manifest counts them under "stale_chunks_removed"

### Requirement: Chunk partition
gen.py SHALL split each module's functions into contiguous chunks of at most `--chunk-fns` functions (default 3000) and about `--chunk-bytes` of estimated C (default 3000000), giving a function estimated above `--big-fn` bytes (default 300000) a chunk of its own.

#### Scenario: A large function
- **WHEN** a function's estimated C exceeds `--big-fn`
- **THEN** it is the only function of its chunk file

#### Scenario: Many small functions
- **WHEN** a module has more than `--chunk-fns` small functions in a row
- **THEN** no chunk file holds more than `--chunk-fns` of them

### Requirement: Control transfer out of a function
The generated C SHALL reach a constant target outside the current function by calling `f_<target>` by name when the target is a function start of the same module, and otherwise through `rt_dispatch` with the target in `c->pc`.

#### Scenario: BL to a function start
- **WHEN** a BL at address A targets a function start of its module
- **THEN** the C sets `c->x[30]` to A + 4 and calls `f_<target>(c)`

#### Scenario: Branch to another module
- **WHEN** a B targets an address in another module
- **THEN** the C sets `c->pc` to the target and tail-calls `rt_dispatch(c)`, and the manifest counts it under "external_branches"

#### Scenario: Register targets
- **WHEN** a function holds a BLR, or a `br` that is no computed table jump
- **THEN** the C sets `c->pc` from the register and calls `rt_dispatch(c)`, a BLR after setting `c->x[30]` to its return address

#### Scenario: Falling off the end
- **WHEN** a function's last instruction is no B, BR, RET or trap
- **THEN** the C tail-jumps to the next function start, or calls `rt_udf(c, <end>)` when the function ends at the end of .text

### Requirement: Undecodable words trap at run time
gen.py SHALL emit an instruction word the lifter cannot decode as a call of `rt_udf(c, <address>)` carrying the lifter's reason in a C comment, rather than stopping the lift.

#### Scenario: An unsupported encoding
- **WHEN** a function holds a word the lifter raises Unsupported for
- **THEN** its chunk has `rt_udf(c, <address>); /* <reason> */` at that word
- **AND** the module's manifest counts it under stats "traps" and "unsupported" and lists the reason in "unsupported_census" (the 50 most frequent)

#### Scenario: A word of no instruction class
- **WHEN** a function holds padding or data that falls in no instruction class
- **THEN** its chunk has `rt_udf(c, <address>);` without a comment, counted under "traps" only

### Requirement: Portable FP and SIMD lowering
gen.py SHALL lift FP, AdvSIMD, Crypto and CRC32 instructions to portable C over the helpers of runtime/simd.h (the lifter's simd='c' mode), not to inline assembly.

#### Scenario: A function with SIMD
- **WHEN** a function holds an AdvSIMD instruction
- **THEN** its chunk calls the runtime/simd.h helpers and includes simd.h

#### Scenario: An inline assembly instruction
- **WHEN** the emitter receives an instruction of kind 'asm'
- **THEN** gen.py stops with "<address>: asm instruction from the portable lifter"

### Requirement: Proven jump tables become switches
gen.py SHALL lift a computed `br` whose targets recomp/jumptables.py proves, every target inside the `br`'s function, as a C switch on the register value with a goto per target and `rt_dispatch` for any other value.

#### Scenario: A dense switch
- **WHEN** a function holds a bounds-checked table jump that the resolver proves
- **THEN** its C has `switch (<register>) { case <target>: goto L_<target>; ... default: break; }` followed by `c->pc = <register>` and a tail call of `rt_dispatch`
- **AND** the manifest counts it under "jump_tables" and its targets under "jump_table_targets"

### Requirement: Unresolved computed branches use a fallback dispatcher
gen.py SHALL emit a function holding a computed `br` that is not proved within the function together with a `fb_<entry>` function that switches on `c->pc` to a label at every instruction of the function, keeping flags and general registers in the Cpu there.

#### Scenario: An unresolved table
- **WHEN** jumptables.py's is_computed holds for a `br` but resolve returns no targets inside the function
- **THEN** the `br` sets `c->pc` and tail-calls `fb_<entry>`, whose switch falls back to `rt_dispatch` for an address outside the function
- **AND** the manifest counts it under "all_label_fallbacks"

#### Scenario: The resolver's work cap
- **WHEN** resolving a function's tables takes more than MAX_STEPS (1 << 19) work units
- **THEN** no table of that function is resolved and each of its computed `br` gets this fallback

### Requirement: Folded bytes list
gen.py SHALL write `<mod>/folded.txt` listing, as hex module offsets `[start, end)` one range per line, the merged ranges of module bytes the jump-table resolver read at lift time.

#### Scenario: A table in .rodata
- **WHEN** a function's jump table is resolved from entries in .rodata
- **THEN** folded.txt has a line whose `[start, end)` range covers the offsets of those entries

#### Scenario: A chunk reused from the cache
- **WHEN** a chunk holding a resolved table is reused from the lift cache
- **THEN** folded.txt still lists its table's bytes, taken from the cache entry

### Requirement: Function-local flags
In a function without an unresolved computed `br` that uses flags, the generated C SHALL keep NZCV in a local `Flags F` and write `c->nzcv` where another function can see it: at tail exits (no call or return), before a plugin's inline hook call, and in a plugin module also before calls and at returns.

#### Scenario: Compare and branch
- **WHEN** a function holds `cmp x1, x2` followed by `b.lt` inside the function
- **THEN** the compare stores its operands through `fsub64(&F, ...)` and the branch tests `fc_sub64(&F, CC_LT)`, without reading `c->nzcv`

#### Scenario: Tail exit after a compare
- **WHEN** a flag-setting instruction is followed by a B to another function
- **THEN** the C writes `c->nzcv = fnz_<kind>(&F);` before the tail call

### Requirement: Function-local general registers
In a function without an unresolved computed `br`, the generated C SHALL keep its `--reg-locals` (default 6) most referenced registers among X0-X30 and SP in C locals, storing the changed ones to the Cpu before calls, SVCs, traps, returns and tail exits.

#### Scenario: After a call
- **WHEN** a function calls another
- **THEN** after the call it reloads the locals among X0-X18 and X30 from the Cpu and keeps those among X19-X29 and SP

#### Scenario: No callee-saved trust
- **WHEN** gen.py runs with `--no-callee-saved-trust`
- **THEN** every local is reloaded after a call

#### Scenario: After an SVC
- **WHEN** a function executes an SVC
- **THEN** every local is reloaded from the Cpu after it

### Requirement: Function-local V registers
With `--v-locals K` greater than 0 (default 8), gen.py SHALL keep the K most named V registers of each function in a local `u128 vr[32]` and define RT_VLOCALS at the top of every chunk, while K = 0 leaves every V register in `c->v`.

#### Scenario: Default lift
- **WHEN** gen.py runs without `--v-locals`
- **THEN** each chunk starts its code with `#define RT_VLOCALS 1` and a function naming V registers declares `const unsigned VMASK = <mask>u; u128 vr[32];`

#### Scenario: Trust of V8 to V15
- **WHEN** gen.py runs with `--v-trust`
- **THEN** the locals among V8-V15 are not reloaded after a call

#### Scenario: A form the rewrite does not know
- **WHEN** a function holds a V register access the rewrite cannot convert
- **THEN** that function keeps every V register in `c->v` (VMASK 0) and the manifest counts it under "v_unsupported_functions"

### Requirement: Unchanged outputs keep their timestamps
gen.py SHALL leave a chunk, table, folded.txt, manifest.json or patches.h file whose new text equals its bytes on disk untouched, and write a changed one under a temporary name that is then renamed into place.

#### Scenario: A second lift of the same inputs
- **WHEN** gen.py runs twice with the same inputs into the same folder
- **THEN** the chunk files keep their modification times and the manifest's "chunks_written" is 0

### Requirement: Lift cache reuse
Unless `--no-cache` is given or TOTK_LIFT_CACHE is 0, gen.py SHALL reuse a chunk without lifting it when `<mod>/lift_cache.json` has an intact entry whose key equals the chunk's key and the chunk file still has the recorded size, modification time and SHA-256.

#### Scenario: Unchanged inputs
- **WHEN** gen.py runs again on the same module, patch table and options
- **THEN** stderr has a line starting `reusing <N> of <N> chunks (inputs unchanged)` and the manifest's "chunks_reused" equals the chunk count

#### Scenario: One patch site changed
- **WHEN** a replacement word of one site changes
- **THEN** only the chunk holding that site is lifted again

#### Scenario: Generator change
- **WHEN** any recomp/*.py file or an emitter option such as `--reg-locals` changes
- **THEN** every chunk is lifted again

#### Scenario: Cache switched off
- **WHEN** TOTK_LIFT_CACHE=0 is set in the environment
- **THEN** stderr has `lifting every chunk (TOTK_LIFT_CACHE=0)`, no chunk is reused, and lift_cache.json is rebuilt from this run's chunks (rewritten only when its text changes)

#### Scenario: A chunk file changed behind the cache
- **WHEN** a chunk file's bytes or modification time differ from its cache entry
- **THEN** that chunk is lifted again

### Requirement: Emit worker count
gen.py SHALL run `--jobs` emit workers, else the positive integer in TOTK_LIFT_JOBS, else the CPU count, never more than the number of chunks left to lift (at least one).

#### Scenario: Invalid environment value
- **WHEN** TOTK_LIFT_JOBS holds no positive integer and `--jobs` is not given
- **THEN** stderr has `ignoring TOTK_LIFT_JOBS='<value>': not a positive integer` and the count follows from the CPUs (and, on Windows, the free memory)

#### Scenario: Few chunks left
- **WHEN** `--jobs 8` is given and three chunks need lifting
- **THEN** stderr has `emitting with 3 workers (3 chunks to lift)`

### Requirement: Free memory caps the default worker count on Windows
On Windows, when neither `--jobs` nor a valid TOTK_LIFT_JOBS is given, gen.py SHALL cap the CPU count at 80 percent of the available physical memory (capped by a job object's memory limit) divided by 1.5 GiB, at least one worker, while elsewhere the free memory is unknown and the CPU count stands.

#### Scenario: Little free memory
- **WHEN** gen.py runs on Windows with 16 CPUs, 6 GiB available, no job memory limit, no `--jobs` and at least 3 chunks to lift
- **THEN** stderr has `emitting with 3 workers (16 CPUs, 6.0 GiB free memory allows 3)`

#### Scenario: Linux
- **WHEN** gen.py runs on Linux with 16 CPUs, no `--jobs` and at least 16 chunks to lift
- **THEN** stderr has `emitting with 16 workers (16 CPUs, free memory unknown)`

### Requirement: Out-of-memory halves the worker pool
gen.py SHALL answer a MemoryError from a pool of more than one emit worker by halving the pool and emitting again the chunks not yet done, and let it end the run with one worker.

#### Scenario: Out of memory
- **WHEN** a worker raises MemoryError in a pool of N > 1 workers
- **THEN** stderr has `emit: out of memory with N workers, retrying with M` with M = N // 2, and the chunks not yet done are emitted again

#### Scenario: Out of memory with one worker
- **WHEN** a single worker raises MemoryError
- **THEN** the error propagates and gen.py fails

### Requirement: Write failures fail the lift
gen.py SHALL exit with status 1 and list the paths when a chunk file could not be written or a stale chunk or temporary file could not be removed, after retrying a refused rename or removal for up to about 30 seconds.

#### Scenario: A chunk held open by another process
- **WHEN** a chunk file stays locked while gen.py writes it
- **THEN** stderr has `<n> files could not be written or removed (held open by another process?):` followed by the paths, and the exit status is 1

### Requirement: Unknown patch line forms are refused
Loading a `--patches` table SHALL raise a PatchError "<file>:<line>: cannot parse ..." for a line whose keyword, field count or trailing word it does not know, before gen.py lifts anything.

#### Scenario: Unknown keyword
- **WHEN** a `set` line ends in a word other than `ordered`
- **THEN** loading the table raises PatchError "<file>:<line>: cannot parse ..."

#### Scenario: A number field that is no number
- **WHEN** a `site` line has a known form but its offset field is not hexadecimal
- **THEN** loading the table raises a plain ValueError from int(), with no file and line in its message

### Requirement: Conflicting patch lines are refused
Loading a `--patches` table SHALL raise a PatchError naming the file and line for a set defined twice, a `site` of an unknown set or of a module not in the layout, or a site one set patches twice.

#### Scenario: A set defined twice
- **WHEN** two `set` lines give the same name
- **THEN** loading the table raises PatchError "<file>:<line>: set <name> defined twice"

### Requirement: Patched words match the module
Before discovering a module's functions, gen.py SHALL stop with a PatchError when a `site` or `code` line's expected word differs from the module's word at that offset or the offset lies outside .text.

#### Scenario: Wrong original word
- **WHEN** a `site` line's original word differs from the word the module has at that offset
- **THEN** gen.py stops with "<module>+<offset>: module has <word>, the patch expects <word>"

### Requirement: Patched sites switch at run time
The generated C of a patched site SHALL run the replacement words of the first set, in patch file order, whose `rt_patch_on[<set>]` byte is set, and the original instruction when none is set.

#### Scenario: Two sets on one site
- **GIVEN** sets a and b, in that order, both patch one site and neither is `ordered`
- **WHEN** gen.py emits the site
- **THEN** its C tests `rt_patch_on[<a>]` first and `rt_patch_on[<b>]` in an else-if, with the original instruction in the final else

#### Scenario: An invalid replacement
- **WHEN** a replacement word other than the last one branches, or a site's original is a `br`, `ret` or trap, or the alternatives write different flags
- **THEN** gen.py stops with a PatchError naming the site

### Requirement: Patch page addressing
A replacement word `@page:x<n>` SHALL be lifted as `adrp x<n>` of the patch page, the first 4 KiB page after main's image, whose address patches.h gives as RT_PATCH_PAGE.

#### Scenario: A site using the page
- **WHEN** a site's replacement holds `@page:x8`
- **THEN** the lifted replacement sets x8 to the patch page's address

#### Scenario: No room after main
- **WHEN** the page would reach past the base of the next module
- **THEN** loading the table raises PatchError "no room for the patch page after main (<address>)"

### Requirement: Contested sites test a pick byte
A site that two or more `ordered` sets patch SHALL test `rt_patch_pick[<n>] == <j>` for those sets, j being the set's place among the site's ordered sets in file order counted from 1, while its other sets keep their `rt_patch_on` test and place.

#### Scenario: Two ordered sets after a cheat
- **GIVEN** the site lines of an unordered set and then of two ordered sets patch one site, the table's only contested site
- **WHEN** gen.py emits it
- **THEN** the C tests `rt_patch_on[<cheat>]` first, then `rt_patch_pick[0] == 1` and `rt_patch_pick[0] == 2`
- **AND** patches.h defines `RT_PATCH_PICK_COUNT` and lists the site in `RT_PATCH_PICKS(X)`

#### Scenario: One ordered set alone
- **WHEN** a site has one ordered set
- **THEN** its C and patches.h equal what the same table without the keyword gives

### Requirement: Spin wait gates
gen.py SHALL lift each back-edge a `spin` line names, when its target is the head inside the same function, as `rt_spin_gate(c, <head>)` followed by its branch to the head, after checking that the back-edge is a direct branch to that head.

#### Scenario: A spin line
- **WHEN** the patch table has `spin main <head> <back-edge>` and both lie in one function
- **THEN** the back-edge's C calls `rt_spin_gate(c, <head>)` before its goto and the manifest counts it under "spin_gates"

#### Scenario: A back-edge that is no branch to the head
- **WHEN** the word at a named back-edge is no B, B.cond, CBZ/CBNZ or TBZ/TBNZ to the head
- **THEN** gen.py stops with "<module>+<offset>: not a direct branch to the spin wait head <module>+<head>"

### Requirement: Function entry hooks
The generated C of a guest function SHALL start with `FN_ENTER(<address>)` when the patch table has no `hook` line or gen.py runs with `--fn-enter-all`, and otherwise only in the functions the `hook` lines name.

#### Scenario: Hook lines present
- **WHEN** the patch table has `hook main <offset>` for one function start
- **THEN** only that function's C starts with FN_ENTER

#### Scenario: A hook on no function start
- **WHEN** a `hook` line names an offset that is no function start
- **THEN** gen.py stops with "<patch file>: hook <module>+<offset> is no function start of <module>"

### Requirement: Plugin modules lift from their post-init image
gen.py SHALL lift a module that has a `plugin` line from the line's post-init image instead of its NSO's .text, lifting the fourth word of each of its `stub` offsets as a `ret`, and stop when the image's .text SHA-256 differs from the line's hash.

#### Scenario: Image hash mismatch
- **WHEN** the image's .text hashes to another value than the `plugin` line names
- **THEN** gen.py stops with "<module>: <image> is not the image whose .text the patch table names"

#### Scenario: A stub without its branch
- **WHEN** the fourth word of a `stub` offset is no B
- **THEN** gen.py stops with "<module>+<offset>: no inline-hook stub (its fourth word <word> is no b)"

### Requirement: Spin wait search
tools/spin_waits.py SHALL print, for each module of `--modules` (default main,subsdk0,sdk), a line `spin <module> <head> <back-edges>   # ...` for each loop within 512 bytes that it proves cannot leave by itself, keeping every site of the `--patches` table out of the loop regions it reports.

#### Scenario: A plain test loop
- **WHEN** a module holds `ldr w8, [x0]; cbz w8, <the ldr>`
- **THEN** the loop is reported with its cbz as back-edge

#### Scenario: A counted loop
- **WHEN** the loop also decrements a register it tests (`subs w1, w1, #1; b.ne`)
- **THEN** it is not reported

#### Scenario: A patch site inside
- **WHEN** a site of the patch table lies on the only path of a loop back to its head
- **THEN** the loop is not reported

### Requirement: Differential tests fail on a differing case
tests/diff/lift.py, simd.py, atomic.py and func.py (they need unicorn, capstone and clang with lld, and lift.py and func.py also an extracted ExeFS, default `build/extracted/v121/exefs`) SHALL exit with status 1 when a case of the clang-built harness differs from Unicorn or the harness run fails.

#### Scenario: A wrong lift
- **WHEN** the lifter's C for one sampled encoding leaves another value in a register than Unicorn does
- **THEN** the script prints the failing encoding and exits with status 1

#### Scenario: A clean run
- **WHEN** every case matches and the harness ran every case
- **THEN** the script exits with status 0

### Requirement: Differential state compared per instruction
tests/diff/lift.py, simd.py and atomic.py SHALL compare X0-X30, SP, NZCV and V0-V31 after each case, plus the scratch buffer for memory instructions (stores only in simd.py, every case in atomic.py), and lift.py also the PC when the harness reports one.

#### Scenario: A flag difference
- **WHEN** a lifted compare leaves NZCV different from Unicorn's while every register matches
- **THEN** lift.py counts the case as failing with `nzcv: got <x> want <x>`

### Requirement: Whole-function differential test ignores NZCV
tests/diff/func.py SHALL compare X0-X30, SP, V0-V31 and the scratch buffer after a lifted function returns, and not NZCV, which a generated function keeps in a local.

#### Scenario: Flags left differently
- **WHEN** a lifted function leaves `c->nzcv` other than Unicorn's NZCV while registers and memory match
- **THEN** func.py counts no failure for that case

### Requirement: Lifter coverage listing
tests/diff/lift.py with `--coverage` SHALL lift every distinct word of each chosen module's .text, list the words the lifter rejects or turns into an `rt_udf` trap by mnemonic, and exit with status 0 without building a harness.

#### Scenario: Coverage listing
- **WHEN** lift.py runs with `--coverage` on an extracted ExeFS
- **THEN** it prints the rejected words per module and exits with status 0, compiling nothing

### Requirement: Jump table oracle check
tests/jumptables_check.py (an extracted ExeFS, unicorn and capstone) SHALL exit with status 1 when, over every `br` of the chosen modules, the resolver and LAS Recomp's Unicorn oracle both resolve a table to different targets without independent evidence, a hoisted table base is not verified, or a PLT stub counts as computed or resolved.

#### Scenario: A disagreement
- **WHEN** the resolver and the oracle give different target lists for one `br` and oracle_wrong finds no evidence against the oracle
- **THEN** the module's report counts it under `disagree` and the script exits with status 1

#### Scenario: A table only the oracle resolves
- **WHEN** the oracle resolves a `br` the resolver leaves unresolved, and nothing else fails
- **THEN** the report counts it under `only oracle` and the script exits with status 0

#### Scenario: Reports
- **WHEN** it finishes
- **THEN** its report is in build/logs/jumptables-check.log and the rows of table-like `br` sites are in build/logs/jumptables-<module>.tsv

### Requirement: Flag and exclusive-monitor helper checks
tests/flags_check.py and tests/excl_mt.py SHALL build a C program with clang against runtime/cpu.h from sources they hold or write themselves, without game files, and exit with a non-zero status when that program reports a failure.

#### Scenario: A failing flag helper
- **WHEN** the compiled flags_check program exits non-zero at -O0 or at -O1
- **THEN** flags_check.py exits with status 1

#### Scenario: A lost exclusive store
- **WHEN** excl_mt's program sees a store-exclusive succeed after another thread's ABA change, or a wrong counter total
- **THEN** it prints `FAILED` and excl_mt.py exits non-zero

### Requirement: Generator unit tests without game files
tests/spin_waits_test.py and tests/lift_cache_test.py SHALL check tools/spin_waits.py on hand-assembled loops and gen.py's lift cache on a module the test writes itself, without game files, and exit non-zero when a case fails.

#### Scenario: Cached lift equals a fresh one
- **WHEN** lift_cache_test.py runs and a cached lift's output differs from a `--no-cache` lift's
- **THEN** the unittest run fails and exits non-zero

## Open Questions
- The patches.py docstring says a site's original may be any instruction but `br` and `ret`, while Emitter.patch in recomp/gen.py also refuses a trap (BRK, an undecodable word); should the docstring name traps too?
- recomp/lifter.py's docstring describes an inline-assembly mode (simd='asm', the Lifter default) and names tools/simd_c.py, but every caller in the repository builds the lifter with simd='c' (recomp/module.py's default), gen.py stops on an 'asm' instruction, and the file is recomp/simd_c.py; is the asm path kept on purpose?
- tests/flags_check.py and tests/excl_mt.py import tests/diff/common.py only for compiler() and MSYS_BIN, which pulls in unicorn and capstone at import; docs/building.md lists both as needing no game files but not this dependency. Intended?
- tests/diff/lift.py, tests/diff/func.py and tests/jumptables_check.py default to `build/extracted/v121/exefs` while 1.4.3 is the primary version and docs/building.md asks jumptables_check for 0 disagreements "on 1.4.3 too"; lift.py's BASES knows only main, subsdk0 and sdk. Should the defaults follow 1.4.3?
- gen.py `--limit N` emits and lists only the first N functions of a module, but the emitter still calls every discovered start by name (it gets all starts), so chunks may reference functions no chunk defines; is `--limit` meant only for lifts that are not linked?
- gen.py writes layout.h and layout.json with write_text on every run (new modification times) while its other outputs keep theirs when unchanged (write_if_changed); is that intended?
- gen.py catches OSError for chunk writes and stale removals and reports them with exit status 1, but `<mod>_table.c`, folded.txt and manifest.json are written outside any handler, so a failure there ends the run with a traceback instead of the list; intended?
- tests/excl_mt.py and tests/flags_check.py have no `--cflags`, and excl_mt always compiles with -march=x86-64-v3, while docs/building.md says a `--cpu v2` build passes the same differential tests with `--cflags=-march=x86-64-v2`; are these two outside that rule?
- recomp/patches.py load() converts number fields with int() outside any handler, so a `set`, `site`, `code`, `spin`, `entry` or `hook` line with a field that is no number ends in a plain ValueError without the file and line a PatchError carries; should it raise PatchError?
- tools/exefs_plugins.py repeats SPIN_WIN (512) from tools/spin_waits.py as its own constant; should one import the other?
