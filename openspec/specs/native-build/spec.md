# native-build Specification

## Purpose
Turning the generated C and the runtime sources into a native executable: `tools/build_game.py` (Ninja file, job
budget, CPU levels, object reuse and verification, split runtime library, profile-guided builds), `tools/check_isa.py`,
`tools/check_platform.py`, `tools/pgo.py` and `tools/build_xlate.py` (building the shader translator). What the lifter
emits is `recompiler`'s, extraction of the inputs is `game-extraction`'s, the translator's patches and the shader cache
are `shader-pipeline`'s, release packaging is `release`'s, the installer's build step is `installer`'s, and which game
versions exist is `game-versions`'s.

## Requirements

### Requirement: Default build target
`tools/build_game.py` MUST compile `generated/<version>` and the runtime into `build/<version>/totk.exe` (`totk` off
Windows) through a `build.ninja` it writes into that folder, where `<version>` defaults to `v121` and `--gen` and
`--out` replace the generated C folder and the build folder.

#### Scenario: Build without options
- **GIVEN** `<work dir>/extracted/v121/romfs/index.json` and `generated/v121/layout.json` exist
- **WHEN** `tools/build_game.py` runs on Windows without `--version`, `--gen` or `--out`
- **THEN** it reads `generated/v121`, writes `build/v121/build.ninja` and `build/v121/modules.c`
- **AND** a successful link produces `build/v121/totk.exe`

#### Scenario: Separate build folder
- **WHEN** it runs with `--version v143 --out build/v143-test`
- **THEN** the Ninja file, objects and executable go to `build/v143-test`

### Requirement: Incremental compiles through Ninja
The build MUST rewrite `build.ninja` and `modules.c` only when their text changes and let Ninja decide which objects
to recompile from their inputs, depfiles and flags.

#### Scenario: Unchanged second build
- **GIVEN** a completed build in a folder
- **WHEN** `tools/build_game.py` runs again with the same arguments and no source changed
- **THEN** `build.ninja` and `modules.c` keep their modification times and Ninja recompiles no object

### Requirement: Missing RomFS index stops the build
Without `--no-romfs`, `--compile-only` and `--make-runtime-lib`, the build MUST exit before writing any build file when the RomFS folder has no `index.json`.

#### Scenario: No extracted RomFS
- **WHEN** `<work dir>/extracted/<version>/romfs/index.json` does not exist, no `--romfs` names another folder and no `--pgo gen` stops a Windows build first
- **THEN** the build exits with a message naming that `index.json` and the options `--romfs DIR` and `--no-romfs`
- **AND** `build/<version>/build.ninja` is not written

