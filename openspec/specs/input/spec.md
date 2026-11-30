# input Specification

## Purpose
How the keyboard, the mouse and an SDL3 gamepad become the one Switch controller the game reads: the merge, the
bindings and `bind_` lines, the gamepad layout, dead zones, the cursor capture, the mouse camera (direct and stick
emulation), the mouse in the game's 1.4.3 menus, the scroll wheel, rumble, motion, the choice of button prompts,
scripted input, recording and the camera speed. Reading `totk.ini` and its precedence is `settings`'s; the Controls tab
rows that edit these keys are `settings-ui`'s; loading a prompts folder as a RomFS overlay and
`tools/make_romfs_patches.py` are `display`'s; the free camera, quick save and the gameplay tweaks are
`gameplay-extras`'.

## Requirements

### Requirement: Merged Switch controller
The runtime MUST present the first SDL3 gamepad (one Steam Input hides only when no other is there), the keyboard and the mouse to the game as one Switch controller whose buttons are the OR of the sources' buttons and whose each stick takes the source with the larger deflection (an input script's stick line overrides it).

#### Scenario: Buttons from two sources
- **GIVEN** the default bindings
- **WHEN** E is held on the keyboard and the gamepad's south button is held with `pad_layout = nintendo`
- **THEN** the game reads both Switch A and Switch B pressed

#### Scenario: Larger deflection wins
- **GIVEN** the gamepad's left stick at a quarter tilt to the left
- **WHEN** W is held on the keyboard
- **THEN** the game's left stick reads the keyboard's full tilt up

### Requirement: Keyboard and mouse need the foreground window
Keys and mouse buttons MUST count toward the controller only while the game window is the foreground window (on Linux, the window with the focus).

#### Scenario: Window in the background on Windows
- **GIVEN** another window in the foreground
- **WHEN** a bound key is held
- **THEN** the game does not read that key's button
- **AND** the gamepad's buttons still reach the game

### Requirement: Input switched off
With `TOTK_INPUT=none` the runtime MUST read no gamepad, keyboard or mouse input and capture no cursor, while the lines of an input script still reach the game.

#### Scenario: Automated run with a script
- **GIVEN** `TOTK_INPUT=none` and an input script that presses A at tick 100
- **WHEN** the game runs
- **THEN** the log has `input: disabled (TOTK_INPUT=none)`
- **AND** the game reads A at tick 100
- **AND** keys pressed on the keyboard press no button

### Requirement: Gamepad layout
`pad_layout` (live, default `auto`) MUST map the gamepad's face buttons by position as on a Switch for `nintendo`, put Switch A on the south button for `xbox`, and for any other value use `nintendo` when SDL labels the pad's east button A and `xbox` otherwise.

#### Scenario: Xbox pad under auto
- **GIVEN** `pad_layout = auto` and a gamepad whose east button SDL does not label A
- **WHEN** the south button is pressed
- **THEN** the game reads Switch A
- **AND** the log has `input: gamepad layout xbox (pad_layout = auto)`

#### Scenario: Older value
- **GIVEN** `pad_layout = xbox_prompts`
- **WHEN** the layout is picked
- **THEN** it is `nintendo`

### Requirement: Bind lines replace a button's defaults
A `bind_<button>` line (`TOTK_BIND_<button>`) with at least one valid entry MUST replace every default key and gamepad button of that Switch button, in both layouts, with its entries, and remove the keys it binds from the defaults of the buttons without a line.

#### Scenario: Key moved to another button
- **GIVEN** `bind_X = key:t`
- **WHEN** T is pressed
- **THEN** the game reads X and not Y
- **AND** Space and the gamepad's default X button no longer press X

#### Scenario: Keyboard defaults kept
- **GIVEN** `bind_A = key:default, pad:south`
- **WHEN** E or the gamepad's south button is pressed
- **THEN** the game reads Switch A

### Requirement: Invalid bind entries are skipped
An entry of a bind line that is not `pad:<name>`, `key:<name>`, `pad:default`, `key:default` or `none`, or a `pad:` entry on a stick direction or `SHAKE`, MUST be skipped with a log line, and a line left without a valid entry keeps the button's defaults.

