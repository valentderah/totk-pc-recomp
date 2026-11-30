# installer Specification

## Purpose
TotK-Setup as the code runs it today: the command line (`python -m installer`), its events and exit codes, the step
runner's skip and rerun rule, the twelve steps' checks and outputs, the DLSS and FSR 4 downloads, the update over an
existing install, the window (`installer.gui`) with its languages and rebuild mode, and the launcher exe. Reading the
player's game files is `game-extraction`'s, the shader and layout tools the steps run are `shader-pipeline`'s and
`display`'s, the compile is `native-build`'s, release packaging is `release`'s, and what the game does with mods and the
rebuild trigger is `mods`'s, and which updates are supported is `game-versions`'s.

## Requirements

### Requirement: Exit codes of a run that reaches the step runner
Once the state file is read and the steps start, the command line SHALL emit an `end` event with the run's result and exit with code 0 for `ok`, 1 for `failed` and 3 for `cancelled`, except for a `SystemExit` raised inside the runner (dev mode: `tools/shader_list.py` on a shallow `refs/MacNativeGames` clone), which ends the process with code 1 and no `end` event.

#### Scenario: Finished install
- **WHEN** every step runs or is skipped without an error
- **THEN** the last event is `{"type": "end", "result": "ok", ...}` and the exit code is 0

#### Scenario: Failed step
- **WHEN** a step raises an install error with a message id
- **THEN** an `error` event carries that id, its parameters and the step id
- **AND** the `end` event has `result` `failed` and the exit code is 1

#### Scenario: Unexpected exception in a step
- **WHEN** a step raises an exception that is not an install error
- **THEN** the `error` event has the id `internal` with the exception's name and text, and the exit code is 1

#### Scenario: Shallow shader list history in dev mode
- **WHEN** a repository run computes the `prepare` key and `refs/MacNativeGames` is a shallow clone
- **THEN** the process exits with code 1 and its message on stderr, and no `error` or `end` event is emitted

### Requirement: Bad command line exits with code 2
When argparse rejects the command line (an unknown option, a missing `--dest`, an option without its value), the command line SHALL emit one `error` event with the id `cli.usage` and the parser's message as the `detail` parameter, and exit with code 2.

#### Scenario: No install folder
- **WHEN** `python -m installer --lang en-US` runs without `--dest`
- **THEN** stdout has an `error` event with `"id": "cli.usage"`
- **AND** no `start` or `end` event follows and the exit code is 2

### Requirement: An unreadable state file stops the run before any step
When `totk-install.json` in the install folder cannot be read, is not a JSON object of the expected field types, or has a `format` newer than 1, the command line SHALL emit an `error` event (`state.unreadable` or `state.newer_format`) and an `end` event with `result` `failed`, and exit with code 1 before any step.

#### Scenario: Newer format
- **WHEN** the state file has `"format": 2`
- **THEN** the error id is `state.newer_format` with the file's path
- **AND** no `start` event is emitted

### Requirement: Cancel while the steps run
A cancel that reaches the command line while the step runner runs (Ctrl+C, or SIGTERM and on Windows Ctrl+Break, which it handles as Ctrl+C) SHALL end the run with `result` `cancelled` and exit code 3, the tool process tree a step runs being killed.

#### Scenario: Window cancels during the lift
- **WHEN** the window sends Ctrl+Break to the CLI's process group during `lift`
- **THEN** the log has `cancelled during lift`
- **AND** the steps that finished before stay recorded in `totk-install.json`

### Requirement: Events on stdout and the log
The command line SHALL write one JSON object per line on stdout with a `type` and `t`, the seconds since start (`start`, `plan`, `step`, `progress`, `space`, `warning`, `error`, `end`), and write each event to `<temp>/logs/install-<date>-<time>.log`, `step`, `progress`, `warning` and `error` events as English text from `installer/text/en.json` and the others as JSON.

