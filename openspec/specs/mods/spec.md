# mods Specification

## Purpose
Player mods as the port takes them today: the scan of the mods folder, the load order and switches, RomFS files served
from mods and their conflicts, ExeFS code patches (.ips, .pchtxt) and exlaunch plugins built into the game and switched
at start, the rebuild the game starts at start for code files and code cheats the build lacks, and the texture heap
growth of HD texture packs. The Mods tab as UI is `settings-ui`'s, saving totk.ini is `settings`'s, cheat files and
which cheats wait for a rebuild are `gameplay-extras`'s, the resource size table merge and file access are
`host-runtime`'s, and the setup steps that build mods in (lift key, plugin rounds, rebuild window) are `installer`'s.

## Requirements

### Requirement: Mods folder location
The runtime SHALL scan the folder that `mods_dir` (TOTK_MODS_DIR) names when it is set and not empty, else the `mods` folder next to the game executable, and take each subfolder of it as one mod named after the subfolder.

#### Scenario: Default folder
- **GIVEN** `mods_dir` is not set and the folder `mods/Better Grass` exists next to the game executable
- **WHEN** the game starts
- **THEN** the mod list holds a mod named `Better Grass`
- **AND** the log has `mods: <n> folders in <folder>`

#### Scenario: No mods folder
- **WHEN** the scanned folder does not exist
- **THEN** the log has `mods: no folder <folder>`
- **AND** the mod list is empty

### Requirement: RomFS root search order
The scan SHALL take as a mod's RomFS root the first existing folder of `<mod>/romfs`, `<mod>/atmosphere/contents/0100F2C0115B6000/romfs`, `<mod>/contents/0100F2C0115B6000/romfs` and `<mod>/0100F2C0115B6000/romfs`, and look for `romfslite` in the same four places only when none of those exists.

#### Scenario: Atmosphere layout
- **WHEN** a mod holds only `atmosphere/contents/0100F2C0115B6000/romfs/x.bin`
- **THEN** that `romfs` folder is the mod's RomFS root

#### Scenario: TKMM romfslite
- **WHEN** a mod holds only `romfslite/k.bin`
- **THEN** `<mod>/romfslite` is the mod's RomFS root

#### Scenario: A romfs place beats romfslite
- **WHEN** a mod holds both `romfslite/` and `atmosphere/contents/0100F2C0115B6000/romfs/` with files
- **THEN** the Atmosphere `romfs` folder is the mod's RomFS root and `romfslite` is not read

### Requirement: The first existing RomFS place is the root even when empty
The scan SHALL end the RomFS root search at the first place that exists as a folder, even when that folder holds no file, so that a later place's files are not used.

#### Scenario: Empty romfs folder
- **GIVEN** a mod with an empty `<mod>/romfs` folder and no other part
- **WHEN** the mods folder is scanned
- **THEN** the mod has no RomFS files and its state is `empty`

### Requirement: ExeFS and cheats folder places
The scan SHALL take as a mod's ExeFS folder and as its cheats folder the first existing folder of `<mod>/<part>`, `<mod>/atmosphere/contents/0100F2C0115B6000/<part>`, `<mod>/contents/0100F2C0115B6000/<part>` and `<mod>/0100F2C0115B6000/<part>`, `<part>` being `exefs` or `cheats`.

#### Scenario: Cheats in the plain layout
- **WHEN** a mod holds `cheats/0123456789ABCDEF.txt` and nothing else
- **THEN** the mod's cheats folder is `<mod>/cheats` and the mod is usable as a cheats mod

### Requirement: Every mod folder is listed
The scan SHALL list each subfolder of the mods folder whatever it holds, up to 512 of them, leaving out with a log line one whose name or path is too long.

#### Scenario: main.npdm is no code
- **WHEN** a mod holds `romfs/l.bin`, `cheats/0123456789ABCDEF.txt` and `exefs/main.npdm`
- **THEN** the mod is listed, usable with its RomFS and cheats parts and without a code module

