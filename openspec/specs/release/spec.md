# release Specification

## Purpose
The release packages: the Windows setup folder and zip of `tools/make_release.py`, the Linux folder and AppImage of
`tools/make_release_linux.py`, the private portable folder of `tools/package_build.py`, and the `VERSION` file they
read. What the setup does with the folder (steps, build kit, events) is `installer`'s; what `tools/check_content.py`
refuses is `content-boundary`'s; `build_game.py`, its runtime library and execution profiles are `native-build`'s; the
translator build is `shader-pipeline`'s; `TOTK_ROMFS` is `settings`'.

## Requirements

### Requirement: Release folder is rebuilt from scratch
On a run without `--prove`, `make_release.py` (once its translator check passes) and `make_release_linux.py` SHALL
delete the folder named by the required `--out` and assemble it anew.

#### Scenario: Earlier release in the folder
- **GIVEN** `build/release/TotK-Setup` holds the folder of an earlier run and the translator is current
- **WHEN** `tools/make_release.py --out build/release/TotK-Setup` runs
- **THEN** the old folder is removed before the first part is copied in

#### Scenario: Prove leaves the folder alone
- **WHEN** either script runs with `--prove`
- **THEN** it builds and probes from the existing folder without removing it

### Requirement: Windows release stops on a stale translator
`make_release.py` SHALL exit before it touches the release folder when `build/xlate/totk_xlate.id` is missing or
differs from the identity of the translator's current sources.

#### Scenario: Translator sources changed
- **GIVEN** the translator sources changed after the last `tools/build_xlate.py`
- **WHEN** `tools/make_release.py --out ...` runs
- **THEN** it exits with `build/xlate has translator <id>, the sources are <id>: run tools/build_xlate.py`, each id cut to 16 characters
- **AND** the release folder is not removed

#### Scenario: No translator identity
- **GIVEN** `build/xlate/totk_xlate.id` does not exist
- **WHEN** `tools/make_release.py --out ...` runs
- **THEN** the message names the translator as `none`

### Requirement: Pinned downloads are checked by SHA-256
Both release scripts SHALL take each download named in their `PINS` from its pinned URL into `toolchain/release-dl/`
and stop the build when a finished download's SHA-256 differs from its pin.

#### Scenario: Cached file with another hash
- **GIVEN** `toolchain/release-dl/` holds a file of a pin with another SHA-256
- **WHEN** the release needs that pin
- **THEN** the file is deleted and downloaded again

#### Scenario: Download does not match
- **WHEN** a finished download's SHA-256 differs from the pin
- **THEN** the file is deleted and the script exits with `<path>: sha256 <got>, pinned <want>; deleted, run again to download it anew`

### Requirement: Cut downloads resume
A pinned download SHALL go into `<file>.part` and, when an earlier run left that file, continue from its size by a
range request.

#### Scenario: Server answers the range
- **GIVEN** an earlier run left `<file>.part`
- **WHEN** the pin is fetched again and the server answers with status 206
- **THEN** the download appends to the `.part` file and renames it to `<file>` when complete

#### Scenario: Server ignores the range
- **WHEN** the server answers a range request with another status than 206
- **THEN** the `.part` file is written from the start

### Requirement: Release needs one lifted game version
Building the runtime libraries and `--prove` MUST find `generated/v121/layout.json`, else `generated/v143/layout.json`,
and use that version.

#### Scenario: Nothing lifted
- **GIVEN** neither `generated/v121` nor `generated/v143` has `layout.json`
- **WHEN** a release is built
- **THEN** it exits with `neither generated/v121 nor generated/v143 exists: extract a game version and lift it first (tools/extract.py, recomp/gen.py; docs/building.md)`

#### Scenario: Only 1.4.3 lifted
- **GIVEN** only `generated/v143` has `layout.json`
- **WHEN** a release is built
- **THEN** the runtime libraries build against `generated/v143`

### Requirement: Windows bundled Python passes an import check
`make_release.py` SHALL put the python.org embeddable Python 3.14.9 into `python/` with the packages of
`tools/requirements-installer.txt` and the Tcl/Tk files of the pinned installer, and exit when that Python cannot
import them.

#### Scenario: Bundled Python built
- **WHEN** the `python/` step finishes
- **THEN** `python/python.exe -I` imports tkinter, numpy, lz4.block, cryptography, cffi, pycparser and fontTools.ttLib with PATH holding only `python/` and the Windows system folders
- **AND** the python.org installer is not run: its Tcl/Tk component is unpacked with `msiexec /a`

