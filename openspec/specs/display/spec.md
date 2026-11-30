# display Specification

## Purpose
What reaches the screen and in which shape: the game window and fullscreen, the present mode, the picture's fit in the
window, game resolutions of another shape than 16:9 (the display-shape default of `output_res`, the camera's aspect
ratio, the UI layout overlays `romfs-patches-<w>x<h>` and `hud_width`, the field of view and Vert+, the movies' shape),
HDR10 output and the loading window. The game resolution, render scale and upscalers are `image-quality`'s; the
settings file, its defaults table and the Steam Deck profile are `settings`'s; the button prompts' folders are
`input`'s; a player mod's UI layout archive (`mod_layout`) is `mods`'s; the in-game menu is `settings-ui`'s.

## Requirements

### Requirement: Window size setting
The game window's client area SHALL take the size `window_size` gives, `<w>x<h>` within 640x360 to 7680x4320, in physical pixels on Windows, using the settings table's 1920x1080 when the value does not parse or is out of range, and apply a changed value while the game runs.

#### Scenario: Default
- **WHEN** neither the environment nor `totk.ini` sets `window_size` and the desktop profile is in effect
- **THEN** the window's client area is 1920x1080

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile is in effect and `window_size` is not set
- **THEN** the window's client area is 1280x800

#### Scenario: Out of range
- **WHEN** `window_size = 320x200`
- **THEN** the window's client area is 1920x1080

#### Scenario: Changed in fullscreen
- **GIVEN** the window is in fullscreen on Windows
- **WHEN** `window_size` changes in the menu
- **THEN** the new size is kept for the window that fullscreen returns to

### Requirement: Fullscreen setting
With `fullscreen = 1` the game window SHALL be a borderless window covering its monitor, and with `0` a framed window, following a change of the setting while the game runs; on Windows a window started with `background_window = 1` stays framed at start.

#### Scenario: Default
- **WHEN** `fullscreen` is not set and the desktop profile is in effect
- **THEN** the game starts in a framed window

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile is in effect and `fullscreen` is not set
- **THEN** the game starts in fullscreen

#### Scenario: Windows start
- **GIVEN** `fullscreen = 1` on Windows and `background_window` not set
- **WHEN** the window opens
- **THEN** it turns fullscreen at its first activation

### Requirement: F11 switches fullscreen and saves it
Pressing F11 in the game window, without auto-repeat, SHALL switch between fullscreen and the framed window and write the new state to `totk.ini` as `fullscreen`.

#### Scenario: Into fullscreen
- **GIVEN** a framed window
- **WHEN** the player presses F11
- **THEN** the window covers its monitor without a frame
- **AND** `totk.ini` has `fullscreen = 1`

### Requirement: Present mode
The swapchain SHALL use the present mode `vk_present` names (`mailbox`, `fifo` or `immediate`) when the surface offers it and FIFO otherwise, and be made again at a present after the setting changes.

#### Scenario: Default
- **WHEN** `vk_present` is not set, the desktop profile is in effect and the surface offers mailbox
- **THEN** the log has `gfx: present mode <mode> (TOTK_VK_PRESENT=<value>)` with mailbox for both

#### Scenario: Not offered
- **WHEN** `vk_present = immediate` and the surface does not offer it
- **THEN** the swapchain uses FIFO

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile is in effect and `vk_present` is not set
- **THEN** the swapchain asks for FIFO

### Requirement: Picture fit in the window
With `aspect = fit`, read at every present, the present SHALL draw the game picture into the largest centred rectangle of the window that has the picture's own aspect ratio and clear the rest to black, and with `aspect = stretch` fill the whole window.

#### Scenario: 16:9 picture on a 16:10 window
- **WHEN** a 1280x720 game picture is presented into a 1280x800 window with `aspect = fit`
- **THEN** the picture fills 1280x720 with black bars of 40 rows above and below

#### Scenario: Stretch
- **WHEN** `aspect = stretch`
- **THEN** the picture fills the whole window whatever its shape

### Requirement: Display-shape default for output_res
On Windows with the desktop profile, when neither the environment nor `totk.ini` sets `output_res` and the primary display's current mode is not 16:9 within 1 percent, the default game resolution SHALL be the smallest listed size of the display's shape that is at least 1080 high and fits the display, else the largest listed size of that shape that fits, provided the button prompts in effect have their folder for that shape.

#### Scenario: 21:9 monitor
- **WHEN** the primary display is 3440x1440 and `output_res` is not set
- **THEN** the game resolution asked for is 2560x1080
- **AND** the log has `cfg: the display is <w>x<h>: output_res defaults to <size>, its shape (totk.ini output_res sets another)` with 3440x1440 and 2560x1080

#### Scenario: 3:2 laptop
- **WHEN** the primary display is 2256x1504 and `output_res` is not set
- **THEN** the game resolution asked for is 1920x1280

#### Scenario: Prompts without a folder of that shape
- **WHEN** the primary display is 3440x1440, `prompts = xbox` and the Xbox prompts' folder for 2560x1080 has no manifest
- **THEN** the game resolution asked for stays 1920x1080

#### Scenario: Linux
- **WHEN** the game runs on Linux with any primary display
- **THEN** no display-shape default is applied

### Requirement: Shape folder size
The runtime SHALL name the UI layout folder of a `w x h` game resolution by the listed size closest in aspect ratio within 1 percent (the first of equal ones), by `w x h` itself for an unlisted aspect ratio from 4:3 to 32:9 (1 percent either side), and by none for 16:9, portrait shapes and shapes outside that range.

#### Scenario: Listed shape
- **WHEN** the game resolution is 5120x2160
- **THEN** its folder size is 2560x1080

#### Scenario: Unlisted shape in range
- **WHEN** the game resolution is 2560x1200
- **THEN** its folder size is 2560x1200

#### Scenario: Outside the range
- **WHEN** the game resolution is 1080x1920 or 7680x1440
- **THEN** it has no folder size
- **AND** `totk.exe --probe-cfg` checks these cases

### Requirement: Camera follows the game resolution's shape
When the game resolution is not 16:9 (more than 1 percent off) and the resolution patch sets are on, the runtime SHALL switch on the camera aspect patch set with the game resolution's aspect ratio, so a wider shape shows more of the world at the sides instead of a stretched 16:9 view.

#### Scenario: 21:9
- **WHEN** the game resolution is 2560x1080 and its UI layout folder is there
- **THEN** the log has `resolution: camera aspect ratio <r> (16:9 is <r>)` with 2.3704 and 1.7778

#### Scenario: 16:9
- **WHEN** the game resolution is 2560x1440
- **THEN** the camera aspect patch set is off

### Requirement: 16:9 picture without the shape's UI layout
When the game resolution asked for is not 16:9, `TOTK_ROMFS_PATCHES` is not set and no `romfs-patches-<w>x<h>` folder with a manifest serves that size or its shape, the game SHALL draw the largest 16:9 size with even sides that fits inside it, with the camera at 16:9 and the present adding bars.

#### Scenario: Steam Deck without the 16:10 layout
- **WHEN** the game resolution asked for is 1280x800 and no layout folder serves 1280x800
- **THEN** the game draws 1280x720
- **AND** the log has `resolution: no romfs-patches-<w>x<h> for the HUD at this shape; the game draws <w>x<h> (16:9) and the present adds bars` with 1280x800 and 1280x720

### Requirement: UI layout overlay of the shape
At start, for a game resolution that is not 16:9 and with `TOTK_ROMFS_PATCHES` unset, the RomFS SHALL serve the UI layout overlay from the `romfs-patches-<w>x<h>` folder next to `romfs-index.bin` of the exact size when it has a manifest, else from the folder of the size's shape, in place of `romfs-patches`, unless a button prompts' folder of that shape (`input`) loads in its place.

#### Scenario: Shape folder
- **WHEN** the game resolution is 5120x2160 and only `romfs-patches-2560x1080` has a manifest
- **THEN** the log has `RomFS overlay: the UI layout for <w>x<h> from <folder>` with 5120x2160 and romfs-patches-2560x1080

#### Scenario: Exact folder first
- **WHEN** both `romfs-patches-5120x2160` and `romfs-patches-2560x1080` have a manifest
- **THEN** the layout comes from `romfs-patches-5120x2160`

### Requirement: HUD width cap
With `hud_width = 21:9` or `16:9`, read at start, on a game resolution whose shape is wider than that cap by more than 1 percent, the runtime SHALL take the layout folder with the suffix `-hud21x9` or `-hud16x9`, and fall back to the full-width folder with a log line when that one has no manifest, while `full`, a cap not narrower than the screen and 16:9 or taller resolutions take the folder without a suffix.

#### Scenario: 32:9 with a 16:9 HUD
- **WHEN** the game resolution is 5120x1440, `hud_width = 16:9` and `romfs-patches-3840x1080-hud16x9` has a manifest
- **THEN** the UI layout comes from `romfs-patches-3840x1080-hud16x9`

#### Scenario: Capped folder missing
- **WHEN** the game resolution is 5120x1440, `hud_width = 16:9` and only `romfs-patches-3840x1080` has a manifest
- **THEN** the UI layout comes from `romfs-patches-3840x1080`
- **AND** the log has `RomFS overlay: the selected HUD layout is missing; using the full HUD`

#### Scenario: Taller screen
- **WHEN** the game resolution is 1280x800 and `hud_width = 21:9`
- **THEN** the layout folder is looked up without a HUD suffix

### Requirement: Missing layout folders made in the background
At start, when the layout or prompts folders the settings in effect need are missing, `TOTK_ROMFS_PATCHES` is not set and `build-cache/rebuild.txt` next to `romfs-index.bin` names the setup's Python and tools with `romfs/romfs.bin` present, the runtime SHALL start `tools/make_romfs_patches.py --background` once per folder per process without waiting for it, so the next start can load the folder.

#### Scenario: Install with the setup's tools
- **WHEN** the game resolution asked for is 3440x1440 and no folder serves its shape
- **THEN** the log has a `RomFS overlay: making` line naming 3440x1440 and the generator script
- **AND** the game draws 16:9 this time

#### Scenario: Source build
- **WHEN** there is no `build-cache/rebuild.txt`
- **THEN** no generator is started

### Requirement: Layout tool arguments
`tools/make_romfs_patches.py` SHALL exit with an argument error when `--aspect` is not `<w>x<h>` with positive integers or is exactly 16:9, when `--hud` is set without `--aspect`, or when the `--hud` cap is not narrower than the `--aspect` shape by more than 1 percent, and name its default output `build/<version>/romfs-patches[-<style>][-<w>x<h>][-hud<a>x<b>]`.

#### Scenario: 16:9 aspect
- **WHEN** it runs with `--aspect 2560x1440`
- **THEN** it stops with `--aspect must have another shape than 16:9`

#### Scenario: Cap too wide
- **WHEN** it runs with `--aspect 2560x1600 --hud 16:9`
- **THEN** it stops with `is not narrower than a <w>x<h> screen (that is --hud full)` with 2560x1600

#### Scenario: Default folder
- **WHEN** it runs with `--version v143 --aspect 5120x1440 --hud 16:9` and no `--out`
- **THEN** its output folder is `build/v143/romfs-patches-5120x1440-hud16x9`

### Requirement: Layout edits checked against shipped values
`tools/ultrawide_layout.py` SHALL write a pane field or animation key, other than the edits that move a pane off the screen, only after reading the value the game ships there, stopping the run when a value differs in the game's own archive and listing the edit as skipped, keeping the archive's value, when it edits a mod's archive.

#### Scenario: Game archive of another version
- **WHEN** a pane field of the game's archive holds another value than the edit expects
- **THEN** the run stops with a message naming the layout, the pane and the value

#### Scenario: Mod archive
- **WHEN** `tools/make_romfs_patches.py --archive` edits a mod's layout archive in which a pane differs
- **THEN** that edit is listed as skipped and the other edits are made

### Requirement: Layout checks without game files
The HUD layout and its folder selection SHALL be checked without game files by `tests/hud_layout_test.py` (run with `.venv-py314`) and `tests/romfs_shapes_check.py` (run with `.venv` and a C compiler), both part of the default `tests/run_all.py` run.

#### Scenario: Default test run
- **WHEN** a contributor runs `python tests/run_all.py`
- **THEN** both tests run, `romfs_shapes_check` being skipped with its reason when no C compiler is found

### Requirement: Field of view
The runtime SHALL scale the camera's vertical view angle by `fov` percent of the game's, clamped to 70..140, switching the field-of-view patch set off at 100 without Vert+, at the first present and at every settings change.

#### Scenario: Wider view
- **WHEN** `fov` changes to `120` in the menu
- **THEN** the log has `resolution: field of view <n>% of the game's` with 120

#### Scenario: Out of range
- **WHEN** `fov = 200`
- **THEN** the view angle is 140 percent of the game's

### Requirement: Vert+ on narrower shapes
With `vert_plus = 1` and a game resolution narrower than 16:9 whose camera aspect patch is on, the runtime SHALL multiply the field-of-view factor by the factor that gives the game's default view its 16:9 horizontal angle (from a vertical angle of 51.2 degrees), and leave the factor unchanged at 16:9 or wider.

#### Scenario: 16:10
- **WHEN** the game resolution is 1280x800 with its layout folder and `vert_plus = 1`
- **THEN** the log has `for Vert+ (the 16:9 width at this narrower shape)`

#### Scenario: 21:9
- **WHEN** the game resolution is 2560x1080 and `vert_plus = 1`
- **THEN** the field-of-view factor is `fov` alone

### Requirement: Movie shape
With `movie_aspect = keep`, read when a movie starts, a movie whose aspect ratio differs from the game resolution's by more than 1 percent SHALL be squeezed back to its own shape inside the frame with black around it, and with `movie_aspect = stretch` it fills the frame.

#### Scenario: 16:9 movie on a 21:9 game resolution
- **WHEN** a 1920x1080 movie starts at a 2560x1080 game resolution with `movie_aspect = keep`
- **THEN** the log has `picture kept in shape on the` with the sizes

### Requirement: HDR10 swapchain
With `hdr = 1`, read once at start, the swapchain SHALL use an HDR10 format (10-bit UNORM with the ST 2084 colour space) when the surface offers one, and stay SDR with a log line when it offers none.

#### Scenario: HDR off in Windows
- **WHEN** `hdr = 1` and the surface offers no HDR10 format
- **THEN** the log has `hdr: the display offers no HDR10 format, so the picture stays SDR`

#### Scenario: HDR display
- **WHEN** `hdr = 1` and the surface offers HDR10
- **THEN** the log has `hdr: HDR10 swapchain (format` and the present sends PQ code values

### Requirement: HDR brightness settings
The HDR present SHALL take `hdr_peak_nits`, `hdr_game_nits` and `hdr_ui_nits` (each at least 80) and `hdr_hue` (clamped to 0..100) again whenever the settings change, and send the peak and the picture's white as HDR metadata on a new swapchain and after a change where the device supports HDR metadata.

#### Scenario: Peak changed in the menu
- **GIVEN** an HDR10 swapchain
- **WHEN** `hdr_peak_nits` changes to `600`
- **THEN** the next present uses a peak of 600 nits

#### Scenario: Too low
- **WHEN** `hdr_ui_nits = 40`
- **THEN** the HUD's white is 80 nits

### Requirement: HDR present path
On an HDR10 swapchain the present SHALL encode the game's float picture to PQ code values in place of the SDR colour adjustment, once its passes could be made, and draw the in-game menu into a separate 8-bit image blended on at the HUD's white.

#### Scenario: Colour profile with HDR
- **GIVEN** an HDR10 swapchain
- **WHEN** `color_preset = vivid`
- **THEN** the picture is not colour-adjusted

### Requirement: Loading window opens for a game run
On Windows, a game run started without a mode SHALL show the loading window from the start until the game window opens, unless `console = 1` or the GPU back end is `null`, keeping the console with a log line when the panel cannot open.

#### Scenario: Console kept
- **WHEN** `console = 1`
- **THEN** no loading window opens and the console stays

#### Scenario: Panel fails
- **WHEN** the panel's window cannot be made
- **THEN** the log has `loadwin: the loading window did not open; the console stays`

#### Scenario: Linux
- **WHEN** the game runs on Linux
- **THEN** no loading window opens

### Requirement: Loading window closes with the game window
When the game window is on the screen, the loading window SHALL close and keep the start's timeline in `<profile>/loading-time.txt`, as the mean of this start and the one kept before (this start alone when none was kept), for the next start's estimate.

#### Scenario: Game window opens
- **WHEN** the game window opens
- **THEN** the log has `loadwin: the game window opened` and the panel closes

### Requirement: Closing the loading window ends the game
When the player closes the loading window (its close button, Alt+F4 or the taskbar) before the game window opens and no failure is shown, the game SHALL exit with status 0.

#### Scenario: Closed by the player
- **WHEN** the player closes the loading window during the start
- **THEN** the log has `loadwin: the player closed the loading window; the game exits`
- **AND** the process exits with status 0

### Requirement: Loading window shows a failure
In a player's run (no `--seconds`), a fatal error or a crash before the game window SHALL turn the open loading window into a report of why the game stopped, with the log, and hold the failing thread until the player closes it.

#### Scenario: Fatal error at start
- **WHEN** the start stops with a fatal error while the loading window is open
- **THEN** the panel shows the message and the log, and the process ends after the player closes it

### Requirement: Console detached for a loading window
When the loading window opened and the process is the only one using its console, the runtime SHALL close that console and send the C streams to `NUL`, with a log line.

#### Scenario: Started from Explorer
- **WHEN** the game is started from a shortcut and the loading window opens
- **THEN** the log has `loadwin: the console window is closed; the log is in the loading window's Details and in the log file (console = 1 keeps the console)`

#### Scenario: Started from a terminal
- **WHEN** the game is started from a terminal that other processes share
- **THEN** the console stays

## Open Questions
- An unparsable or out-of-range `window_size` falls back to the settings table's 1920x1080 (`runtime/gfx_present.c` `gfx_cfg_window_size` reads `cfg_meta("WINDOW_SIZE")->def`), also under the Steam Deck profile, whose own value is 1280x800 (`runtime/cfg.c` `DECK`). Should the fallback be the profile's value?
- The display-shape default of `output_res` (`runtime/cfg.c` `screen_default`) works on Windows only: `runtime/platform/linux.c` `plat_screen_size` returns 0. `totk.ini.example` (`output_res`) does not say so. Intended for now?
- `totk.ini.example` names 21:9, 32:9, 16:10, 3:2 and 4:3 displays for the display-shape default, but `runtime/cfg.c` `SHAPED` also lists 19.5:9 and 20:9 sizes, so a primary display of those shapes gets a default too. Should the comment list them?
- `totk.ini.example` says portrait shapes "draw 16:9 with bars", which `runtime/resolution.c` `shape_fallback` does by taking the largest 16:9 size inside the asked one; for a portrait size that is below the 1280x720 minimum `decide` enforces (1080x1920 gives 1076x606). Is a game resolution under 1280x720 intended there?
- `runtime/romfs.c` `overlay_init` has a branch that logs `the UI keeps its 16:9 layout` when no shaped folder is found, but `runtime/resolution.c` `shape_fallback` already turns such a resolution into 16:9 with the same lookup before `overlay_init` runs. Is the branch still reachable?
