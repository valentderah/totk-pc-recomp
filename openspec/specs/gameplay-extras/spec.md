# gameplay-extras Specification

## Purpose
Features the port adds to the game itself: Atmosphere cheats of the mods' cheat files, the emulated amiibo reader, the
free camera, the mouse wheel and keyboard gameplay tweaks, quick save and quick load, the play time count and Discord
Rich Presence. The mods folder, its order and switches and the ExeFS patch files are `mods`'s; the menu tabs that show
these features (Cheats, amiibo, Game) are `settings-ui`'s; the key names, the controller merge and the mouse in the
game's menus are `input`'s; reading `totk.ini` is `settings`'s.

## Requirements

### Requirement: Cheat files come from enabled mods
At start the runtime MUST read the cheat file `<build id>.txt`, the name matched in any case, from the cheats folder of each enabled mod the port can use, in the Mods tab's order, and log `cheats: no enabled mod holds cheats/<id>.txt` when none holds one.

#### Scenario: Cheat file in a mod
- **GIVEN** game 1.4.3 and a mod folder `My cheats` whose `cheats` folder holds the 1.4.3 cheat file, its name in lower case
- **WHEN** the game starts
- **THEN** the cheats of that file are listed under the mod `My cheats`

#### Scenario: Mod switched off
- **GIVEN** the only mod with a cheat file switched off on the Mods tab
- **WHEN** the game starts
- **THEN** the log has `cheats: no enabled mod holds cheats/` with the file name

### Requirement: Cheat switches
Each cheat's switch MUST be the setting `cheat_<hash>` (`TOTK_CHEAT_<hash>`), the hash FNV-1a 32 of `<mod folder name>/<cheat name>` with `#2`, `#3` and so on appended to a name repeated in one file, and a cheat other than a master cheat is off without a set switch.

#### Scenario: Switched on in totk.ini
- **GIVEN** a data cheat and `cheat_<hash> = 1` under `[cheats]` for its mod folder and name
- **WHEN** the game starts
- **THEN** that cheat is on

#### Scenario: Folder renamed
- **GIVEN** a cheat switched on and its mod folder renamed
- **WHEN** the game starts
- **THEN** the cheat is off

### Requirement: Data cheats run in a cheat VM
A data cheat that is on MUST run in the runtime's cheat VM, with opcodes 0 to A and C0 to C3 as Atmosphere's dmnt runs them, at each call of the menu overlay's frame hook from frame 60 on, its registers cleared before each run and the static registers shared by all cheats.

#### Scenario: Value written each frame
- **GIVEN** a data cheat that stores a value into the heap, switched on
- **WHEN** frames are presented after the first 60
- **THEN** the value is written again on each run where it differs

#### Scenario: Unsupported opcode
- **GIVEN** a cheat with opcode C4
- **WHEN** the game starts without a status line for it
- **THEN** the cheat is classified as not supported, with a note naming the opcode

### Requirement: Master cheats are on
A master cheat (`{name}`) the build holds as a patch set, or one of data writes only, MUST count as on without a switch, the data one running in the cheat VM, while a master that writes main's code without a matching status line waits for a rebuild like a code cheat.

#### Scenario: Data master code
- **GIVEN** a `{name}` cheat with data writes only
- **WHEN** the game starts
- **THEN** it runs in the cheat VM at each frame hook call without a switch

#### Scenario: Code master code added after the build
- **GIVEN** a `{name}` cheat that writes into main's code and has no line in `build-cache/cheats.status`
- **WHEN** the game starts
- **THEN** the `cheats:` summary line counts it among those that wait for a rebuild

### Requirement: Key cheats follow the buttons
A cheat the build made a button-held patch set MUST have its patch set enabled only while the cheat is on and every button of its condition is held, and the buttons read 0 while the settings menu is open.

#### Scenario: Hold ZL and X
- **GIVEN** a key cheat for ZL+X switched on
- **WHEN** ZL and X are held
- **THEN** its patch set is enabled until one of them is released

### Requirement: Code cheats switch at once
Switching a code cheat MUST enable or disable its patch set at once and set its switch `cheat_<hash>`, while a switch of a master, heading, restore, not supported or waiting cheat changes nothing.