#### Scenario: Import fails
- **WHEN** one of those imports fails
- **THEN** the script exits with `bundled python check failed:` and the error output

### Requirement: Windows bin folder
`make_release.py` SHALL fill `bin/` with `totk_xlate.exe` and `totk_xlate.id` from `build/xlate`, `hactool.exe` from
`toolchain/hactool`, the upstream SDL release's `SDL3.dll` checked against its own pinned SHA-256, `libopus-0.dll`
and `ninja.exe`.

#### Scenario: SDL3 from the upstream release
- **WHEN** `bin/` is assembled
- **THEN** `bin/SDL3.dll` comes from the pinned SDL release zip, not from MSYS2

#### Scenario: Another SDL3.dll in the zip
- **WHEN** the unpacked `SDL3.dll` has another SHA-256 than the pinned one
- **THEN** the script exits with `<path>: not the pinned SDL3.dll`

### Requirement: Runtime libraries for two CPU levels
Both release scripts SHALL build the runtime library twice with the folder's own compiler, as `runtime/libtotkrt.a`
for x86-64-v3 and `runtime/libtotkrt-v2.a` for x86-64-v2, and copy the runtime headers and the install-side sources of
`build_game.py` into `runtime/`.

#### Scenario: Release runtime folder
- **WHEN** a release folder is finished
- **THEN** `runtime/` holds `libtotkrt.a`, `libtotkrt-v2.a`, the `.h` and `.inc` files of `runtime/`, and the sources in `build_game.INSTALL_SIDE`

### Requirement: Windows release ships the execution profiles
`make_release.py` SHALL copy each `build/pgo/pgo-<version>.profdata`, with its `.json` record when there is one, into
`data/` and build both runtime libraries with the profile whose version tag sorts last.

#### Scenario: Profiles for 1.2.1 and 1.4.3
- **GIVEN** `build/pgo` holds `pgo-v121.profdata` and `pgo-v143.profdata` with their records
- **WHEN** the release is built
- **THEN** `data/` holds both profiles and both records
- **AND** the runtime libraries compile with `pgo-v143.profdata`

#### Scenario: No profile
- **GIVEN** `build/pgo` holds no `pgo-*.profdata`
- **WHEN** the release is built
- **THEN** stderr has `make_release: no execution profile in <dir>: installs build the game at -O1` and the build goes on

### Requirement: Windows release warns on a stale profile
`make_release.py` SHALL warn on stderr, and go on, when a profile's record names another `recomp/` tree than HEAD's,
when `recomp/` has local changes, or when the record has no runtime header digests or other ones than the checkout's.

#### Scenario: Profile of an older lifter
- **GIVEN** `pgo-v143.json` records another `recomp_tree` than `git rev-parse HEAD:recomp`
- **WHEN** the release is built
- **THEN** stderr has `make_release: warning: <profile> was trained on recomp tree ...` and the profile is still shipped

### Requirement: Linux release ships no execution profile
`make_release_linux.py` SHALL build its runtime libraries without a profile and put no execution profile into `data/`.

#### Scenario: Profiles present on the build machine
- **GIVEN** `build/pgo` holds profiles
- **WHEN** `tools/make_release_linux.py --out ...` runs
- **THEN** the folder's `data/` holds no `pgo-*.profdata` and the runtime libraries are built without `--pgo`

### Requirement: Release string carries the commit
The release folder's `VERSION` SHALL hold the repository's `VERSION` text, a `+`, and the short hash that
`git rev-parse --short HEAD` gives for the checkout.

#### Scenario: Release of 0.5.1-rc3
- **GIVEN** `VERSION` holds `0.5.1-rc3` and HEAD's short hash is `bf32ec1`
- **WHEN** a release folder is built
- **THEN** its `VERSION` holds `0.5.1-rc3+bf32ec1`

#### Scenario: No git checkout
- **WHEN** `git rev-parse --short HEAD` exits non-zero or prints nothing
- **THEN** the script exits with `no git version: not a git checkout`

### Requirement: Release ships the tools the setup steps run
The release SHALL copy the `tools/` scripts of `make_release.TOOLS_FILES`, the folders `tools/vendor/macnativegames`
and `tools/data`, the `.py` and `.txt` files of `recomp/`, `installer/` without its launcher sources,
`totk.ini.example` and `THIRD_PARTY_NOTICES.md`.

