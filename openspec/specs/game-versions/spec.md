# game-versions Specification

## Purpose
Which game updates the port builds (1.1.0, 1.2.1, 1.4.3), how the tools name a version, how a built `totk.exe` knows
its game version and shows it, and what differs per version at the level of whole files (patch tables, profile folder,
game languages). Identifying an update by its hash and extracting it are `game-extraction`'s; the patch-file format and
the content of each patch set are `recompiler`'s; version restrictions of single features (free camera, direct mouse,
upscalers) are owned by the capability of that feature; the installer's other steps are `installer`'s.

## Requirements

### Requirement: Updates the installer builds
The installer SHALL build only from an update identified as 1.1.0, 1.2.1 or 1.4.3 and stop with the error
`check.update_wrong_version` for any other identified or unidentified update.

#### Scenario: A 1.1.2 update
- **WHEN** the check step identifies the update as 1.1.2, or as no known version
- **THEN** the install stops with `The update is version <found>; this release takes 1.2.1 / 1.4.3 / 1.1.0.`

### Requirement: Version tags
The tools SHALL name a game version by the tag `v` followed by the digits of its display version (`v110`, `v121`,
`v143`, and `v0` for the 1.0.0 base game in the extraction), in build folders, generated folders, extracted folders and
patch table names.

#### Scenario: 1.4.3
- **WHEN** a 1.4.3 game is extracted and built
- **THEN** `tools/extract.py` writes it to `<work dir>/extracted/v143` (`build/extracted/v143` without a
  `config.local.toml` work dir), `tools/build_game.py --version v143` reads `generated/v143` and writes `build/v143`
  by default, and its patch table is `recomp/patches-v143.txt`

### Requirement: Default version of the build tools
`tools/build_game.py`, `tools/make_romfs_patches.py`, `tools/prepare_shaders.py` and `tools/package_build.py` SHALL use
`v121` when `--version` is not given.

#### Scenario: No version argument
- **WHEN** `tools/build_game.py` runs without `--version`
- **THEN** it builds `generated/v121` into `build/v121`

### Requirement: Patch table per version
The installer SHALL lift the game with `recomp/patches-<tag>.txt` of the identified update, and the table is part of the
lift step's key.

#### Scenario: Install of 1.1.0
- **WHEN** the installer builds from a 1.1.0 update
- **THEN** the lift uses `recomp/patches-v110.txt`

### Requirement: Patch sets differ between versions
Each version's patch table SHALL declare its own sets: the 1.4.3 table has the sets `fade`, `zstd`, `report`, `qstamp`,
`shutter` and `freecam`, which the 1.1.0 and 1.2.1 tables lack, and lacks their `cursor`, `gears` and `pooloff` sets.

#### Scenario: Reading the tables
- **WHEN** the `set` lines of `recomp/patches-v110.txt`, `recomp/patches-v121.txt` and `recomp/patches-v143.txt` are
  compared
- **THEN** 1.1.0 and 1.2.1 declare the same set names and 1.4.3 differs by exactly those nine sets

### Requirement: Expected hashes chosen by version
Without `--expected`, `tools/build_game.py` SHALL read the ExeFS hashes from
`tools/data/expected-v<display version>.json` of its `--version` and stop with
`no expected hashes known for <version>; pass --expected` for a version tag it does not know.

#### Scenario: Unknown tag
- **WHEN** `tools/build_game.py --version v999 --no-romfs` runs without `--expected`
- **THEN** it stops with `no expected hashes known for v999; pass --expected`

### Requirement: Game version compiled into the build
`tools/build_game.py` SHALL write `rt_game_version` into `modules.c` as the digits of the display version of its
`--version` (100, 110, 112, 121 or 143 for the tags of `DISPLAY_VERSIONS`), or 0 for a tag it does not know.

#### Scenario: 1.2.1 build
- **WHEN** `tools/build_game.py --version v121` writes `modules.c`
- **THEN** it has `const int rt_game_version = 121;`

### Requirement: ExeFS of the build's version required at start
`totk.exe` SHALL log `FATAL: loader: <path> has SHA-256 <hash>, expected <hash>` and exit with code 70 when an ExeFS
file it loads differs from the hash its build took from the expected file, and log `FATAL: loader: cannot read <path>
(extract the game first: tools/extract.py)` and exit with code 70 when the file is missing.

#### Scenario: ExeFS of another version
- **WHEN** a 1.4.3 build is pointed at a 1.2.1 ExeFS folder
- **THEN** the log has the `FATAL: loader: ... has SHA-256 ...` line, followed by the fatal handler's further lines,
  and the process exits with code 70

### Requirement: Versions in the log
`totk.exe` SHALL write `[host] version: TotK Recomp <port version>, game <x.y.z>` to its log at start, before the
restart wait and the crash hook.

#### Scenario: Start of a 1.4.3 build
- **WHEN** a 1.4.3 build starts
- **THEN** its log has `[host] version: TotK Recomp <port version>, game 1.4.3`

### Requirement: Versions in the menu and the overlay
The settings menu's title line and the full view of the performance overlay SHALL show the port version and the game version, in the
English menu as `TotK Recomp <port version>, game <x.y.z>`.

#### Scenario: Screenshot for a bug report
- **WHEN** the player opens the menu (F1), or switches the performance overlay (F10) to its full view, on a 1.1.0
  build in English
