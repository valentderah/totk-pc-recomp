# settings-ui Specification

## Purpose
The in-game settings menu and the performance overlay as user interface: the tabs, how option rows show and change
settings, which rows are greyed or hidden and when, the remapping page, the confirmations, the menu languages of
`runtime/ui_text.c` and the play time row. How settings are read, defaulted and saved is `settings`'s; the keys that
open the menu and the remapping tables are `input`'s; the overlay's numbers are `frame-rate-and-performance`'s; what a
mod, cheat or amiibo row does is `mods`'s and `gameplay-extras`'s.

## Requirements

### Requirement: Tabs and their order
The menu MUST show the tabs Screen, Game, Sound, Controls, Amiibo, Menu, Advanced, Mods and Cheats in that order, where R (gamepad) or E (keyboard) steps to the next tab and L or Q to the previous, wrapping at the ends, while no key capture and no confirmation of the Controls or Advanced tab is open.

#### Scenario: Step past the last tab
- **GIVEN** the menu open on the Cheats tab
- **WHEN** the player presses R on the gamepad or E on the keyboard
- **THEN** the Screen tab is shown with its first row under the cursor

#### Scenario: Confirmation open
- **GIVEN** the reset confirmation open on the Advanced tab
- **WHEN** the player presses Q
- **THEN** the tab does not change

### Requirement: Version on the title line
The menu's title line MUST show the port version and the game update as `major.minor.patch`, right-aligned.

#### Scenario: Game 1.4.3
- **GIVEN** a build for game 1.4.3
- **WHEN** the menu opens with the English menu language
- **THEN** the title line has `TotK Recomp <port version>, game 1.4.3`

### Requirement: Open menu takes the input
While the menu is open the game MUST receive no input; Continue closes the menu, and so do B and Esc while no confirmation or key capture is open.

#### Scenario: Closing with B
- **GIVEN** the menu open with no confirmation shown
- **WHEN** the player presses B on the gamepad
- **THEN** the menu closes and the game gets input again once nothing is held, or one second after closing with something still held

#### Scenario: B in a confirmation
- **GIVEN** the reset confirmation open
- **WHEN** the player presses B
- **THEN** the confirmation closes and the menu stays open

### Requirement: Rows fixed by the environment are greyed
An option row whose setting a `TOTK_*` environment variable sets MUST be drawn greyed, change nothing on A, a click, left or right, stay selectable, and show `set by environment variable` under its label and with the variable's name in its description.

#### Scenario: Volume set in the environment
- **GIVEN** `TOTK_VOLUME=70`
- **WHEN** the player selects the master volume row on the Sound tab and presses right
- **THEN** the value stays 70 % and the row is grey
- **AND** the description ends with `set by environment variable` followed by `TOTK_VOLUME`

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
An option row MUST show the `default` mark under its value while the value equals the defaults table's default of its setting and the row has no note of its own.

#### Scenario: Unchanged FOV
- **GIVEN** no `fov` setting
- **WHEN** the Screen tab shows the FOV row
- **THEN** the value 100 % carries the `default` mark

#### Scenario: Changed FOV
- **GIVEN** `fov = 110`
- **WHEN** the row is shown
- **THEN** it has no `default` mark

### Requirement: Stepping a row
A choice or slider row MUST step to the next value on A or a click, wrapping from the last value to the first, and one value on left or right (ten on a slider of more than 40 steps once left or right is held over a second), stopping at the ends, while a toggle flips on any of these.

#### Scenario: A on the last choice
- **GIVEN** the presentation row on `immediate`, its last value
- **WHEN** the player presses A
- **THEN** it becomes `mailbox`

#### Scenario: Right on the last choice
- **GIVEN** the same row on `immediate`
- **WHEN** the player presses right
- **THEN** it stays `immediate`

### Requirement: Automatic choice unsets the key
A row choice that stands for the setting unset (Automatic, System default) MUST remove the key from memory and its active line from `totk.ini` at the next write.

#### Scenario: GPU back to automatic
- **GIVEN** `gpu_index = 1` in `totk.ini`
- **WHEN** the player steps the GPU row to Automatic and the menu writes the file
- **THEN** `totk.ini` has no active `gpu_index` line