#### Scenario: Every tool a step runs
- **WHEN** a release folder is built
- **THEN** its `tools/` holds each script that `installer/steps.py` runs as `layout.tools / '<name>.py'`

#### Scenario: Launcher sources stay out
- **WHEN** a release folder is built
- **THEN** its `installer/` has no `launcher/` folder

### Requirement: Windows launcher carries every window language
`make_release.py` SHALL build `TotK-Setup.exe` from `installer/launcher/launcher.c` with the folder's clang as a
windowed program, with its title and missing-Python texts for each language of `installer.guilogic.UI_LANGUAGES`.

#### Scenario: Launcher built
- **WHEN** the release is built
- **THEN** `launcher_text.h` defines `LAUNCHER_TITLE_<LANG>` and `LAUNCHER_PYTHON_MISSING_<LANG>` for each window language, from `launcher.title` and `launcher.python_missing` of `installer/text/<lang>.json`
- **AND** `TotK-Setup.exe` is linked with `-mwindows`

#### Scenario: Character outside the BMP
- **WHEN** a launcher text holds a character above U+FFFF
- **THEN** the script exits with `launcher text: <char> is outside the BMP`, where `<char>` is the character's Python repr in quotes

### Requirement: Content check over the release folder
Both release scripts MUST run `check_content.problems_for` (large files allowed) over every file of the finished
folder and exit on any hit, before the bundle check.

#### Scenario: Derived file in the folder
- **WHEN** a file of the folder carries the generated-code marker
- **THEN** the script exits with `game-derived content in the release folder:` and one line per hit

#### Scenario: Clean folder
- **WHEN** no file hits
- **THEN** it prints `check_content: <count> files, no hit` and goes on to the bundle check (on Linux after the
  glibc check)

### Requirement: Bundle check stops at the game files
Both release scripts SHALL run the folder's own Python as `-m installer --lang en-US` without game files and exit
unless its error events are exactly one `check.inputs_needed`, a `start` event carries the folder's `VERSION` as its
release, and a progress event has the phase `inputs`.

#### Scenario: Installer reaches the game files
- **WHEN** the bundled installer passes the release, toolchain and host checks and stops at the missing game files
- **THEN** the script prints `bundle check: the installer ran the host check from the folder and stopped at the game files` with the exit code

#### Scenario: Release string not read
- **WHEN** the `start` event carries another release string than `VERSION`
- **THEN** the script exits with `bundle check: exit <code>, errors <ids>, release read False` and the output tails

### Requirement: Bundled window selftest
Both release scripts SHALL run `-m installer.gui --selftest` with the folder's own Python and exit when it returns
non-zero.

#### Scenario: Window fails
- **WHEN** the selftest exits with 1
- **THEN** the script exits with `bundle check: window selftest exit 1` and the output tails

### Requirement: Release zip with fixed dates
With `--zip <path>`, `make_release.py` SHALL write every file of the folder into the zip under the folder's name, in
sorted order, dated 1980-01-01 00:00:00, with mode 0644, deflated at level 6.

#### Scenario: Zip of the setup folder
- **WHEN** `tools/make_release.py --out build/release/TotK-Setup --zip build/release/TotK-Setup.zip` finishes
- **THEN** each entry is named `TotK-Setup/<path>` and dated 1980-01-01

### Requirement: Prove builds the game with the folder's toolchain
With `--prove`, the release scripts SHALL build the lifted version's game from its generated C and
`build/extracted/<version>` with the folder's Python, compiler, Ninja and runtime library for `--cpu` (default `v3`).

#### Scenario: Windows prove
- **WHEN** `tools/make_release.py --out <folder> --prove` runs
- **THEN** PATH of the build holds only the folder's `python/`, `llvm/bin`, `bin/` and the Windows system folders
- **AND** `build/release-check/totk.exe` is built

#### Scenario: Linux prove
- **WHEN** `tools/make_release_linux.py --out <folder> --prove` runs
- **THEN** PATH of the build is the folder's `llvm/bin` and `bin/`, then `/usr/bin` and `/bin`, with the rest of the environment kept
- **AND** `build/release-linux-check/game/totk` is built against `llvm/sysroot`

### Requirement: Prove runs the probes
After the prove build, the release scripts SHALL run each probe against the built game in its folder and exit, after
all probes ran, when any probe exited non-zero.

#### Scenario: Windows probes
- **WHEN** the Windows prove build finishes
- **THEN** `--probe-kernel`, `--probe-vkexec`, `--probe-nvn-tex` and `--probe-shader` run against `build/release-check/totk.exe`

