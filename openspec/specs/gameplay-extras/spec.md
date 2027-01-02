# gameplay-extras Specification

## Purpose
Features the port adds to the game itself: Atmosphere cheats of the mods' cheat files, the emulated amiibo reader, the
free camera, the mouse wheel and keyboard gameplay tweaks, quick save and quick load, the play time count and Discord
Rich Presence. The mods folder, its order and switches and the ExeFS patch files are `mods`'s, and so is the rebuild the
game starts at start for code cheats the build lacks; the menu tabs that show these features (Cheats, amiibo, Game) are
`settings-ui`'s; the key names, the controller merge and the mouse in the game's menus are `input`'s; reading and saving
`totk.ini` is `settings`'s.

## Requirements

### Requirement: Cheat files come from enabled mods
At start the runtime MUST read the cheat file `<build id>.txt`, the name matched in any case, from the cheats folder of each switched-on mod the port can use, in the Mods tab's order, and log `cheats: no enabled mod holds cheats/<build id>.txt` when it reads none.

#### Scenario: Cheat file in a mod
- **GIVEN** game 1.4.3 and a mod folder `My cheats` whose `cheats` folder holds the 1.4.3 cheat file, its name in lower case
- **WHEN** the game starts
- **THEN** the cheats of that file are listed under the mod `My cheats`

#### Scenario: Mod switched off
- **GIVEN** the only mod with a cheat file switched off on the Mods tab
- **WHEN** the game starts
- **THEN** the log has `cheats: no enabled mod holds cheats/` with the file name

### Requirement: Cheat switches
A cheat other than a master cheat MUST be on only while its switch `cheat_<hash>` (`TOTK_CHEAT_<hash>`) holds a value other than empty or `0`, the hash FNV-1a 32 of `<mod folder name>/<cheat name>` with `#2`, `#3` and so on appended to a name repeated in one file.

#### Scenario: Switched on in totk.ini
- **GIVEN** a data cheat and `cheat_<hash> = 1` under `[cheats]` for its mod folder and name
- **WHEN** the game starts
- **THEN** that cheat is on

#### Scenario: Folder renamed
- **GIVEN** a cheat switched on and its mod folder renamed
- **WHEN** the game starts
- **THEN** the cheat is off

### Requirement: Data cheats run in a cheat VM
A data cheat that is on MUST run in the runtime's cheat VM (the opcodes 0 to A and C0 to C3 of Atmosphere's dmnt) at each call of the menu overlay's frame hook from frame 60 on, writing a value only where memory holds another.

#### Scenario: Value written each frame
- **GIVEN** a data cheat that stores a value into the heap, switched on
- **WHEN** frames are presented after the first 60
- **THEN** the value is written again on each run where it differs

### Requirement: Cheats the VM cannot run are not supported
A cheat without a matching line in `build-cache/cheats.status` MUST be classified as not supported, with a note naming the opcode, when an opcode that the VM does not run or that is cut short comes before any store into main's code.

#### Scenario: Unsupported opcode
- **GIVEN** a cheat with opcode C4 and no status line
- **WHEN** the game starts
- **THEN** the cheat is classified as not supported, with a note naming the opcode

### Requirement: Built master cheats follow a switch of 0
A master cheat (`{name}`) the build holds as a patch set MUST have that patch set on at start unless its switch `cheat_<hash>` is set to `0`.

#### Scenario: No switch
- **GIVEN** a `{name}` cheat with instruction writes that the build holds and no `cheat_<hash>` setting
- **WHEN** the game starts
- **THEN** the `patches:` line lists its set `cheat_<hash>` as on

#### Scenario: Switch set to 0
- **GIVEN** the same cheat and `cheat_<hash> = 0`
- **WHEN** the game starts
- **THEN** the `patches:` line lists its set as off
- **AND** the cheat still counts as on in the `cheats:` summary line

### Requirement: Data master cheats always run
A master cheat (`{name}`) of data writes only MUST run in the cheat VM at each call of the menu overlay's frame hook from frame 60 on, whatever its switch holds.

#### Scenario: Data master code
- **GIVEN** a `{name}` cheat with data writes only and `cheat_<hash> = 0`
- **WHEN** frames are presented after the first 60
- **THEN** it runs in the cheat VM at each frame hook call

### Requirement: Key cheats follow the buttons
A cheat the build made a button-held patch set MUST have its patch set enabled only while the cheat is on and every button of its condition is held, the buttons reading 0 while the settings menu is open.