#### Scenario: Too many folders
- **WHEN** the mods folder holds more than 512 subfolders
- **THEN** the log has `mods: more than 512 folders in <folder>; the rest are left out`

#### Scenario: Name too long
- **WHEN** a subfolder's name does not fit the mod name's 255 characters
- **THEN** the log has `mods: <name>: name too long, left out` and the mod is not listed

### Requirement: Each mod's state is logged
The scan SHALL log for each listed mod one line `mods: <name>: <on or off>, <parts>, <state>` with the note of its first unusable ExeFS patch file when it has one.

#### Scenario: Folder without game files
- **WHEN** a mod folder holds no RomFS file, no ExeFS patch, no code module and no cheat file
- **THEN** the mod is listed with the state `empty`
- **AND** its log line has `no files`

### Requirement: Load order from mods_order
The scan SHALL order the mods by the `|`-separated names of `mods_order` (TOTK_MODS_ORDER), top first, and place the folders that list does not name below the named ones, sorted by name.

#### Scenario: Partly named order
- **GIVEN** folders `A`, `B`, `C` and `D` and `mods_order = B|A|Gone`
- **WHEN** the mods folder is scanned
- **THEN** the order is `B`, `A`, `C`, `D`

### Requirement: Only switched-on mods without a problem are used
The runtime SHALL serve a mod's RomFS files, read its cheat files and switch on its ExeFS patch sets only when at start the mod is not named in `mods_disabled` (TOTK_MODS_DISABLED) and its state has no problem, a switched-off mod staying listed.

#### Scenario: Switched off
- **GIVEN** `mods_disabled = C` and a RomFS mod folder `C`
- **WHEN** the game starts
- **THEN** `C` is listed as off and none of its files is served

#### Scenario: Problem keeps a switched-on mod out
- **GIVEN** a switched-on mod with RomFS files and an ExeFS patch file for the game's build id that no status line lists
- **WHEN** the game starts
- **THEN** none of its RomFS files is served

### Requirement: Mod list changes apply at the next start
A change of the mod order or of a mod's switches through the mod list SHALL set `mods_order`, `mods_disabled` and `mods_no_code` from the whole list and take effect only at the next start, the running game keeping the files, data and code it started with.

#### Scenario: Move a mod up
- **GIVEN** the order `B`, `A`, `C` and `mods_order = B|A|Gone`
- **WHEN** `A` is moved up
- **THEN** `mods_order` becomes `A|B|C`, without the name of the missing folder
- **AND** the mod list reports a change against the start

#### Scenario: Switch a mod on
- **GIVEN** `mods_disabled = C`
- **WHEN** `C` is switched on
- **THEN** `mods_disabled` becomes empty

### Requirement: Folder names with a bar are unusable
A mod folder whose name holds `|` SHALL be listed as unusable and be left out of the three keys the mod list sets.

#### Scenario: Bar in a Linux folder name
- **WHEN** a folder named `a|b` is in the mods folder
- **THEN** the mod is listed and not used, its problem "its folder name holds '|', which the order list uses; rename the folder"
- **AND** the `mods_order` the mod list sets does not hold its name

### Requirement: Higher mod wins a RomFS file
When two used mods give the same RomFS path, the runtime SHALL serve the file of the mod higher in the order and count the other mod's file as overridden.

#### Scenario: Two mods replace one file
- **GIVEN** used mods `X` above `Y`, both with `romfs/<path>`
- **WHEN** the game opens `<path>`
- **THEN** it reads the bytes of `X`'s file
- **AND** `Y`'s line `mods: Y: <n> files served (...), <o> overridden, ...` counts the file in `overridden`
- **AND** the log has `mods: X: overrides Y at 1 files`

### Requirement: Mod files win over the port's RomFS overlays
A used mod's RomFS file SHALL be served in place of a file of the same path from the `romfs_mods` manifest overlay or from the port's own RomFS folders.