#### Scenario: Start event
- **WHEN** a run starts
- **THEN** the `start` event carries the release, the mode, the install folder, the log path and the step ids in order

#### Scenario: Skipped step
- **WHEN** a step is not run
- **THEN** its `step` event has `"state": "skipped"` and the reason `current` or `not_needed`

### Requirement: Install, resume and update modes
The runner SHALL call a run `install` when the folder has no `totk-install.json`, `resume` when the recorded release equals this release, and `update` otherwise.

#### Scenario: Newer setup on an install
- **WHEN** a setup of another release runs on a folder whose state records an older release
- **THEN** the `start` event has `"mode": "update"`

### Requirement: Skip rule for recorded steps
The runner SHALL skip a step, with the reason `current`, when `totk-install.json` records it with the key computed for this run and the step's own cheap check of its output passes; `check` and `cleanup` and the steps the run forces always run.

#### Scenario: Rerun after a finished install
- **WHEN** the same setup runs again on a finished install with the same game files
- **THEN** `extract` is skipped as `current` while `check` and `cleanup` run

#### Scenario: Output removed
- **WHEN** the recorded `totk.exe` was deleted
- **THEN** the `compile` step runs again although its key is unchanged

#### Scenario: Input changed upstream
- **WHEN** a step's key differs from the recorded one, because the key includes the keys of the steps it reads from
- **THEN** the step runs

### Requirement: The lift runs only when the compile runs
The runner SHALL not run a transient step (the `lift`, whose output lives in the temp folder) when the step after it does not run, giving it the skip reason `not_needed`.

#### Scenario: Lift key changed, compile current
- **GIVEN** the lift's record differs and the compile's record and output are current
- **WHEN** the plan is made
- **THEN** `lift` is skipped as `not_needed`

### Requirement: Finished steps are recorded after each step
After each step that runs, other than `check` and `cleanup`, the runner SHALL record in `totk-install.json` the step's key, the release, the finish time, the seconds and the step's own fields, replacing the file through a temporary file, and write the run's release into it only when every step finished.

#### Scenario: Resume after a failure
- **GIVEN** a run failed in `compile` after `extract` and `lift` finished
- **WHEN** the setup runs again with the same inputs
- **THEN** `extract` is skipped as `current` and the run goes on from the steps not recorded with the current key

### Requirement: Output kept from another release is checked in full
In the `check` step the runner SHALL run the full check (`Step.verify`) of every step it would skip whose record another release wrote, or of every such step with `--verify`, and plan a step that fails it to run, with a `warning` event `state.output_changed`.

#### Scenario: RomFS damaged since the last release
- **GIVEN** an update run whose recorded `extract` comes from an older release
- **WHEN** the SHA-256 of `romfs/romfs.bin` differs from the expected one
- **THEN** the warning `state.output_changed` names `extract` and the step runs

### Requirement: Another update file builds again from it
When the extraction will run and the update the `check` step identifies by hash is not the recorded one (1.2.1 when none is recorded), the `check` step SHALL record the new version, compute the keys again and force `extract`, `lift`, `compile` and `prepare` to run.

#### Scenario: From 1.2.1 to 1.4.3
- **GIVEN** an install recorded as 1.2.1
- **WHEN** the setup runs with the 1.4.3 update
- **THEN** the extraction, lift, compile and preparation run again and `profile/` stays

### Requirement: A fresh install needs an empty folder
In `install` mode the `check` step SHALL stop with `check.dest_not_empty` when the install folder holds anything other than the run's own temp folder or a folder that holds it, and with `check.dest_not_folder` when the path is a file.

#### Scenario: Folder with files
- **WHEN** a first install targets a folder that holds a file
- **THEN** the run fails with `check.dest_not_empty` before the `kit` and `extract` steps

### Requirement: The game language is required and known
The `check` step SHALL take the language from `--lang`, else from the recorded install, and stop with `check.lang_missing` when there is none and with `check.lang_unknown` when it is not one of the game's language codes.