#### Scenario: Unknown pad name
- **GIVEN** `bind_A = pad:foo`
- **WHEN** the tables are built
- **THEN** the log has `input: bind A: no valid entry, keeping the defaults`
- **AND** E and the gamepad's button for A still press A

#### Scenario: Gamepad entry on a stick direction
- **GIVEN** `bind_LSTICK_UP = pad:north, key:i`
- **WHEN** the tables are built
- **THEN** the log has `input: bind LSTICK_UP: ignoring 'pad:north' (...)`
- **AND** I moves the left stick up

### Requirement: Minus and Plus open the menu
Minus and Plus held together, from the gamepad, the keys or an input script, MUST toggle the settings menu once and hide both buttons from the game until neither is held.

#### Scenario: Chord
- **WHEN** Minus is held and then Plus is pressed
- **THEN** the settings menu opens once
- **AND** the game reads neither Minus nor Plus until both are released

#### Scenario: Minus alone
- **WHEN** Minus is pressed without Plus
- **THEN** the game reads Minus

### Requirement: Input held back around the menu and text entry
While the settings menu or a text entry is open the game MUST read a neutral controller (apart from the presses of a quick load under way), and after it closes until every button and stick reads released or 1 s has passed.

#### Scenario: Button still held after closing
- **GIVEN** the settings menu closed with A still held
- **WHEN** the game polls within 1 s
- **THEN** it reads no button and centred sticks
- **AND** at the first poll 1 s or more after the close it reads A and the log has `input: the menu closed 1 s ago and input is still held (...)...`

### Requirement: Round stick dead zone
Each gamepad stick MUST read centred inside a round dead zone of `lstick_deadzone` or `rstick_deadzone` percent of full deflection, falling back to `stick_deadzone` (default 8) while unset or empty and clamped to 0 to 50, and scale the rest of its travel so that full deflection still reads full.

#### Scenario: Drifting stick
- **GIVEN** `stick_deadzone = 8` and no per-stick value
- **WHEN** the right stick rests at 5 percent deflection
- **THEN** the game's right stick reads centred

#### Scenario: Full deflection
- **WHEN** a stick is pushed to its edge
- **THEN** the game's stick reads full tilt

### Requirement: Cursor capture
On Windows the cursor MUST be hidden and confined to the client area only while the game window is the active foreground window, not minimised, outside a size or move loop and a fullscreen switch, not released by Esc or a title bar click, and the mouse is allowed to be captured.

#### Scenario: Focus lost
- **GIVEN** the cursor captured
- **WHEN** another application is activated
- **THEN** the cursor is released

#### Scenario: Title bar click
- **GIVEN** the window in the background
- **WHEN** it is activated by a click on its title bar
- **THEN** the cursor stays released until a click in the client area

### Requirement: When the mouse may be captured
The runtime MUST allow no cursor capture while the settings menu, a text entry or a game menu with the pointer is open, `TOTK_INPUT` is `none`, or `mouse_sens` is 0 and no gameplay tweak needs the mouse.

#### Scenario: Settings menu
- **GIVEN** the cursor captured in play
- **WHEN** the settings menu opens
- **THEN** the cursor is released for the menu's mouse

#### Scenario: Mouse camera off
- **GIVEN** `mouse_sens = 0` and `gameplay_tweaks_enabled = 0`
- **WHEN** the mouse moves in play
- **THEN** the cursor is not captured

### Requirement: Esc releases the cursor
Esc MUST release a captured cursor until the settings menu it opens closes again or a mouse button goes down in the client area, and that click does not reach the game.

#### Scenario: Release and recapture
- **GIVEN** the cursor captured in play
- **WHEN** Esc is pressed
- **THEN** the cursor shows, the settings menu opens and the mouse camera and mouse buttons stop
- **AND** closing the menu captures the cursor again

#### Scenario: Menu that cannot open
- **GIVEN** the settings menu failed to start and Esc released the cursor
- **WHEN** the left button is clicked in the client area
- **THEN** the cursor is captured again and the click does not press the left button's binding

