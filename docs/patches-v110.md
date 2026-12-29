# Game 1.1.0 patch coverage

The built-in table is [recomp/patches-v110.txt](../recomp/patches-v110.txt). These sites were located in the local 1.1.0 main and checked against its original instruction words, rather than applying a version-wide address shift. The generator rejects a different word or an invalid spin back-edge.

## Added coverage

| Set | Sites added | Runtime control |
| --- | ---: | --- |
| realtime | 1 | Equipment-switch cooldown: step every positive remainder, including values below FLT_EPSILON. Follows the existing real-time clock switch. |
| cursor | 3 | Scale map panning, vertical ability aim and vertical gyro aim by the 30 Hz ratio; follows `TOTK_HIGHFPS_FIX`. |
| aspect | 4 | The two camera and two viewport projections read page +56. The resolution code enables it for non-16:9 output. |
| fov | 2 | The two camera projections multiply their vertical angle by page +60. The field-of-view setting is live; 100 leaves the original path. |
| pooloff | 2 | Widen texture-pool offsets unsigned, covering 2..4 GiB without changing offsets below 2 GiB. Enabled by default; `TOTK_POOL_OFFSET_PATCH=0` retains the original path. |
| shadow | 1 | The sun shadow map takes its fixed size from page +92 before rounding. The shadow-resolution setting enables it; `shadow_res=game` leaves the game's sizing. |
| cascade | 6 | Read the four sun shadow cascade defaults from page +64..76, and scale the shadow controller's per-frame d[1..n] stores by page +64 / 20. Shadow range 100 leaves both paths unchanged. |
| cascade | 4 | Read the four sun shadow cascade defaults from page +64..76. Shadow range 100 leaves the original constructor. |
| grass | 9 | Near grass map extent, step, texture sizes and half-extent read page +128..144. The blade cutoff, blade LOD and cross-grass fade read the reciprocal range scale at page +148. Grass range 100 leaves the original path. |
| steady | 1 | Skip the load-dependent quality reduction list walk in the graphics settings setup (`main+0xcad2bc`, site `main+0xcad324`), controlled by `TOTK_LOD_STEADY`. |
| climb | 1 | Climbing speed above 60 fps: the 1.2.1 climb factor in the 1.1.0 climb controller. Follows `TOTK_CLIMB_FIX` and needs the real-time step. |
| gears | 2 | The gear rotation check scales its one-frame threshold by the update's frame delta, so shrine gears read as turning above 30 fps. Follows `TOTK_HIGHFPS_FIX`. |
| ability | 2 | Check the Recall / Ultrahand target actor and drop stale or non-writable targets before the game dereferences them (`TOTK_ABILITY_GUARD`, `runtime/ov_ability.c`). |
| audiodrain | 1 | Sends the audio thread back to its command ring after each list (main+0x7bf0d0 -> main+0x7bec38), so every queued list is drained per 5 ms audio frame (#337). Follows `TOTK_AUDIO_DRAIN_FIX`. |
| mouse_direct | 82 | Direct raw-count mouse camera across camera input, activity, free orbit, Ultrahand and the 16 `ExecutePlayerCamera*` modes (`runtime/mouse_direct.c`, `layout_110`); follows `TOTK_MOUSE_DIRECT_PATCH` and `mouse_mode = direct`. |
| optref | 1 | Treat a negative optional reference at object +0x6b0 (`main+0x163159c`) as absent instead of dereferencing it (#1005). Follows `TOTK_OPTREF_GUARD`. |
| lightning | 3 | Scale the three thunderstorm chance draws by the time object's 30 Hz ratio, at most 1; `TOTK_LIGHTNING_FIX` defaults on. |
| freecam | 1 | Reuse the existing free-camera hook with the proven 1.1.0 component layout; `TOTK_FREECAM_PATCH` defaults off. |

The table has 23 sets and 156 instruction sites in total. Its 889 spin back-edges are unchanged. The sets use the existing runtime page and settings; no new allocator or renderer path is introduced.

The camera sites were cross-checked by normalized instruction-window matching from the local 1.0.0 main. The viewport routine has two matching copies: both are patched. Other sites were checked through their data flow: the equipment timer and its gate, the map clock, the ability clock, the NVN texture storage/package calls, the shadow size publication, the cascade parameter constructor and the shadow controller's per-frame cascade boundary stores (main+0xd076f4 and main+0xd0774c, where x3, s16 and s17 are dead). FOV's s8 is overwritten by the next original instruction; x10 is saved. The cursor sites use the same scratch registers as their 1.2.1 counterparts.

## Deliberately separate

- Fade: the four 1.4.3 sites are not presumed to exist in 1.1.0. An equivalent zero-increment path has not been established.
- Native Zstandard: the existing host bridge calls back to hard-coded 1.4.3 decoder entry points on fallback. Adding only the BL patches to 1.1.0 would be incorrect.
- Live DLSS scene sizing and game-menu mouse input retain their existing version restrictions. They are not patch-table parity work.

## Validation

Run with Python's numpy, lz4, capstone and unicorn dependencies and a runtime-supported Clang:

```sh
# CC selects the Clang used by the differential harness.
python tests/patches_v110_check.py
python tests/patches_v110_check.py --cflags=-march=x86-64-v2
python tests/patches_v110_check.py --exefs <local ExeFS directory>
```

Without ExeFS, the test uses synthetic memory and the patch table only. It compares the complete integer/SIMD register state, SP and NZCV of the lifted C and Unicorn for all 17 additions, on and off, at 30/60/120 Hz, including pool offsets immediately below and above 2 GiB and at the end of the 32-bit range. Windows test mappings respect its 64 KiB allocation granularity. With ExeFS it additionally validates every original word and spin target. Extracted images and generated C are local build artifacts, never repository content.

These checks establish instruction and code-generation contracts. World-scene visual acceptance, texture packs allocating a pool above 2 GiB, physical gyro and comparisons of shadow quality still require gameplay checks.

## Lightning

The 1.1.0 thunderstorm update is main+0xbdd27c..0xbddf88 (an .eh_frame_hdr function, one call from main+0xbdcad4, one
ret at 0xbdd91c, no landing pads). Its state field at +0x34 selects six states through the byte table at
main+0x382c61c; state 1 runs the 150..450 frame-step timer, 3 and 4 the 30 and 240 ones, and 5 replaces 1. Three
chances are drawn per update and compared with a random number in [0, 1). They are rodata constants here:
0.013333 at main+0x3816c5c for the distant bolt (bit 0 of the +8 flags, every state but 0), and 0.01 at
main+0x3816f50 for the near strike (state 1 draws twice through s9 and stores the 90-unit countdown at +0xa0) and
for bit 3. The three loads are main+0xbddb30 (`ldr s1,[x8,#0xc5c]`), main+0xbddd70 (`ldr s1,[x8,#0xf50]`) and
main+0xbdddf4 (`ldr s9,[x8,#0xf50]`); each replacement keeps the load and multiplies it by the frame ratio at
most 1, exactly as [recomp/patches-v143.txt](../recomp/patches-v143.txt) does.

The ratio is the guest time object's +0x38, read the way the game's own slow-motion check reads it at main+0xbee7d8
(set bounce): its GOT slot main+0x4630920, the storage that slot points at, then +0xc8. The 1.1.0 slot is a GOT
entry to the singleton's storage, so the local chain needs one dereference more than the 1.2.1 and 1.4.3 slots.
The time object is written by the game every frame, so the set does not read the patch page and stays correct with
`TOTK_REALTIME=0`; at 30 fps and slower the ratio is 1 and the chance is unchanged bit for bit.

Each site's block is reachable, each use of the loaded chance is in the same block, and liveness over the full
control-flow graph (dispatch table and `blr` calls included) shows x10, s2, s3 and s4 dead after every site, so the
clamp uses s3/s4 and x10 like the 1.4.3 sites. s9's prologue save keeps the caller's value. `runtime/cfg.c` already
lists `LIGHTNING_FIX` (default 1, group "frame rate"), so the set needs no runtime change.

| Window | Length | SHA-256 |
| --- | ---: | --- |
| +0xbddb10 | 64 bytes | 8dcb5cfa49320817b226f6c1703317cbc46bfb7d93f3e2ef021436ee2388e2e0 |
| +0xbddd50 | 64 bytes | dcc9217db839dc30a1fa036c73d06ba3c1fb555d24c1885b40f35437f15ffb45 |
| +0xbdddd4 | 64 bytes | c4864d703ba6837ac786d4e4b2400de4f2f5455fa114654aca6f5bc9bcf65377 |

```sh
python tests/patches_v110_lightning_check.py
python tests/patches_v110_lightning_check.py --cflags=-march=x86-64-v2
python tests/patches_v110_lightning_check.py --exefs <local ExeFS directory>
```

Without `--exefs` the test checks the table and the lifted replacement against Unicorn for the three sites on and
off at 30, 60, 120 and 240 fps steps, a NaN ratio and ratios on both sides of 1, with all GPRs, full SIMD, SP, NZCV
and scratch memory compared; only x10, s3, s4 and the chance may change. With `--exefs` it also checks the three
original words, the window hashes above, the rodata chances and the chain instructions at main+0xbee70c..0xbee7e0.
Whether a storm shows the upstream rates (distant bolts per minute at 30/60/120 fps, near strikes, bit 3) needs a
gameplay check with a build that counts the draws.

## Climbing and gears

Both sets port their 1.2.1 counterparts in [recomp/patches-v121.txt](../recomp/patches-v121.txt); the comments there explain the formulas.

**climb**, one site at main+0x19279f0 (1.2.1: main+0x19182cc) in the climb controller's velocity step at main+0x1927948. The site replaces `fmov s1, #1.5` after the shipping factor 1.272 - 0.362 (r - 1), r in s9, s8 = 0.5. The body between prologue and epilogue is word for word the 1.2.1 one: it reads u = max(page +0, r) and gives s0 = max(s0, h), s1 = max(1.5, h). At r >= 1 h stays at or below the shipping factor, so 30 fps and slower keep it bit for bit; at 60 fps the factor becomes 1.4.3's, about 1.8665 instead of 1.453; above 60 fps g(u) takes over. Unlike 1.2.1, the site does not rely on dead registers: a 96-byte stack frame saves x8 and full q5, q6, q7, q16 and q17 and restores them before the original code continues, so only s0 and s1 change. `TOTK_CLIMB_FIX=0` runs the original `fmov`; [frame_step_init](../runtime/frame_rate.c) switches the set off without the real-time step, where the page is not written.

**gears**, two sites in the ActorCheckRotateModule update at main+0x213eec4 (vtable 0x347e8e8 slot +0x110; 1.2.1: main+0x21350c0). The first, main+0x213eee4, loads the update context's frame delta (x1 + 8) into s12 before the function overwrites x1; the prologue saved d12 at main+0x213eec8, nothing writes s12 before the second site, and callees preserve the low 64 bits of v12. The second, main+0x213f0d4, turns `fdiv s12, s0, s4` into s12 = (s0 / s4) * delta, the RotateStartDeg / 30 threshold scaled by the delta, which the three `fcmp s8, s12` at main+0x213f10c, +0x213f174 and +0x213f1b0 read. It saves full q4 in a 16-byte stack slot and restores it and SP. The set does not read the patch page and works with or without the real-time step; `TOTK_HIGHFPS_FIX=0` keeps both original sites.

Each original window below occurs once in the 1.1.0 main (addresses and hashes, not game bytes):

| Window | Length | SHA-256 |
| --- | ---: | --- |
| +0x19279b0 | 108 bytes | 8262a11c180c734f2692a74e9563140f26d743f0f1f95d31732f975b46c27331 |
| +0x213eee4 | 32 bytes | 17487c0fe195655e9a1bcaf49835208bd1ebca86eeef9a2ca0059752f503e378 |
| +0x213f0d0 | 28 bytes | d07279a2abea53cffbd8861e95034cd1a5c85edf90f6094c5261ba55da203577 |

```sh
python tests/patches_v110_highfps_check.py
python tests/patches_v110_highfps_check.py --cflags=-march=x86-64-v2
python tests/patches_v110_highfps_check.py --exefs <local ExeFS directory>
```

The test lifts both sets and runs them against Unicorn on and off, at 30, 60, 120 and 240 Hz and slower steps, with zero and tiny deltas, adjacent ULPs around 0.5 and at each compare threshold, and all 16 NZCV values (3240 cases). It compares all general and full 128-bit SIMD registers, SP, NZCV and the whole scratch memory: only s0/s1 (climb), x1/s12 (gears) and the exact save slots may change. It also compiles [patches.c](../runtime/patches.c) with frame_step_init for the nine combinations of the three switches. With `--exefs` it checks every original word, the shipping constants, the d12 save, the vtable entry and the three compares with their branch targets. These are instruction and switch contracts; climbing and the shrine gears still need checks in the game.

## Free camera

The `freecam` set adds one site at main+0xcdb6cc to the existing hook in
It is added as set 21, just ahead of the lightning set, so every set before it keeps its index.
The runtime and Controls tab permit exactly 1.1.0 and 1.4.3; 1.2.1 and unknown versions remain unavailable.
`freecam_patch = 0` (the default) runs the original load with no host call. No new setting or camera algorithm is added.

Local 1.1.0 main has build ID `d5ad6ac71ef53e3e52417c1b81dbc9b4142aa3b3`. Its EH bounds are
main+0xcdb628..0xcdc5d4. The original site is `ldr x8, [x19, #0x18]`; its replacement calls page +0xf50.
The function sets x19 from x0 at +0xcdb654 and saves/restores x29/x30 at +0xcdb630/+0xcdc010,
using stack +0x80. Its only reachable return is +0xcdc018. All 1003 reachable CFG instructions have resolved
local branch edges. Removing the site makes all eye/target/up reads and both override cold blocks unreachable.
This is a pre-copy hook, not the later FOV load. The caller at +0xe123b8 obtains the component through
+0xe1c0c0: actor +0x228, slot +0x270.

The component fields match the existing hook: eye +0xe8, target +0x110 (three doubles each), up +0x128
(three floats), one-shot eye/target +0x180/+0x198 and additive up +0x200. Reads at +0xcdb6d0, +0xcdb734,
+0xcdb764 and +0xcdb7a0, and override clear blocks +0xcdc250/+0xcdc264 establish those contracts.
The host changes only x8 and those override fields; its retained up offset is restored on exit.

```sh
python tests/patches_v110_freecam_check.py
python tests/patches_v110_freecam_check.py --cflags=-march=x86-64-v2
python tests/patches_v110_freecam_check.py --exefs <local ExeFS directory>
```

The original load has 32 native/Unicorn comparisons with all GPRs, full SIMD, SP, all 16 NZCV states and memory.
The native fixture compiles the real runtime, patch switch implementation and a synthetic function emitted by
the actual generator. It checks registration and default/off/on settings on versions 100, 110, 121, 143 and 144;
the emitted BL and restored link register; Off/Move/Lock/Off; shared/default/distant components; zero and
one-nanosecond deltas; hitch clamping; lost-anchor replacement; complete Cpu preservation and exact write domains.
It models the game consuming the one-shot overrides; it does not claim to execute a game function.
The 110 registration assertion fails against the original 1.4.3-only runtime and passes after the version gate changes.
With ExeFS, the test also checks every original site/spin, EH bounds, CFG dominance, actor getter and five
window hashes stored in the test (addresses/hashes only, no extracted instruction arrays).

World camera selection, real controller/keyboard input suppression, mouse turning, load transitions and visual
acceptance remain gameplay checks. No game was run for these instruction/host tests.