### Requirement: Menu changes are written soon
A row change MUST be written to `totk.ini` no later than about 400 ms after the last change while the menu is open, and at once when the menu closes with a write pending.

#### Scenario: Slider held
- **GIVEN** the player holding right on the volume row
- **WHEN** the value changes on many frames in a row
- **THEN** `totk.ini` is written once the changes stop for 400 ms, not on every frame

#### Scenario: Closing
- **GIVEN** a change made less than 400 ms ago
- **WHEN** the menu closes
- **THEN** `totk.ini` is written on the next presented frame

### Requirement: Failed write is shown
While the last write of `totk.ini` failed, the menu MUST show `could not save settings` on the left of its bottom row; the first failed write of a row change in a run also logs `menu: could not write totk.ini; the changed settings hold for this session`.

#### Scenario: Read-only totk.ini
- **GIVEN** a read-only `totk.ini`
- **WHEN** the player changes a row and the menu writes the file
- **THEN** the bottom row shows `could not save settings` until a later write succeeds
- **AND** the changed value applies for this session

### Requirement: HUD width row by game resolution shape
The Screen tab MUST show the HUD width row only while the game resolution's shape is wider than 16:9 by more than 1%, and offer `21:9` in it only while that shape is wider than 21:9 by more than 1%.

#### Scenario: 16:9 resolution
- **GIVEN** `output_res = 2560x1440`
- **WHEN** the Screen tab is shown
- **THEN** it has no HUD width row

#### Scenario: 32:9 resolution
- **GIVEN** `output_res = 5120x1440`
- **WHEN** the HUD width row is stepped
- **THEN** it offers full, 21:9 and 16:9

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
The scene upscaler row MUST leave out an engine that cannot run on this machine and say why in the note under the value, keep such an engine in the list while the settings name it, and on a platform other than Windows leave FSR 4 out without a note unless the settings name it.

#### Scenario: No NVIDIA GPU
- **GIVEN** a GPU that cannot run DLSS and `scene_upscaler = off`
- **WHEN** the scene upscaler row is stepped
- **THEN** DLSS is not offered and the note says why

### Requirement: Missing layout note under the game resolution
When the game resolution in the settings needs a layout folder of its shape, or the prompts' folder at that shape, that the install lacks, the game resolution row MUST say in its note that the folder is being made, could not be made, or is missing, with a retry row under it while its generator failed to start.

#### Scenario: Generator failed
- **GIVEN** a game resolution of a shape without its layout folder and a generator that did not start
- **WHEN** the Screen tab is shown
- **THEN** the game resolution row has the note for a failed start and a retry row follows it

### Requirement: Free camera rows by game version
On the Controls tab the free camera switch MUST be greyed on a game version other than 1.4.3, the free camera combo row greyed while the free camera is not available (switch off, not yet restarted, or another game version), and the free camera key row left selectable with the reason added to its description.

#### Scenario: Game 1.2.1
- **GIVEN** a build for game 1.2.1
- **WHEN** the Controls tab is shown
- **THEN** the free camera switch and combo rows are grey with the note that they need game 1.4.3

#### Scenario: Switch on, not restarted
- **GIVEN** game 1.4.3 and `freecam_patch` just set to 1 in the menu
- **WHEN** the Controls tab is shown
- **THEN** the switch can be changed and the combo row is grey

### Requirement: Gameplay tweak rows behind their switch
The Controls tab MUST show the rows of the individual gameplay tweaks only while `gameplay_tweaks_enabled` reads true.

#### Scenario: Switch off
- **GIVEN** `gameplay_tweaks_enabled = 0`
- **WHEN** the Controls tab is shown
- **THEN** only the gameplay tweaks switch row of that group is shown

### Requirement: Gyro calibrate row behind its switch
The Controls tab MUST show the Calibrate gyro row, with the state of the last calibration as its value, only while `gyro_calibration` reads true.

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
The Mods tab MUST show a "use without its code" switch under a mod only when that mod has code the port cannot run, and grey it while `mods_without_code` reads true.