### Requirement: Mouse sensitivity
`mouse_sens` (live, default 1, clamped to 0 to 10) MUST scale the mouse's turn of the camera in both mouse modes, the mouse turning no camera at 0.

#### Scenario: Mouse camera off
- **GIVEN** `mouse_sens = 0` and the cursor captured for the gameplay tweaks
- **WHEN** the mouse moves in play
- **THEN** the camera does not turn

### Requirement: Stick emulation mouse camera
Where the direct mouse camera does not apply, the mouse's motion while captured MUST become a deflection of the right stick (the left one on the Purah Pad's map) of counts per second times `mouse_sens` / 3000 of full tilt, sampled per presented frame, divided by the `stick_sens` factor the camera pack was served with and capped at full tilt.

#### Scenario: Steady motion
- **GIVEN** `mouse_mode = stick`, `mouse_sens = 1` and `stick_sens = 1`
- **WHEN** the mouse moves 1500 counts a second to the right
- **THEN** the game's right stick reads about half tilt to the right

#### Scenario: Fast flick
- **WHEN** the mouse moves 10000 counts a second
- **THEN** the right stick reads full tilt

### Requirement: Direct mouse camera
With `mouse_mode = direct` (the default) and the `mouse_direct` patch set on (the default), on games 1.1.0, 1.2.1 and 1.4.3, the mouse MUST turn the cameras the direct hooks reach by 0.08 degrees per raw count times `mouse_sens`, outside the stick values the game reads.

#### Scenario: Free orbit camera
- **GIVEN** `mouse_mode = direct`, `mouse_sens = 1` and the free orbit camera in play
- **WHEN** the mouse moves 100 raw counts to the right
- **THEN** the camera turns 8 degrees
- **AND** the game's right stick carries no part of that motion

### Requirement: Cameras without a direct hook
In direct mode, after two camera steps in a row that ran no direct hook, the mouse MUST act as the right stick, as with `mouse_mode = stick`, until a step runs a direct hook again.

#### Scenario: Placement camera
- **GIVEN** `mouse_mode = direct` and a camera that runs none of the direct hooks
- **WHEN** two such camera steps pass
- **THEN** mouse motion moves the right stick
- **AND** the log has `mouse: the camera runs no direct hook; the mouse acts as the right stick` (for the first six changes)

### Requirement: Bow aim scale
On game 1.4.3 in direct mode, the mouse's motion MUST be multiplied by `mouse_aim_scale` (live, default 1, clamped to 0.1 to 3) while the player holds a bow and ZR is held.

#### Scenario: Drawn bow
- **GIVEN** game 1.4.3, `mouse_aim_scale = 0.5` and the bow drawn with ZR held
- **WHEN** the mouse moves 100 counts
- **THEN** the camera turns half as far as without the bow

#### Scenario: Older update
- **GIVEN** game 1.2.1
- **WHEN** the bow is drawn
- **THEN** `mouse_aim_scale` changes nothing

### Requirement: Scroll wheel notches as stick pulses
Where it has a place, each notch of the scroll wheel MUST become one full-tilt pulse with neutral after it, at most four notches queued and a turn the other way dropping the queue, the notches being dropped while the settings menu is open or where nothing takes them.

#### Scenario: Menu list
- **GIVEN** game 1.4.3 with `menu_cursor = 1` and the inventory open
- **WHEN** the wheel turns one notch away from the player
- **THEN** the game's left stick reads full tilt up for 70 ms and then centred for 50 ms, each to within one poll

#### Scenario: Nothing takes it
- **GIVEN** play with no map, strip, camera or menu open and `gameplay_tweaks_enabled = 0`
- **WHEN** the wheel turns
- **THEN** the game reads no stick or button from it

### Requirement: Where the scroll wheel goes
The scroll wheel's pulses MUST go to the right stick's y on the Purah Pad's map, the right stick's x while a D-pad strip is held open, D-pad up or down in the Purah Pad's camera and the left stick's y in a menu with the focus box, except where a gameplay tweak takes the wheel (`gameplay-extras`).