#### Scenario: Mod over the port's patch folder
- **GIVEN** a used mod with a file at a path the port's own RomFS folder also holds
- **WHEN** the game opens that path
- **THEN** it reads the mod's file
- **AND** the log has `RomFS overlay: <path> from mod <mod> replaces the one of the port's patches`

### Requirement: Mod paths matched without case
A mod file whose path matches a RomFS path only when case is ignored SHALL be served under the RomFS spelling of that path.

#### Scenario: Other case
- **GIVEN** the RomFS holds `Pack/Foo.pack.zs` and a used mod holds `romfs/Pack/foo.pack.zs`
- **WHEN** the game opens `Pack/Foo.pack.zs`
- **THEN** it reads the mod's file

### Requirement: Files named for another game version are served under their own names
A used mod's file that the RomFS lacks and whose name holds `.Product.` followed by a digit SHALL be served under its own name as an added file and counted as for another game version, except a resource size table of another version, which is not served.

#### Scenario: Another version's sound pack
- **GIVEN** a used mod with `romfs/Sound/Resource/Pack_X.Product.110.bars.zs` that the RomFS lacks
- **WHEN** the game opens that path
- **THEN** it reads the mod's file
- **AND** the mod's log line counts it in `for another game version`, a count that also holds the mod's ExeFS patch files of another build

#### Scenario: Another version's size table
- **WHEN** a used mod ships `System/Resource/ResourceSizeTable.Product.<n>.rsizetable.zs` of another version
- **THEN** that file is not served under its name

### Requirement: ExeFS patch files are matched to the game's build id
The scan SHALL count a readable `.ips` or `.pchtxt` file of a mod's ExeFS folder or of `<mod>/atmosphere/exefs_patches/<name>/` as a patch for the game when its build id (an IPS file's name, a pchtxt file's hex after `@nsobid-` at the start of a line) equals main's in any case with or without trailing zeros, and as another version's otherwise.

#### Scenario: Patch for another update
- **WHEN** a mod holds only `exefs/main.pchtxt` without a matching `@nsobid-` line
- **THEN** the mod is listed with "its ExeFS patches are for another game version" and is not used

#### Scenario: RomFS beside another version's patch
- **WHEN** a mod holds `romfs/z.bin` and `exefs/1234.ips` of another build
- **THEN** the mod is used with its RomFS files and the IPS file is counted as another version's

#### Scenario: Main unreadable
- **WHEN** the game's `exefs/main` cannot be read as an NSO
- **THEN** every `.ips` file and every `.pchtxt` file with an `@nsobid-` line counts as a patch for the game

### Requirement: A mod waits for the rebuild of its code files
A mod with an ExeFS patch file for the game or a `subsdk*` plugin that `build-cache/exefs.status` or `build-cache/plugins.status` does not list with the same path hash and content hash, or that `build-cache/plugins.stale` names, SHALL stay off as a whole, its other files included, until a build lists it.

#### Scenario: New patch file
- **GIVEN** a mod `M` with `atmosphere/exefs_patches/x/<build id>.ips` that no status line lists
- **WHEN** the game starts
- **THEN** `M`'s state is "ExeFS patches wait for a rebuild of the game code; the whole mod stays off"

#### Scenario: Edited patch file
- **GIVEN** a status line for the file with another content hash
- **WHEN** the game starts
- **THEN** the mod waits for the rebuild in the same way

### Requirement: The game starts the rebuild for code the build lacks
At start, when a switched-on mod waits for the rebuild of its code files, a code cheat waits for a rebuild (`gameplay-extras`) or a plugin file the build lifted is gone, the game SHALL run the command of `build-cache/rebuild.txt` from the game's folder, write the waiting files' key to `build-cache/rebuild.skip` and exit once the command started.

