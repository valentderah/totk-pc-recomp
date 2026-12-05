# settings-ui Specification

## Purpose
The in-game settings menu and the performance overlay as user interface: the tabs, how option rows show and change
settings, which rows are greyed or hidden and when, the remapping page, the confirmations, the menu languages of
`runtime/ui_text.c` and the play time row. How settings are read, defaulted and saved is `settings`'s (the scene
upscaler the settings name included); the keys that open the menu and the remapping tables are `input`'s; the
overlay's numbers are `frame-rate-and-performance`'s; what a mod, cheat or amiibo row does is `mods`'s and
`gameplay-extras`'s.

## Requirements

### Requirement: Tabs and their order
The menu MUST show the tabs Screen, Game, Sound, Controls, Amiibo, Menu, Advanced, Mods and Cheats in that order, the next-tab and previous-tab keys stepping through them and wrapping at the ends.

#### Scenario: Step past the last tab
- **GIVEN** the menu open on the Cheats tab and no confirmation or key capture open
- **WHEN** the player presses the next-tab key (R on the gamepad)
- **THEN** the Screen tab is shown with its first row under the cursor

### Requirement: Confirmation holds the tab
The next-tab and previous-tab keys MUST leave the tab as it is while a key capture or a confirmation of the Controls or Advanced tab is open.

#### Scenario: Confirmation open
- **GIVEN** the reset confirmation open on the Advanced tab
- **WHEN** the player presses the previous-tab key
- **THEN** the tab does not change

### Requirement: Open menu blocks game input
The game MUST receive no input while the menu is open, nor after it closes until the first poll with nothing held or, with something still held, until one second after the close.

#### Scenario: Closing with a button held
- **GIVEN** the menu open
- **WHEN** it closes while the player keeps a button held
- **THEN** the game gets no input until the button is released or one second has passed since the close

### Requirement: Closing the menu
The menu MUST close on Continue, and on B or Esc while no confirmation or key capture is open.

#### Scenario: Closing with B
- **GIVEN** the menu open with no confirmation shown
- **WHEN** the player presses B on the gamepad
- **THEN** the menu closes

#### Scenario: B in a confirmation
- **GIVEN** the reset confirmation open
- **WHEN** the player presses B
- **THEN** the confirmation closes and the menu stays open

### Requirement: Rows fixed by the environment are greyed
An option row (not a binding row) whose setting a `TOTK_*` environment variable sets MUST be drawn greyed, stay selectable, change nothing on any step, and show `set by environment variable` under its label and, with the variable's name, in its description.

#### Scenario: Volume set in the environment
- **GIVEN** `TOTK_VOLUME=70`
- **WHEN** the player selects the master volume row on the Sound tab and presses right
- **THEN** the value stays `70 %` and the row is grey
- **AND** the description ends with `set by environment variable TOTK_VOLUME`

### Requirement: Read-at-start rows say after restart
An option row whose setting the defaults table marks as read at start MUST show `after restart` under its label and at the end of its description, unless the row is greyed.

#### Scenario: Render scale
- **GIVEN** the Screen tab
- **WHEN** the render scale row is shown
- **THEN** it has the note `after restart`

#### Scenario: Live setting
- **WHEN** the master volume row is shown
- **THEN** it has no `after restart` note

### Requirement: Default mark
A toggle, choice or slider row MUST show the `default` mark under its value while the value equals the defaults table's default of its setting and the row has no note of its own.

#### Scenario: Unchanged FOV
- **GIVEN** no `fov` setting
- **WHEN** the Screen tab shows the FOV row
- **THEN** the value `100 %` carries the `default` mark

#### Scenario: Changed FOV
- **GIVEN** `fov = 110`
- **WHEN** the row is shown
- **THEN** it has no `default` mark

### Requirement: Choice rows step
A choice row MUST step to the next value on A or a click, from the last value to the first, and one value on left or right, stopping at the ends.

#### Scenario: A on the last choice
- **GIVEN** the presentation row on `immediate`, its last value
- **WHEN** the player presses A
- **THEN** it becomes `mailbox`

#### Scenario: Right on the last choice
- **GIVEN** the same row on `immediate`
- **WHEN** the player presses right
- **THEN** it stays `immediate`

### Requirement: Slider rows step
A slider row MUST step up one step on A or a click, going to its lowest value past the top, and one step on left or right, stopping at the ends, ten steps at a time on a slider of more than 40 steps once left or right has been held over a second.

#### Scenario: A at the top
- **GIVEN** the master volume row on `100 %`
- **WHEN** the player presses A
- **THEN** it becomes `0 %`