#### Scenario: Hold ZL and X
- **GIVEN** a key cheat for ZL+X switched on
- **WHEN** ZL and X are held
- **THEN** its patch set is enabled until one of them is released

#### Scenario: Menu open
- **GIVEN** the same cheat and the settings menu open
- **WHEN** ZL and X are held
- **THEN** its patch set stays disabled

### Requirement: Code cheats switch at once
Switching a code cheat MUST enable or disable its patch set at once and set its switch `cheat_<hash>` for the run, which reaches `totk.ini` when the settings are next saved (`settings`).

#### Scenario: Code cheat switched from the menu
- **GIVEN** a code cheat the build holds
- **WHEN** it is switched on
- **THEN** its patch set is enabled and the log has `cheats: <mod>/<name> on`

### Requirement: Code cheats the build lacks wait for a rebuild
A cheat without a matching status line that stores into main's code before any opcode the VM cannot run, or a code or key cheat whose patch set the build lacks, MUST count as waiting for a rebuild, which starts the rebuild at start as `mods` specifies.

#### Scenario: Code master code added after the build
- **GIVEN** a `{name}` cheat that writes into main's code and has no line in `build-cache/cheats.status`
- **WHEN** the game starts
- **THEN** the `cheats:` summary line counts it in `wait for a rebuild`

#### Scenario: Edited code cheat
- **GIVEN** a code cheat whose status line has another content hash
- **WHEN** the game starts
- **THEN** it counts in `wait for a rebuild` and its switch changes nothing

### Requirement: Amiibo dumps are checked
The amiibo loader MUST accept a file only when it can be read, is exactly 540 bytes, its capability container at offset 0x0C is F1 10 FF EE, its UID is not all zero or all 0xFF bytes, and both check bytes of its UID match.

#### Scenario: Plain NDEF tag
- **GIVEN** a 540-byte file whose capability container starts with E1
- **WHEN** it is tapped
- **THEN** it is refused and the log has `amiibo: dump failed NTAG215 structure sanity checks: <path>`

#### Scenario: Wrong size
- **GIVEN** a 572-byte file
- **WHEN** it is tapped
- **THEN** it is refused and the log has `amiibo: invalid dump size (572 bytes, expected exactly 540): <path>`

### Requirement: Amiibo folder listing
The amiibo tab MUST list the subfolders and the `.bin` and `.nfc` files, the extension in any case, of the folder `amiibo_dir` names, `./amiibo` while it is unset or empty.

#### Scenario: Default folder
- **GIVEN** `amiibo_dir` unset and an `amiibo` folder in the working folder holding `link.bin` and `notes.txt`
- **WHEN** the tab opens
- **THEN** it lists `link.bin` and not `notes.txt`

#### Scenario: Missing folder
- **GIVEN** `amiibo_dir` naming a folder that does not exist
- **WHEN** the tab opens
- **THEN** it lists nothing, says it cannot open the folder and sets no setting

### Requirement: Amiibo folder kept for the run
Browsing into a folder, picking one or taking the default folder on the amiibo tab MUST set `amiibo_dir` to that folder for the run, which reaches `totk.ini` only when the settings are next saved (`settings`).

#### Scenario: Folder picked
- **GIVEN** the tab open and no other setting changed
- **WHEN** the player picks the folder `D:/dumps`
- **THEN** the tab lists that folder and `amiibo_dir` reads `D:/dumps` for the rest of the run
- **AND** `totk.ini` holds the folder only after a save of the settings

### Requirement: Tapping an amiibo
Tapping a valid dump MUST put it on the emulated reader, where the game's Mount finds a tag through nfp, until the player lifts it or the auto-lift lifts it.

#### Scenario: Tag on the reader
- **GIVEN** a valid dump tapped
- **WHEN** the game calls Mount
- **THEN** Mount succeeds

#### Scenario: Empty reader
- **GIVEN** no amiibo on the reader
- **WHEN** the game calls Mount, GetTagInfo or GetModelInfo
- **THEN** each answers device not found (0x8073)

### Requirement: Amiibo auto-lift
With auto-lift on (on at each start, the delay 2.5 s at each start), the runtime MUST lift a tapped tag at the first presented frame at least the delay after the tap.

