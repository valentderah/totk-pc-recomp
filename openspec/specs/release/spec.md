# release Specification

## Purpose
The release packages: the Windows setup folder and zip of `tools/make_release.py`, the Linux folder and AppImage of
`tools/make_release_linux.py`, the private portable folder of `tools/package_build.py`, and the `VERSION` file they
read. What the setup does with the folder (steps, build kit, events) is `installer`'s; what `tools/check_content.py`
refuses is `content-boundary`'s; `build_game.py`, its runtime library and execution profiles are `native-build`'s; the
translator build is `shader-pipeline`'s; `TOTK_ROMFS` is `settings`'.

## Requirements

### Requirement: Release folder is rebuilt from scratch
`make_release.py` and `make_release_linux.py` SHALL delete the folder named by the required `--out` and assemble it
anew on every run without `--prove`.

#### Scenario: Earlier release in the folder
- **GIVEN** `build/release/TotK-Setup` holds the folder of an earlier run
- **WHEN** `tools/make_release.py --out build/release/TotK-Setup` runs
- **THEN** the old folder is removed before the first part is copied in

#### Scenario: Prove leaves the folder alone
- **WHEN** either script runs with `--prove`
- **THEN** it builds and probes from the existing folder without replacing it

### Requirement: Windows release stops on a stale translator
`make_release.py` SHALL exit before it touches the release folder when `build/xlate/totk_xlate.id` is missing or
differs from the identity of the translator's current sources.

#### Scenario: Translator sources changed
- **GIVEN** the translator sources changed after the last `tools/build_xlate.py`
- **WHEN** `tools/make_release.py --out ...` runs
- **THEN** it exits with `build/xlate has translator <id>, the sources are <id>: run tools/build_xlate.py`
- **AND** the release folder is not replaced

### Requirement: Pinned downloads are checked by SHA-256
Both release scripts SHALL take each download named in their `PINS` from its pinned URL and SHA-256, cached in
`toolchain/release-dl/`, and stop the build when a fresh download does not match its pin.

#### Scenario: Cached file with another hash
- **GIVEN** `toolchain/release-dl/` holds a file of a pin with another SHA-256
- **WHEN** the release needs that pin
- **THEN** the file is deleted and downloaded again

#### Scenario: Download does not match
- **WHEN** a finished download's SHA-256 differs from the pin
- **THEN** the file is deleted and the script exits with `<path>: sha256 <got>, pinned <want>; deleted, run again to download it anew`

#### Scenario: Cut connection
- **GIVEN** an earlier run left `<file>.part`
- **WHEN** the pin is fetched again
- **THEN** the download resumes from the size of the `.part` file when the server answers the range request

### Requirement: Release needs one lifted game version
Building the runtime libraries and `--prove` MUST find `generated/v121/layout.json`, else `generated/v143/layout.json`,
and use that version.

#### Scenario: Nothing lifted
- **GIVEN** neither `generated/v121` nor `generated/v143` has `layout.json`
- **WHEN** a release is built
- **THEN** it exits with `neither generated/v121 nor generated/v143 exists: extract a game version and lift it first` followed by the tools to run

#### Scenario: Only 1.4.3 lifted
- **GIVEN** only `generated/v143` exists
- **WHEN** a release is built
- **THEN** the runtime libraries build against `generated/v143`

### Requirement: Windows bundled Python passes an import check
`make_release.py` SHALL put the python.org embeddable Python 3.14.9 into `python/`, with the packages of
`tools/requirements-installer.txt` and tkinter taken from the pinned installer's Tcl/Tk component, and exit when that
Python cannot import them in an environment without the user's tools.

#### Scenario: Bundled Python built
- **WHEN** the `python/` step finishes
- **THEN** `python/python.exe -I` imports tkinter, numpy, lz4.block, cryptography, cffi, pycparser and fontTools.ttLib with PATH holding only `python/` and the Windows system folders
- **AND** the python.org installer is never run; its Tcl/Tk component is unpacked with `msiexec /a`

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
- **AND** a DLL with another SHA-256 stops the script with `not the pinned SDL3.dll`

### Requirement: Runtime libraries for two CPU levels
Both release scripts SHALL build the runtime library twice with the folder's own compiler, as `runtime/libtotkrt.a`
for x86-64-v3 and `runtime/libtotkrt-v2.a` for x86-64-v2, and copy the runtime headers and the install-side sources of
`build_game.py` into `runtime/`.

