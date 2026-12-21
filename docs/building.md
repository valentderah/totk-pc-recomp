# Building from source

Windows 10 or later, an x86-64 CPU with SSE4.2, and a GPU with Vulkan 1.3; `VK_EXT_external_memory_host` is recommended (without it CPU-visible pools get shadow storage,
slower and larger, see `vk_no_host_import` in [settings.md](settings.md)). The
default build targets x86-64-v3 (AVX2/FMA); a CPU without them builds with `--cpu v2` instead and runs slower (see
"Build"). Allow about 60 GB for the work folder. Extraction wants about 55 GB free while it runs and keeps about 35 GB
afterwards.

Players who only want to play can use the [installer](installer.md) instead: it builds the game on their machine
without this toolchain.

## Toolchain

Versions are the ones the build was verified with; newer patch releases are fine.

| Tool | Version | Install | Used for |
|---|---|---|---|
| MSYS2 UCRT64 | clang/lld 23.1.3 | msys2.org installer to `C:\msys64`, packages below | compiling the generated C and the runtime |
| Visual Studio Build Tools | 2026, C++ workload, Windows SDK 10.0.26100 | winget `Microsoft.VisualStudio.BuildTools` with `--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended` | the linker .NET NativeAOT calls |
| .NET SDK | 10.0 | winget `Microsoft.DotNet.SDK.10` | the shader translator (`totk_xlate.exe`) |
| Vulkan SDK | 1.4.363 | winget `KhronosGroup.VulkanSDK` | validation layers, `vulkaninfo` |
| uv | 0.13 | standalone installer from astral.sh | the two Python environments |
| hactool | 1.4.0 @ `1d64a83` | `.venv\Scripts\python tools\build_hactool.py`, see below | NCA and update extraction |

MSYS2 packages, after `pacman -Syuu` (run it twice; the first pass updates the core and exits):

```sh
pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-{clang,lld,ninja,gcc,make,pkgconf,sdl3,opus,libvpx,zstd,vulkan-devel,\
vulkan-memory-allocator,vulkan-validation-layers,shaderc,spirv-tools} base-devel git unzip
```

`ffmpeg` from MSYS2 is a GPLv3 build and is never linked; the movies go through libvpx.

PATH:

- Add `C:\Program Files (x86)\Microsoft Visual Studio\Installer` to the user PATH: NativeAOT needs `vswhere.exe`, or
  the publish fails at the link step (MSB3073).
- Another `cmake` or `ninja` earlier on PATH (a 32-bit winlibs MinGW, for example) is picked up by accident. The build
  scripts call Ninja from `C:\msys64\ucrt64\bin` themselves; from a shell, put `C:\msys64\ucrt64\bin` first.

### hactool

`tools/build_hactool.py` fetches SciresM/hactool at `1d64a83` into `toolchain\src\hactool`, applies the three patches in
`tools/hactool/` and builds a static `toolchain\hactool\hactool.exe` with MSYS2 UCRT64 gcc (a few seconds):

- `portable.patch`: the parts of MacNativeGames' `build_hactool()` that run on Windows, the `MNG_TITLE_KEYS` variable and
  the two BKTR fixes in `nca.c` for the subsection table padding and the subsection layout of newer cumulative updates;
- `unicode.patch`: a manifest with `<activeCodePage>UTF-8</activeCodePage>`, so paths under a non-ASCII user profile
  reach it intact;
- `mbedtls-asm-clobbers.patch`: the `memory` and `cc` clobbers the bundled mbedtls 2.6.1's x86-64 multiply asm lacks.
  Without them a clang build (the Linux release) fails every RSA signature check and the update merge stops.

hactool reads `-k <prod.keys>`; MSYS2 shells set `HOME`, which hides its default key location, so pass `-k` there.

## Build

From the repository root, in PowerShell. Every step that depends on the game version takes it as `<ver>`: `v143` for
1.4.3, `v121` for 1.2.1 or `v110` for 1.1.0. The tools default to `v121` when `--version` is left out. Saves load on any
of them.

1. Python environments (once). `.venv` runs the lifter and the build; `.venv-py314` runs the extraction scripts, which
   need the stdlib `compression.zstd` of Python 3.14:

   ```powershell
   uv venv --python 3.12 .venv
   uv pip install --python .venv/Scripts/python.exe -r tools/requirements.txt
   uv venv --python 3.14 .venv-py314
   uv pip install --python .venv-py314/Scripts/python.exe -r tools/requirements-py314.txt
   ```