#### Scenario: Map zoom by notches
- **GIVEN** game 1.4.3 with `menu_cursor = 1`, the gameplay tweaks off and the Purah Pad's map open
- **WHEN** the wheel turns one notch away from the player
- **THEN** the game's right stick reads full tilt up for 100 ms and then centred

### Requirement: Mouse pointer in the game's menus
On game 1.4.3 with `menu_cursor` on (live, default 1) and `TOTK_INPUT` not `none`, while a game menu screen (not the ability wheel, a D-pad strip, Autobuild, the Purah Pad's camera or the map) has the focus box, the window is in front and keyboard and mouse were used last, the runtime MUST release the cursor and show the pointer.

#### Scenario: Gamepad used last
- **GIVEN** a gamepad button was pressed last
- **WHEN** a menu with the focus box opens
- **THEN** no pointer shows and the cursor stays captured

#### Scenario: Switched off
- **GIVEN** `menu_cursor = 0`
- **WHEN** a menu opens
- **THEN** no pointer shows and the keys and the pad drive the menu

### Requirement: The pointer drives the menu focus
While a game menu has the pointer, the item under it MUST take the focus box, a left click pressing A on that item and a right click pressing B.

#### Scenario: Click on an item
- **GIVEN** the inventory open after the mouse moved
- **WHEN** the pointer rests on an item and the left button is clicked
- **THEN** the focus moves to that item and the game reads A

### Requirement: Left click on the map
With `map_click = 1` (live, default 0) on game 1.4.3, a left mouse button press that goes down while the Purah Pad's map is found open MUST press A instead of its binding until it is released.

#### Scenario: Map open
- **GIVEN** `map_click = 1`, `menu_cursor = 1` and the Purah Pad's map open
- **WHEN** the left button is pressed
- **THEN** the game reads A and not Y

#### Scenario: Held across closing
- **GIVEN** the left button went down on the map
- **WHEN** the map closes while it is still held
- **THEN** the press stays A until the button is released

### Requirement: Clicks in dialogue
With `dialogue_click = 1` (live, default 0) on game 1.4.3, a mouse press that goes down with the cursor captured while the dialogue box `MessageDialog_00` is open, or within 500 ms after it was last open, MUST press B for the left button and A for the right one instead of their bindings until released.

#### Scenario: Advancing text
- **GIVEN** `dialogue_click = 1`, `menu_cursor = 0` and a character's lines on screen
- **WHEN** the left button is clicked
- **THEN** the game reads B and not Y

#### Scenario: Setting off
- **GIVEN** `dialogue_click = 0`
- **WHEN** the left button is clicked in a dialogue box
- **THEN** the game reads its binding, Y by default

### Requirement: Button prompts folder
`prompts` (read at start, default `nintendo`) MUST name the prompts folder `display` loads: none for `nintendo`, `romfs-patches-pc` for `pc`, and for `xbox` or `playstation` `romfs-patches-xbox` or `romfs-patches-playstation` when `pad_layout` is `nintendo`, `romfs-patches-xbox-label` or `romfs-patches-playstation-xbox` otherwise.

#### Scenario: Xbox prompts under auto
- **GIVEN** `prompts = xbox` and `pad_layout = auto`
- **WHEN** the folder is chosen at start
- **THEN** it is `romfs-patches-xbox-label`

#### Scenario: Older value
- **GIVEN** `prompts` unset and `pad_layout = xbox_prompts`
- **WHEN** the folder is chosen
- **THEN** it is `romfs-patches-xbox`

### Requirement: Rumble follows the game's vibration
With a gamepad that has rumble motors, each band of the game's vibration values MUST drive the heavy motor at 160 Hz and below, the light motor at 320 Hz and above and both between, split on a log scale, the stronger of the two sides driving each motor.

#### Scenario: Low band
- **GIVEN** the defaults
- **WHEN** the game asks for amplitude 0.1 in its low band at 160 Hz and nothing in its high band
- **THEN** only the heavy motor runs

### Requirement: Rumble stops with the game
Each rumble send MUST last 250 ms and be renewed every 50 ms while the game keeps sending, so that the motors stop within 250 ms of the game's last vibration value, and at once when the game forbids vibration.

#### Scenario: Game stops sending
- **GIVEN** the game sent a strong vibration
- **WHEN** it sends nothing more
- **THEN** the gamepad's motors stop within 250 ms (plus the gamepad write's own delay)