#### Scenario: Tap and auto-lift
- **GIVEN** auto-lift on with its start delay
- **WHEN** a valid dump is tapped and frames are presented
- **THEN** the tag is lifted at the first presented frame 2.5 s or more after the tap
- **AND** the log has `amiibo: auto-removed tag after 2.5s timeout`

#### Scenario: Auto-lift off
- **GIVEN** auto-lift switched off on the amiibo tab
- **WHEN** a valid dump is tapped
- **THEN** the tag stays on the reader until the player lifts it

### Requirement: Free camera needs its patch set
The free camera MUST be available only on game 1.4.3 with the `freecam` patch set on (`freecam_patch = 1`, read at start, default 0), its combo and key doing nothing and the game getting the combo's buttons otherwise.

#### Scenario: Patch set off
- **GIVEN** `freecam_patch = 0` and `freecam_pad = zl+zr+lstick`
- **WHEN** ZL, ZR and L3 are held
- **THEN** the free camera does not start and the game reads ZL, ZR and the left stick click

### Requirement: Free camera stages
With the free camera available, a press of `freecam_key` with the game window in the foreground, or the `freecam_pad` combo becoming fully held on the gamepad or by an input script (not by keys bound to its buttons), MUST step it from off to move, to lock and to off again.

#### Scenario: Combo held
- **GIVEN** game 1.4.3, `freecam_patch = 1` and `freecam_pad = zl+zr+lstick`
- **WHEN** ZL, ZR and L3 are held on the gamepad
- **THEN** the log has `freecam: move`

#### Scenario: Neither set
- **GIVEN** `freecam_pad = none` and `freecam_key = none`, the defaults
- **WHEN** any buttons or keys are pressed
- **THEN** the free camera stays off

### Requirement: Free camera combo hidden from the game
With the free camera available, the buttons of the `freecam_pad` combo MUST stay hidden from the game from the moment the combo becomes fully held until all of its buttons are released.

#### Scenario: Combo held into lock
- **GIVEN** the free camera moving and `freecam_pad = zl+zr+lstick`
- **WHEN** ZL, ZR and L3 are held, which steps it to lock
- **THEN** the game reads none of the three until all three are released

### Requirement: Free camera flight
While the free camera moves, its view MUST fly with the controller the game no longer reads: the left stick along the view and to the side at the flight speed, ZR up and ZL down (as trigger axes or buttons), the right stick and, with the cursor captured, the mouse turning it, stepped by the wall clock.

#### Scenario: Flying
- **GIVEN** the free camera in its move stage at its start speed
- **WHEN** the left stick is pushed fully forward for one second at a steady frame rate of 10 fps or more
- **THEN** the view moves 8 m along its direction
- **AND** Link does not move

#### Scenario: Locked
- **WHEN** the free camera steps to lock
- **THEN** the view stays where it was and the game reads the controller again

### Requirement: Free camera speed
Each press of L or R while the free camera moves MUST halve or double its flight speed, which starts at 8 m/s at each new flight and stays within 0.25 to 512 m/s.

#### Scenario: Faster
- **GIVEN** a new flight
- **WHEN** R is pressed twice
- **THEN** full deflection flies 32 m/s

#### Scenario: Floor
- **WHEN** L is pressed six times in a new flight
- **THEN** full deflection flies 0.25 m/s

### Requirement: Gameplay tweaks switch
The gameplay tweaks MUST act only while `gameplay_tweaks_enabled = 1` (live, default 0), the game window is in the foreground, the cursor is captured and neither the settings menu nor a text entry is open, each tweak also behind its own switch (default 1).

#### Scenario: Default off
- **GIVEN** `gameplay_tweaks_enabled = 0`
- **WHEN** the mouse wheel turns while Ultrahand holds an object
- **THEN** the tweaks press nothing

### Requirement: Gameplay tweak sensitivities
Each gameplay tweak sensitivity (`gameplay_rotation_sensitivity`, `gameplay_distance_sensitivity`, `gameplay_item_sensitivity`, `gameplay_map_zoom_sensitivity`, `gameplay_weapon_sensitivity`) MUST be taken as 1 when it is not a number from 0.25 to 4.

#### Scenario: Out of range
- **GIVEN** the tweaks on, Ultrahand holding an object and `gameplay_rotation_sensitivity = 9`
- **WHEN** the wheel turns one notch
- **THEN** the game reads one rotation step, as at sensitivity 1