#### Scenario: All mods without code
- **GIVEN** `mods_without_code = 1` and a mod with a code module
- **WHEN** the Mods tab is shown
- **THEN** the switch under that mod shows on, is grey and cannot be changed

### Requirement: Cheat rows that cannot be switched
The Cheats tab MUST grey, with the reason as the row's note, a cheat that is a master code, one that only restores the game's code, one that waits for a rebuild, and one this game version does not support.

#### Scenario: Unsupported cheat
- **GIVEN** a cheat the cheat engine marks unsupported
- **WHEN** the Cheats tab is shown
- **THEN** its row is grey with the unsupported note and the reason in the description

#### Scenario: No cheats
- **GIVEN** no cheats read at start
- **WHEN** the Cheats tab is shown
- **THEN** it shows a text saying where cheat files go instead of rows

### Requirement: Play time row
The Game tab MUST show the play time across runs in hours and minutes with this run's time as its note, and leave the row out while play time is not counted for lack of a profile directory.

#### Scenario: Counted
- **GIVEN** a profile directory and 90 minutes of play time
- **WHEN** the Game tab is shown with the English menu language
- **THEN** the play time row shows `1 h 30 min` and a `this run:` note

#### Scenario: No profile directory
- **GIVEN** no profile directory
- **WHEN** the Game tab is shown
- **THEN** it has no play time row

### Requirement: Restart now for new prompts
The Controls tab MUST offer Restart now only while the prompts note says the prompts change after a restart, with a confirmation (Cancel selected first) that restarts the game only after `totk.ini` is written and disables its restart button while the game writes a save.

#### Scenario: Prompts changed
- **GIVEN** the prompts changed to Xbox and their folder present
- **WHEN** the player confirms Restart now
- **THEN** `totk.ini` is written and the game closes and starts again with the same command line

#### Scenario: totk.ini cannot be written
- **GIVEN** a read-only `totk.ini`
- **WHEN** the player confirms Restart now
- **THEN** the game keeps running and the confirmation shows `could not save settings`

### Requirement: Reset all settings
After its confirmation, with Cancel selected first, "Reset all settings to defaults" on the Advanced tab MUST reset every key of the defaults table that the environment does not set and write `totk.ini` soon after.