#### Scenario: Vibration forbidden
- **WHEN** the game calls PermitVibration with false
- **THEN** the motors are silenced at once

### Requirement: Rumble strength and curve
Each motor's drive MUST be the amplitude raised to `rumble_curve` (live, default 0.6, clamped to 0.2 to 1.5) times `rumble_strength` percent (live, default 130, clamped to 0 to 300) of full drive, saturating at full drive.

#### Scenario: Weak pulse lifted
- **GIVEN** the defaults
- **WHEN** the game asks for amplitude 0.1 in its low band at 160 Hz
- **THEN** the heavy motor runs at about 33 percent of full drive

#### Scenario: Strength zero
- **GIVEN** `rumble_strength = 0`
- **WHEN** the game vibrates
- **THEN** the motors stay still

### Requirement: Rumble switched off
With `rumble = 0` (`TOTK_RUMBLE=0`) the game MUST be told its controller has no vibration devices.

#### Scenario: No devices
- **GIVEN** `rumble = 0`
- **WHEN** the game asks for its vibration device handles
- **THEN** it gets none
- **AND** the log has `hid: no vibration devices (TOTK_RUMBLE=0)`

### Requirement: Six-axis sensor from the gamepad
With `motion` on (live, default 1) and a gamepad that has a gyro and an accelerometer, the runtime MUST feed the game's six-axis sensor from them at 250 Hz once the game starts the sensor, and otherwise report a controller lying still.

#### Scenario: Gyro aiming
- **GIVEN** a DualSense connected and `motion = 1`
- **WHEN** the game starts its six-axis sensor and the pad turns
- **THEN** the game reads the turn as angular velocity

#### Scenario: Motion off
- **WHEN** `motion` is set to 0 while the game runs
- **THEN** the sensor reads a controller at rest

### Requirement: Motion behind Steam Input
With `motion = 1` at start and controllers listed in `SDL_GAMECONTROLLER_IGNORE_DEVICES` (a game Steam started), the runtime MUST keep the buttons and sticks on Steam's virtual gamepad and read the gyro and accelerometer from the hidden controller that has both sensors, before the virtual pad's own.

#### Scenario: Steam Controller
- **GIVEN** a game started by Steam with the Steam Controller hidden behind Steam's virtual gamepad
- **WHEN** input starts and the game starts its six-axis sensor
- **THEN** buttons come from the virtual gamepad
- **AND** the log has `input: motion from "<name>" (<vendor>:<product>), the controller behind Steam Input's virtual gamepad`

#### Scenario: Motion off at start
- **GIVEN** `motion = 0` at start
- **WHEN** input starts
- **THEN** Steam's ignore list stays in force