#### Scenario: Resume without --lang
- **WHEN** a run on a recorded install gives only `--dest`
- **THEN** the recorded language is used

### Requirement: Host checks before writing
The `check` step SHALL build and run the host check with the layout's clang (the bundled one in a release) and stop when the CPU is below x86-64-v2 (`check.cpu_too_old`), when there is no Vulkan loader or device, or when no device offers Vulkan 1.3 (`check.vulkan_too_old`), choosing the `v3` build with x86-64-v3 and the `v2` build otherwise.

#### Scenario: CPU without AVX2
- **WHEN** the host has x86-64-v2 and not x86-64-v3
- **THEN** the steps build and record the `v2` level

#### Scenario: Old GPU
- **WHEN** every Vulkan device reports an API version below 1.3
- **THEN** the run fails with `check.vulkan_too_old`, listing the devices and their versions

### Requirement: Space check
The `check` step SHALL emit a `space` event with the bytes needed and free on the install disk and the temp disk, counting the temp need on the install disk when both are one disk, and stop with `check.disk_space` when a disk has less free than needed.

#### Scenario: Too little space
- **WHEN** a first install's estimate exceeds the free bytes on the install disk
- **THEN** the run fails with `check.disk_space` and the needed and free sizes in GB

### Requirement: Input files are checked before the extraction
When the extraction will run, the `check` step SHALL stop when the base, update or keys path is missing (`check.inputs_needed`, `check.input_missing`), the update is not an NSP or NSZ (`check.update_not_nsp`), or the update is not one of 1.1.0, 1.2.1 and 1.4.3 by hash (`check.update_wrong_version`).

#### Scenario: XCI as the update
- **WHEN** the update path is an XCI or XCZ file
- **THEN** the run fails with `check.update_not_nsp`

#### Scenario: Unsupported update
- **WHEN** the update's ExeFS matches none of the supported versions
- **THEN** the run fails with `check.update_wrong_version` naming what was found and `1.2.1 / 1.4.3 / 1.1.0`

### Requirement: Mod stages of the lift cost the mods, not the install
The `lift` step SHALL turn a failure of the mods' cheat, ExeFS patch or plugin stage into a `warning` event (`warn.cheats_skipped`, `warn.exefs_skipped`, `warn.plugins_skipped`), drop that stage's status files and lift without it, and fail with `lift.failed` when the lift with the game's own patch file fails.

#### Scenario: ExeFS stage fails
- **WHEN** `tools/exefs_patches.py` exits with an error during the lift
- **THEN** a `warn.exefs_skipped` warning names its log and `build-cache/exefs.status` and `exefs.data` are removed
- **AND** the run goes on to `compile`

### Requirement: The lift key follows the mods' code files, not their order
The `lift` step's key SHALL fingerprint the content and the path under `mods/` of each mod's cheat files, ExeFS patch files and `subsdk*` plugins, and not the mod order or switches.

#### Scenario: Renamed mod folder
- **WHEN** a mod folder with an ExeFS patch file is renamed
- **THEN** the lift key changes and the lift and compile run again

#### Scenario: Order changed
- **WHEN** only `mods_order` changes in `totk.ini`
- **THEN** the lift key is unchanged

### Requirement: Plugin lift rounds
With mod plugins, the `lift` step SHALL repeat the lift with the plugins, a build of `totk.exe` and the plugin service run at most four times in all, adding each round the main addresses `tools/exefs_plugins.py` names as `entry main` lines, and stop early when a round fails or finds no new address.

#### Scenario: Init calls into the middle of a function
- **WHEN** the first round's service run names an address of main the lift has no function start for
- **THEN** a second round lifts with that address as an `entry` line

### Requirement: A stale plugin rebuilds the lift and the compile
When `build-cache/plugins.stale` is not empty, the runner SHALL treat the `lift` and `compile` steps as not current, and the `lift` step removes that file when it runs.