#### Scenario: Held right on a long slider
- **GIVEN** the HDR peak brightness row on 1000, a slider of 50 per step from 400 to 10000
- **WHEN** the player holds right for more than a second
- **THEN** each further repeat raises the value by 500

### Requirement: Toggle rows flip
A toggle row MUST flip its setting on A, a click, left or right.

#### Scenario: Left on a toggle
- **GIVEN** the fullscreen row on Off
- **WHEN** the player presses left
- **THEN** it shows On

### Requirement: Automatic choice unsets the key
A row choice that stands for the setting unset (Automatic, System default) MUST remove the key from memory, and its active line from `totk.ini` at the next write.

#### Scenario: GPU back to automatic
- **GIVEN** `gpu_index = 1` in `totk.ini`
- **WHEN** the player steps the GPU row to Automatic and the menu writes the file
- **THEN** `totk.ini` has no active `gpu_index` line

### Requirement: Menu changes are written soon
A row change MUST be written to `totk.ini` on the first menu frame 400 ms or more after the last row change while the menu stays open, or on the next presented frame once the menu is closed.

#### Scenario: Slider held
- **GIVEN** the player holding right on the volume row
- **WHEN** the value changes on many frames in a row
- **THEN** `totk.ini` is not written before the changes have stopped for 400 ms

#### Scenario: Closing
- **GIVEN** a change made less than 400 ms ago
- **WHEN** the menu closes
- **THEN** `totk.ini` is written on the next presented frame

### Requirement: Failed write is shown
While the last write of `totk.ini` failed, the menu MUST show `could not save settings` on the left of its bottom row.

#### Scenario: Read-only totk.ini
- **GIVEN** a read-only `totk.ini`
- **WHEN** the player changes a row and the menu writes the file
- **THEN** the bottom row shows `could not save settings` until a later write succeeds
- **AND** the changed value applies for this session

### Requirement: Failed write is logged once
The first failed write of a row change in a run MUST log one line, and later failed writes of row changes in that run none.

#### Scenario: Two failed writes
- **GIVEN** a read-only `totk.ini`
- **WHEN** the player changes two rows, each written after its own 400 ms wait
- **THEN** the log has `menu: could not write totk.ini; the changed settings hold for this session` once

### Requirement: HUD width row by game resolution shape
The Screen tab MUST show the HUD width row only while the shape of the game resolution in the settings is wider than 16:9 by more than about 1% (16:9 below 0.99 times the shape).

#### Scenario: 16:9 resolution
- **GIVEN** `output_res = 2560x1440`
- **WHEN** the Screen tab is shown
- **THEN** it has no HUD width row

### Requirement: HUD width 21:9 choice
The HUD width row MUST offer `21:9` only while the game resolution's shape is wider than 21:9 by more than about 1%, and `full` and `16:9` whenever it is shown.

#### Scenario: 32:9 resolution
- **GIVEN** `output_res = 5120x1440`
- **WHEN** the HUD width row is stepped
- **THEN** it offers full, 21:9 and 16:9

#### Scenario: 19.5:9 resolution
- **GIVEN** `output_res = 2340x1080`
- **WHEN** the HUD width row is stepped
- **THEN** it offers full and 16:9

### Requirement: Upscaler rows follow the scene upscaler
The Screen tab MUST show the DLSS mode row only while the scene upscaler the settings name is not off, the FSR sharpness row only for `fsr3` or `fsr4`, and the DLSS preset, characters mask, fixed exposure and effects-after rows only for `dlss`.

#### Scenario: FSR 3
- **GIVEN** `scene_upscaler = fsr3`
- **WHEN** the Screen tab is shown
- **THEN** it has the mode and FSR sharpness rows and none of the DLSS-only rows

#### Scenario: Off
- **GIVEN** no scene upscaler
- **WHEN** the Screen tab is shown
- **THEN** none of these rows are shown

### Requirement: Scene upscaler choices that cannot run
The scene upscaler row MUST leave out DLSS, or on Windows FSR 4, when that engine cannot run on this machine and say why in the note under the value, unless the settings name that engine, which then stays in the list with the note.

#### Scenario: No NVIDIA GPU
- **GIVEN** a GPU that cannot run DLSS and `scene_upscaler = off`
- **WHEN** the scene upscaler row is stepped
- **THEN** DLSS is not offered and the note says why

#### Scenario: Named anyway
- **GIVEN** a GPU that cannot run DLSS and `scene_upscaler = dlss`
- **WHEN** the Screen tab is shown
- **THEN** the row shows DLSS with the note saying why