### Requirement: Ultrahand rotation by the wheel
With the tweaks and `gameplay_ultrahand_rotate` on, while the direct mouse hooks see Ultrahand holding an object, each wheel step (at sensitivity 1) MUST press D-pad right towards the player or left away from them (down or up while C is held and `gameplay_ultrahand_c_axis` is on) for 3 presented frames, R held around it and the right stick centred.

#### Scenario: Rotate the held object
- **GIVEN** the tweaks on and Ultrahand holding an object
- **WHEN** the wheel turns one notch towards the player
- **THEN** the game reads R with D-pad right for 3 frames

### Requirement: Ultrahand distance by the wheel
With the tweaks and `gameplay_ultrahand_distance` on, while the direct mouse hooks see Ultrahand holding an object and the right mouse button is held, each wheel step (at sensitivity 1) MUST press D-pad up away from the player or down towards them for 3 presented frames, without R, the right button reaching no binding.

#### Scenario: Distance instead
- **GIVEN** the tweaks on, `gameplay_ultrahand_distance = 1` and Ultrahand holding an object
- **WHEN** the wheel turns one notch away from the player with the right mouse button held
- **THEN** the game reads D-pad up for 3 frames and not R

### Requirement: Weapon switching by the wheel
With the tweaks and `gameplay_weapon_wheel` on, a wheel step in free roam, lock-on or on a vehicle with no menu or strip open MUST hold D-pad right and push the right stick one step per notch at sensitivity 1, until E confirms or B, the right mouse button or another context cancels.

#### Scenario: Two notches
- **GIVEN** the tweaks on, free roam and the cursor captured
- **WHEN** the wheel turns two notches
- **THEN** the game reads D-pad right held and two right-stick pulses
- **AND** E then ends the hold without reaching its binding

### Requirement: Smooth map zoom
With the tweaks and `gameplay_map_zoom` on, on game 1.4.3, a wheel turn on the Purah Pad's map that the menu cursor finds MUST push the right stick's y by a velocity that decays each poll, in place of the wheel's notch pulses, with `menu_cursor` on or off.

#### Scenario: Map open with the menu cursor off
- **GIVEN** `menu_cursor = 0`, the tweaks on, the cursor captured and the Purah Pad's map open
- **WHEN** the wheel turns away from the player
- **THEN** the game reads the right stick pushed up by an amount that fades out over the next polls, and no notch pulses

### Requirement: Quick save is for game 1.4.3
`quicksave = 1` (live, default 0) MUST be refused on game 1.1.0 and 1.2.1 with one log line per run, its keys staying ordinary bindings there.

#### Scenario: Game 1.2.1
- **GIVEN** game 1.2.1 and `quicksave = 1`
- **WHEN** the setting is read
- **THEN** the log has `quicksave: game 1.4.3 only; quick save and quick load stay off`
- **AND** F6 and F7 do nothing more than their bindings

### Requirement: Quick save keys
While quick save is on, a press of `quicksave_key` or `quickload_key` (live, defaults `f6` and `f7`) with the game window in the foreground MUST start quick save or quick load unless the settings menu or a text entry is open, the two keys reaching no binding either way.

#### Scenario: Save key
- **GIVEN** game 1.4.3, `quicksave = 1` and play
- **WHEN** F6 is pressed
- **THEN** quick save starts and F6's binding is not pressed

### Requirement: Quick save key names
A `quicksave_key` or `quickload_key` that is neither a key name of the bindings (any case) nor `none` MUST be replaced by its default with a log line.

#### Scenario: Unknown key name
- **GIVEN** `quicksave = 1` and `quickload_key = f13`
- **WHEN** the setting is read
- **THEN** the log has `quicksave: quickload_key: unknown key 'f13', f7 is used`

### Requirement: One key does not save and load
When `quickload_key` names the same key as `quicksave_key`, that key MUST save and no key load, with a log line.

#### Scenario: Same key
- **GIVEN** `quicksave = 1`, `quicksave_key = f5` and `quickload_key = f5`
- **WHEN** the setting is read
- **THEN** F5 saves, no key loads and the log has `quicksave: quickload_key is the quick save key f5: it saves, no key loads`

### Requirement: Quick save starts in play
Quick save and quick load MUST start only with a save loaded, the HUD `PlayerStatus_00` open, no menu with the focus box, no dialogue box and no loading or event fade, else showing a toast that quick save is not possible right now and logging the reason.