#### Scenario: Game marked a plugin stale
- **GIVEN** the game wrote a line into `build-cache/plugins.stale`
- **WHEN** the rebuild runs with unchanged mod files
- **THEN** `lift` and `compile` run again

### Requirement: Shader preparation does not follow the lift
The `prepare` step's key SHALL depend on the extraction, the runtime and toolchain fingerprint, the translator and the shader tools, and not on the lift's key, so a rebuild for mods keeps the prepared shaders.

#### Scenario: New code patch mod
- **WHEN** a rebuild runs for a new ExeFS patch file
- **THEN** `lift` and `compile` run and `prepare` is skipped as `current`

### Requirement: DLSS download
With `--dlss` on Windows and an NVIDIA RTX GPU among the host check's Vulkan devices, the `dlss` step SHALL download `nvngx_dlss.dll` 310.9.1 from NVIDIA's DLSS repository into the install folder after checking its size and SHA-256, keep a DLSS library with another hash that is already there (`warn.dlss_kept`), and warn on a failed download.

#### Scenario: No RTX GPU
- **WHEN** `--dlss` is given and no Vulkan device name holds both NVIDIA and RTX
- **THEN** the step only logs and records `skipped` `no_rtx`

#### Scenario: Failed download
- **WHEN** the download fails or the file's hash differs
- **THEN** a `warn.dlss_download_failed` warning is emitted, the run goes on, and the next run tries again

### Requirement: FSR 4 download
With `--fsr` on Windows, the `fsr` step SHALL download `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` of FSR SDK 2.4.0, check both sizes and SHA-256, and put them into the install folder when both pass, keeping libraries already there (`warn.fsr_kept`) and warning on a failed download (`warn.fsr_download_failed`).

#### Scenario: Second file fails
- **WHEN** the loader downloads and the upscaler download fails
- **THEN** neither file is put into the install folder and the next run tries again

### Requirement: Build kit on Windows
In a Windows release the `kit` step SHALL copy the release folder's items of `KIT_ITEMS` (all that `tools/make_release.py` writes but `TotK-Setup.exe`) into `<install>/build-kit` through `build-kit.new` and point the later steps at it, stopping with `kit.in_use` when the old kit cannot be replaced.

#### Scenario: Kit's own rebuild
- **WHEN** the setup runs from the install folder's `build-kit`
- **THEN** the kit is not copied again

#### Scenario: Dev mode or Linux
- **WHEN** the setup runs from a repository or from the Linux AppImage
- **THEN** the step installs no kit

### Requirement: Cleanup writes the language and the rebuild command
The `cleanup` step SHALL write `lang = <code>` into `totk.ini` (from `totk.ini.example` when the file is new) keeping its other lines, remove the temp folder's `check` and `unpacked` folders while keeping `gen` and `build`, stop with `cleanup.romfs_unreadable` when `romfs/romfs.bin` is not the verified image, and write `build-cache/rebuild.txt`.

#### Scenario: Existing ini
- **GIVEN** a `totk.ini` with an active `lang = ja` line and other settings
- **WHEN** the setup runs with `--lang de`
- **THEN** that line becomes `lang = de` and the other lines stay as they were

### Requirement: Rebuild command
`build-cache/rebuild.txt` SHALL hold one argument per line: from the Windows build kit `build-kit\python\pythonw.exe`, `-c`, the boot line, `build-kit`, `--root`, `build-kit`, `--rebuild`, `.`; in a release with `APPIMAGE` naming a file that file, `--rebuild` and the install folder; elsewhere the same eight lines with the Python (the running one in a repository, its `pythonw.exe` on Windows when there), the release folder and the install folder as absolute paths.

#### Scenario: AppImage
- **GIVEN** a release run where `APPIMAGE` names an existing file
- **WHEN** cleanup writes the command
- **THEN** its lines are the AppImage path, `--rebuild` and the install folder