### Requirement: FSR 4 outside Windows
On a platform other than Windows the scene upscaler row MUST leave FSR 4 out without a note, unless the settings name `fsr4`, which then stays with a note.

#### Scenario: Linux
- **GIVEN** Linux and `scene_upscaler = off`
- **WHEN** the scene upscaler row is stepped
- **THEN** FSR 4 is not offered and no note mentions it

### Requirement: Missing layout note under the game resolution
When the game resolution in the settings needs a layout folder of its shape, or the prompts' folder at that shape, that the install lacks, the game resolution row MUST say in its note that the folder is being made, did not start being made, or is missing.

#### Scenario: Generator failed
- **GIVEN** a game resolution of a shape without its layout folder and a generator that did not start
- **WHEN** the Screen tab is shown
- **THEN** the game resolution row has the note for a failed start

### Requirement: Retry row for the layout folders
A retry row MUST follow the game resolution row while the generator of the folders it needs failed to start, and start the generator again when chosen.

#### Scenario: Retry shown
- **GIVEN** a game resolution of a shape without its layout folder and a generator that did not start
- **WHEN** the Screen tab is shown
- **THEN** a retry row follows the game resolution row

### Requirement: Free camera switch needs 1.4.3
On the Controls tab the free camera switch MUST be greyed, with the note that it needs game 1.4.3, on a game version other than 1.4.3.

#### Scenario: Game 1.2.1
- **GIVEN** a build for game 1.2.1
- **WHEN** the Controls tab is shown
- **THEN** the free camera switch is grey with the note `Game version 1.4.3 only`

### Requirement: Free camera combo needs the running hook
The free camera combo row MUST be greyed while the free camera is not available: another game version than 1.4.3, or its patch set not on in this run.

#### Scenario: Switch on, not restarted
- **GIVEN** game 1.4.3, a start with `freecam_patch` off, and `freecam_patch` then set to 1 in the menu
- **WHEN** the Controls tab is shown
- **THEN** the switch can be changed and the combo row is grey

### Requirement: Free camera key row says why
While the free camera is not available, the free camera key row MUST stay selectable and add the reason to its description.

#### Scenario: Key row on 1.2.1
- **GIVEN** a build for game 1.2.1
- **WHEN** the free camera key row is selected
- **THEN** it can be changed and its description ends with `Game version 1.4.3 only`

### Requirement: Gameplay tweak rows behind their switch
The Controls tab MUST show the rows of the individual gameplay tweaks only while `gameplay_tweaks_enabled` reads true.

#### Scenario: Switch off
- **GIVEN** `gameplay_tweaks_enabled = 0`
- **WHEN** the Controls tab is shown
- **THEN** only the gameplay tweaks switch row of that group is shown

### Requirement: Gyro calibrate row behind its switch
The Controls tab MUST show the Calibrate gyro row, with the state of the last calibration as its value, only while gyro calibration is on.

#### Scenario: Calibration off
- **GIVEN** `gyro_calibration = 0`
- **WHEN** the Controls tab is shown
- **THEN** it has no Calibrate gyro row

### Requirement: Validation row needs the layer
The Advanced tab MUST grey the Vulkan validation row with a note while the `VK_LAYER_KHRONOS_validation` instance layer is missing and `vk_validation` reads false.

#### Scenario: Layer not installed
- **GIVEN** a machine without the Khronos validation layer and `vk_validation` unset
- **WHEN** the Advanced tab is shown
- **THEN** the validation row is grey and cannot be switched on

### Requirement: Use-without-code switch
The Mods tab MUST show a "use without its code" switch under a mod only when that mod has a code module or an ExeFS patch file the port cannot apply.

#### Scenario: Mod without code
- **GIVEN** a mod with only RomFS files
- **WHEN** the Mods tab is shown
- **THEN** no "use without its code" switch follows its row

### Requirement: Global use-without-code holds the switches
While `mods_without_code` reads true, each "use without its code" switch MUST show on, greyed, and not change.

#### Scenario: All mods without code
- **GIVEN** `mods_without_code = 1` and a mod with a code module
- **WHEN** the Mods tab is shown
- **THEN** the switch under that mod shows on, is grey and cannot be changed

### Requirement: Cheat rows that cannot be switched
The Cheats tab MUST grey, with the reason as the row's note, a cheat that is a master code, one that only restores the game's code, one that waits for a rebuild, and one the cheat engine marks unsupported (an opcode the cheat VM cannot run or that is cut short, or a cheat kind it does not know).