#### Scenario: Menu open
- **GIVEN** the inventory open
- **WHEN** the quick save key is pressed
- **THEN** nothing is saved
- **AND** the log has `quicksave: not now` with the reason `a menu is open`

### Requirement: Quick save takes a game autosave
In play, quick save MUST ask the game for one of its autosaves, the game's autosave wait skipped and its other checks kept, and copy the slot folder that save commits to `<profile>/quicksave/slot`, its name in `<profile>/quicksave/slot.txt`, with the toast *Game saved*.

#### Scenario: Saved
- **GIVEN** play where the game would autosave
- **WHEN** the quick save key is pressed
- **THEN** the game writes an autosave slot and the runtime copies it to `<profile>/quicksave/slot`
- **AND** the log has `quicksave: saved: the game's autosave in <slot> (<n> s), kept in <profile>/quicksave/slot`

#### Scenario: Game holds the save back
- **GIVEN** the game took the request
- **WHEN** no save commit comes within 5 s (checked at each pad read)
- **THEN** the log has `quicksave: not now` with a reason starting `the game held`
- **AND** the request flag quick save set, if the game had not set it already, is cleared

### Requirement: Quick load drives the load list
Quick load of an existing quick save MUST press through the game's load list (Plus, R to the System tab, Load, the first save, the confirmation) under a held picture, which comes back with the game's loading fade, or after B closes the menus when a step fails.

#### Scenario: Loaded
- **GIVEN** a quick save in the profile and play
- **WHEN** the quick load key is pressed
- **THEN** the picture shows *Loading the quick save* and holds until the game's loading fade

#### Scenario: No quick save
- **GIVEN** no `<profile>/quicksave/slot` folder
- **WHEN** the quick load key is pressed
- **THEN** the log has `quickload` with the reason `there is no quick save`

#### Scenario: Unexpected screen
- **WHEN** a step of quick load finds another menu than it expects
- **THEN** it presses B until no menu has the focus box (at most 10 presses), gives the picture back and shows *Quick load failed: see totk.log*

### Requirement: Quick load reads the quick save's files
From the confirmation on, the game's reads of a save slot's files MUST open the quick save's files instead, until the load is over (the HUD back 0.5 s after the loading fade), a menu with the focus box opens, or 120 s have passed.

#### Scenario: Load over
- **GIVEN** quick load confirmed the first save of the list
- **WHEN** the game loads it
- **THEN** the game loads the quick save's state
- **AND** the log has `quickload: slot reads go to the save again (the load is over, <n> files read from the quick save)`

### Requirement: Play time counting
In a run with a profile directory and without `--seconds`, the runtime MUST add the time since its last one-second wake to the play time when the game window has the focus and at least one frame was presented meanwhile, at most 2 s per wake.

#### Scenario: Window in the background
- **WHEN** the game window loses the focus for a minute
- **THEN** at most 1 s of that minute is counted

#### Scenario: Machine slept
- **WHEN** the machine sleeps for an hour with the game open
- **THEN** the play time grows by at most 2 s for it

#### Scenario: Scripted run
- **GIVEN** a run with `--seconds` and a profile directory
- **WHEN** it runs
- **THEN** the log has `playtime: a scripted run (--seconds); play time is shown, not counted`

### Requirement: Play time file
The play time MUST be kept in `<profile>/playtime.txt` as the line `total_seconds <n>` and read back from there at the next start.

#### Scenario: Next run
- **GIVEN** a run that ended with 3 s of play counted
- **WHEN** the game starts again
- **THEN** the log has `playtime: 0 h 00 min played before this run (...)`

#### Scenario: No file yet
- **GIVEN** no `playtime.txt` in the profile
- **WHEN** the game starts
- **THEN** the count starts from zero

### Requirement: Play time saved
The runtime MUST write `playtime.txt` atomically every 30 s, at a one-second wake, when the total's whole seconds changed since the last write, and again when the window closes or the guest exits the process.

#### Scenario: Periodic save
- **GIVEN** a run that started with no `playtime.txt` and is played
- **WHEN** 32 s pass
- **THEN** `playtime.txt` holds the total counted

#### Scenario: Window closed
- **WHEN** the game window is closed after 3 s more of play
- **THEN** `playtime.txt` holds the total with those 3 s

### Requirement: Damaged play time file
A `playtime.txt` that does not read as `total_seconds <n>`, or holds more than a hundred years, MUST be kept whole as `playtime.txt.bad` (when that file can be written) while the count starts again from zero.