#### Scenario: Rebuild starts
- **GIVEN** a switched-on mod waits for the rebuild and `build-cache/rebuild.txt` holds a program and its arguments
- **WHEN** the game starts
- **THEN** the log has `cheats: <c> code cheats and <p> ExeFS patch files or plugins differ from the build; starting the rebuild: <program>`
- **AND** `build-cache/rebuild.skip` holds the key of the waiting files and the game exits

### Requirement: Cases without a rebuild
The game SHALL start without the rebuild, logging the reason after `no rebuild:`, when `mods_rebuild = off`, the run is scripted (`--seconds`, `--boot`), `build-cache/rebuild.skip` holds the key of the same waiting files, or there is no `build-cache/rebuild.txt`.

#### Scenario: Rebuild switched off
- **GIVEN** `mods_rebuild = off`
- **WHEN** the game starts with a mod waiting for the rebuild
- **THEN** the log has `...; no rebuild: mods_rebuild = off` and the game goes on without that mod

#### Scenario: Same files again
- **GIVEN** a rebuild for the same waiting files was started before and `rebuild.skip` holds their key
- **WHEN** the game starts
- **THEN** the log has `...; no rebuild: the last rebuild for them failed or was cancelled`

### Requirement: A rebuild that cannot start
When `build-cache/rebuild.txt` holds fewer than two non-empty lines, `rebuild.skip` cannot be written or the command does not start, the game SHALL go on with the code it has, removing `rebuild.skip` again when the command did not start.

#### Scenario: Command does not start
- **WHEN** the rebuild command cannot be started
- **THEN** `build-cache/rebuild.skip` is removed
- **AND** the log has `cheats: the rebuild did not start (<path>); the game starts with the code it has`

#### Scenario: Short command file
- **GIVEN** a `rebuild.txt` with one line
- **WHEN** the game starts with a mod waiting for the rebuild
- **THEN** the log has `...; cannot start the rebuild (<path>)` and the game goes on

### Requirement: Higher mod's code runs at a shared code site
Where the patch sets of several used mods patch one instruction of the game's code, the runtime SHALL run the patch of the mod highest in the order, and between two patch files of one mod the one later in the build's file order.

#### Scenario: Two mods on one instruction
- **GIVEN** used mods `A` above `B` that patch the same instruction
- **WHEN** the game starts
- **THEN** `A`'s patch runs there and `B`'s patches run at their other sites
- **AND** the log has `mods: code site <module>+<offset>: A's patch runs; B's stays off (higher in the list wins)` and `mods: A: overrides B at 1 code sites`

#### Scenario: Order changed
- **WHEN** `B` is moved above `A` and the game restarts
- **THEN** `B`'s patch runs at that instruction without a rebuild

#### Scenario: Two files of one mod
- **GIVEN** a mod with `atmosphere/exefs_patches/one/<id>.ips` and `atmosphere/exefs_patches/two/<id>.ips` patching one instruction
- **WHEN** the game starts
- **THEN** the patch of the file under `two` runs there

### Requirement: Mod patches switch the port's own patch set off
For a used mod whose patch file or plugin status line names port patch sets that patch an instruction it patches, the runtime SHALL switch each of those whole sets off for the run, unless the mod's data writes could not all be stored.

#### Scenario: Patch over a built-in patch
- **GIVEN** a used mod whose patch file's status line names the port's set `<set>` as built-in
- **WHEN** the game starts
- **THEN** the set `<set>` is off for the run and the mod's patch runs at that instruction
- **AND** the log has `mods: <mod> replaces the port's patch set <set>; it stays off`

### Requirement: Data writes are stored with the top mod winning
The runtime SHALL store the data writes of the used mods' ExeFS patch files (`build-cache/exefs.data`) into the loaded main before the game's code runs, from the bottom mod up, so that the higher mod's bytes stay where two mods write the same bytes.

#### Scenario: Two mods write one byte
- **GIVEN** used mods `Y` above `X` that write the same byte of main's data
- **WHEN** the game starts
- **THEN** that byte holds `Y`'s value
- **AND** the log has `mods: Y: overrides X at 1 bytes of main's data`

