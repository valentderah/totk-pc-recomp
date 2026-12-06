# Installer

A public release that turns the player's own game files into a playable TotK folder. The release carries no game
data and no code derived from the game: the installer builds the game on the player's machine. On Windows the
installed folder also holds the build kit, the installer's tools the game rebuilds itself with for code mods, so the
setup folder can be deleted after the install and the install folder moved.

## What the player does

1. Downloads `TotK-Setup-<version>-windows.zip` from GitHub Releases (none is published yet), unpacks it anywhere and
   starts `TotK-Setup.exe`.
2. Picks:
   - the base game (XCI or NSP) and the 1.1.0, 1.2.1 or 1.4.3 update (NSP); an NSZ or XCZ (compressed by the nsz
     tool) works as it is, the setup unpacks it itself;
   - their `prod.keys`;
   - optionally the firmware folder (`system/Contents/registered` of an unpacked firmware or an emulator's install),
     needed for Chinese, Korean and Traditional Chinese text;
   - the game language and the install folder.
3. Waits for the setup, one time. The window shows each step and its progress.
4. Plays `totk.exe` from the install folder. The setup folder and the source NSP or XCI (or NSZ, XCZ) can be deleted,
   and the install folder can be moved: code mods rebuild the game with the build kit inside it.

The install folder (`main.c` `portable_paths()` reads this layout; it stays portable):

```
<install folder>/
  totk.exe, SDL3.dll, libopus-0.dll, totk_xlate.exe
  nvngx_dlss.dll                 NVIDIA DLSS, downloaded by the setup's DLSS step when the player keeps it ticked
  amd_fidelityfx_*_vk.dll        AMD FSR 4 (loader and upscaler), downloaded by the setup's FSR step likewise
  totk.ini                       language; the other keys as commented defaults (totk.ini.example)
  exefs/, romfs/                 extracted from the player's files
  shared-fonts/                  the Switch system fonts, with Chinese, Korean or Traditional Chinese text
  profile/                       saves
  mods/                          the player's mods, one folder per mod (created by the menu's "Open mods folder")
  logs/                          totk.log of the last run, totk.1.log to totk.4.log of the runs before it
  shader and pipeline caches     prepared by the setup; shader-cache/shader-cache.pack holds the translations
  totk-install.json              what built this folder: release version, input hashes, finished steps
  build-kit/                     Windows: the release folder without TotK-Setup.exe (about 0.65 GB); the game's rebuild
                                 for code mods runs the setup window from it
  build-cache/                   what the rebuild built in (cheats.status, exefs.status, plugins.status), rebuild.txt,
                                 and work/: the generated C, the lift cache and the objects (about 1.6 GB, Windows)
```

## Updating the port

The player runs a newer installer on the same folder. It reads `totk-install.json`, keeps `romfs/`, `exefs/`,
`shared-fonts/`, `profile/` and `totk.ini` after checking their hashes, replaces `build-kit/` with its own files,
rebuilds `totk.exe` and re-prepares the shaders. The setup is an installer and updater: nothing after the install needs
its folder. An install made by a setup before the build kit kept its temp folder in that setup's folder
(`<setup>/temp/<install name>-<hash>`, the setup `build-cache/rebuild.txt` named); the first newer setup moves it into
`build-cache/work` when both are on one disk (on another it starts empty) and writes the new `rebuild.txt`. Until then
the old `rebuild.txt` keeps using the old setup folder. A newer release that changes nothing game-derived skips the
rebuild. The window starts with the last install folder and the base, update, keys and firmware paths it ran with (paths
only, never the keys file's contents), kept in `%LOCALAPPDATA%\TotK Recomp\setup.json`
(`$XDG_STATE_HOME/totk-recomp/setup.json` elsewhere). Entries that no longer exist stay empty. A reinstall or a switch
to another game version starts filled in.

Given an update file other than the recorded one (1.1.0, then 1.2.1, then 1.4.3), the installer extracts and builds again from it
and keeps `profile/`. Saves carry over both ways between 1.2.1 and 1.4.3: 1.4.3 converts a 1.2.1 save on load, and 1.2.1
loads the saves 1.4.3 wrote.

## Setup steps

1. **Check** before writing anything: an NSZ or XCZ input is unpacked first (below), the files open with the keys, the update is 1.1.0, 1.2.1 or 1.4.3 (by hash, as
   `tools/extract.py`), the keys are new enough for the update, enough space is free on the target disk (about 36 GiB at the peak of a
   first install, 20 GiB after it), the CPU is at least x86-64-v2 (SSE4.2; with AVX2/FMA the faster `v3` build is used,
   otherwise the `v2` one), a Vulkan 1.3 GPU exists. Each failure is one clear message.
2. **Kit** (Windows): copy the release folder without `TotK-Setup.exe` into `build-kit/` in the install folder
   (`installer/steps.py` `Kit`, `installer/layout.py` `KIT_ITEMS`); every step after it runs its tools from there, so
   the commands the build records (the compiler's path in the Ninja file) are the ones the game's rebuild runs later.
   A newer setup replaces the kit; the kit's own rebuild keeps it. The steps' keys fingerprint file contents, not
   paths (`runtime_key` leaves out the lines of `clang --version` that name its folder), so a rebuild from the kit
   or from a moved install folder keeps every step the setup recorded.
3. **Fonts** with Chinese, Korean or Traditional Chinese text and a firmware folder: extract the Switch system fonts
   from the firmware into `shared-fonts/` (MacNativeGames' `extract_shared_fonts.py`, which verifies every NCA layer
   and BFTTF header). Without a firmware folder the setup warns and goes on; the game then lacks those glyphs.
4. **Extract** ExeFS and RomFS into the install folder and verify the hashes.
5. **Lift** the ExeFS to C (`recomp/gen.py`, `recomp/patches-v121.txt` or `patches-v143.txt`) into the temp folder,
   `build-cache/work` in the install folder (`.setup-temp` on Linux, `--temp DIR` elsewhere). The code cheats of the
   mods' cheat files and the mods' ExeFS patch files become patch sets first (`tools/cheats.py`,
   `tools/exefs_patches.py`, status in `build-cache/cheats.status` and `exefs.status`); a file the tools refuse costs
   those cheats or patches, not the install. The patch files' writes into main's data go to `build-cache/exefs.data`,
   which the game stores into main at start; after the lift they are checked against the bytes the lifted code read as
   constants (`<gen>/main/folded.txt`, its jump tables).
6. **Compile** the generated C, `modules.c`, `romfs.c`, `patches.c` and `ov_zstd.c` (they bake the per-install layout, RomFS
   hashes and the game version's patch page) and link
   them with the prebuilt runtime library for the host's level (`libtotkrt.a` or `libtotkrt-v2.a`) into `totk.exe`
   (`build_game.py --runtime-lib`; about 3 min on 24 cores).
7. **Prepare** (only when the runtime, the translator or the game version changed, not for a new lift) the RomFS
   patches and the shaders (`tools/make_romfs_patches.py`, `tools/prepare_shaders.py`,
   `totk.exe --prepare-shaders`) in the install folder, then fold the shader cache's loose files (four per shader, about
   117,000) into `shader-cache/shader-cache.pack` (`tools/pack_shader_cache.py`). totk.exe reads the pack first and
   writes the translations it makes in play as loose files; running the tool again with the game closed folds those in.
   On game 1.4.3 `romfs-patches` is written alone: every prompts style, Nintendo's too (its variant 0), comes from the live folder below.
   A player who sets `live_prompts = 0` in `totk.ini` gets the per-style folder of the prompts they chose from the game's
   background generator at the next start (`romfs_folders_prepare`), as for any folder the install lacks; the setup writes
   nothing extra for it.
   On 1.2.1 and 1.1.0 the patches are written five times: `romfs-patches`, `romfs-patches-xbox` and
   `romfs-patches-xbox-label` (`--prompts`: Xbox button prompts for `prompts = xbox`, the first for
   `pad_layout = nintendo`, the second for `xbox` and `auto`), `romfs-patches-playstation` and
   `romfs-patches-playstation-xbox` (PlayStation prompts for `prompts = playstation`, the same split). The prompt
   folders are optional: when one cannot be made, the setup warns and finishes.
   **PC and live prompts** (step `pc_prompts`): on game 1.4.3 `romfs-patches-live`, the one folder with every style that
   `prompts = auto`, `nintendo`, `xbox`, `playstation` and `pc` show while the game runs and switch live in the menu
   (`--prompts live`, 45 MiB at 16:9); on 1.2.1 and 1.1.0 `romfs-patches-pc`, the keyboard and mouse prompts for
   `prompts = pc` (`--prompts pc`). Both are drawn from the `bind_` lines of `totk.ini` (`--binds`). Its key holds those
   lines, so a setup run after a change of the bindings draws only these again. Optional like the Xbox prompts. The
   16:9 folders a game version needs are always written, so a switch of the prompts style at 16:9 needs no setup run;
   1.4.3 needs 278 MiB less for them than the five per-style folders took (323 MiB). An install an earlier setup made for
   1.4.3 keeps its `romfs-patches-xbox`, `-xbox-label`, `-playstation`, `-playstation-xbox` and `-pc` folders: the setup
   does not delete them, the game does not load them while the live folder is valid and says so once in the log
   (`prompts: the single-style prompt folders (...) are not loaded; they stay as the fallback when prompts-live.bin is
   missing or damaged`). They are that fallback, so they are not safe to delete: a start where `prompts-live.bin` is
   missing or damaged loads the one of the style at start. A per-style
   folder made for another game version (an install that went from 1.2.1 to 1.4.3) is not one of these: the `prepare`
   step removes it, since its original hashes differ from the new `romfs-patches` (the log names each). A live folder
   (or a shaped one) whose `prompts-live.bin` is missing or does not pass `tools/prompts_live.py` (`read`, which refuses
   what the runtime's parser refuses, game version included) is written again by the next run, which checks the file as
   well as `manifest.tsv`.
   When the graphics driver crashes while building the shaders, `prepare_shaders.py` runs that part again without the
   variants it was building ([building.md](building.md), step 6), and the setup finishes with a warning that names how
   many were left out.
8. **Shapes**: the UI laid out for each screen shape this player needs, `romfs-patches-<w>x<h>`
   (`--aspect`), and with Xbox, PlayStation or PC prompts, or `prompts = auto` (on 1.4.3 every value, `nintendo`
   included, is the style `live`), in `totk.ini` that
   layout with those prompts too, `romfs-patches-<style>-<w>x<h>` (`--prompts <style> --aspect --reuse
   romfs-patches-<style>`, which hard-links every file but the UI archive; for `pc` and `live` with the same `--binds` as
   the PC prompts step, whose key the step follows). The shapes are those of every connected display (Windows: `EnumDisplayDevices`; Linux:
   `xrandr`, else the DRM connectors), of the `output_res` the game defaults to on each, and of the `totk.ini`
   `output_res` (`installer/screens.py`). One folder per shape, named after the shape's size in `ASPECT_SIZES` (the
   closest within 1%; `5120x2160` uses `2560x1080`), or for an unlisted shape from 4:3 to 32:9 its own size (a
   `totk.ini` `output_res` of `2560x1200`, say; a display of an unlisted shape gets none, as the game keeps 1920x1080
   there); `runtime/romfs.c` `overlay_init` maps the game resolution the
   same way, and a folder of the exact size from an older setup still wins. A 16:9 player gets none. The step runs
   again when the displays, the prompts or the patches change. At a game resolution whose shape has no folder the
   game draws 16:9 with bars and starts the generator itself, in the background, for the next start: at start and
   when the settings menu changes the resolution, the HUD width, the prompts or the pad layout
   (`runtime/romfs.c`, `romfs_folders_prepare`, with the Python and tools that `build-cache/rebuild.txt` names; a
   missing 16:9 prompts folder too). Those runs use `--background`: below-normal priority, and a folder that has a
   manifest is never written into. Every `make_romfs_patches.py` run writes `<folder>.part-<pid>` and renames it into
   place when complete; the clean-up step removes the `.part` folders of stopped runs once they are an hour old.
9. **DLSS** (the window's tick box, on by default, or `--dlss`; Windows with an NVIDIA RTX GPU): download
   `nvngx_dlss.dll` from NVIDIA's own DLSS SDK repository (github.com/NVIDIA/DLSS, a pinned tag, NVIDIA RTX SDK
   license) into the install folder and check its size and SHA-256 (`steps.py`, `Dlss`). The release does not ship
   the library; NGX loads it from the folder of totk.exe for `dlaa` and the DLSS modes. A DLSS library already in the
   folder (a newer one the player put there) is kept. Without an RTX GPU the step only logs and does nothing; a failed
   download warns, the game runs without DLSS, and the next run of the setup tries again.
10. **FSR** (the window's tick box, on by default when Windows lists an AMD display adapter, `screens.py`
   `windows_adapter_names`; or `--fsr`; Windows): download
   `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` from AMD's FSR SDK repository
   (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag `v2.4.0`, `Kits/FidelityFX/signedbin/`, AMD FSR SDK
   license) into the install folder and check their sizes and SHA-256 (`steps.py`, `Fsr`). Both go in only when both
   downloaded and matched. `scene_upscaler = fsr4` loads them from the folder of totk.exe and runs FSR 4 where they
   offer it for the GPU. Libraries already in the folder are kept; a failed download warns, the game runs without FSR
   4, and the next run tries again.
11. **Clean up** the temp folder, except the generated C and the objects (about 1.3 GB), and write
   `build-cache/rebuild.txt` in the install folder.

A cancelled or failed setup resumes from the last finished step (`totk-install.json`).

## Rebuilding for the mods

The generated C and the objects stay in the temp folder, inside the install folder. The next lift lifts again only the
chunks whose inputs changed (the lift cache of `recomp/gen.py`: the patch sites inside a chunk, with their set indices)
and rewrites only those whose C changed, and Ninja recompiles only those. A new or edited code cheat costs a few seconds
of lift (discovery and a hash of the kept chunks; 7 s for one changed cheat word on 12 cores, against 102 s for the
whole lift) and the compile of the chunks that hold its sites, not a full compile, and the shaders stay prepared. A
cheat set added or removed before others in the patch file moves their set indices, so the chunks of their sites are
lifted too. A change to `recomp/*.py` lifts everything.

`build-cache/rebuild.txt` holds the command that opens the setup window in its rebuild mode on the install folder
(`installer/gui.py --rebuild <install folder>`, started through `python -c` so the release folder is on `sys.path`
whatever the working folder), one argument per line. On Windows it names the build kit relative to the install folder
(`build-kit\python\pythonw.exe`, `build-kit`, `--rebuild .`): `totk.exe` takes the program from its own folder and
starts the command there, so no path of the setup or of the install folder is stored. When an enabled mod has code
cheats or ExeFS patch files the build lacks, `totk.exe` runs it at start and exits (`runtime/cheats.c`
`rebuild_if_needed`); the window runs the setup on the folder at once and starts the game again when it succeeds. A
failed or cancelled rebuild offers to start the game with the code it has; `build-cache/rebuild.skip` then keeps the
same files from starting it again, until "Rebuild the game now" on the Cheats or Mods tab. A command that does not start
at all leaves no `rebuild.skip`, so the next start tries it again. `[mods] mods_rebuild = off` turns it off. A moved
install folder keeps its incremental rebuild: the kit's builds run `tools/build_game.py --portable`, whose Ninja file
and deps log name every path relative to the kit (3.5 s to rebuild after a move instead of a full compile). A build with
a mod plugin names the plugin's file by its absolute path (`recomp/layout.py`), so after a move the game finds it gone
and runs the rebuild once. On Linux the command starts the AppImage file itself (`$APPIMAGE --rebuild <install
folder>`), because the AppImage's mounted folder is gone once the setup exits; a moved or deleted AppImage means running
a setup again. Installs set up by an AppImage before this change hold a command into that mount: running the new setup
once on the install folder writes the new one.

## Command line

`installer/` (stdlib only; `installer/layout.py` maps the release folder and, in a repository, the dev toolchain):

```
python -m installer --base FILE --update FILE --keys FILE --lang CODE --dest DIR [--firmware DIR] [--root DIR] [--temp DIR] [--verify]
```

- On a folder with `totk-install.json` only `--dest` is needed; the game files only when the extraction must run again.
- `--firmware DIR` is the folder holding the firmware NCAs: an unpacked firmware, or the emulators' installed
  `Contents/registered` (the parent `Contents` folder works too). It is read only with Chinese, Korean or Traditional
  Chinese text, and only when `shared-fonts/` is not already in the install folder.
- stdout: one JSON event per line, types `start`, `plan`, `step` (started, done, skipped), `progress` (step, phase,
  done/total/unit), `space` (bytes needed and free on the install disk and the temp disk), `warning`, `error`, `end` (`installer/events.py`). Messages are ids with parameters;
  `installer/text/en.json` holds their English text. The human-readable log goes to `<temp>/logs/`.
- Exit codes: 0 done, 1 failed, 2 bad command line, 3 cancelled. The window cancels with Ctrl+Break to the
  installer's process group.
- Each step records a key over its inputs (runner.py). A step with the recorded key and intact output is skipped, so
  resume and update are one rule; output kept from another release is re-hashed first.
- Peak space on the install disk is about 36 GiB, not 22: the extraction copies both Program NCAs (16.3 GiB) next to
  the merged RomFS (15.9 GiB) before it deletes them. The check computes the exact figure.
- Window (`python -m installer.gui`, `installer/gui.py` draws, `installer/guilogic.py` decides): form (game files and
  install sections, the explanations under More details, the share notice next to Start) in the Sun Valley ttk theme
  (`installer/vendor/sv_ttk/`, the platform theme when it does not load), step list with progress, space line,
  collapsible log, Cancel (Ctrl+Break to the CLI's process group, then it waits for the exit), finish screen with Open
  folder. English, Russian, Brazilian Portuguese, Simplified Chinese, German, French, Spanish, Italian, Dutch, Japanese,
  Korean or Vietnamese (`guilogic.UI_LANGUAGES`), chosen from the Windows display language (every Chinese, zh-TW and zh-HK
  included, gives Simplified Chinese; pt-PT and languages without a catalog give English), switchable in the window;
  every sentence is an id in `installer/text/<lang>.json`. The game language starts as the window's when the game has
  it; a Chinese or Korean window still starts with English, because that game text needs the Switch shared fonts,
  which the setup extracts only from a firmware folder. A folder with
  `totk-install.json` needs only the folder. `--selftest [--shots DIR]` builds every screen in every language and
  closes itself. The window is not stretched on a display whose scale is the system DPI: `installer/dpi.py` makes the
  process system DPI aware before Tk starts, Tk then draws the fonts at the display's scale and `dpi.px` sizes the
  paddings and wrap widths with it; the launcher does the same for its error box.
- `tests/installer_gui_test.py`: event model, form, catalogs, cancel, the display scale, the self-closing window and
  one end-to-end run of the CLI in `--verify` mode (needs `build/install-test` and `build/extracted/v121`; see its
  docstring).
- `tests/installer_test.py`: bookkeeping with fake steps. `tests/installer_e2e.py`: a dev-mode run with the files of
  `config.local.toml`.

## Release layout

The unpacked release; `tools/make_release.py` assembles it and `--zip` packs it:

```
TotK-Setup.exe        starts python/pythonw.exe -m installer.gui (installer/launcher/launcher.c, no console); the
                      rest is what the Kit step copies into the install folder's build-kit/
installer/            the installer: steps, CLI, window, text catalogs (text/<lang>.json), Sun Valley theme (vendor/)
python/               Python 3.14.9 embeddable + numpy, lz4, cryptography, cffi, pycparser (+ tkinter for the window)
recomp/, tools/       the lifter and the build, extraction and shader scripts the steps run (copied from the repo)
llvm/                 llvm-mingw, x86_64-only subset (Apache-2.0 with LLVM exception; mingw-w64 parts permissive)
runtime/              libtotkrt.a, libtotkrt-v2.a and the headers the generated code and modules.c/romfs.c/patches.c
                      include
bin/                  totk_xlate.exe, hactool.exe, SDL3.dll, libopus-0.dll, ninja.exe
data/                 shader_list.tsv (MacNativeGames, MIT); pgo-<ver>.profdata + .json, the execution profile an
                      update's code and the runtime libraries compile with (pgo.md)
THIRD_PARTY_NOTICES.md
totk.ini.example, VERSION  the default ini; the release string (the repository's VERSION plus the commit)
```

- SDL3 comes from the upstream release, not MSYS2: MSYS2's DLL imports the LGPL libiconv.
- Every bundled third-party piece gets a row in `THIRD_PARTY_NOTICES.md`.
- The release contains no code, data, text or assets of the game; `make_release.py` runs `tools/check_content.py` over
  the folder before it finishes. The execution profiles name lifted functions by address (`f_<address>`) and hold
  branch counts and control-flow hashes of the generated C.

## Switch system fonts

Simplified Chinese, Traditional Chinese and Korean text needs the Switch system fonts (`0-standard.bfttf` and the other
nn::pl shared fonts). The game does not ship them. Without them it exits before its first frame in those languages
(`rt_fatal` in `runtime/ov_system.c`). Supply them from your own console, in either way:

- Give the setup the firmware folder (`--firmware DIR`, or the window's firmware field); the Fonts step extracts them to
  `shared-fonts/` in the install folder.
- Run `python tools/extract_fonts.py --firmware <dir>` with `.venv-py314` and the keys from `config.local.toml`, or
  point `TOTK_SHARED_FONTS` at a folder that holds the extracted fonts.

## Linux release

`tools/make_release_linux.py` builds the same setup for Linux and packs it as `TotK-Setup-x86_64.AppImage` (the static
type-2 runtime: no libfuse2 needed on the host). The player makes it executable and starts it; on a Steam Deck, from
Desktop Mode. The command-line setup needs the desktop session's display (`DISPLAY` or `WAYLAND_DISPLAY`) because preparing the
shaders opens a window; the check step fails at once without it. Building the release also needs `make` and `pkg-config`. The bundled Tcl/Tk 9.0.4 is rebuilt with
Xft against the sniper sysroot so Russian text uses system TrueType fonts. The setup builds the game into the folder they pick, as on Windows, and the game is `totk` there with
`libSDL3.so.0` beside it. The folder inside the AppImage:

```
AppRun                starts python/bin/python3 -m installer.gui (no bytecode written into the read-only mount)
totk-setup.desktop, totk-setup.png
installer/, recomp/, tools/, data/, licenses/, THIRD_PARTY_NOTICES.md, totk.ini.example, VERSION   as on Windows,
                      the execution profiles in data/ included (make_release_linux.py --no-pgo leaves them out)
python/               python-build-standalone 3.14 (with tkinter) + the installer's packages; a .pth puts the folder,
                      tools/ and recomp/ on sys.path
llvm/                 LLVM 23 (clang, lld, llvm-ar) and llvm/sysroot: the files of the Steam Runtime 3 "sniper" SDK the
                      game's compile and link read (about 130 files)
runtime/              libtotkrt.a, libtotkrt-v2.a, headers, the install-side sources, totk.png; deps/ with the Vulkan
                      headers, VMA and a static zstd
bin/                  totk_xlate, hactool, ninja, libSDL3.so.0
```

- What we compile is built against the sniper sysroot (glibc 2.31): the game, hostcheck, hactool and the translator
  need no newer glibc. The game links Opus, libvpx, zstd and libstdc++ statically and needs only glibc, the system's
  Vulkan loader and the SDL3 beside it. The setup itself needs glibc 2.34 (Ubuntu 22.04, Debian 12, Fedora 35,
  SteamOS 3): the official LLVM binaries and the `cryptography` wheel are built against it. `make_release_linux.py`
  checks every ELF file in the folder against that floor (`check_glibc`), and the setup's check step stops with one
  message on an older system.
- The setup's temp folder is `.setup-temp` inside the install folder (`--temp` changes it): the AppImage is mounted
  read-only, and a Steam Deck's `/home` is often too full for the generated C while the game goes to the SD card.
- The game keeps Mesa's shader cache in `mesa-cache` beside `totk` unless `MESA_SHADER_CACHE_DIR` is set, for the
  same reason: RADV fills its default folder in `~/.cache` up to 1 GB.
- The window follows `LANG` for English or Russian, cancels through SIGTERM to the CLI's process group (the CLI handles
  it as Ctrl+Break on Windows) and opens the finished folder with `xdg-open`.
- Requirements beyond Windows': Linux 6.7 or later (the write watch, `docs/building.md`) and glibc 2.34.
- Building the release needs one game version extracted and lifted (`tools/extract.py`, `recomp/gen.py`, either
  version): the runtime library includes the generated `layout.h`, whose shared part (`MOD_COUNT`, `MOD_MAIN_BASE`)
  is the same for both. `tools/make_release.py` takes `generated/v121`, else `generated/v143`.

## RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs the release for the player: it downloads the Windows zip or the
AppImage, unpacks it into its game folder (the AppImage too: it starts AppRun from the unpacked folder) and reads
`recomplauncher.json` at its top. `tools/make_release.py` and `tools/make_release_linux.py` copy that file from the
repository's root; the copy in the repository alone does nothing.

- **Setup**: the launcher asks for the base game, the update, `prod.keys` and, optionally, the firmware folder, then runs
  `recomplauncher.cmd` (Windows) or AppRun `--launcher-prepare` (Linux) with no window. The launcher runs the first
  name in `prepare.program` that its folder holds, so only the Windows zip ships `recomplauncher.cmd`: in the unpacked
  AppImage it would win over AppRun and run under Proton. Both run
  `installer/recomplauncher.py`, which runs the command-line setup on `game/` inside the release folder and prints
  `progress <share> <text>` lines, the warnings and the error, and `wrong-input <input> <reason>` for a file the check
  refuses. The ticked options add `--dlss` and `--fsr` (NVIDIA or AMD GPUs on Windows, with their licenses shown).
- **Updates**: a new release unpacks over the folder and runs the setup again. `game/` is not a release file, so it
  stays; the setup's keys skip what is current, as an update from the window does. Without the game files picked again
  it works unless the new release has to extract again.
- **Language**: the launcher's Language setting writes `lang` into `game/totk.ini`; each setup run passes that language
  on, so the setup keeps it. Before the first install the system's language is used, as in the window. A first install
  accepts a `game/` that holds only `totk.ini` (the check's empty-folder rule).
- **Play**: the launcher starts the program the release ships, as its guide asks: `TotK-Setup.exe --play`
  (`installer/launcher/launcher.c`) or AppRun `--play`, which start `game/totk.exe` (`game/totk`) in its folder with
  the rest of the command line and exit with its exit code (2 when the game is not built). Its settings edit
  `game/totk.ini`; it backs up `game/profile/` and opens `game/logs/` and `game/mods/`. `folders.game` names `game/`,
  so with `keeps_copy` an update rebuilds from what the setup kept there without asking for the game files again.
- `tests/recomplauncher_test.py` checks the file against the setup (paths, input ids, arguments, ini keys, languages)
  and the event translation. The launcher's schema is at https://recomplauncher.com/schema/recomplauncher.json.

## Constraints

- The installer steps contain no Win32 calls; only the window's DPI awareness (`installer/dpi.py`) is Windows-only, and
  it does nothing elsewhere. Linux runs the same steps with its own compiler ("Linux release").
- The keys file path is passed to the tools; key values never appear in the UI, logs or files.
- The window is a front end over the CLI (`python -m installer --base ... --update ... --keys ... --lang ... --dest
  ...`), which prints one JSON progress event per line. Tests and CI use the CLI.
- Paths may hold any Unicode characters (a Cyrillic user name puts the temp and install folders under it). Every exe
  the setup runs or builds reads its arguments and paths as UTF-8 through an `activeCodePage` manifest: hactool
  (our patch, [building.md](building.md)), totk.exe (`runtime/totk.rc`), ninja (upstream). The Python steps write
  their files and logs as UTF-8, and `build_game.py` quotes paths with spaces on its Ninja command lines.
- A game file whose data fails its hash checks or ends early stops the setup with `check.input_damaged`, which names
  the file and asks to copy it again (`extract.DamagedFile`). A failed merge checks the base Program NCA alone to tell
  which file is damaged.
- Unsigned exe: SmartScreen warns on first start.
- NSZ and XCZ input (game files compressed by the nsz tool: NCAs stored as NCZ, their sections decrypted and
  compressed with zstd): the check step tells them by their content, not their name (an NSP or XCI holding NCZ files),
  so the file dialog has one filter for all four. It unpacks each into `<temp>/unpacked/<base|update>.nsp`
  (`tools/ncz.py`), an NSP of the NSZ's files or of the XCZ's secure partition, and the extraction reads that.
  Unpacking encrypts the sections again, so every NCA comes back byte for byte, and checks each against the hash its
  name carries; a mismatch is `check.input_damaged`. It needs the unpacked size free in the temp folder (checked
  first), runs at about 500 MB/s, and an interrupted setup reuses a finished NSP of the same file. The extract step
  deletes the folder when it is done. An XCZ update is refused like an XCI one.

## Later

- Re-warm the driver cache on start after a move, GPU or driver change.
- Per-monitor DPI in the setup window: Tk 9 has none, so a display whose scale differs from the primary one still gets
  the window stretched.