- **THEN** the text `TotK Recomp <port version>, game 1.1.0` is shown

### Requirement: Versions in the loading window
On Windows, the loading window SHALL show the port version and the game version.

#### Scenario: Windows start
- **WHEN** the loading window is drawn on Windows in English
- **THEN** it shows `v<port version>` and `game <x.y.z>` on one line

### Requirement: Port version from the VERSION file
`tools/build_game.py` SHALL compile the stripped contents of `VERSION` at the root of the tree it runs from as the port
version, or `unknown` when that file does not exist.

#### Scenario: No VERSION file
- **WHEN** a build runs in a tree without `VERSION`
- **THEN** the log line of the built exe has `TotK Recomp unknown`

### Requirement: Profile folder per version in a source build
`tools/build_game.py` SHALL make `build/profile` the default save profile folder of a `v121` build and
`build/profile-<tag>` the default of any other version, unless `--profile` names another.

#### Scenario: 1.4.3 source build
- **WHEN** `tools/build_game.py --version v143` runs without `--profile`
- **THEN** `modules.c` names `build/profile-v143` (absolute) as `rt_default_profile`

### Requirement: Changing the update rebuilds the install
When the installer's check identifies another update than the recorded one (1.2.1 when none is recorded), it SHALL log
`check: update <found> (recorded <old>)`, record the new version and run the extract, lift, compile and prepare steps
again.

#### Scenario: 1.2.1 install given a 1.4.3 update
- **GIVEN** an install recorded as 1.2.1
- **WHEN** the installer runs with a 1.4.3 update file
- **THEN** it records 1.4.3 and runs extract, lift, compile and prepare again

### Requirement: Old 1.1.1 records read as 1.1.0
When an install's state records the update as `1.1.1`, the installer SHALL treat it as 1.1.0, re-key the recorded
extract step under the 1.1.0 expected file and log `state: the update recorded as 1.1.1 is 1.1.0`.

#### Scenario: Install made before 0.3.1
- **GIVEN** an install whose state names version `1.1.1`
- **WHEN** a newer installer runs on it
- **THEN** the install is handled as 1.1.0 and its extraction is kept if it still matches

### Requirement: Installs without a recorded version are 1.2.1
The installer SHALL treat an install whose state records no game version as 1.2.1.

#### Scenario: Install from before 1.4.3 support
- **GIVEN** a state file without a `version`
- **WHEN** the installer reads which update the install is built from
- **THEN** it uses 1.2.1

### Requirement: Game languages per version
The settings menu SHALL offer Brazilian Portuguese (`pt-BR`) as a game language only on a 1.4.3 build, and the
other fourteen game languages on every version.

#### Scenario: 1.2.1 build
- **WHEN** the player opens the game language row on a 1.2.1 build
- **THEN** `pt-BR` is not offered

## Open Questions
- `config.example.toml` says of the updates "1.4.3 and 1.2.1 are supported", but the installer (`installer/layout.py`
  `SUPPORTED`), `tools/make_romfs_patches.py` (`--version` choices) and `recomp/patches-v110.txt` support 1.1.0 too; the
  help texts of `tools/package_build.py` and `tools/pgo.py` also name only v121 and v143. Update those texts?
- `tools/data/expected-v1.1.2.json` and the `v112` entry of `DISPLAY_VERSIONS` in `tools/build_game.py` let
  `tools/extract.py` identify and extract a 1.1.2 update into `extracted/v112`, but there is no
  `recomp/patches-v112.txt` and the installer refuses 1.1.2. Is a 1.1.2 source build meant to work, or should the
  extraction refuse it?
- `DISPLAY_VERSIONS` in `tools/build_game.py` maps `v0` to 1.0.0, which compiles `rt_game_version = 100`, and
  `docs/building.md` speaks of "a build of 1.0.0 itself", yet there is no `recomp/patches-v0.txt` and the README lists
  only the updates. Is a 1.0.0 build supported?
- Saves: README.md and docs/installer.md say 1.2.1 and 1.4.3 saves carry over between them, while docs/building.md
  says "Saves load on any of them" (1.1.0 included) and docs/architecture.md "on either". No code in the repository
  converts saves (the game does); which versions' saves are a contract, and does a 1.1.0 save load on 1.2.1 or 1.4.3?
- A source build keeps 1.2.1 saves in `build/profile` and other versions' in `build/profile-<tag>`
  (`tools/build_game.py` main), while the installer keeps one `profile/` across versions. Should a source build share
  the profile between 1.2.1 and 1.4.3 too, as the carry-over claim suggests?
- The installer's extract step only warns (`warn.npdm_differs`, installer/steps.py `Extract.run`) when the update's
  `main.npdm` differs from the expected file, and `tools/extract.py` `report_npdm` only reports it, but the build
  compiles the expected `main.npdm` hash into `rt_exefs_sha256` and `runtime/boot.c` `check_npdm` reads it through
  `ldr_read_verified`, which is fatal on a mismatch. Should the runtime skip the hash of `main.npdm`, or should the
  extraction refuse such an update?
- `rt_game_version` is 0 for a tag outside `DISPLAY_VERSIONS` (built with `--expected`), and the log, menu and loading
  window then show game 0.0.0 while `RT_V143` (`runtime/host.h`) is false. Is such a build meant to run?