#### Scenario: Linux probes
- **WHEN** the Linux prove build finishes
- **THEN** `--selftest` and the same four probes run against `build/release-linux-check/game/totk`

#### Scenario: A probe fails
- **WHEN** one probe exits non-zero
- **THEN** the script exits with `probes failed: <list>`, the Python list of the failed probe options

### Requirement: Linux build targets the sniper sysroot
`make_release_linux.py` SHALL compile the runtime libraries, hactool, the translator and zstd against the pinned Steam
Runtime 3 "sniper" SDK sysroot.

#### Scenario: Linux release built
- **WHEN** the Linux release is built
- **THEN** `build_game.py --make-runtime-lib` and `build_xlate.py` get `--sysroot` of the sniper SDK, and hactool and zstd compile with `--sysroot=` of it
- **AND** `bin/libSDL3.so.0` is the sysroot's SDL3

### Requirement: Linux release ships a sysroot subset
`make_release_linux.py` SHALL put into `llvm/sysroot` the sniper files that the runtime library's compile, the
install-side sources, `installer/hostcheck.c` and a traced link read, plus the whole C library and kernel headers and
the C runtime.

#### Scenario: Sysroot in the folder
- **WHEN** the Linux release is built
- **THEN** `llvm/sysroot` holds a subset of the SDK's files, not the whole SDK
- **AND** it holds the glibc and kernel headers under `usr/include` and the `crt` objects

### Requirement: Linux glibc floor
`make_release_linux.py` MUST exit when an ELF file of the folder, outside `llvm/sysroot`, needs a glibc symbol version
newer than 2.34.

#### Scenario: Binary needs glibc 2.35
- **WHEN** a library in `python/` references `GLIBC_2.35`
- **THEN** the script exits with `glibc check: <files> need glibc 2.35, above 2.34`

#### Scenario: Within the floor
- **WHEN** the newest version any ELF file needs is 2.34 or older
- **THEN** it prints which files set the newest version and goes on

### Requirement: Linux Tk renders with Xft
`make_release_linux.py` SHALL replace the bundled Python's Tcl/Tk with the pinned Tcl/Tk 9.0.4 rebuilt with Xft against
the sysroot, ship libXft and libXrender beside it, and exit when the built Tk library does not import Xft symbols.

#### Scenario: Tk without Xft
- **WHEN** `nm -D` of the built `libtcl9tk9.0.so` shows no undefined `Xft` symbol
- **THEN** the script exits with `Tcl/Tk build has no Xft font rendering`

#### Scenario: Libraries beside Tk
- **WHEN** the Linux `python/` is finished
- **THEN** `python/lib` holds `libtcl9tk9.0.so` and the sysroot's `libXft.so.2` and `libXrender.so.1` files

### Requirement: Linux bundle check measures Cyrillic glyphs
`make_release_linux.py` SHALL stop the build when the folder's Python measures a Cyrillic letter with zero width in
Tk's default font, DejaVu Sans or DejaVu Sans Mono.

#### Scenario: Glyphs missing
- **WHEN** a Cyrillic letter measures zero width in one of those fonts during the bundle check
- **THEN** the script stops with a non-zero exit before the window selftest runs

### Requirement: AppImage packing
With `--appimage <path>`, `make_release_linux.py` SHALL pack the folder with the pinned `appimagetool` release and the
pinned static type-2 runtime, with the folder's `AppRun`, `totk-setup.desktop` and `totk-setup.png` as its entry.

#### Scenario: AppImage written
- **WHEN** `tools/make_release_linux.py --out build/release/TotK-Setup-linux --appimage build/release/TotK-Setup-x86_64.AppImage` finishes
- **THEN** the AppImage exists and its `AppRun` starts `python/bin/python3 -m installer.gui` from the mount

### Requirement: AppRun ignores the user site
The AppImage's `AppRun` SHALL export `PYTHONNOUSERSITE=1` and `PYTHONDONTWRITEBYTECODE=1` before it starts the bundled
Python, so a package in the user's site-packages cannot shadow the bundled `installer`.

#### Scenario: PyPI installer package in the user site
- **GIVEN** the user site holds a package named `installer` without `gui`
- **WHEN** Python runs with the environment of AppRun's export lines and the bundle added as a site directory
- **THEN** `import installer.gui` loads the bundle's `installer.gui`