2. Copy `config.example.toml` to `config.local.toml` and set the paths to your base game, the update and your console's
   keys file. `config.local.toml` is ignored by git. The tools read the keys file themselves.

2b. **The blueprint preview's model decoder** (once). The preview draws each part's real model, and decoding a
   `.bfres.mc` needs MeshCodec, whose only implementation ([dt-12345/MeshCodec](https://github.com/dt-12345/MeshCodec))
   is GPL-2.0. None of it is in this repository, so it is built into `build\<ver>\libmeshcodec.a` beside `totk.exe`:

   ```powershell
   .venv\Scripts\python tools\build_meshcodec.py --version v143
   ```

   That fetches MeshCodec at a pinned commit into `build\meshcodec\MeshCodec` (its zstd submodule included), compiles it
   with this repository's own C door (`tools\meshcodec_bridge.cpp`) and writes the library. Pass
   `--meshcodec <dir>` to use a checkout you already have. `tools\build_game.py` then puts the library on the link line
   and defines `TOTK_MESHCODEC` for every version.

   It is optional. Without the library the port still builds: `TOTK_MESHCODEC` stays undefined, `runtime/model_romfs.c`
   resolves no model, and the preview falls back to each part's collision body — the same fallback the reference viewer
   uses for actors it has no model for. Delete `build\<ver>\libmeshcodec.a` to go back to that.

   One build detail, because it is not obvious: MeshCodec calls zstd's **internal** block API, so it needs zstd's internal
   headers, but not its sources — the symbols it calls are exported by the `libzstd.a` this port already links, and
   compiling zstd here would only duplicate them and fail at link time.

   What a build that links the library becomes, and how to distribute one, is stated in "The model decoder and the GPL" in
   `THIRD_PARTY_NOTICES.md`.

3. Extract and verify. This writes `build\extracted\v0` (1.0.0) and `build\extracted\<ver>` for each update in
   `updates`, identified by its hash; a hash mismatch stops the run. With another `[work] dir` in `config.local.toml`,
   `extracted` goes there instead, and `build_game.py` reads the ExeFS and RomFS from there:

   ```powershell
   .venv-py314\Scripts\python tools\extract.py
   ```

   `--skip-base-romfs` leaves out the base game's 17 GB RomFS image (`extracted0
omfs`): no build step reads it, and
   the update merge verifies what it takes from the base game file. Only a build of 1.0.0 itself needs it.

4. Shader translator (no game files; again after a change to its sources, and `tools\make_release.py` stops on an older
   one). This publishes `build\xlate\totk_xlate.exe`:

   ```powershell
   .venv\Scripts\python tools\build_xlate.py
   ```

5. Lift the modules to C, write the RomFS overlay (the frame-rate fix), then compile and link
   `build\<ver>\totk.exe`:

   ```powershell
   .venv\Scripts\python recomp\gen.py --exefs build\extracted\<ver>\exefs --out generated\<ver> --patches recomp\patches-<ver>.txt
   .venv-py314\Scripts\python tools\make_romfs_patches.py --version <ver>
   .venv\Scripts\python tools\build_game.py --version <ver>
   ```

   Two bit-identical speedups are on by default: `gen.py` binds each PLT stub of a game module to
   the function its symbol resolves to, so a call through the PLT skips `rt_dispatch` while the GOT holds that
   function (`runtime/pltdirect.h`; at boot `rt_plt_check` logs a `plt-direct:` line per module), and `build_game.py`
   compiles the generated code with `RT_FPFORM`, cheaper exact forms of the FP result check and FPCR tests
   (`runtime/simd_fp.h`). `build_game.py` also compiles with `RT_FPNATIVE` by default, skipping the FP result check for
   IEEE add, sub, mul, nmul, div, abd, sqrt and madd (relying on host IEEE NaN bit patterns and round-to-nearest
   `FPCR.RMode`, while keeping `FMINMAX`, `MULX`, `RECPS` and `RSQRTS` exact). `gen.py --no-plt-direct`,
   `build_game.py --no-fpform` and `build_game.py --no-fpnative` turn them off for A/B builds.

   `--cpu v2` targets x86-64-v2 (SSE4.2, no AVX2/FMA) for older CPUs; the default `v3` needs AVX2. The v2 build links
   `runtime/fma.c`, a correctly rounded software fma the FP lowering needs, and runs slower. Inline assembly,
   target attributes and intrinsics are not bound by `-march`, so a v2 build runs `tools/check_isa.py` over the runtime
   objects before it links: any AVX, BMI or other instruction above x86-64-v2 outside a function listed there as
   dispatched by a runtime CPU check stops the build.

   `gen.py` sizes its emit pool from the CPU count and the free memory; `--jobs N` sets it, and so does the environment variable `TOTK_LIFT_JOBS=N`, which the installer's lift step honours too (it has no `--jobs`). When a worker runs out of memory, the pool restarts with half the workers (`emit: out of memory with N workers, retrying with M`), down to one; only an out-of-memory error with one worker fails the step. A later lift into the same `--out` lifts again only the chunks whose inputs changed (`<mod>/lift_cache.json`, see the top of `recomp/gen.py`); `--no-cache`, or `TOTK_LIFT_CACHE=0` (which the installer's lift step honours too), lifts every chunk.

   Lifting takes about 15 s, a clean compile about 200 s on 24 threads; later builds recompile only what changed.
   A compiler cache in front of clang shortens it further: with `SCCACHE` set to an sccache executable, `build_game.py`
   writes it into the ninja file ahead of `cc`, and every lift rewrites the generated chunks with the same contents, so
   a second build of the same version hits all of their objects:

   ```powershell
   $env:SCCACHE = "path\to\sccache.exe"
   .venv\Scripts\python tools\build_game.py --version <ver>
   ```

   A build into another `--out` (a task build, or a private lift of a patch change with `--gen generated\<ver>-<tag>`)
   hardlinks the objects of the main build `build\<ver>` and compiles only `runtime/` and the generated files whose
   compile differs. An object is reused when the main `build.ninja` has the same compiler, flags and rule, the main
   build is up to date, and every file its compile read according to the main Ninja deps log (the `.c`, the `runtime/`
   and generated headers, the system headers) has the same bytes in this build's trees and has not changed since the
   object was written, and neither has the compiler. A lift that changes one patch site then compiles one or two chunks
   instead of all of them. The build prints `reused N of M generated objects`; `--verbose` lists the others with the
   reason, and `--full-build` compiles everything.
   `--patches` builds in the frame-rate, resolution and other patch sets, switchable at run time. The link copies
   `SDL3.dll`, `libiconv-2.dll` and `libopus-0.dll` next to the exe.
   For Xbox and PlayStation button prompts, run `make_romfs_patches.py` twice more for each, with `--prompts xbox`,
   `--prompts xbox-label`, `--prompts playstation` and `--prompts playstation-xbox`: they write
   `build\<ver>\romfs-patches-xbox`, `-xbox-label`, `-playstation` and `-playstation-xbox`
   ([controls.md](controls.md), "Xbox and PlayStation button prompts"), which `build_game.py` copies next to `totk.exe`
   like `romfs-patches`. `--prompts pc` writes `romfs-patches-pc`, the keyboard and mouse prompts
   ([controls.md](controls.md), "PC button prompts").
   `--aspect <w>x<h>` writes the UI laid out for a game resolution of another shape; with `--hud 16:9` or `--hud 21:9`
   (a screen wider than that) the HUD stays within the middle 16:9 or 21:9 instead of the screen's corners. The default
   `--out` then is `build\<ver>\romfs-patches-<w>x<h>-hud16x9` (`-hud21x9`), which the game loads for `hud_width = 16:9`
   (`21:9`) in `totk.ini` ([totk.ini.example](../totk.ini.example)).
   Setup's Shapes step builds only the currently selected cap for the canonical shapes needed by connected displays
   and `output_res`, together with the selected prompts. `full` generates no capped folders. After changing the HUD
   width, use the Screen tab's layout preparation action or rerun setup before restarting the game. Lookup prefers
   the selected cap at the exact or canonical size before falling back to a full-width layout.

   A build from source has no layouts for other shapes than 16:9. At an `output_res` such as 5120x1440 the game then
   draws the largest 16:9 size inside it (2560x1440) and the present adds bars, instead of a wide camera over a
   stretched HUD (`runtime/resolution.c`, `shape_fallback`). For the full shape make `romfs-patches-<w>x<h>` once per
   size: `make_romfs_patches.py --version <ver> --aspect <w>x<h> --out build\<ver>\romfs-patches-<w>x<h>` (the sizes
   the installer maps to are in `installer/screens.py`); `build_game.py` copies every `romfs-patches*`
   folder next to `totk.exe`.

6. Prepare the shaders (once per build folder and translator). It needs `refs\MacNativeGames` (`tools\fetch_refs.sh`)
   for the shared shader list:

   ```powershell
   .venv-py314\Scripts\python tools\prepare_shaders.py build\<ver> --version <ver>
   ```

   Without this step the first launch compiles shaders and pipelines during play and stutters until the caches fill.
   The AMD driver keeps its pipeline cache per exe path and holds a limited amount: preparing another build folder can
   evict this one's. `totk.exe --warm-shaders` rebuilds it from the shader cache.
   When the driver's shader compiler crashes on a variant (NVIDIA 615.78.08 on an RTX 5080 does, issue #30),
   `prepare_shaders.py` runs the driver step again with `--warm-shaders`, up to three times, without the variants the
   driver was building at the crash. `shader-prepare-skip.txt` next to the exe lists them with the GPU and driver
   version; they build at their first draw instead, another driver version builds them again, and so does deleting the
   file.

7. Run. The game keeps running when its window loses the focus (`assume_focus = 1` in `totk.ini`, the default; the
   Game tab switches it). With 0 it pauses, as it does on the Switch when Home is pressed.

   ```powershell
   build\<ver>\totk.exe
   ```

Settings live in `totk.ini` next to `totk.exe` ([totk.ini.example](../totk.ini.example) lists them). Saves go to
`build\profile` for `v121` and `build\profile-<ver>` for other versions (`build_game.py --profile` changes it).

### Portable folder

`.venv\Scripts\python tools\package_build.py --version <ver>` writes `build\<ver>-portable`, which runs on another of
your machines without MSYS2, Python or .NET. `romfs.bin` stays out unless you pass `--with-romfs`; otherwise put it in
`romfs\` next to the exe or point `TOTK_ROMFS` at its folder. Run `totk.exe --prepare-shaders` once in the copied
folder. The folder holds code and data derived from your game: for your own machines only.

### Profile-guided build

`build_game.py --pgo <file>.profdata` compiles the generated code and the runtime at -O2 with an execution
profile, 6-12% shorter frames. Which build uses which profile, when to retrain, where and how to train and how to
measure a new profile: [pgo.md](pgo.md).

## Linux (in progress)

The runtime builds and runs on x86-64 Linux with a window, input and menu on SDL3 (`*_sdl.c`) in place of the Win32
files (`*_win.c`); `runtime/platform/linux.c` implements `platform.h`. Status: the selftest and the probes pass; 1.2.1
plays at 60 fps on RADV (RX 7800 XT) and NVIDIA (RTX 3060); 1.4.3 builds, probes and plays on RADV (RX 6600, and the
Vega 7 of a Ryzen 5 4600G at about 34 fps). Long play sessions and the Steam Deck itself are not verified yet.

Requirements:

- Linux 6.7 or later: the write watch uses userfaultfd write protection with `PAGEMAP_SCAN`. SteamOS 3.8 qualifies.
- A Vulkan 1.3 driver (RADV, NVIDIA). Linux uses shadow storage by default, so `VK_EXT_external_memory_host` is not needed.
- Packages on Arch:

  ```sh
  pacman -S --needed clang lld ninja make sdl3 opus libvpx zstd vulkan-headers vulkan-icd-loader \
      vulkan-validation-layers shaderc spirv-tools dotnet-sdk uv git
  ```

  Vulkan Memory Allocator is a single header (AUR `vulkan-memory-allocator`). Without it, `build_game.py` fetches the
  version the Windows release pins (3.4.0) into `toolchain/vma/` on first use and checks its hash.

The steps are the Windows ones with POSIX paths: `.venv/bin/python` in place of `.venv\Scripts\python`, and `totk` in
place of `totk.exe`. `build_game.py` takes clang, lld and Ninja from PATH (or the ones in `<dir>/bin` with
`--toolchain <dir>`) and links against the system libraries, with `libstdc++` static and an `$ORIGIN` rpath;
`build_hactool.py` builds `hactool` with make. `tools/prepare_shaders.py` reads the shader list from
`refs/MacNativeGames` at `origin/HEAD`, which must be the pinned commit with its history (the list format changed later).

The probes open a window, so from an SSH session they need the desktop session's display, or they stop at `gpu 0
skipped: no graphics+compute+present queue family`: on Wayland `XDG_RUNTIME_DIR=/run/user/$(id -u)
WAYLAND_DISPLAY=wayland-1 SDL_VIDEODRIVER=wayland` (the socket name is in `$XDG_RUNTIME_DIR`), on X11 `DISPLAY=:0`.

Memory: on Windows the GPU imports guest memory and `GetWriteWatch` tracks the CPU's writes to it. On Linux,
re-protecting imported memory invalidates the driver's userptr buffer on every submit (about 1.3 ms per 16 MiB on
amdgpu), and importing pins the pages, which drops their write protection. Each CPU-visible pool therefore gets a
host-visible copy (shadow storage, `runtime/vk_memory.c`): the pages the CPU wrote go in before each submit, and the GPU's
writes come back at its fence. In play that costs about 0.2 ms a frame and doubles the memory of those pools (about
1.1 GB). `shadow = 1` in `totk.ini` (or `TOTK_SHADOW=1`) turns it on under Windows too. The Steam Deck's RADV has `VK_EXT_external_memory_host` as
well: the shadow copies are chosen for the measured cost above, not for a missing extension.

The Deck's GPU (Van Gogh) has no native ASTC, so its textures go through the compute decoder (`runtime/vk_astc.c`,
`TOTK_ASTC`) as on desktop AMD GPUs without it; frame times measured there include it.

## Checks

Before a commit:

- `python tools/check_content.py --staged`: nothing game-derived is staged. CI runs the same check;
  `git config core.hooksPath .githooks` runs it before each local commit.
- `build\<ver>\totk.exe --selftest`: layout, dispatch table and host-function registry, without game files.

A change to the button prompts (`tools/make_romfs_patches.py --prompts`, `tools/button_icons.py`) passes
`.venv-py314\Scripts\python tests\romfs_prompts_test.py`, which runs the tool on a RomFS it makes itself (no game
files); a change to the settings passes `totk.exe --probe-cfg` and `python tests\settings_doc_check.py`, which fails
when a setting is described neither in `totk.ini.example` nor in [settings.md](settings.md).
HUD pane/animation and generator naming regressions run with Python 3.14+: `tests/hud_layout_test.py`.
Set `HUD_TEST_ROMFS` to a verified extracted RomFS directory to include a real-archive comparison against the
pre-port layout generator; all game-derived temporary data stays under `build/`.
`python tests/romfs_shapes_check.py --cc <clang>` compiles the production folder-selection and preparation helpers
to check canonical aliases, capped/full fallback, prompt arguments, the missing 16:9 prompts and generation
deduplication without game files. `tests/romfs_prompts_test.py` checks that two `--background` runs for one folder
publish it once and that a folder with a manifest is kept.
A change to the loading window (`runtime/loadwin.c`, `runtime/loadwin_win.c`) passes
`python tests\loadwin_pace.py`, which runs its estimate and its hearts through every pair of emulated starts (warm, cold
file cache, pipelines compiled anew, a slow guest start, a slow machine) and fails when the hearts go back, stand still
or fill before the game window (Windows only).
A change to the mods' ExeFS patches
(`tools/exefs_patches.py`, `runtime/mods.c`, the `folded.txt` of `recomp/gen.py`) passes
`.venv\Scripts\python tests\exefs_patches_test.py`, which makes its own modules and runs `gen.py` on one with a jump
table (no game files), and `totk.exe --probe-mods`. A change to the cheat VM or the cheat opcode tables
(`runtime/cheats.c`, `tools/cheats.py`) passes `.venv\Scripts\python tests\cheats_vm_check.py`, which runs both on
cheats of its own with clang from PATH (`--cc` names another). A change to what a generated chunk depends on, or to
the lift cache of `recomp/gen.py` (`<mod>/lift_cache.json`), passes `.venv\Scripts\python tests\lift_cache_test.py`,
which lifts a module it makes itself with and without the cache and compares the output (no game files); a new input
of the chunk text goes into `chunk_key` with a case there. On game files, a lift with the cache into a used output
folder and a `--no-cache` lift into an empty one give the same files apart from `manifest.json` and
`lift_cache.json`.

A change to the blueprint picker passes `python tests\picker_layout_test.py`, which compiles the real
`runtime/blueprint_picker.c` with a stubbed platform and UI surface and checks the panel geometry at several window
sizes, that no two rectangles overlap, that the list clears the scrollbar, and that the wheel and a thumb drag move the
list and the thumb together (no game files and no build of the game).

A change to the Autobuild history rotation passes `python tests\blueprint_rotation_test.py`, which compiles the real
`runtime/blueprint_import.c` against stubs and checks `bp_rotate_ages`: the new creation takes age 0 on the evicted
entry, favourites keep their age, every other entry moves down exactly one, the evicted card is the oldest free one, the
result stays a permutation of 0..29, an all-favourite history is refused, and forty successive imports keep the history
valid.

A change to the blueprint format passes `python tests\blueprint_cai_test.py`, which compiles the real
`runtime/blueprint_cai.c` and builds its blobs byte by byte: every rejection path (too short, wrong magic, wrong
version, a bad or disagreeing actor count, an empty name, a non-finite transform, a TOTKAuto file), the accepted shapes
(1 to 21 actors, and the 6712-byte community form), the positions and bounding box the picker previews from, and a text
for every result code.

A change to the BYML reader passes `python tests\byml_test.py`, which builds v2..v7 documents byte by byte (every value
type, a root array, name-keyed and hash-keyed tables, and damaged documents), compiles the real `runtime/byml.c` with a
walker main, compares the walker's dump line for line with what Python built, then truncates a valid document at every
byte and only requires survival.

A change to the convex hull passes `python tests\hull_test.py`, which compiles the real `runtime/hull.c` and checks it
against a brute-force reference: a box, a cylinder ring, an 81-point polytope-like cloud, a random cloud with duplicates
and interior points, and an all-coplanar set. It asserts every input point is inside every face, every normal points
away from the centroid, every edge is shared by exactly two opposite triangles (watertight), and the volume matches the
analytic value.

The lifter (`recomp/`) and the CPU headers (`runtime/cpu.h`, `runtime/simd.h`) are checked against Unicorn. Every lifter
change passes these, all run with `.venv`:

| Test | Checks | Game files |
|---|---|---|
| `tests\diff\lift.py` | instructions sampled from the extracted modules; `--coverage` lists every word the lifter rejects or traps | yes |
| `tests\diff\simd.py` | the whole FP/SIMD encoding space | no |
| `tests\diff\atomic.py` | exclusive load/store sequences and ARMv8.1 atomics | no |
| `tests\diff\func.py` | whole functions as the generator emits them, loops, jump tables and calls included (calls go to a stub that checks the registers at the call) | yes |
| `tests\flags_check.py` | the function-local flag helpers of `runtime\cpu.h` against its packed ones | no |
| `tests\fpslim_check.py` | the scalar and vector FP ops of `runtime\simd_fp.h` against those of an earlier commit (`--base`, read from git), bit for bit under every FPCR.FZ/DN/RMode | no |
| `tests\fpform_check.py` | the `RT_FPFORM` forms of the FP helpers (on in every `build_game.py` build) against the plain ones (`--no-fpform`), bit for bit, under every FPCR.FZ/DN/RMode, at -O1 and -O2; the s2d form relies on the CPU reading a denormal as zero under MXCSR.DAZ, so run it once on each CPU family | no |
| `tests\excl_mt.py` | the exclusive monitor helpers under contention and a value change by another thread, on several threads; ABA (X->Y->X) is reported as the known limit of the compare-and-swap monitor, not checked | no |
| `tests\jumptables_check.py` | `recomp/jumptables.py` against a Unicorn oracle; must report 0 disagreements, on 1.4.3 too | yes |

A `--cpu v2` build passes the same differential tests with `--cflags=-march=x86-64-v2`; they compile `runtime/fma.c`
too, so they check the software fma the v2 build links rather than the C runtime's.

Runtime probes, each a mode of `totk.exe` (the list is at the top of `runtime/main.c`): `--probe-kernel`,
`--probe-vkexec`, `--probe-nvn-tex` and `--probe-shader` cover most runtime changes. `--probe-shader` and the draw
part of `--probe-vkexec` translate shaders of the census below: they look for `build/<ver>/shaders/jobs.json` of the
exe's own version first, then of the other one.

Shaders: `.venv-py314\Scripts\python tools\shader_census.py --version <ver> --translate` extracts every Maxwell shader
to `build\<ver>\shaders\` and runs it through the translator and `spirv-val`; failure groups go to `failures.txt`.
`tools\xlate_smoke.py` checks the translator alone, without game files.

## Reverse engineering (optional)

- Ghidra 12.1.2 with Adubbz's Ghidra-Switch-Loader in `toolchain\ghidra\` (JDK 21) opens the game modules (NSO).
- `tools\fetch_refs.sh` clones the upstream projects this port builds on into `refs\`, read-only.