### Requirement: A mod whose data writes cannot all be stored keeps its patches off
When a used mod's data writes cannot all be stored, because a line of `build-cache/exefs.data` does not fit this build, the file lacks bytes its status lines count, or a store fails, the runtime SHALL keep every ExeFS patch set of that mod off for the run.

#### Scenario: Missing data bytes
- **GIVEN** a mod whose status lines count more data bytes than `exefs.data` holds for it
- **WHEN** the game starts
- **THEN** none of its data bytes is stored and its patch sets stay off
- **AND** the log has `mods: <mod>: its ExeFS patch files stay off: their data writes could not all be stored`

### Requirement: A patch file the port cannot apply keeps its mod off
A mod with an ExeFS patch file whose status is `unsupported` SHALL stay off as a whole, its log line naming the first such file and its reason, unless the mod is used without its code and has another usable part.

#### Scenario: Unsupported file only
- **WHEN** a mod holds only one ExeFS patch file and its status is `unsupported`
- **THEN** the mod stays off with "an ExeFS patch file cannot be applied; the whole mod stays off ..."

### Requirement: A code module the port cannot run keeps its mod off
A mod whose ExeFS folder holds a replaced `main` or a `subsdk*` plugin that the build refused or that cannot be read SHALL stay off as a whole, unless it is used without its code and holds RomFS files, ExeFS patch files, cheat files or a built plugin.

#### Scenario: RomFS with a replaced main
- **WHEN** a mod holds `romfs/i.bin` and `exefs/main`
- **THEN** the mod stays off with "has a code module (subsdk or main), not supported; ..."

#### Scenario: Plugin alone used without its code
- **GIVEN** `mods_without_code = 1`
- **WHEN** a mod holds only a refused `exefs/subsdk9`
- **THEN** the mod still stays off

### Requirement: Use a mod without its code
The scan SHALL use a mod without the code parts the port cannot run (its unrunnable code modules and its unsupported ExeFS patch files) when `mods_no_code` (TOTK_MODS_NO_CODE) names it or `mods_without_code = 1`, provided it has another usable part.

#### Scenario: RomFS and a refused plugin
- **GIVEN** `mods_no_code = H` and a mod `H` with `romfs/h.bin` and a refused `exefs/subsdk9`
- **WHEN** the game starts
- **THEN** `H`'s RomFS files are served
- **AND** the log has `mods: H: used without its code: its code module (subsdk9) does not load; the rest of the mod is used`

#### Scenario: Unsupported patch file left out
- **GIVEN** a mod used without its code with RomFS files and one unsupported patch file
- **WHEN** the game starts
- **THEN** the log has `mods: <mod>: used without its code: 1 ExeFS patch files the port cannot apply are left out (...); the rest of the mod is used`

### Requirement: A plugin that does not start as built stays off for the run
When a built plugin's file is not the one the build lifted, it has no DT_INIT, or its start-up at a game start asks for what the port does not serve, writes other words than the build recorded or leaves other code than the build lifted, the runtime SHALL switch the plugin's patch set off for that run.

#### Scenario: Start-up differs
- **GIVEN** a used mod `P` with a built plugin whose start-up leaves recorded words unwritten
- **WHEN** the game starts
- **THEN** the log has `mods: P: its plugin stays off this run (<why>); it waits for the rebuild at the next start`
- **AND** another mod's patch at a shared instruction runs there

### Requirement: A plugin switched off at start waits for the rebuild
A used mod's plugin switched off at a game start SHALL get a line in `build-cache/plugins.stale`, so that at the next start its mod waits for the rebuild of its code files.

#### Scenario: Next start
- **GIVEN** a start that switched the plugin of mod `P` off
- **WHEN** the game starts again
- **THEN** `P` waits for the rebuild of its code files