### Requirement: Window language
Without `--lang`, the window SHALL start in the language of the display (Windows: the user's UI LANGID by its primary language, Brazilian Portuguese only for pt-BR, every Chinese as Simplified Chinese; elsewhere `LC_ALL`, `LC_MESSAGES` or `LANG`), English when the setup has no catalog for it, and take a missing text from English, then the id.

#### Scenario: Portugal's Portuguese
- **WHEN** the Windows display language is pt-PT
- **THEN** the window is in English

#### Scenario: Text missing in a catalog
- **WHEN** a window language's catalog lacks an id that `en.json` has
- **THEN** the window shows the English text

### Requirement: Window form
The window form SHALL ask only for the install folder when that folder has `totk-install.json`, else for the base, update and keys files and a game language, and start with the DLSS box ticked and the FSR box ticked only when Windows lists an AMD or Radeon display adapter.

#### Scenario: Update over an install
- **WHEN** the chosen folder holds `totk-install.json` and the file fields are empty
- **THEN** Start runs `python -m installer` with `--dest <folder>`, the language box's `--lang` and the ticked download options, without asking for the game files

### Requirement: Window rebuild mode
With `--rebuild <folder>` the window SHALL start the run on that folder at once when the form finds no problem (a readable `totk-install.json` there), start the game of the folder when the run ends `ok`, and otherwise offer a Start game button on its finish screen.

#### Scenario: Game started the rebuild
- **WHEN** `totk.exe` starts the command of `build-cache/rebuild.txt` and the run succeeds
- **THEN** the window starts `totk.exe` in the install folder and closes

### Requirement: Launcher
`TotK-Setup.exe` SHALL start `python\pythonw.exe -m installer.gui` from its own folder with that folder as the working folder, and show an error box in the display language and exit with code 1 when that Python is missing or cannot be started.

#### Scenario: Python folder missing
- **WHEN** `python\pythonw.exe` is not next to `TotK-Setup.exe`
- **THEN** an error box opens and the launcher exits with code 1

## Open Questions
- `installer/cli.py` (module docstring) and `docs/installer.md` "Command line" list the exit codes 0, 1, 2 and 3, but code before `run_steps` is outside every handler: an exception in `layouts.find` (a checkout without `VERSION`), `Reporter` (a log folder it cannot create) or `migrate_state` ends with a Python traceback, exit code 1 and no `end` event, a cancel there does not give code 3, and `--help` exits 0 without events. Inside `run_steps` the handlers catch `Exception` only, so the `sys.exit` of `tools/shader_list.py` `history` (dev mode, shallow clone, reached from `Prepare.key` through `shader_list_text`) also ends without an `end` event. Is that intended?
- `tests/installer_test.py` says "stdlib only" and `python tests/installer_test.py`, but it imports `installer.steps`, which imports `tools/ncz.py` (`cryptography`, `compression.zstd` of Python 3.14); `tests/run_all.py` runs it with `.venv-py314`.
- `installer/__init__.py` speaks of "the eight steps", `installer/steps.py` `all_steps` has twelve, and `docs/installer.md` "Setup steps" numbers eleven (PC prompts inside Prepare).
- `docs/mods.md` says the rebuild lifts again "up to four times" for a plugin init that calls into a function's middle; `installer/steps.py` `PLUGIN_ENTRY_ROUNDS = 4` counts the first lift, so at most three lifts are added.
- `docs/installer.md` "Linux release" says the window follows `LANG` for English or Russian, while `installer/guilogic.py` `ui_language_for_locale` maps every catalog language from `LC_ALL`, `LC_MESSAGES` or `LANG`.
- In rebuild mode the window builds the CLI command from its form, whose DLSS box starts ticked and FSR box follows the display adapters (`installer/gui.py`), so a rebuild started by the game may pass `--dlss` or `--fsr` that the original install did not; is that intended?