#### Scenario: Edited by hand
- **GIVEN** `playtime.txt` holding `total_seconds twelve`
- **WHEN** the game starts
- **THEN** `playtime.txt.bad` holds that text and the play time counts from zero

### Requirement: Discord Rich Presence is off by default
While `discord_rpc = 0` (live, the default) a game run MUST keep no connection to a Discord client and send it nothing.

#### Scenario: Switched off while connected
- **GIVEN** a connection to a running Discord client
- **WHEN** `discord_rpc` is set to 0 in the menu
- **THEN** the connection is closed within 2.5 s (half a second's wait plus an exchange under way of at most 2 s)

### Requirement: Discord connection
With `discord_rpc = 1` the runtime MUST connect to the first of the pipes `discord-ipc-0` to `discord-ipc-9` that answers the handshake with a frame within 2 s, trying again every 15 s while none does.

#### Scenario: No client running
- **GIVEN** `discord_rpc = 1` and no Discord client
- **WHEN** the game runs
- **THEN** the log has `discord: no client is running; trying again every 15 s while the setting is on`

### Requirement: Discord activity
While connected, the runtime MUST set the activity with the game update and the port version without its `+` suffix as its details, the process start as its start time and the `discord_image` asset as its large image.

#### Scenario: Connected
- **GIVEN** `discord_rpc = 1` and a running Discord client
- **WHEN** the game runs on update 1.4.3
- **THEN** the SET_ACTIVITY frame's details start `Game 1.4.3` and its start time is the process's start

### Requirement: Discord keep-alive
While connected, the runtime MUST send the activity again every 60 s and, when a send fails, close the connection and connect again 15 s later.

#### Scenario: Client gone
- **GIVEN** a connection whose client quits
- **WHEN** the next send fails
- **THEN** the log has `discord: the connection broke; reconnecting`
- **AND** the next connection attempt comes 15 s later

### Requirement: Discord settings checked
A `discord_app_id` that is not 1 to 20 digits, or a `discord_image` that is not 1 to 63 letters, digits, `_` or `-`, MUST be replaced by its default with a log line.

#### Scenario: Bad application id
- **GIVEN** `discord_app_id = my-app`
- **WHEN** the presence thread reads its settings
- **THEN** the log has `discord: DISCORD_APP_ID does not fit what the Rich Presence protocol takes; using ...`
- **AND** the project's own application id is used

## Open Questions
- `cheats_frame` in `runtime/cheats.c` reads the buttons through `input_poll`, the game's own poll, from the menu overlay's frame hook (`runtime/ui/menu.cpp` `menu_overlay_frame`): that call also takes wheel notches, applies one-shot script lines, writes the input recording and runs `menu_cursor_poll`, which its comment says runs on the game thread; is a second full poll per frame intended while data or key cheats are loaded?
- `rt_patches_init` in `runtime/patches.c` turns a built master cheat's patch set (generated on by `tools/cheats.py`) off when `cheat_<hash>` is set to 0 for it, while `cheats_init` in `runtime/cheats.c` counts every master as on, a data master runs whatever its switch holds, and `cheats_set` ignores a master's switch; is a master's switch meant to stop it?
- `amiibo_get_application_area` in `runtime/amiibo.c` copies 0xD8 bytes from offset 0xDC of the dump as it is on the file, while its comment speaks of a decrypted application area; for an encrypted dump (as tag readers save them) the game gets encrypted bytes. Is a decrypted dump expected?
- `amiibo_tap_tag` in `runtime/amiibo.c` signals no activate event; the game learns of a tag tapped during a detection only when it attaches the event again (`ov_nfp_attach_activate` in `runtime/ov_system.c`) or starts detection again through the IPC path (`runtime/nfp.c`, StartDetectionNfp). Is that enough for every amiibo prompt of the game?
- The auto-lift switch and delay of the amiibo tab (`amiibo_set_auto_remove`, `amiibo_set_auto_remove_delay_s` in `runtime/amiibo.c`) are not settings and reset at each start, and the setter accepts 0.5 to 10 s while the menu's slider offers 1 to 6 s; is that intended?
- The gameplay tweaks' Ultrahand and weapon tweaks depend on `input_camera_context` (`runtime/mouse_direct.c`), which reports no context while the `mouse_direct` patch set is off; `docs/controls.md` ("Gameplay tweaks") names no such condition. Should it?