### Requirement: Portable folder from a build
`tools/package_build.py` SHALL copy a built `totk.exe` (`totk` off Windows), its DLLs on Windows, the translator, the
prepared state files, the RomFS patch folders, the extracted ExeFS and the shared fonts into a folder, by default
`build/<version>-portable` for `--version` (default `v121`), and create its `profile/`.

#### Scenario: Default run
- **WHEN** `tools/package_build.py --version v143` runs after a build of `build/v143`
- **THEN** `build/v143-portable` holds the exe, `exefs/`, `shared-fonts/`, `romfs-patches/` and a `profile/` folder
- **AND** a missing state file prints `package_build: <file> not in <build>, skipped`

#### Scenario: Input missing
- **WHEN** the exe, the translator, the ExeFS, the fonts, `romfs-patches`, `romfs-index.bin`, a DLL, or with `--with-romfs` the `romfs.bin`, is missing
- **THEN** it exits with `package_build: missing: ` and the missing paths

### Requirement: Portable folder leaves RomFS out by default
`package_build.py` SHALL copy the RomFS image `romfs.bin` into `romfs/` only with `--with-romfs`.

#### Scenario: Without RomFS
- **WHEN** `package_build.py` runs without `--with-romfs`
- **THEN** the folder has no `romfs/romfs.bin` and the last line printed has `no RomFS: put romfs.bin into romfs<sep> or set TOTK_ROMFS`

### Requirement: Portable folder carries the shader cache
`package_build.py` SHALL copy the build's `shader-cache/` folder, when there is one, unless `--no-shader-cache` is
given.

#### Scenario: Without the shader cache
- **GIVEN** the build has a `shader-cache/` folder
- **WHEN** `package_build.py` runs with `--no-shader-cache`
- **THEN** the portable folder has no `shader-cache/`

### Requirement: Portable output is not the build folder
`package_build.py` SHALL exit with `package_build: --out must not be the build dir` when `--out` resolves to the build
folder, once the inputs are found.

#### Scenario: Out is the build
- **WHEN** `package_build.py --version v121 --out build/v121` runs with every input present
- **THEN** it exits with `package_build: --out must not be the build dir` and copies nothing

### Requirement: Portable output outside build warns
`package_build.py` SHALL print a warning, and copy on, when the `--out` path does not start with the repository's
`build` or `generated` path.

#### Scenario: Out outside build
- **WHEN** `--out` names a folder outside `build/` and `generated/`
- **THEN** it prints `package_build: warning: the folder holds game code; keep it out of the repository` and copies on

## Open Questions
- `make_release.py` `version()` appends HEAD's short hash with no mark for uncommitted changes; only `profiles()`
  looks at local changes, and only in `recomp/`. Should a release built from a dirty tree be refused or marked?
- docs/installer.md ("What the player does") names the download `TotK-Setup-<version>-windows.zip`, but
  `make_release.py` writes the zip to whatever `--zip` names (its docstring example is `TotK-Setup.zip`). Who sets
  the published name?
- docs/installer.md ("Linux release") says building the Linux release also needs `make` and `pkg-config`; the
  `make_release_linux.py` docstring names `make`, the .NET 10 SDK and Python 3.12+ with Pillow, and the code also
  runs `tar`, `nm` and `readelf`. Which list is the contract?
- docs/installer.md ("Release layout") lists numpy, lz4, cryptography, cffi and pycparser for `python/`;
  `tools/requirements-installer.txt` also pins fonttools, the Windows import check (`build_python`) imports
  `fontTools.ttLib`, and the Linux check (`make_release_linux.py` `build_python`) does not. Should the Linux check
  import it too?
- `package_build.py` says to put `romfs.bin` into `romfs/` or set `TOTK_ROMFS` to a path; docs/building.md
  ("Portable folder") says to point `TOTK_ROMFS` at its folder. Whether it names the file or the folder is
  `settings`' to settle.
- The bundle checks (`check_bundle` in both scripts) judge the installer by its events and print its exit code but do
  not require a particular one. Is any exit code acceptable there?
- `package_build.py` decides "outside `build/` and `generated/`" by a string prefix of the resolved path, so a sibling
  folder such as `build2` counts as inside and gets no warning. Is the prefix test intended?
- The Linux Cyrillic glyph check (`make_release_linux.py` `check_bundle`) runs through `run(..., check=True)`, so a
  missing glyph ends the build with a Python traceback (`CalledProcessError`) rather than a one-line message like the
  other checks. Is that intended?