#### Scenario: Unsupported cheat
- **GIVEN** a cheat the cheat engine marks unsupported
- **WHEN** the Cheats tab is shown
- **THEN** its row is grey with the note `not supported` and the reason in the description

### Requirement: Cheats tab without cheats
With no cheats read at start the Cheats tab MUST show a text saying where cheat files go instead of rows.

#### Scenario: No cheats
- **GIVEN** no cheats read at start
- **WHEN** the Cheats tab is shown
- **THEN** it shows that text and no cheat rows

### Requirement: Play time row
The Game tab MUST show the play time across runs in hours and minutes with this run's time as its note, and leave the row out while play time is not counted.

#### Scenario: Counted
- **GIVEN** a profile directory and 90 minutes of play time
- **WHEN** the Game tab is shown with the English menu language
- **THEN** the play time row shows `1 h 30 min` and a `this run: ...` note

#### Scenario: No profile directory
- **GIVEN** no profile directory
- **WHEN** the Game tab is shown
- **THEN** it has no play time row

### Requirement: Restart now for new prompts
The Controls tab MUST offer Restart now only while the prompts note says the prompts change after a restart.

#### Scenario: Prompts changed
- **GIVEN** the prompts changed to Xbox in the menu and their folder present
- **WHEN** the Controls tab is shown
- **THEN** a Restart now row follows the prompts row

### Requirement: Restart writes totk.ini first
The restart confirmation, with Cancel selected first, MUST restart the game with the same command line only after a save of the pending settings to `totk.ini` succeeds, and keep the game running otherwise.

#### Scenario: Restart
- **GIVEN** the restart confirmation open and a writable `totk.ini`
- **WHEN** the player confirms
- **THEN** the game closes and starts again with the same command line

#### Scenario: totk.ini cannot be written
- **GIVEN** a read-only `totk.ini` and a pending prompts change
- **WHEN** the player confirms Restart now
- **THEN** the game keeps running and the confirmation shows `could not save settings`

### Requirement: Restart waits for a game save
The restart confirmation MUST disable its restart button while the game writes a save.

#### Scenario: Saving
- **GIVEN** the restart confirmation open while the game writes a save
- **WHEN** the player selects the restart button
- **THEN** it cannot be pressed until the save is written

### Requirement: Reset all settings
After its confirmation, with Cancel selected first, "Reset all settings to defaults" on the Advanced tab MUST reset every key of the defaults table that the environment does not set, and have `totk.ini` written as after a row change.