#### Scenario: Reset with an environment key
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_FPS_LIMIT=30` in the environment
- **WHEN** the player confirms the reset
- **THEN** the active volume line leaves `totk.ini` and the frame limit stays 30
- **AND** the log has `menu: reset <n> settings to their defaults`

### Requirement: Remapping capture
On the Controls tab, activating a binding cell MUST open a window that gives a key cell the next key or mouse button pressed and the controller cell the next controller button, and ends without a change on Esc, after 5 seconds without a press, or when a controller button is pressed for a key cell.

#### Scenario: New key
- **GIVEN** the first key cell of A selected
- **WHEN** the player presses Enter and then F
- **THEN** A's first key becomes F and a `bind_a` line is written to `totk.ini` soon after

#### Scenario: Timeout
- **GIVEN** a capture window open
- **WHEN** nothing is pressed for five seconds
- **THEN** the window closes and the binding is unchanged

### Requirement: Clearing and fixed binding cells
A selected binding cell MUST be cleared by Delete, Backspace or the gamepad's top face button, while the controller cell of a stick direction or of the shake key is greyed and skipped by the cursor.

#### Scenario: Clear a key
- **GIVEN** the second key cell of ZL selected
- **WHEN** the player presses Delete
- **THEN** ZL keeps only its first key

#### Scenario: Stick direction
- **WHEN** the cursor moves along the left-stick-up row
- **THEN** it skips the controller cell, which shows the left stick greyed

### Requirement: Reset all buttons
The "Reset all buttons" row MUST remove every `bind_*` key the environment does not set from memory and from `totk.ini`, so each action returns to its default bindings.

#### Scenario: Remapped buttons
- **GIVEN** `bind_a` and `bind_x` lines in `totk.ini`
- **WHEN** the player chooses Reset all buttons
- **THEN** both lines leave `totk.ini` and the log has `menu: reset 2 button bindings`

### Requirement: Menu language
The menu and performance overlay text MUST be in the language `menu_lang` names, and with `menu_lang` unset in the system UI language, tried with its region and then without it, Simplified Chinese for any other Chinese, and English for a language without menu text.

#### Scenario: Russian Windows
- **GIVEN** no `menu_lang` and a system UI language `ru-RU`
- **WHEN** the menu opens
- **THEN** its text is Russian

#### Scenario: Traditional Chinese Windows
- **GIVEN** no `menu_lang` and a system UI language `zh-TW`
- **WHEN** the menu opens
- **THEN** its text is Simplified Chinese

#### Scenario: Changed in the menu
- **WHEN** the player steps the menu language row on the Menu tab to Deutsch
- **THEN** the menu text is German at once

### Requirement: Missing translation falls back to English
A menu text the chosen language's catalog row leaves undefined or empty MUST be shown in English.

#### Scenario: Untranslated string
- **GIVEN** a catalog id with English text and no Vietnamese text
- **WHEN** the menu language is `vi`
- **THEN** that text shows in English

### Requirement: Performance overlay cycling
While the environment does not set `TOTK_PERF_OVERLAY`, each press of the overlay key (F10, or L3 and R3) MUST step `perf_overlay` from off to fps to full and back to off, the new value written to `totk.ini` on the next presented frame.

#### Scenario: F10 twice
- **GIVEN** `perf_overlay` unset
- **WHEN** the player presses F10 twice
- **THEN** the full panel is shown and `totk.ini` has `perf_overlay = full`

### Requirement: Menu test hooks
`TOTK_MENU_TEST=<frame>[:<frames per page>]` MUST open the menu at that presented frame, show each tab for the given frames (30 by default), save one screenshot per tab as `menu-test-<frame of the shot>-<page>.png` in `TOTK_MENU_TEST_DIR` (default the working directory), and close the menu after the last tab.

#### Scenario: Screenshot run
- **GIVEN** `TOTK_MENU_TEST=600`
- **WHEN** the game presents frame 600
- **THEN** the menu opens on the Screen tab and nine screenshots are written, one per tab, then the menu closes

## Open Questions
- `runtime/ui/menu.h` (header comment) lists the tabs as Screen, Game, Mods, Sound, Controls and Menu, while `runtime/ui/menu.cpp` (`TAB_*` enum, `kTabNames`) has nine tabs in another order. Should the comment follow the code?
- `docs/controls.md` ("the menu tabs (L, R) are Q and R") disagrees with `runtime/ui/menu.cpp` `layout_menu`, which steps tabs with Q and E. Which is intended?
- The English description of "Reset all settings to defaults" is "Applies to every tab." (`runtime/ui_text.c`), but `reset_all` in `runtime/ui/menu.cpp` resets only the keys of the `metas[]` table: the button bindings, the mod order and switches and the cheats stay. Should the text or the reset change?
- `reset_all` also resets `gyro_bias_x/y/z` and `gyro_bias_pad`, which the Calibrate gyro row writes (`runtime/cfg.c` `metas[]`), so a reset loses the gyro calibration. Intended?
- Binding rows (`opt_bind_row`, `runtime/ui/option_rows.cpp`) are not greyed when the environment sets their `TOTK_BIND_*` variable; only the description names it, and a change goes through `cfg_set` without effect while the variable is set. Intended?
- The `default` mark (`opt_choice_list`, `opt_toggle`, `opt_slider` in `runtime/ui/option_rows.cpp`) compares with the `metas[]` default, not with the Steam Deck profile's value (`runtime/cfg.c` `DECK`), so on a Steam Deck the 40 fps limit shows without the mark. Intended?
- `layout_menu` (`runtime/ui/menu.cpp`) sets `g_modal` back to false at the end of every frame on a tab other than Controls and Advanced, so while the Restart confirmation is open on the Mods or Cheats tab (`restart_confirm` from `tab_mods` / `tab_cheats`), L, R, Q and E still switch tabs. Intended?