### Requirement: The plugin build judges each plugin alone
`tools/exefs_plugins.py` SHALL run each plugin's start-up in service runs of its own (`totk.exe --plugin-init`: two, the second with a tick offset, or one when the first record is refused) and refuse that plugin alone when a run gives no record or outlasts the timeout, a check rule fails, or the two runs differ in code.

#### Scenario: Start-up hangs
- **GIVEN** the default `--timeout` of 120 seconds and `--status`
- **WHEN** a plugin's start-up does not return within it
- **THEN** its status line is `unsupported` with `its init did not return within 120 s`
- **AND** the other plugins are still judged and built

#### Scenario: Accepted plugin
- **WHEN** both runs pass every check and agree in code
- **THEN** its status line has kind `plugin` and the note `<module>, <n> hooks`

### Requirement: Plugin build exit codes
`tools/exefs_plugins.py` run on a build SHALL exit with code 2 when the service run without any start-up gives no record, and with code 1 when it refused a plugin.

#### Scenario: Refused plugin
- **WHEN** a plugin is refused
- **THEN** the tool exits with code 1

#### Scenario: Service run broken
- **WHEN** the service run without any start-up gives no record
- **THEN** the tool exits with code 2 before judging a plugin

### Requirement: ExeFS patch file kinds
`tools/exefs_patches.py` SHALL write one status line per ExeFS patch file of the mods folder with the kind `code` (sites), `data` (data writes only), `other` (another game version), `empty` (nothing to write) or `unsupported`.

#### Scenario: Code patch
- **WHEN** a pchtxt file for main replaces an instruction of main's code
- **THEN** its status line has kind `code` and the patch file gets a set `mod_<hash>` marked `ordered`

### Requirement: ExeFS patch files the port cannot express are unsupported
`tools/exefs_patches.py` SHALL make a patch file `unsupported` as a whole when one of its writes cannot be expressed as a site, falls outside main's image, writes the dynamic linker's tables or a pointer it binds lazily, or writes main's data while the run has no `--data` file.

#### Scenario: Write into the linker's tables
- **WHEN** a patch file for main writes into main's `.dynamic`
- **THEN** its status line has kind `unsupported` and a note with `it writes the dynamic linker's tables at main+<offset>`

### Requirement: Data writes over bytes the lift reads make the file unsupported
After the lift, `tools/exefs_patches.py --folded` SHALL mark `unsupported` each file with a data write into a range that `<gen>/main/folded.txt` lists, or into `.rodata` when that list is missing, and remove that file's lines from the data file.

#### Scenario: Write into a jump table
- **WHEN** a code file's data run overlaps a range of `folded.txt`
- **THEN** its status line becomes `unsupported` with a note that the lifted code reads those bytes when the game is built
- **AND** the data file keeps no line of that file

### Requirement: HD texture packs grow the texture heap
Before the game's memory is sized, the runtime SHALL read `System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs` in the RomFS root of each mod that `mods_disabled` does not name, and grow the texture heap and the pool by the largest TextureHeap growth over 506880 KiB, at most 4096 MiB.

#### Scenario: Texture pack
- **WHEN** a mod's HeapDef holds a TextureHeap larger than 506880 KiB
- **THEN** the log has `resolution: mod <name> ships a HeapDef with TextureHeap <n> KiB (the game's 506880 KiB): the port grows the texture heap and the pool by the difference`

### Requirement: Texture heap growth by setting
`tex_heap_extra_mb` (0 to 4096) SHALL grow the texture heap and the pool by that many MiB when it is larger than the growth the mods' HeapDef files ask for, a value outside 0 to 4096 counting as 0 with one log line.

#### Scenario: Value out of range
- **WHEN** `tex_heap_extra_mb` is not a number from 0 to 4096
- **THEN** the log has `resolution: TOTK_TEX_HEAP_EXTRA_MB=<value> is not 0..4096; 0` and the setting counts as 0