#### Scenario: Reset with an environment key
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_FPS_LIMIT=30` in the environment
- **WHEN** the player confirms the reset and the menu writes the file
- **THEN** the active volume line leaves `totk.ini` and the frame limit stays 30
- **AND** the log has `menu: reset <n> settings to their defaults`

### Requirement: Remapping capture
On the Controls tab, activating a binding cell MUST open a window that gives a key cell the next key or mouse button pressed and the controller cell the next controller button.

#### Scenario: New key
- **GIVEN** the first key cell of A selected
- **WHEN** the player presses Enter and then F
- **THEN** A's first key becomes F and a `bind_a` line is written to `totk.ini` with the next write

### Requirement: Remapping capture ends without a change
The capture window MUST end without a change on Esc, more than 5 seconds after it opened without a press, or on a controller button pressed for a key cell, and close on the first frame more than 0.35 s after it ends.

#### Scenario: Timeout
- **GIVEN** a capture window open
- **WHEN** nothing is pressed for five seconds
- **THEN** the window closes within the next half second and the binding is unchanged

#### Scenario: Controller button for a key cell
- **GIVEN** a capture window open for a key cell
- **WHEN** the player presses a controller button
- **THEN** the window closes and the binding is unchanged

### Requirement: Clearing a binding cell
A selected binding cell MUST be cleared by Delete, Backspace or the gamepad's top face button.

#### Scenario: Clear a key
- **GIVEN** the second key cell of ZL selected
- **WHEN** the player presses Delete
- **THEN** ZL keeps only its first key

### Requirement: Stick cells are fixed
The controller cell of a stick direction and of the shake action MUST be greyed and skipped by the cursor.

#### Scenario: Stick direction
- **WHEN** the cursor moves along the left-stick-up row
- **THEN** it skips the controller cell, which shows the left stick greyed

### Requirement: Reset all buttons
The "Reset all buttons" row MUST remove every `bind_*` key the environment does not set from memory, and from `totk.ini` at the next write, so each action returns to its default bindings.

#### Scenario: Remapped buttons
- **GIVEN** `bind_a` and `bind_x` lines in `totk.ini`
- **WHEN** the player chooses Reset all buttons and the menu writes the file
- **THEN** both lines leave `totk.ini` and the log has `menu: reset 2 button bindings`

### Requirement: Menu language setting
The menu and performance overlay text MUST be in the language `menu_lang` names, from the next frame after a change.

#### Scenario: Changed in the menu
- **WHEN** the player steps the menu language row on the Menu tab to Deutsch
- **THEN** the menu text is German from the next frame

### Requirement: Menu language follows the system
With `menu_lang` unset the menu language MUST be the system UI language when it has menu text, else that language without its region, else Simplified Chinese for any Chinese, else English.

#### Scenario: Russian Windows
- **GIVEN** no `menu_lang` and a system UI language `ru-RU`
- **WHEN** the menu opens
- **THEN** its text is Russian

#### Scenario: Traditional Chinese Windows
- **GIVEN** no `menu_lang` and a system UI language `zh-TW`
- **WHEN** the menu opens
- **THEN** its text is Simplified Chinese

### Requirement: Missing translation falls back to English
A menu text the chosen language's catalog row leaves undefined or empty MUST be shown in English.

#### Scenario: Untranslated string
- **GIVEN** a catalog id with English text and no Vietnamese text
- **WHEN** the menu language is `vi`
- **THEN** that text shows in English

### Requirement: Performance overlay cycling
While the environment does not set `TOTK_PERF_OVERLAY`, each press of the overlay key (F10, or L3 and R3) MUST step `perf_overlay` from off to fps to full and back to off, and have `totk.ini` written on the next presented frame.

#### Scenario: F10 twice
- **GIVEN** `perf_overlay` unset
- **WHEN** the player presses F10 twice
- **THEN** the full panel is shown and `totk.ini` has `perf_overlay = full`

### Requirement: Menu test hooks
`TOTK_MENU_TEST=<frame>[:<frames per page>]` MUST open the menu on its first tab at that presented frame, keep each tab the given frames (30 by default), shoot each tab's last frame to `menu-test-<frame>-<page>.png` in `TOTK_MENU_TEST_DIR` (default the working directory), and close the menu after the last tab.

#### Scenario: Screenshot run
- **GIVEN** `TOTK_MENU_TEST=600` and the menu closed at frame 600
- **WHEN** the game presents frame 600 and the frames after it
- **THEN** the menu opens on the Screen tab and nine screenshots are written, one per tab, then the menu closes

## Open Questions
- `runtime/ui/menu.h` (header comment) lists the tabs as Screen, Game, Mods, Sound, Controls and Menu, while `runtime/ui/menu.cpp` (`TAB_*` enum, `kTabNames`) has nine tabs in another order. Should the comment follow the code?
- `docs/controls.md` ("the menu tabs (L, R) are Q and R") disagrees with `runtime/ui/menu.cpp` `layout_menu`, which steps tabs with Q and E. Which is intended?
- The English description of "Reset all settings to defaults" is "Applies to every tab." (`runtime/ui_text.c`), but `reset_all` in `runtime/ui/menu.cpp` resets only the keys of the `metas[]` table: the button bindings, the mod order and switches and the cheats stay. Should the text or the reset change?
- `reset_all` also resets `gyro_bias_x/y/z` and `gyro_bias_pad`, which the Calibrate gyro row writes (`runtime/cfg.c` `metas[]`), so a reset loses the gyro calibration. Intended?
- Binding rows (`opt_bind_row`, `runtime/ui/option_rows.cpp`) are not greyed when the environment sets their `TOTK_BIND_*` variable; only the description names it, and a change goes through `cfg_set` without effect while the variable is set. Intended?
- The `default` mark (`opt_choice_list`, `opt_toggle`, `opt_slider` in `runtime/ui/option_rows.cpp`) compares with the `metas[]` default, not with the Steam Deck profile's value (`runtime/cfg.c` `DECK`), so on a Steam Deck the 40 fps limit shows without the mark. Intended?
- `layout_menu` (`runtime/ui/menu.cpp`) sets `g_modal` back to false at the end of every frame on a tab other than Controls and Advanced, so while the Restart confirmation is open on the Mods or Cheats tab (`restart_confirm` from `tab_mods` / `tab_cheats`), the tab keys still switch tabs. Intended?
- `menu_perf_cycle` (`runtime/ui/menu.cpp`) calls `cfg_set` and asks for a `cfg_save` even while `TOTK_PERF_OVERLAY` is set in the environment, so the overlay key then writes a `perf_overlay` line to `totk.ini` without changing the overlay. Intended?
