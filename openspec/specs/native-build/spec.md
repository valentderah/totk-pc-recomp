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
The build MUST stop when the RomFS folder has no `index.json`, unless `--no-romfs`, `--compile-only` or
`--make-runtime-lib` is given, in which case it writes `game-extraction`'s placeholder `romfs_config.h` (removing
`romfs-index.bin`) and warns on stderr that the executable will have no RomFS.

#### Scenario: No extracted RomFS
- **WHEN** `<work dir>/extracted/<version>/romfs/index.json` does not exist and no `--romfs` names another folder
- **THEN** the build exits with a message naming that `index.json` and the options `--romfs DIR` and `--no-romfs`

#### Scenario: Build without the RomFS on purpose
- **WHEN** the same build runs with `--no-romfs`
- **THEN** it prints a warning on stderr that the executable will have no RomFS and goes on building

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
folders, the game version number and the `VERSION` string.

#### Scenario: Default profile folder per version
- **WHEN** `v121` is built without `--profile`
- **THEN** the baked default profile folder is `build/profile` of the repository
- **AND** for `v143` it is `build/profile-v143`

#### Scenario: Version without known hashes
- **WHEN** `--version` names a version outside `v0`, `v110`, `v112`, `v121`, `v143`, `--expected` is not given and
  `--no-romfs` keeps the RomFS check from stopping the build first
- **THEN** the build exits with `no expected hashes known for <version>; pass --expected`

### Requirement: Prerequisite checks before compiling
The build MUST exit before compiling when clang or Ninja is missing, when `layout.json` is missing from the generated
C folder, when `--modules` names a module the layout lacks, or when the expected-hash file has no entry for a layout
module that is not a plugin.

#### Scenario: No compiler
- **WHEN** the clang the build would use does not exist (MSYS2 UCRT64 on Windows, PATH elsewhere, `--toolchain` bin)
- **THEN** the build exits with a message that names the missing tool and refers to `docs/building.md`

#### Scenario: Generator not run
- **WHEN** `generated/<version>/layout.json` does not exist
- **THEN** the build exits with a message saying to run the generator first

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
A `--cpu v2` build MUST disassemble the runtime objects changed since the last clean scan and stop before linking when
a function not listed in `DISPATCHED` holds an instruction above x86-64-v2, and it skips the check with a warning when
no `llvm-objdump` or `objdump` is found.

#### Scenario: AVX instruction in the runtime
- **GIVEN** a runtime object whose function uses a YMM register
- **WHEN** a `--cpu v2` build reaches the check
- **THEN** the build exits with a report naming the function and its mnemonics and does not link

#### Scenario: No disassembler
- **WHEN** neither `llvm-objdump` nor `objdump` can be found
- **THEN** the check prints that the v2 instruction check is skipped and the build goes on

### Requirement: check_isa command line
`tools/check_isa.py FILE...` MUST exit with a failure report when any given object, archive or executable has a
function outside `DISPATCHED` with an instruction above x86-64-v2, and with a message when no disassembler is found.

#### Scenario: Clean files
- **WHEN** it runs on objects built for x86-64-v2 without such instructions
- **THEN** it prints `check_isa: <n> files, no instructions above x86-64-v2` and exits 0

#### Scenario: Linked image
- **WHEN** it runs on a linked executable that contains an AVX2 function
- **THEN** it reports that function, as `tests/check_isa_test.py` checks for object and linked-image disassembly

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
MUST hardlink (or copy) the main build's generated objects whose compile is provably identical (same compiler, flags
and rule, no `CPATH`-like variable set, up-to-date main build, byte-identical inputs from the main Ninja deps log
unchanged since the object was written) and print `reused N of M generated objects`.

#### Scenario: Private build after a one-chunk change
- **GIVEN** an up-to-date `build/<version>` and a `--gen` folder that differs from `generated/<version>` in one chunk
- **WHEN** `tools/build_game.py --gen <folder> --out <other>` runs
- **THEN** the unchanged chunks' objects are hardlinked from `build/<version>` and only the changed chunk compiles
- **AND** `--verbose` lists each compiled object with the reason it was not reused

#### Scenario: Reuse switched off
- **WHEN** the private build runs with `--full-build` or `--toolchain`
- **THEN** it prints `compiling all generated C:` with that reason and reuses none of the main build's objects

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
`--make-runtime-lib` MUST archive every runtime source except the install-side ones (`romfs.c`, `patches.c`,
`ov_zstd.c`, `mouse_direct.c`, `ov_ability.c`, `plugin_init.c`, `freecam.c`) into `<out>/libtotkrt.a`, and stop when a
library source includes `patches.h` or `romfs_config.h`.

#### Scenario: Library build
- **GIVEN** `generated/<version>/layout.json` exists (the library build still reads the layout and writes `modules.c`)
- **WHEN** `tools/build_game.py --make-runtime-lib --out <dir>` runs
- **THEN** it compiles no generated C, writes `<dir>/libtotkrt.a` and links no executable

#### Scenario: Per-version header in a library source
- **WHEN** a runtime source outside the install-side list includes `"patches.h"`
- **THEN** the build exits naming that source and saying to add it to `INSTALL_SIDE`

### Requirement: Linking against a prebuilt runtime library
With `--runtime-lib PATH` the build MUST compile only the generated C, `modules.c` and the install-side sources and
link them with the whole library, and stop when the library or an install-side source is missing.

#### Scenario: Library missing
- **WHEN** `--runtime-lib` names a file that does not exist
- **THEN** the build exits with `<path> not found: build it with --make-runtime-lib`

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

#### Scenario: Long training session on Windows
- **WHEN** an instrumented `totk.exe` runs for several minutes and then exits through `plat_exit`
- **THEN** its `.profraw` holds the counts of each minute and of the time up to the exit, less those taken between a
  periodic write and its counter reset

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

#### Scenario: Run on this branch
- **WHEN** `python tools/check_platform.py` runs on this branch
- **THEN** it prints `FAIL` lines for `runtime/vk_ffx.c`, `runtime/vk_fg.cpp` and `runtime/vk_fsr3.cpp`
- **AND** it prints `total 0 in 0 files` for the empty allowlist and exits 1

### Requirement: Linux build
Off Windows the build MUST compile the `*_sdl.*` sources and `platform/linux.c` in place of the `*_win.*` ones,
`platform/win32.c` and `totk.rc`, and link `totk` with the clang and lld from PATH (or `--toolchain DIR/bin`) through
the Ninja from PATH (or `--ninja`) against the system libraries, with `libstdc++` static, `-no-pie` and an `$ORIGIN`
rpath.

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