#### Scenario: Setting larger than the packs
- **GIVEN** `tex_heap_extra_mb = 2048` and no mod with a grown HeapDef
- **WHEN** the game starts
- **THEN** the texture heap and the pool grow by 2048 MiB

### Requirement: Mods Python tests run without game files
`tests/exefs_patches_test.py` and `tests/exefs_plugins_test.py` SHALL run with the repository's `.venv` (lz4 and numpy, as `recomp/`) on modules they make themselves, without game files and without a built game.

#### Scenario: No clang
- **WHEN** `tests/exefs_plugins_test.py` runs on a machine without clang
- **THEN** its start-up lookup test is skipped with `no clang` and the other tests run

### Requirement: The mods self-test needs a built game and no game files
`totk.exe --probe-mods` SHALL build a `mods-probe` folder next to the executable, check the scan, order, switches, data writes, code-site picks and plugin states against it, and exit with code 1 when a check of it or of the resource size table probe fails.

#### Scenario: Failed check
- **WHEN** a check of the probe fails
- **THEN** stderr has `FAIL mods: <what>` and stdout has `mods: FAIL`
- **AND** the exit code is 1

### Requirement: The RomFS mods check needs a game build and a RomFS index
`tests/mods_romfs_check.py` SHALL need a built `totk.exe`, the extracted RomFS index (`--romfs`, by default `build/extracted/v143/romfs` whatever `--version` says) and the `zstandard` package, and run `totk.exe --probe-fs` on mods folders it makes in a temp folder.

#### Scenario: Load order checked through the RomFS
- **WHEN** the check runs with `--exe` and `--version`
- **THEN** it runs `totk.exe --profile <profile> --probe-fs` with `TOTK_MODS_DIR`, `TOTK_MODS_ORDER` and `TOTK_MODS_DISABLED` set and reads the `mods:` lines of its log

## Open Questions
- The header comment of `runtime/mods.c` (lines 3-5) lists `<mod>/romfslite` second, before the Atmosphere and contents places, but `scan_cb` and `peek_cb` look for `romfs` in all four places first and for `romfslite` only after (`find_root`); which order is intended? The spec follows the code.
- `runtime/mods.h` (line 3) names only `atmosphere/exefs_patches/<name>/*.ips`, while `runtime/mods.c` `exefs_file_cb` and `tools/exefs_patches.py` `patch_files` also take `.pchtxt` files there.
- `runtime/mods.c` `mods_peek_romfs` skips only the names of `mods_disabled`; it does not check the mod's state, so a mod that stays off (waiting for a rebuild, a code module, a `|` in its name) still grows the texture heap through `runtime/resolution.c` `mod_heapdef`. Is that intended?
- `runtime/mods.c` `exefs_file_cb` drops a `code` file silently when the mod already has 16 patch sets (`m->nsets` full), leaving the mod usable without that file's patch; `plugin_file` treats a fifth built plugin of one mod as a code module the port cannot run. Are these limits meant to be visible to the player?
- `runtime/mods.c` `exefs_file_cb` takes `@nsobid-` only at the very start of a line and anywhere in the file, while `tools/exefs_patches.py` `parse_pchtxt` strips leading blanks and stops at `@stop`; a file with an indented `@nsobid-` line is another version's at run time but built by the tool. Which reading is intended?
- `docs/mods.md` says "A mod never stops the game from starting", but `runtime/romfs.c` stops the start through `need()` when a mod file's information cannot be read (`identity_of`), and its header says an overlay open that finds another file stops the game.
- `runtime/cheats.c` `rebuild_if_needed` runs only from `cheats_init`, which returns before it when main's NSO build id cannot be read (`build_id`) or the executable's folder is unknown; a mod waiting for the rebuild then starts no rebuild and logs no `no rebuild:` line. Is that intended?
- The docstring of `tests/mods_romfs_check.py` says the RomFS index comes from `build/extracted/<version>/romfs/index.json`, but its `--romfs` default is `build/extracted/v143/romfs` for `--version v121` too; which is intended?