#### Scenario: Code cheat switched from the menu
- **GIVEN** a code cheat the build holds
- **WHEN** it is switched on
- **THEN** its patch set is enabled and the log has a line `cheats: <mod>/<name> on`

### Requirement: Code cheats the build lacks start a rebuild
At start, when an enabled mod has code cheats whose status line in `build-cache/cheats.status` is missing or has another content hash, or whose patch set the build lacks, the runtime MUST run the command in `build-cache/rebuild.txt` and exit once it has started, unless `mods_rebuild = off`, the run is scripted (`--seconds`, `--boot`), the same set was already tried, or there is no `rebuild.txt`.

#### Scenario: New code cheat on an installed game
- **GIVEN** an install whose setup wrote `build-cache/rebuild.txt` and a code cheat added after the build
- **WHEN** the game starts
- **THEN** it writes `build-cache/rebuild.skip`, starts the rebuild and exits

#### Scenario: Rebuild turned off
- **GIVEN** `mods_rebuild = off`
- **WHEN** the game starts with such a cheat
- **THEN** the log has a `cheats:` line ending `no rebuild: <reason>` with the reason `mods_rebuild = off`
- **AND** the cheat waits for a rebuild

### Requirement: Amiibo dumps are checked
The amiibo loader MUST accept a file only when it is exactly 540 bytes, its capability container at offset 0x0C is F1 10 FF EE, its UID is not all zero or all 0xFF bytes, and both check bytes of its UID match.

#### Scenario: Plain NDEF tag
- **GIVEN** a 540-byte file whose capability container starts with E1
- **WHEN** it is tapped
- **THEN** it is refused and the log has a line starting `amiibo: dump failed NTAG215 structure sanity checks`

#### Scenario: Wrong size
- **GIVEN** a 572-byte file
- **WHEN** it is tapped
- **THEN** it is refused and the log has a line starting `amiibo: invalid dump size`

### Requirement: Amiibo folder
The amiibo tab MUST list the subfolders and the `.bin` and `.nfc` files of the folder `amiibo_dir` names, `./amiibo` while it is unset, and save the folder the player browses to or picks as `amiibo_dir`.

#### Scenario: Default folder
- **GIVEN** `amiibo_dir` unset and an `amiibo` folder in the working folder holding `link.bin` and `notes.txt`
- **WHEN** the tab opens
- **THEN** it lists `link.bin` and not `notes.txt`

#### Scenario: Missing folder
- **GIVEN** `amiibo_dir` naming a folder that does not exist
- **WHEN** the tab opens
- **THEN** it lists nothing, says it cannot open the folder and writes no setting