#### Scenario: Release runtime folder
- **WHEN** a release folder is finished
- **THEN** `runtime/` holds `libtotkrt.a`, `libtotkrt-v2.a`, the `.h` and `.inc` files of `runtime/`, and the sources in `build_game.INSTALL_SIDE`

### Requirement: Windows release ships the execution profiles
`make_release.py` SHALL copy each `build/pgo/pgo-<version>.profdata` with its `.json` record into `data/`, build both
runtime libraries with the newest version's profile, and warn when a record names another `recomp/` tree, local
changes in `recomp/`, or other runtime header digests.

#### Scenario: Profiles for 1.2.1 and 1.4.3
- **GIVEN** `build/pgo` holds `pgo-v121.profdata` and `pgo-v143.profdata` with their records
- **WHEN** the release is built
- **THEN** `data/` holds both profiles and both records
- **AND** the runtime libraries compile with `pgo-v143.profdata`

#### Scenario: No profile
- **GIVEN** `build/pgo` holds no `pgo-*.profdata`
- **WHEN** the release is built
- **THEN** stderr has `make_release: no execution profile in <dir>: installs build the game at -O1` and the build goes on

### Requirement: Linux release ships no execution profile
`make_release_linux.py` SHALL build its runtime libraries without a profile and put no execution profile into `data/`.

#### Scenario: Profiles present on the build machine
- **GIVEN** `build/pgo` holds profiles
- **WHEN** `tools/make_release_linux.py --out ...` runs
- **THEN** the folder's `data/` holds no `pgo-*.profdata` and the runtime libraries are built without `--pgo`

### Requirement: Release string carries the commit
The release folder's `VERSION` SHALL hold the repository's `VERSION` text, a `+`, and the short hash of the checkout's
HEAD; without a git checkout the release build stops.

#### Scenario: Release of 0.5.1-rc3
- **GIVEN** `VERSION` holds `0.5.1-rc3` and HEAD's short hash is `bf32ec1`
- **WHEN** a release folder is built
- **THEN** its `VERSION` holds `0.5.1-rc3+bf32ec1`

#### Scenario: No git
- **WHEN** `git rev-parse --short HEAD` fails
- **THEN** the script exits with `no git version: not a git checkout`

### Requirement: Release ships the tools the setup steps run
The release SHALL copy the `tools/` scripts of `make_release.TOOLS_FILES` and the folders `tools/vendor/macnativegames`
and `tools/data`, plus `recomp/` (its `.py` and `.txt` files), `installer/` without its launcher sources,
`totk.ini.example` and `THIRD_PARTY_NOTICES.md`.

#### Scenario: A step runs a new tool
- **GIVEN** `installer/steps.py` runs a `layout.tools / '<name>.py'` that `TOOLS_FILES` lacks
- **WHEN** `tests/installer_test.py` runs (`ReleaseFilesTest`)
- **THEN** it fails, naming the missing tool

### Requirement: Windows launcher carries every window language
`make_release.py` SHALL build `TotK-Setup.exe` from `installer/launcher/launcher.c` with the folder's clang as a
windowed program, with its title and missing-Python texts generated for every language of `installer.guilogic.UI_LANGUAGES` from `installer/text/<lang>.json`.

#### Scenario: Launcher built
- **WHEN** the release is built
- **THEN** `launcher_text.h` defines `LAUNCHER_TITLE_<LANG>` and `LAUNCHER_PYTHON_MISSING_<LANG>` for each window language
- **AND** `TotK-Setup.exe` is linked with `-mwindows`

#### Scenario: Character outside the BMP
- **WHEN** a launcher text holds a character above U+FFFF
- **THEN** the script exits with `launcher text: <char> is outside the BMP`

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
unless its JSON events hold exactly one error, `check.inputs_needed`, a `start` event whose release equals the folder's
`VERSION`, and a progress event of phase `inputs`.

#### Scenario: Installer reaches the game files
- **WHEN** the bundled installer passes the release, toolchain and host checks and stops at the missing game files
- **THEN** the script prints `bundle check: the installer ran the host check from the folder and stopped at the game files` with the exit code

#### Scenario: Release string not read
- **WHEN** the `start` event carries another release string than `VERSION`
- **THEN** the script exits with `bundle check: exit <code>, errors <ids>, release read <bool>` (here `False`) and the output tails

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

### Requirement: Prove builds with the folder's tools only
With `--prove`, the release scripts SHALL build the game from the lifted version's generated C and
`build/extracted/<version>` with the folder's Python, compiler, runtime library (`--cpu`, default `v3`) and Ninja, then
run the probes beside it and exit when any probe exits non-zero.