### Requirement: Build without the RomFS index
With `--no-romfs`, `--compile-only` or `--make-runtime-lib` and no `index.json` in the RomFS folder, the build MUST write the placeholder RomFS index (its content is `game-extraction`'s), warn on stderr that the executable will have no RomFS, and go on.

#### Scenario: Build without the RomFS on purpose
- **WHEN** a build whose RomFS folder has no `index.json` runs with `--no-romfs`
- **THEN** stderr has `build_game: warning: no <romfs folder>/index.json; totk.exe will have no RomFS` (`totk` off Windows) and the build goes on

### Requirement: Work folder for the game inputs
The default ExeFS and RomFS folders MUST be `extracted/<version>/exefs` and `extracted/<version>/romfs` below the
`[work] dir` of `config.local.toml`, or below `build/` when that file or key is absent.

#### Scenario: Work folder configured
- **GIVEN** `config.local.toml` sets `[work] dir` to another folder
- **WHEN** `tools/build_game.py` runs without `--exefs` and `--romfs`
- **THEN** it reads `index.json` and builds the RomFS index from `extracted/<version>/romfs` in that folder

### Requirement: Defaults baked into the executable
The build MUST write into `modules.c` the module layout, the linked function tables, the expected ExeFS SHA-256 of
each module from `tools/data/expected-v<display version>.json` (or `--expected`), the default ExeFS, RomFS and profile
folders, and the game and port versions (their values are `game-versions`'s).

#### Scenario: Default profile folder per version
- **WHEN** `v121` is built without `--profile`
- **THEN** the baked default profile folder is `build/profile` of the repository
- **AND** for `v143` it is `build/profile-v143`

#### Scenario: Version without known hashes
- **WHEN** `--version` names a version outside `v0`, `v110`, `v112`, `v121`, `v143`, `--expected` is not given and
  `--no-romfs` keeps the RomFS check from stopping the build first
- **THEN** the build exits with `no expected hashes known for <version>; pass --expected`

### Requirement: Compiler and Ninja locations
The build MUST take clang from `--toolchain DIR/bin`, else MSYS2 UCRT64 on Windows or PATH elsewhere, and Ninja from `--ninja`, else MSYS2 UCRT64 on Windows or PATH elsewhere, else the `bin/ninja` of the release folder, and exit before compiling when the chosen clang or Ninja is no file.

#### Scenario: No compiler
- **WHEN** the clang the build would use does not exist and the RomFS and expected-hash checks passed
- **THEN** the build exits with `<path> not found: install ...` naming the missing tool and `(docs/building.md)`

#### Scenario: Release folder Ninja
- **WHEN** a Linux build without `--ninja` finds no `ninja` on PATH and the checkout has `bin/ninja`
- **THEN** the build runs `bin/ninja`

### Requirement: Generated C must match the build request
The build MUST exit before compiling when `layout.json` is missing from the generated C folder, when `--modules` names a module the layout lacks, or when the expected-hash file has no entry for a layout module that is not a plugin.

#### Scenario: Generator not run
- **WHEN** `generated/<version>/layout.json` does not exist and the clang and Ninja checks passed
- **THEN** the build exits with `<path>/layout.json not found: run the generator first`

### Requirement: Compile jobs sized by memory
Without `--jobs`, the number of parallel generated-C compiles MUST be the CPU count capped by a memory budget divided by
768 MiB per job, and at least one, where the budget is the smallest of 50 GiB, 80% of the RAM and, on Windows, 80% of
the memory free at start (capped by a job-object memory limit).

#### Scenario: Small machine with little free memory
- **GIVEN** a Windows machine with 8 GiB of RAM, 3 GiB free and 16 CPUs
- **WHEN** the build runs without `--jobs`
- **THEN** the budget is 80% of 3 GiB and 3 compiles run at once

#### Scenario: Explicit job count
- **WHEN** the build runs with `--jobs 8`
- **THEN** Ninja runs with `-j 8` and the budget line is not printed

### Requirement: Target CPU level
The build MUST compile the generated C and the runtime with `-march=x86-64-v3` by default and with `-march=x86-64-v2`
for `--cpu v2`, passing `RT_CPU_LEVEL` so that the self-test checks the same level.

#### Scenario: Older CPU build
- **WHEN** the build runs with `--cpu v2`
- **THEN** every C and C++ compile uses `-march=x86-64-v2` and the runtime is compiled with `-DRT_CPU_LEVEL=2`

### Requirement: Instruction-set check of v2 builds
A `--cpu v2` build that finds `llvm-objdump` or `objdump` MUST disassemble the runtime objects changed since the last
clean scan and stop before linking when a function not listed in `DISPATCHED` holds an instruction above x86-64-v2.

#### Scenario: AVX instruction in the runtime
- **GIVEN** a runtime object whose function uses a YMM register
- **WHEN** a `--cpu v2` build reaches the check
- **THEN** the build exits with a report naming the function and its mnemonics and does not link

#### Scenario: No disassembler
- **WHEN** neither `llvm-objdump` nor `objdump` can be found
- **THEN** the check prints that the v2 instruction check is skipped and the build goes on

### Requirement: check_isa command line
`tools/check_isa.py FILE...` MUST exit with status 1 and a report when any given object, archive or executable has a
function outside `DISPATCHED` with an instruction above x86-64-v2.

#### Scenario: Clean files
- **WHEN** it runs on objects built for x86-64-v2 without such instructions
- **THEN** it prints `check_isa: <n> files, no instructions above x86-64-v2` and exits 0

#### Scenario: Linked image
- **WHEN** it runs on a linked executable that contains an AVX2 function
- **THEN** it exits with status 1 and a report line `  <function> in <file>: <mnemonic> x<count>...` for that function

#### Scenario: No disassembler
- **WHEN** neither `--objdump` nor PATH gives `llvm-objdump` or `objdump`
- **THEN** it exits with status 1 and `check_isa: no llvm-objdump or objdump found`

### Requirement: Object hash verification before linking
After compiling, the build MUST hash every object it owns against `obj/objects.sha256` (size, mtime, SHA-256),
delete and recompile each object whose hash differs while size and mtime match, record the objects just rebuilt, and
print an `objects verified:` line with the recompile count.

#### Scenario: Flipped bit in an old object
- **GIVEN** an object whose bytes changed after the manifest recorded it, with size and mtime unchanged
- **WHEN** the build runs
- **THEN** it prints that the object does not match its hash, deletes it, recompiles it through Ninja and links

### Requirement: Reuse of the main build's objects
A build whose `--out` differs from `build/<version>`, without `--full-build`, `--toolchain` or `--make-runtime-lib`,
MUST hardlink (copy where linking fails) the main build's generated objects it can reuse and print a line
`build_game: reused <N> of <M> generated objects of ...`.

#### Scenario: Private build after a one-chunk change
- **GIVEN** an up-to-date `build/<version>` and a `--gen` folder that differs from `generated/<version>` in one chunk
- **WHEN** `tools/build_game.py --gen <folder> --out <other>` runs
- **THEN** the unchanged chunks' objects are hardlinked from `build/<version>` and only the changed chunk compiles
- **AND** `--verbose` lists each compiled object with the reason it was not reused

#### Scenario: Reuse switched off
- **WHEN** the private build runs with `--full-build` or `--toolchain`
- **THEN** it prints `build_game: compiling all generated C: <reason>` and reuses none of the main build's objects

### Requirement: Reuse needs a provably identical compile
The build MUST compile a generated object instead of reusing the main build's unless the main `build.ninja` has the same compiler, flags and rule, no `CPATH`-like variable is set, the main build is up to date, and every input its Ninja deps log lists is byte-identical and unchanged since the object was written.

#### Scenario: Include path variable set
- **WHEN** a private build runs with `CPATH` set
- **THEN** it prints `build_game: compiling all generated C: CPATH is set`

#### Scenario: Stale main build
- **WHEN** a dry run of the main `build.ninja` finds work for the candidate objects
- **THEN** it prints `build_game: compiling all generated C: main generated objects are stale (... needs a build)`

### Requirement: Bad shared object stops a private build
A private build MUST stop when a hardlinked object of the main build no longer matches the main build's
`obj/objects.sha256`, asking for a run of the main build before rebuilding.

#### Scenario: Shared object damaged
- **GIVEN** a private build that reused an object whose bytes no longer match the main manifest
- **WHEN** the private build verifies its objects
- **THEN** it names the object on stderr and exits telling to run `tools/build_game.py` for the main build first

### Requirement: Failed link keeps the old executable
When the link step of an executable fails, the build MUST exit with Ninja's exit code after printing on stderr that
the executable in the build folder is the old one.

#### Scenario: Executable locked by a running game
- **GIVEN** `build/<version>/totk.exe` is running
- **WHEN** a build of that folder reaches the link
- **THEN** the build prints `build_game: link failed, ... is the old one` with the likely lock causes and exits non-zero

### Requirement: Runtime DLLs beside the executable
On Windows a successful link MUST copy `SDL3.dll`, `libiconv-2.dll` and `libopus-0.dll` from MSYS2 UCRT64 next to the
executable, or every DLL of the deps folder's `bin/` when building with `--toolchain`.

#### Scenario: MSYS2 build
- **WHEN** a Windows build without `--toolchain` links
- **THEN** the three DLLs are copied from `C:\msys64\ucrt64\bin` into the build folder

### Requirement: RomFS overlays follow the build
The build MUST copy each `romfs-patches*` folder of `build/<version>` that has a `manifest.tsv` into the build folder
when the build folder is another one and its copy's manifest differs, leaving out `.part-` folders.

#### Scenario: Task build folder
- **GIVEN** `build/v143/romfs-patches` and `build/v143/romfs-patches-xbox` with manifests
- **WHEN** a build with `--out build/v143-task` runs
- **THEN** both folders are copied into `build/v143-task` and a line `romfs patches: copied <name> from <src>` is printed

### Requirement: Stale SPIR-V headers stop the build
The build MUST exit before compiling when a shader source in `shaders/` of the runtime folder has no generated SPIR-V
header or one that records another source hash, telling to run `tools/build_shaders.py`.

#### Scenario: Shader edited without regenerating its header
- **WHEN** a runtime shader source changed and its header was not rebuilt
- **THEN** the build exits with a message naming the first such source and `python tools/build_shaders.py`

### Requirement: Split runtime library build
`--make-runtime-lib` MUST archive every runtime source of this OS except the install-side ones (`romfs.c`, `patches.c`,
`ov_zstd.c`, `mouse_direct.c`, `ov_ability.c`, `plugin_init.c`, `freecam.c`) into `<out>/libtotkrt.a`.

#### Scenario: Library build
- **GIVEN** `generated/<version>/layout.json` exists (the library build still reads the layout and writes `modules.c`)
- **WHEN** `tools/build_game.py --make-runtime-lib --out <dir>` runs
- **THEN** it compiles no generated C, writes `<dir>/libtotkrt.a` and links no executable

### Requirement: Per-version headers stay out of the runtime library
A `--make-runtime-lib` build MUST exit when a library source (a `.c` or `.cpp` outside the install-side list) contains `"patches.h"` or `"romfs_config.h"`.

#### Scenario: Per-version header in a library source
- **WHEN** a runtime source outside the install-side list includes `"patches.h"` and `--make-runtime-lib` is given
- **THEN** the build exits with `build_game: library sources with a per-version header (...): <source>; add them to INSTALL_SIDE`

### Requirement: Linking against a prebuilt runtime library
With `--runtime-lib PATH` the build MUST compile only the generated C, `modules.c` and the install-side sources and
link them with the whole library, and stop when the library or an install-side source is missing.

#### Scenario: Library missing
- **WHEN** `--runtime-lib` names a file that does not exist
- **THEN** the build exits with `<path> not found: build it with --make-runtime-lib`

#### Scenario: Install-side source missing
- **WHEN** `--runtime-lib` names an existing library and the runtime folder has no `freecam.c`
- **THEN** the build exits with `build_game: freecam.c missing from ...`

#### Scenario: New library over old objects
- **GIVEN** a release extracted over an older install whose files carry older dates
- **WHEN** the build runs with `--runtime-lib`
- **THEN** a changed hash in `obj/runtime/inputs.sha256` (library, install-side sources, runtime headers) rebuilds the install-side objects and the link

### Requirement: Profile-guided builds
The build MUST compile the generated C at -O2 under `--pgo`, instrumented to write `<out>/pgo/*.profraw` for
`--pgo gen`, and with the named profile as an input of every compile for `--pgo FILE`.

#### Scenario: Instrumented build with MSYS2 clang
- **WHEN** `--pgo gen` is given on Windows without `--toolchain`
- **THEN** the build exits saying MSYS2 UCRT64 clang ships no profile runtime and to pass `--toolchain`

#### Scenario: Missing profile
- **WHEN** `--pgo` names a file that does not exist
- **THEN** the build exits with `--pgo <file>: no such profile`

### Requirement: Instrumented executable flushes its counts
An executable built with `--pgo gen` MUST write its profile counters when the process exits through `plat_exit`, and
on Windows also add them to the `.profraw` file every minute.

#### Scenario: Killed after a minute on Windows
- **WHEN** an instrumented `totk.exe` runs for more than 60 s and is then killed without `plat_exit`
- **THEN** `<out>/pgo` holds a `.profraw` with the counts written by the first periodic flush

#### Scenario: Linux
- **WHEN** an instrumented `totk` on Linux exits through `plat_exit`
- **THEN** the counters are written once at that exit, with no periodic flush

### Requirement: Merging a profile
`tools/pgo.py merge <build> --version <v>` MUST merge `<build>/pgo/*.profraw` with `llvm-profdata` into
`build/pgo/pgo-<v>.profdata` (or `--out`) and write beside it a `.json` record with the version, the git tree of
`recomp/`, the merge date, the raw file count and the digests of the runtime headers the generated objects include.

#### Scenario: Merge after training
- **GIVEN** an instrumented build folder with `.profraw` files and a clean `recomp/`
- **WHEN** `tools/pgo.py merge build/v143-pgogen --version v143` runs
- **THEN** `build/pgo/pgo-v143.profdata` and `build/pgo/pgo-v143.json` are written

#### Scenario: Merge refused
- **WHEN** the build folder has no `.profraw`, or `recomp/` has uncommitted changes
- **THEN** the merge exits with a message and writes no profile

### Requirement: Shader translator build
`tools/build_xlate.py` MUST copy `tools/vendor/ryujinx` into the build folder, apply the 16 patches of
`tools/xlate/patches`, publish `totk_xlate` with NativeAOT through `dotnet publish`, and write `totk_xlate.id`, a SHA-256
over the script, `Program.cs`, the csproj, the patches and the vendor tree.

#### Scenario: Missing .NET or vswhere
- **WHEN** `dotnet` is not on PATH, or on Windows `vswhere.exe` is found neither in the Visual Studio Installer folder nor on PATH
- **THEN** the script exits naming the missing tool before copying anything

#### Scenario: Patch count or vendor drift
- **WHEN** the patch folder does not hold exactly 16 patches, a patch does not apply, or `refs/MacNativeGames` is present and the vendor tree differs from its pinned commit
- **THEN** the script exits naming the cause

#### Scenario: Identity only
- **WHEN** it runs with `--id-only`
- **THEN** it writes `totk_xlate.id` for the executable already in the build folder without building

### Requirement: Platform split check
`tools/check_platform.py` MUST scan `runtime/*.c`, `*.h`, `*.cpp`, `runtime/ui/*.cpp` and `runtime/ui/*.h`, except
files whose stem ends in `_win`, for Win32 includes (comments included) and Win32 API names outside comments and
strings, print a `FAIL` line per file with uses that is not in `ALLOWED`, and exit 1 when there is one.

#### Scenario: A Win32 call in a shared file
- **WHEN** a shared runtime file not in `ALLOWED` calls `CreateFileW` outside comments and strings
- **THEN** it prints `FAIL runtime/<file>: <n> Win32 uses outside runtime/platform/ (...)` and exits 1

#### Scenario: A Win32 back end
- **WHEN** the only Win32 uses are in files whose stem ends in `_win` and in comments or strings of other files
- **THEN** it prints no `FAIL` line and exits 0

### Requirement: Linux sources
Off Windows the build MUST compile the `*_sdl.*` sources and `platform/linux.c` in place of the `*_win.*` ones,
`platform/win32.c` and `totk.rc`.

#### Scenario: Linux source list
- **WHEN** a Linux build writes its Ninja file
- **THEN** it has compile edges for `platform/linux.c` and the `*_sdl.*` sources and none for `platform/win32.c`, `totk.rc` or a `*_win.*` source

### Requirement: Linux link
Off Windows the build MUST link `totk` with lld against the system Vulkan, SDL3, Opus, libvpx and zstd, with `libstdc++` static, `-no-pie` and an `$ORIGIN` rpath.

#### Scenario: Release-style Linux build
- **WHEN** a Linux build runs with `--deps DIR` and `--sysroot DIR`
- **THEN** Opus, libvpx and zstd link statically and every compile and the link use that sysroot

### Requirement: Vulkan Memory Allocator header
When a build without a deps folder finds no system `vk_mem_alloc.h`, it MUST fetch VMA 3.4.0's header once into
`toolchain/vma` and stop when the download fails or its SHA-256 differs from the pinned one.

#### Scenario: Header absent
- **GIVEN** no `vk_mem_alloc.h` in the system include folder and none in `toolchain/vma`
- **WHEN** a build without a deps folder (`--deps`, or `--toolchain` on Windows) writes its Ninja file
- **THEN** it downloads the header, checks its hash and writes it to `toolchain/vma/vk_mem_alloc.h`

## Open Questions
- `tools/check_platform.py` exits 1 on this branch: `runtime/vk_ffx.c`, `runtime/vk_fg.cpp` and `runtime/vk_fsr3.cpp`
  use Win32 names inside `#ifdef _WIN32` blocks, which the scanner (`scan`, `strip`) does not understand, while
  `ALLOWED` is empty with the comment "every shared file is portable". Neither CI nor `tests/run_all.py` runs it. Should
  those files be in `ALLOWED`, or should the scanner skip guarded blocks? `docs/architecture.md` says the split is not
  finished and the tool lists the uses left.
- `tools/check_platform.py` prints `runtime/<file name>` for files under `runtime/ui/` too, and it does not scan
  `runtime/platform/` or `runtime/third_party/`; is that the intended coverage?
- `tools/pgo.py` `llvm_profdata` without `--toolchain` takes the last match of a lexical sort under `toolchain/`, which
  need not be the llvm-mingw the instrumented build used, while its docstring says the raw format is tied to the
  compiler version. Should the merge take the toolchain from the build folder?
- `docs/pgo.md` says to copy `libiconv-2.dll` by hand when an instrumented build stops with `0xc000007b`, while
  `tools/build_game.py` with `--toolchain` copies every DLL of the deps folder's `bin/`; does the default
  `toolchain/deps-mingw` carry it, making the doc step obsolete?
- `tools/build_xlate.py` says it needs the .NET 10 SDK but checks only that `dotnet` is on PATH; is a version check
  wanted?