### Requirement: Tapping an amiibo
Tapping a valid dump MUST put it on the emulated reader, where the game finds a tag through nfp, and lift it again after the auto-lift delay (on by default, 2.5 s, the menu's slider 1 to 6 s) unless auto-lift is off or the player lifts it first.

#### Scenario: Tap and auto-lift
- **GIVEN** auto-lift on with its default delay
- **WHEN** a valid dump is tapped
- **THEN** the game's Mount succeeds while the tag is on the reader
- **AND** after 2.5 s the tag is lifted and the log has `amiibo: auto-removed tag after <n>s timeout`

#### Scenario: Empty reader
- **GIVEN** no amiibo on the reader
- **WHEN** the game calls Mount, GetTagInfo or GetModelInfo
- **THEN** each answers device not found (0x8073)

### Requirement: Free camera needs its patch set
The free camera MUST be available only on game 1.4.3 with `freecam_patch = 1` (read at start, default 0); otherwise its combo and key do nothing and the game gets the combo's buttons.

#### Scenario: Patch set off
- **GIVEN** `freecam_patch = 0` and `freecam_pad = zl+zr+lstick`
- **WHEN** ZL, ZR and L3 are held
- **THEN** the free camera does not start and the game reads ZL, ZR and the left stick click

### Requirement: Free camera stages
With the free camera available, a press of `freecam_key` in the game window in the foreground or the `freecam_pad` combo becoming fully held (on the gamepad or by an input script, not by keys bound to its buttons) MUST step it from off to move to lock and to off again, and the combo's buttons stay hidden from the game until all are released.

#### Scenario: Combo held
- **GIVEN** game 1.4.3, `freecam_patch = 1` and `freecam_pad = zl+zr+lstick`
- **WHEN** ZL, ZR and L3 are held on the gamepad
- **THEN** the log has `freecam: move`
- **AND** the game reads none of the three until they are released

#### Scenario: Neither set
- **GIVEN** `freecam_pad = none` and `freecam_key = none`, the defaults
- **WHEN** any buttons or keys are pressed
- **THEN** the free camera stays off

### Requirement: Free camera flight
While the free camera moves the game MUST read a neutral controller while the left stick flies along the view and to the side, the triggers lift and lower, the right stick and the mouse turn it, and each L or R press halves or doubles the speed, starting at 8 m/s and kept within 0.25 to 512 m/s, stepped by the wall clock.

#### Scenario: Flying
- **GIVEN** the free camera in its move stage
- **WHEN** the left stick is pushed fully forward for one second
- **THEN** the view moves 8 m along its direction
- **AND** Link does not move

#### Scenario: Locked
- **WHEN** the free camera steps to lock
- **THEN** the view stays where it was and the game reads the controller again

### Requirement: Gameplay tweaks switch
The gameplay tweaks MUST act only while `gameplay_tweaks_enabled = 1` (live, default 0), each of them also behind its own switch (default 1) and each sensitivity taken as 1 when it is outside 0.25 to 4.

#### Scenario: Default off
- **GIVEN** `gameplay_tweaks_enabled = 0`
- **WHEN** the mouse wheel turns while Ultrahand holds an object
- **THEN** the tweaks press nothing

### Requirement: Ultrahand rotation by the wheel
With the gameplay tweaks and `gameplay_ultrahand_rotate` on, while the direct mouse hooks see Ultrahand holding an object and the cursor is captured, each wheel step (at sensitivity 1) MUST press R with D-pad left or right (up or down while C is held and `gameplay_ultrahand_c_axis` is on) for 3 frames, the right stick kept centred meanwhile.

#### Scenario: Rotate the held object
- **GIVEN** the tweaks on and Ultrahand holding an object
- **WHEN** the wheel turns one notch towards the player
- **THEN** the game reads R with D-pad right for 3 frames

#### Scenario: Distance instead
- **GIVEN** `gameplay_ultrahand_distance = 1`
- **WHEN** the wheel turns with the right mouse button held
- **THEN** the game reads D-pad up or down instead of R

### Requirement: Weapon switching by the wheel
With the gameplay tweaks and `gameplay_weapon_wheel` on, a wheel step in free roam, lock-on or on a vehicle with the cursor captured and no menu or strip open MUST hold D-pad right and push the right stick one step per notch at sensitivity 1, until E confirms or B, the right mouse button or another context cancels.

#### Scenario: Two notches
- **GIVEN** the tweaks on, free roam and the cursor captured
- **WHEN** the wheel turns two notches
- **THEN** the game reads D-pad right held and two right-stick pulses
- **AND** E then ends the hold

### Requirement: Smooth map zoom
With the gameplay tweaks and `gameplay_map_zoom` on, on game 1.4.3, a wheel turn with the cursor captured on the Purah Pad's map the menu cursor finds MUST push the right stick's y by a velocity that decays each poll, in place of the wheel's notch pulses, with `menu_cursor` on or off.

#### Scenario: Map open with the menu cursor off
- **GIVEN** `menu_cursor = 0`, the tweaks on and the Purah Pad's map open
- **WHEN** the wheel turns away from the player
- **THEN** the game reads the right stick pushed up by an amount that fades out over the next polls, and no notch pulses

### Requirement: Quick save is for game 1.4.3
`quicksave = 1` (live, default 0) MUST act on game 1.4.3 only; on another update it is refused with one log line and its keys stay bindings.

#### Scenario: Game 1.2.1
- **GIVEN** game 1.2.1 and `quicksave = 1`
- **WHEN** the setting is read
- **THEN** the log has `quicksave: game 1.4.3 only; quick save and quick load stay off`
- **AND** F6 and F7 do nothing more than their bindings

### Requirement: Quick save keys
While quick save is on, `quicksave_key` and `quickload_key` (live, defaults `f6` and `f7`) MUST start quick save and quick load and reach no binding, an unknown key name falling back to the default with a log line and a load key equal to the save key leaving loading without a key.

#### Scenario: Unknown key name
- **GIVEN** `quicksave = 1` and `quickload_key = f13`
- **WHEN** the setting is read
- **THEN** the log has `quicksave: quickload_key: unknown key 'f13', f7 is used`

#### Scenario: Same key
- **GIVEN** `quicksave_key = f5` and `quickload_key = f5`
- **WHEN** the setting is read
- **THEN** F5 saves and no key loads

### Requirement: Quick save starts in play
Quick save and quick load MUST start only with a save loaded, the HUD `PlayerStatus_00` open, no menu with the focus box, no dialogue box and no loading fade; otherwise they show *Quick save is not possible right now* and log the reason.

#### Scenario: Menu open
- **GIVEN** the inventory open
- **WHEN** the quick save key is pressed
- **THEN** nothing is saved
- **AND** the log has `quicksave: not now` with the reason `a menu is open`

### Requirement: Quick save takes a game autosave
In play, quick save MUST ask the game for one of its autosaves after the game's own check, with the game's autosave wait skipped, and copy the slot folder that save commits to `<profile>/quicksave/slot` with its name in `<profile>/quicksave/slot.txt`, showing *Game saved*.

#### Scenario: Saved
- **GIVEN** play where the game would autosave
- **WHEN** the quick save key is pressed
- **THEN** the game writes an autosave slot and the runtime copies it to `<profile>/quicksave/slot`
- **AND** the log has a line starting `quicksave: saved: the game's autosave in`

#### Scenario: Game holds the save back
- **GIVEN** the game took the request
- **WHEN** no save commit comes within 5 s
- **THEN** the log has `quicksave: not now` with a reason starting `the game held`
- **AND** the request flag quick save set, if the game had not set it already, is cleared

### Requirement: Quick load through the load list
Quick load MUST drive the game's load list under a held picture (Plus, R to the System tab, Load, the first save, the confirmation) and from the confirmation until the load is over open the quick save's files for the game's reads of slot files.

#### Scenario: Loaded
- **GIVEN** a quick save in the profile and play
- **WHEN** the quick load key is pressed
- **THEN** the picture shows *Loading the quick save* and holds until the game's loading fade
- **AND** the game loads the quick save's state

#### Scenario: No quick save
- **GIVEN** no `<profile>/quicksave/slot` folder
- **WHEN** the quick load key is pressed
- **THEN** the log has `quickload` with the reason `there is no quick save`

#### Scenario: Unexpected screen
- **WHEN** a step of quick load finds another menu than it expects
- **THEN** it presses B until no menu has the focus box, gives the picture back and shows *Quick load failed: see totk.log*

### Requirement: Play time counting
In a normal run with a profile directory, the runtime MUST add the time since its last one-second wake to the play time when the game window has the focus and at least one frame was presented meanwhile, at most 2 s per wake.

#### Scenario: Window in the background
- **WHEN** the game window loses the focus for a minute
- **THEN** that minute is not counted

#### Scenario: Machine slept
- **WHEN** the machine sleeps for an hour with the game open
- **THEN** the play time grows by at most 2 s for it

#### Scenario: Scripted run
- **GIVEN** a run with `--seconds`
- **WHEN** it runs
- **THEN** the log has `playtime: a scripted run (--seconds); play time is shown, not counted`

### Requirement: Play time file
The play time MUST be kept in `<profile>/playtime.txt` as the line `total_seconds <n>`, written atomically every 30 s while it grows and when the game exits, and read back at the next start.

#### Scenario: Next run
- **GIVEN** a run that ended with 3 s of play counted
- **WHEN** the game starts again
- **THEN** the log has `playtime: <h> h <mm> min played before this run` with 0 h 00 min

#### Scenario: No file yet
- **GIVEN** no `playtime.txt` in the profile
- **WHEN** the game starts
- **THEN** the count starts from zero

### Requirement: Damaged play time file
A `playtime.txt` that does not read as `total_seconds <n>`, or holds more than a hundred years, MUST be kept whole as `playtime.txt.bad` while the count starts again from zero.

#### Scenario: Edited by hand
- **GIVEN** `playtime.txt` holding `total_seconds twelve`
- **WHEN** the game starts
- **THEN** `playtime.txt.bad` holds that text and the play time counts from zero

#### Scenario: Probe
- **WHEN** `totk.exe --probe-playtime` runs, with no game files
- **THEN** it checks the parsing, a missing, a valid and a damaged file, the periodic save and the cap, and exits 0 when all pass

### Requirement: Discord Rich Presence is off by default
With `discord_rpc = 0` (live, the default) the runtime MUST send nothing to Discord, and with `discord_rpc = 1` it connects to the first of the pipes `discord-ipc-0` to `discord-ipc-9` that answers the handshake with a Ready frame, trying again every 15 s while none does.

#### Scenario: No client running
- **GIVEN** `discord_rpc = 1` and no Discord client
- **WHEN** the game runs
- **THEN** the log has `discord: no client is running; trying again every 15 s while the setting is on`

#### Scenario: Switched off while connected
- **WHEN** `discord_rpc` is set to 0 in the menu
- **THEN** the connection is closed within about half a second

### Requirement: Discord activity
While connected, the runtime MUST set the activity to the game update and the port version as its details, the process start as its start time and the `discord_image` asset as its large image, and send it again every 60 s, reconnecting 15 s after a send fails.

#### Scenario: Connected
- **GIVEN** `discord_rpc = 1` and a running Discord client
- **WHEN** the game runs on update 1.4.3
- **THEN** the status shows details starting `Game 1.4.3` and the time elapsed since the game started

### Requirement: Discord settings checked
A `discord_app_id` that is not 1 to 20 digits, or a `discord_image` that is not 1 to 63 letters, digits, `_` or `-`, MUST be replaced by its default with a log line.

#### Scenario: Bad application id
- **GIVEN** `discord_app_id = my-app`
- **WHEN** the presence thread reads its settings
- **THEN** the log has `discord: <name> does not fit what the Rich Presence protocol takes` naming `DISCORD_APP_ID`
- **AND** the project's own application id is used

## Open Questions
- `cheats_frame` in `runtime/cheats.c` reads the buttons through `input_poll`, the game's own poll, from the menu overlay's frame hook (`runtime/ui/menu.cpp` `menu_overlay_frame`): that call also takes wheel notches, applies one-shot script lines, writes the input recording and runs `menu_cursor_poll`, which its comment says runs on the game thread; is a second full poll per frame intended while data or key cheats are loaded?
- `rt_patches_init` in `runtime/patches.c` turns a master cheat's patch set (generated on by `tools/cheats.py`) off when `cheat_<hash>` is set to 0 for it, while `cheats_init` in `runtime/cheats.c` counts every master as on and `cheats_set` ignores its switch; is a master's switch meant to stop it?
- `amiibo_get_application_area` in `runtime/amiibo.c` copies 0xD8 bytes from offset 0xDC of the dump as it is on the file, while its comment speaks of a decrypted application area; for an encrypted dump (as tag readers save them) the game gets encrypted bytes. Is a decrypted dump expected?
- `amiibo_tap_tag` in `runtime/amiibo.c` signals no activate event; the game learns of a tag tapped during a detection only when it attaches the event again (`ov_nfp_attach_activate` in `runtime/ov_system.c`) or starts detection again through the IPC path (`runtime/nfp.c`, StartDetectionNfp). Is that enough for every amiibo prompt of the game?
- The auto-lift switch and delay of the amiibo tab (`amiibo_set_auto_remove`, `amiibo_set_auto_remove_delay_s` in `runtime/amiibo.c`) are not settings and reset at each start, and the setter accepts 0.5 to 10 s while the menu's slider offers 1 to 6 s; is that intended?
- The gameplay tweaks' Ultrahand and weapon tweaks depend on `input_camera_context` (`runtime/mouse_direct.c`), which reports no context while the `mouse_direct` patch set is off; `docs/controls.md` ("Gameplay tweaks") names no such condition. Should it?