#### Scenario: Windows prove
- **WHEN** `tools/make_release.py --out <folder> --prove` runs
- **THEN** PATH of the build holds only the folder's `python/`, `llvm/bin`, `bin/` and the Windows system folders
- **AND** `--probe-kernel`, `--probe-vkexec`, `--probe-nvn-tex` and `--probe-shader` run against `build/release-check/totk.exe`

#### Scenario: Linux prove
- **WHEN** `tools/make_release_linux.py --out <folder> --prove` runs
- **THEN** `--selftest` and the same four probes run against `build/release-linux-check/game/totk`

#### Scenario: A probe fails
- **WHEN** one probe exits non-zero
- **THEN** the script exits with `probes failed: [<probes>]`

### Requirement: Linux build targets the sniper sysroot
`make_release_linux.py` SHALL compile the runtime libraries, hactool, the translator and zstd against the pinned Steam
Runtime 3 "sniper" SDK sysroot and ship in `llvm/sysroot` the sysroot files that the compiles of the runtime library,
the install-side sources and `installer/hostcheck.c` and a traced link read, plus the C library and kernel headers and
the C runtime.

#### Scenario: Sysroot in the folder
- **WHEN** the Linux release is built
- **THEN** `llvm/sysroot` holds a subset of the SDK, not the whole SDK
- **AND** `bin/libSDL3.so.0` is the sysroot's SDL3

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

#### Scenario: Cyrillic glyphs
- **WHEN** the bundle check runs
- **THEN** the folder's Python measures Cyrillic letters in the default and DejaVu fonts, and a zero width stops the release build

### Requirement: AppImage packing
With `--appimage <path>`, `make_release_linux.py` SHALL pack the folder with the pinned `appimagetool` release and the
pinned static type-2 runtime, with `AppRun`, `totk-setup.desktop` and `totk-setup.png` as its entry.

#### Scenario: AppImage written
- **WHEN** `tools/make_release_linux.py --out build/release/TotK-Setup-linux --appimage build/release/TotK-Setup-x86_64.AppImage` finishes
- **THEN** the AppImage exists and its `AppRun` starts `python/bin/python3 -m installer.gui` from the mount

### Requirement: AppRun ignores the user site
The AppImage's `AppRun` SHALL export `PYTHONNOUSERSITE=1` and `PYTHONDONTWRITEBYTECODE=1` before it starts the bundled
Python, so a package in the user's site-packages cannot shadow the bundled `installer`.

#### Scenario: PyPI installer package in the user site
- **GIVEN** the user site holds a package named `installer` without `gui`
- **WHEN** `tests/release_linux_apprun_test.py` runs with a system Python whose user site is on `sys.path`
- **THEN** `installer.gui` of the bundle imports with AppRun's environment and the test prints that AppRun sets `PYTHONNOUSERSITE=1`

### Requirement: Portable folder from a build
`tools/package_build.py` SHALL copy a built `totk.exe` (`totk` off Windows), its DLLs on Windows, the translator, the
prepared state files, the RomFS patch folders, the extracted ExeFS and the shared fonts into a folder, by default
`build/<version>-portable` for `--version` (default `v121`), and create its `profile/`.

#### Scenario: Default run
- **WHEN** `tools/package_build.py --version v143` runs after a build of `build/v143`
- **THEN** `build/v143-portable` holds the exe, `exefs/`, `shared-fonts/`, `romfs-patches/` and a `profile/` folder
- **AND** a missing state file prints `package_build: <file> not in <build>, skipped`

#### Scenario: Input missing
- **WHEN** the exe, the translator, the ExeFS, the fonts, `romfs-patches`, `romfs-index.bin` or a DLL is missing
- **THEN** it exits with `package_build: missing: ` and the missing paths

### Requirement: Portable folder leaves RomFS out by default
`package_build.py` SHALL copy the RomFS image `romfs.bin` into `romfs/` only with `--with-romfs`, and copy
`shader-cache/` unless `--no-shader-cache` is given.

#### Scenario: Without RomFS
- **WHEN** `package_build.py` runs without `--with-romfs`
- **THEN** the folder has no `romfs/romfs.bin` and the last line says to put `romfs.bin` into `romfs` or set `TOTK_ROMFS`

### Requirement: Portable output stays apart from the build
`package_build.py` SHALL exit with `package_build: --out must not be the build dir` when `--out` is the build folder,
and warn that the folder holds game code when `--out` lies outside `build/` and `generated/`.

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