### Requirement: Gyro calibration
A calibration started from the menu with `gyro_calibration` and `motion` on and a gamepad with both sensors MUST skip 125 samples, average the next 250 gyro samples (0.5 s and 1 s at the sensor thread's 4 ms), reject the result when an axis's standard deviation is over 0.04 rad/s, and otherwise subtract the mean from the gyro.

#### Scenario: Pad moved
- **WHEN** the controller is moved during the calibration
- **THEN** the log has `motion: gyro calibration rejected, the controller moved: ...`
- **AND** the bias in effect stays

### Requirement: Gyro bias saved
An accepted calibration MUST save its bias to `totk.ini` as `gyro_bias_x`, `gyro_bias_y`, `gyro_bias_z` with the controller in `gyro_bias_pad`, and apply to the run only when the file cannot be written.

#### Scenario: Pad on a table
- **GIVEN** the controller lying still
- **WHEN** a calibration runs
- **THEN** `totk.ini` holds the bias and the log has `motion: gyro bias calibrated from 250 samples: ...`

#### Scenario: File not writable
- **GIVEN** a `totk.ini` that cannot be written
- **WHEN** a calibration is accepted
- **THEN** the log has `motion: gyro bias <x> <y> <z> rad/s could not be written to totk.ini; it applies to this run only`

### Requirement: Scripted input
`TOTK_INPUT_SCRIPT=<file>` MUST press the buttons of its button lines and set the stick of its stick lines, `<frame>` lines at 60 Hz ticks of game time since the first present and `@<ms>` lines on the world clock, an untimed button held 4 ticks unless the line gives a hold.

#### Scenario: Button at a tick
- **GIVEN** a script line `120 A`
- **WHEN** game time reaches tick 120
- **THEN** the game reads A for 4 ticks
- **AND** the log has `input: script frame <n> tick <t>: A` once

#### Scenario: Unknown button
- **GIVEN** a script whose first line is `10 HOME`
- **WHEN** the script loads
- **THEN** the line is skipped and the log has `input: script line 1: unknown button HOME`

### Requirement: Scripted mouse, wheel and quick save lines
The `MOUSE`, `WHEEL`, `QUICKSAVE` and `QUICKLOAD` lines of an input script MUST act once, at the first poll at or after their time, as raw mouse counts, wheel notches and a quick save or quick load request.

#### Scenario: Wheel line
- **GIVEN** a script line `200 WHEEL 1` and the inventory open on game 1.4.3
- **WHEN** game time reaches tick 200
- **THEN** the game's left stick pulses up once

### Requirement: Input recording
`TOTK_INPUT_RECORD=<file>` (`input_record`, read at start) MUST write the merged input as input-script lines, one per button press and per stick segment and one for each mouse motion and wheel turn, by tick before the world clock starts and timed after it, so that the file replays as a script.

#### Scenario: Recorded press
- **GIVEN** `input_record` set to a file
- **WHEN** A is pressed for half a second after a save was loaded
- **THEN** the file has a timed line for A with a hold of 500 ms of game time, to within one poll

### Requirement: Camera speed
`stick_sens` (read at start, default 1, clamped to 0.1 to 3) MUST multiply every entry of the StickSensitivity array of the PlayerCamera pack the game is served, and at 1 the pack is served as it is.

#### Scenario: Faster camera
- **GIVEN** `stick_sens = 1.5`
- **WHEN** the game loads its PlayerCamera pack
- **THEN** each of its five camera sensitivities is 1.5 times the game's
- **AND** the log has `camera speed: x1.50, StickSensitivity ...` with the five values before and after

#### Scenario: Pack not as expected
- **WHEN** the pack has no StickSensitivity array
- **THEN** the camera keeps the game's own speed and the log has `camera speed: no StickSensitivity array in <member>; the camera keeps its own speed`

## Open Questions
- `docs/controls.md` says `mouse_sens = 0` turns the cursor capture off, but `input_cursor_allowed` in `runtime/input.c` keeps the capture while `gameplay_tweaks_capture_needed()` holds; is a captured cursor with `mouse_sens = 0` and the gameplay tweaks on intended?
- `docs/controls.md` says `rumble_strength = 0` "is the same as `rumble = 0`", but `ov_vibration_handles` in `runtime/ov_input.c` gives the game its vibration devices at strength 0 (silent) and none only with `TOTK_RUMBLE=0`; should the doc say the two differ?
- The stick emulation formula in `docs/controls.md` ("counts per second * TOTK_MOUSE_SENS / 3000") omits the division by `cam_speed_applied()` that `mouse_camera` in `runtime/input.c` applies; should the doc name `stick_sens`?
- `docs/controls.md` ("Left click on the map") says the map is found only while `menu_cursor` is on, but `menu_cursor_poll` in `runtime/menu_cursor.c` also finds it with `menu_cursor = 0` while the gameplay tweaks' map zoom is on, so `map_click` acts then too; which is intended?
- On Windows `start` in `runtime/input.c` logs `input: the gamepad pauses while the window has no focus` when `pad_background = 0`, though the comment there says the Win32 window is not SDL's and the gamepad keeps playing; is that log line correct on Windows?
