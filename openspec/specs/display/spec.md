# display Specification

## Purpose
What reaches the screen and in which shape: the game window and fullscreen, the present mode, the picture's fit in the
window, game resolutions of another shape than 16:9 (the display-shape default of `output_res`, the camera's aspect
ratio, the UI layout overlays `romfs-patches-<w>x<h>` and `hud_width`, the field of view and Vert+), HDR10 output and
the loading window. The game resolution, render scale and upscalers are `image-quality`'s; the settings file, its
defaults table and the Steam Deck profile's values are `settings`'s; the button prompts' folders, which can load in
place of a layout folder, are `input`'s; a player mod's UI layout archive (`mod_layout`) is `mods`'s; the in-game menu
is `settings-ui`'s; the movies' shape (`movie_aspect`) is `audio-and-movies`'s; the fatal path, its exit code and its
wait for the loading window are `diagnostics`'; which tests the default `tests/run_all.py` run holds is
`contribution-workflow`'s.

## Requirements

### Requirement: Window size setting
The game window's client area SHALL be the size in pixels that `window_size` gives as `<w>x<h>`.

#### Scenario: Default
- **WHEN** neither the environment nor `totk.ini` sets `window_size` and the desktop profile is in effect
- **THEN** the window's client area is 1920x1080

#### Scenario: Set
- **WHEN** `window_size = 2560x1440`
- **THEN** the window's client area is 2560x1440

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile (settings) is in effect and `window_size` is not set
- **THEN** the window's client area is the profile's `window_size`

### Requirement: Window size fallback
A `window_size` that does not parse as `<w>x<h>` or lies outside 640x360 to 7680x4320 SHALL give the settings table's default 1920x1080, under the Steam Deck profile too.

#### Scenario: Out of range
- **WHEN** `window_size = 320x200`
- **THEN** the window's client area is 1920x1080

#### Scenario: Not a size
- **WHEN** `window_size = large`
- **THEN** the window's client area is 1920x1080

### Requirement: Window size changed while the game runs
When `window_size` changes while the game runs, the window SHALL take the new size at the next present, or, in fullscreen, keep it for the framed window that fullscreen returns to.

#### Scenario: Framed window
- **GIVEN** a framed window of 1920x1080
- **WHEN** `window_size` changes to 1280x720 in the menu
- **THEN** the window's client area becomes 1280x720

#### Scenario: Changed in fullscreen
- **GIVEN** the window is in fullscreen on Windows
- **WHEN** `window_size` changes to 1280x720 and fullscreen is then switched off
- **THEN** the framed window's client area is 1280x720

### Requirement: Fullscreen setting
With `fullscreen = 1` the game window SHALL be a borderless window covering its monitor, and with `0` a framed window, following a change of the setting while the game runs.

#### Scenario: Default
- **WHEN** `fullscreen` is not set and the desktop profile is in effect
- **THEN** the game starts in a framed window

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile (settings) is in effect and `fullscreen` is not set
- **THEN** the game starts with the profile's `fullscreen` value

#### Scenario: Changed in the menu
- **GIVEN** a framed window
- **WHEN** `fullscreen` changes to 1 while the game runs
- **THEN** the window covers its monitor without a frame

### Requirement: Fullscreen at start on Windows
On Windows a window with `fullscreen = 1` SHALL turn fullscreen at its first activation, unless `background_window` is a nonzero number, which keeps it framed at start.

#### Scenario: Windows start
- **GIVEN** `fullscreen = 1` on Windows and `background_window` not set
- **WHEN** the window opens and is activated
- **THEN** it covers its monitor without a frame

#### Scenario: Background window
- **GIVEN** `fullscreen = 1` and `background_window = 1` on Windows
- **WHEN** the window opens
- **THEN** it stays framed

#### Scenario: Linux
- **WHEN** `background_window` is set on Linux
- **THEN** the log has `gfx: TOTK_BACKGROUND_WINDOW has no effect with SDL windows`

### Requirement: F11 switches fullscreen and saves it
Pressing F11 in the game window, without auto-repeat, SHALL switch between fullscreen and the framed window and save the new state to `totk.ini` as `fullscreen`.

#### Scenario: Into fullscreen
- **GIVEN** a framed window
- **WHEN** the player presses F11
- **THEN** the window covers its monitor without a frame
- **AND** `totk.ini` has `fullscreen = 1`

### Requirement: Present mode
The swapchain SHALL use the present mode `vk_present` names (`mailbox` or `immediate`) when the surface offers it, and FIFO for `fifo`, any other value or a mode the surface does not offer.

#### Scenario: Default
- **WHEN** `vk_present` is not set, the desktop profile is in effect and the surface offers mailbox
- **THEN** the log has `gfx: present mode mailbox (TOTK_VK_PRESENT=mailbox)`

#### Scenario: Not offered
- **WHEN** `vk_present = immediate` and the surface does not offer it
- **THEN** the log has `gfx: present mode fifo (TOTK_VK_PRESENT=immediate)`

#### Scenario: Steam Deck profile
- **WHEN** the Steam Deck device profile (settings) is in effect and `vk_present` is not set
- **THEN** the swapchain asks for the profile's `vk_present` mode

### Requirement: Present mode follows the setting
A change of `vk_present` while the game runs SHALL make the swapchain again at the next present with the new mode.

#### Scenario: Changed in the menu
- **GIVEN** a swapchain in mailbox mode
- **WHEN** `vk_present` changes to `fifo`
- **THEN** the log has `gfx: present mode fifo (TOTK_VK_PRESENT=fifo)`

### Requirement: Picture fit in the window
With `aspect = fit`, read at every present, the present SHALL draw the game picture into the largest centred rectangle of the window with the picture's aspect ratio (each side rounded to the window's parity) and clear the rest to black, and with `aspect = stretch` fill the window.

#### Scenario: 16:9 picture on a 16:10 window
- **WHEN** a 1280x720 game picture is presented into a 1280x800 window with `aspect = fit`
- **THEN** the picture fills 1280x720 with black bars of 40 rows above and below

#### Scenario: Stretch
- **WHEN** `aspect = stretch`
- **THEN** the picture fills the whole window whatever its shape

### Requirement: Display-shape default for output_res
On Windows with the desktop profile, when `output_res` is unset and the primary display's mode is not 16:9 within 1 percent, the default game resolution SHALL be the smallest listed size of the display's shape at least 1080 high that fits the display, else the largest listed one that fits.

#### Scenario: 21:9 monitor
- **WHEN** the primary display is 3440x1440 and `output_res` is not set
- **THEN** the game resolution asked for is 2560x1080
- **AND** the log has `cfg: the display is 3440x1440: output_res defaults to 2560x1080, its shape (totk.ini output_res sets another)`

#### Scenario: 3:2 laptop
- **WHEN** the primary display is 2256x1504 and `output_res` is not set
- **THEN** the game resolution asked for is 1920x1280

#### Scenario: Shape without a listed size
- **WHEN** the primary display is 1280x1024 and `output_res` is not set
- **THEN** the game resolution asked for stays 1920x1080

#### Scenario: Linux
- **WHEN** the game runs on Linux with any primary display
- **THEN** no display-shape default is applied

### Requirement: Display-shape default keeps the chosen prompts
The display-shape default of `output_res` SHALL not apply when the button prompts in effect (`input`) have no folder with a manifest at that size's shape, so `output_res` stays 1920x1080.

#### Scenario: Prompts without a folder of that shape
- **WHEN** the primary display is 3440x1440 on Windows, `prompts = xbox` and the Xbox prompts' folder for 2560x1080 has no manifest
- **THEN** the game resolution asked for stays 1920x1080
- **AND** the log has no `cfg: the display is ...` line

### Requirement: Shape folder size
The runtime SHALL name the UI layout folder of a `w x h` game resolution by the listed size closest in aspect ratio within 1 percent, else by `w x h` itself for an aspect ratio from 4:3 to 32:9 (1 percent either side), and by none for 16:9 and for shapes outside that range.

#### Scenario: Listed shape
- **WHEN** the game resolution is 5120x2160
- **THEN** its folder size is 2560x1080

#### Scenario: Unlisted shape in range
- **WHEN** the game resolution is 2560x1200
- **THEN** its folder size is 2560x1200

#### Scenario: Outside the range
- **WHEN** the game resolution is 1440x2560 or 7680x1440
- **THEN** it has no folder size

### Requirement: Camera follows the game resolution's shape
When the runtime applies the game resolution (`image-quality`) and that resolution is not 16:9 within 1 percent, the runtime SHALL switch on the camera aspect patch set with the game resolution's aspect ratio, so a wider shape shows more of the world at the sides.

#### Scenario: 21:9
- **WHEN** the game resolution is 2560x1080 and its UI layout folder is there
- **THEN** the log has `resolution: camera aspect ratio 2.3704 (16:9 is 1.7778)`

#### Scenario: 16:9
- **WHEN** the game resolution is 2560x1440
- **THEN** the camera aspect patch set is off

### Requirement: 16:9 picture without the shape's UI layout
When the game resolution asked for is not 16:9, `TOTK_ROMFS_PATCHES` is not set and no `romfs-patches-<w>x<h>` folder with a manifest serves that size or its shape, the game SHALL draw the largest 16:9 size with even sides that fits inside it.

#### Scenario: Steam Deck without the 16:10 layout
- **WHEN** the game resolution asked for is 1280x800 and no layout folder serves 1280x800
- **THEN** the game draws 1280x720 and the camera aspect patch set is off
- **AND** the log has `resolution: no romfs-patches-1280x800 for the HUD at this shape; the game draws 1280x720 (16:9) and the present adds bars...`

### Requirement: UI layout overlay of the shape
At start, for a game resolution that is not 16:9 and with `TOTK_ROMFS_PATCHES` unset, the runtime SHALL take the folder `romfs-patches-<w>x<h>` next to `romfs-index.bin` in place of `romfs-patches`, of the exact size when it has a manifest, else of the size's shape.

#### Scenario: Shape folder
- **WHEN** the game resolution is 5120x2160 and only `romfs-patches-2560x1080` has a manifest
- **THEN** the log has `RomFS overlay: the UI layout for 5120x2160 from romfs-patches-2560x1080`

#### Scenario: Exact folder first
- **WHEN** both `romfs-patches-5120x2160` and `romfs-patches-2560x1080` have a manifest
- **THEN** the layout comes from `romfs-patches-5120x2160`

### Requirement: HUD width cap
With `hud_width = 21:9` or `16:9`, read at start, on a game resolution whose shape is wider than that cap by more than 1 percent, the runtime SHALL look for the layout folder with the suffix `-hud21x9` or `-hud16x9`, and without a suffix otherwise.

#### Scenario: 32:9 with a 16:9 HUD
- **WHEN** the game resolution is 5120x1440, `hud_width = 16:9` and `romfs-patches-3840x1080-hud16x9` has a manifest
- **THEN** the UI layout comes from `romfs-patches-3840x1080-hud16x9`

#### Scenario: Taller screen
- **WHEN** the game resolution is 1280x800 and `hud_width = 21:9`
- **THEN** the layout folder is looked up without a HUD suffix

### Requirement: Full HUD when the capped layout is missing
When the folder with the HUD cap's suffix has no manifest, the runtime SHALL load the folder of the same size without the suffix and log that the selected HUD layout is missing.

#### Scenario: Capped folder missing
- **WHEN** the game resolution is 5120x1440, `hud_width = 16:9` and only `romfs-patches-3840x1080` has a manifest
- **THEN** the UI layout comes from `romfs-patches-3840x1080`
- **AND** the log has `RomFS overlay: the selected HUD layout is missing; using the full HUD ...`

### Requirement: Missing layout folders made in the background
At start, when a layout or prompts folder the settings in effect need has no manifest, the runtime SHALL start the setup's `tools/make_romfs_patches.py --background` for it, without waiting, so the next start can load the folder.

#### Scenario: Install with the setup's tools
- **GIVEN** an install whose `build-cache/rebuild.txt` names the setup's Python and tools and whose `romfs/romfs.bin` exists
- **WHEN** the game resolution asked for is 3440x1440 and no folder serves its shape
- **THEN** the log has `RomFS overlay: making 1 missing folder for 3440x1440 in the background (0 failed to start; ...)` naming the generator script
- **AND** the game draws 16:9 this time

### Requirement: One generator per folder per process
The runtime SHALL start the generator for a given folder at most once per process, whether the start or the menu asks for it.

#### Scenario: Asked twice
- **GIVEN** a generator was started for `romfs-patches-3440x1440` in this process
- **WHEN** the same folder is asked for again before the next start
- **THEN** no second generator is started for it

### Requirement: No generator without the setup's tools
The runtime SHALL start no layout generator when `TOTK_ROMFS_PATCHES` is set, or when `build-cache/rebuild.txt` next to `romfs-index.bin` is missing, malformed or names a Python or tools folder that does not exist, or `romfs/romfs.bin` is missing.

#### Scenario: Source build
- **WHEN** there is no `build-cache/rebuild.txt`
- **THEN** no generator is started and the log has no `RomFS overlay: making ...` line

### Requirement: Layout tool shape argument
`tools/make_romfs_patches.py` SHALL stop with an argument error (status 2) when `--aspect` is not `<w>x<h>` of positive whole numbers or is exactly 16:9.

#### Scenario: 16:9 aspect
- **WHEN** it runs with `--aspect 2560x1440`
- **THEN** it exits with status 2 and the error `--aspect must have another shape than 16:9`

#### Scenario: Not a size
- **WHEN** it runs with `--aspect 0x1080`
- **THEN** it exits with status 2 and the error `--aspect must be positive integer dimensions <w>x<h>`

### Requirement: Layout tool HUD argument
`tools/make_romfs_patches.py` SHALL stop with an argument error (status 2) when `--hud 21:9` or `--hud 16:9` comes without `--aspect`, or when that cap is not narrower than the `--aspect` shape by more than 1 percent.

#### Scenario: Cap too wide
- **WHEN** it runs with `--aspect 2560x1600 --hud 16:9`
- **THEN** it exits with status 2 and the error `--hud 16:9 is not narrower than a 2560x1600 screen (that is --hud full)`

#### Scenario: No aspect
- **WHEN** it runs with `--hud 21:9` alone
- **THEN** it exits with status 2 and the error `--hud needs --aspect`

### Requirement: Layout tool default output folder
Without `--out`, `tools/make_romfs_patches.py` SHALL write to `build/<version>/romfs-patches[-<prompts>][-<w>x<h>][-hud<a>x<b>]`, the folder name the runtime looks for.

#### Scenario: Default folder
- **WHEN** it runs with `--version v143 --aspect 5120x1440 --hud 16:9` and no `--out`
- **THEN** its output folder is `build/v143/romfs-patches-5120x1440-hud16x9`

### Requirement: Layout edits checked against shipped values
On the game's own layout archive, `tools/ultrawide_layout.py` SHALL write a pane field, root scale or animation key, other than the edits that move a pane off the screen, only where the archive holds the value the game ships, and stop the run otherwise.

#### Scenario: Game archive of another version
- **WHEN** a pane field of the game's archive holds another value than the edit expects
- **THEN** the run exits with status 1 and the message `<layout> <pane> <field>: <value>, expected <shipped>`

### Requirement: Mod archive edits skipped where the mod differs
With `tools/make_romfs_patches.py --archive`, a pane field, root scale or animation-offset key, or for a shape narrower than 16:9 the animation keys as a whole, that differs from the shipped value SHALL be listed under `skipped` in the summary and keep the mod's value, while the other edits are made.

#### Scenario: Mod archive
- **WHEN** `--archive` names a mod's layout archive in which one pane field differs
- **THEN** the summary's `skipped` list names that pane and the other edits are made

### Requirement: Mod archive map keys stop a wider layout
For a shape wider than 16:9, `tools/ultrawide_layout.py` SHALL stop the run when an archive, a mod's included, has fewer minimap width keys of 2250 than expected or other loading-screen map keys than the game ships.

#### Scenario: Mod with other loading-screen keys
- **WHEN** `--archive` names a mod's archive whose `LoadingFade_00_BarIn` map keys differ from the shipped ones and `--aspect` is wider than 16:9
- **THEN** the run exits with status 1 and the message `LoadingFade_00_BarIn N_Map_00 x: keys <values>, expected (-278, -302)`

### Requirement: Field of view
The runtime SHALL scale the camera's vertical view angle by `fov` percent of the game's, clamped to 70..140, switching the field-of-view patch set off at a factor of 1, at the first present and at every settings change.

#### Scenario: Wider view
- **WHEN** `fov` changes to `120` in the menu
- **THEN** the log has `resolution: field of view 120% of the game's`

#### Scenario: Out of range
- **WHEN** `fov = 200`
- **THEN** the view angle is 140 percent of the game's

### Requirement: Vert+ on narrower shapes
With `vert_plus = 1` and a game resolution narrower than 16:9 by more than 1 percent whose camera aspect patch is on, the runtime SHALL multiply the field-of-view factor by the factor that gives the game's default view (51.2 degrees high) its 16:9 horizontal angle.

#### Scenario: 16:10
- **WHEN** the game resolution is 1280x800 with its layout folder and `vert_plus = 1`
- **THEN** the log has `resolution: field of view 100% of the game's, times <k> for Vert+ (the 16:9 width at this narrower shape)`

#### Scenario: 21:9
- **WHEN** the game resolution is 2560x1080 and `vert_plus = 1`
- **THEN** the field-of-view factor is `fov` alone

### Requirement: HDR10 swapchain
With `hdr = 1`, read once at start, the swapchain SHALL use an HDR10 format (10-bit UNORM with the ST 2084 colour space) when the surface offers one, and stay SDR with a log line when it offers none.

#### Scenario: HDR off in Windows
- **WHEN** `hdr = 1` and the surface offers no HDR10 format
- **THEN** the log has `hdr: the display offers no HDR10 format, so the picture stays SDR ...`

#### Scenario: HDR display
- **WHEN** `hdr = 1` and the surface offers HDR10
- **THEN** the log has `hdr: HDR10 swapchain (format <n>)`

### Requirement: HDR brightness settings
The HDR present SHALL read `hdr_peak_nits`, `hdr_game_nits` and `hdr_ui_nits` (each raised to at least 80) and `hdr_hue` (clamped to 0..100) again whenever the settings change.

#### Scenario: Peak changed in the menu
- **GIVEN** an HDR10 swapchain
- **WHEN** `hdr_peak_nits` changes to `600`
- **THEN** the next present uses a peak of 600 nits

#### Scenario: Too low
- **WHEN** `hdr_ui_nits = 40`
- **THEN** the HUD's white is 80 nits

### Requirement: HDR metadata
Where the device has `VK_EXT_hdr_metadata`, the runtime SHALL send the peak and the picture's white as HDR metadata on each new HDR10 swapchain and at the first present after a settings change.

#### Scenario: New swapchain
- **GIVEN** a device with `VK_EXT_hdr_metadata` and `hdr = 1` on an HDR display
- **WHEN** the swapchain is made
- **THEN** its metadata has the maximum luminance `hdr_peak_nits` and the frame-average light level `hdr_game_nits`

### Requirement: HDR picture encode
On an HDR10 swapchain the present SHALL encode the game's picture to PQ code values in place of the SDR colour adjustment, once its passes could be made.

#### Scenario: Colour profile with HDR
- **GIVEN** an HDR10 swapchain
- **WHEN** `color_preset = vivid`
- **THEN** the picture is not colour-adjusted

#### Scenario: Passes not made
- **WHEN** the HDR present passes cannot be created
- **THEN** the log has `hdr: the present passes could not be created; the picture goes out unconverted`

### Requirement: Menu on an HDR swapchain
On an HDR10 swapchain the present SHALL draw the in-game menu into a separate 8-bit image and blend it onto the picture at the HUD's white.

#### Scenario: Menu open
- **GIVEN** an HDR10 swapchain
- **WHEN** the in-game menu is open
- **THEN** the menu is drawn into the 8-bit image and blended onto the swapchain image at `hdr_ui_nits`

### Requirement: Loading window opens for a game run
On Windows, a game run started without a mode argument SHALL show the loading window from the start until the game window opens, unless `console = 1` or the GPU back end is `null`.

#### Scenario: Console kept
- **WHEN** `console = 1`
- **THEN** no loading window opens and the console stays

#### Scenario: Linux
- **WHEN** the game runs on Linux
- **THEN** no loading window opens

### Requirement: Console kept when the loading window cannot open
When the loading window's panel cannot be made, the runtime SHALL keep the console and log that the console stays.

#### Scenario: Panel fails
- **WHEN** the panel's window cannot be made
- **THEN** the log has `loadwin: the loading window did not open; the console stays`

### Requirement: Loading window closes with the game window
When the game window is on the screen, the loading window SHALL close.

#### Scenario: Game window opens
- **WHEN** the game window opens
- **THEN** the log has `loadwin: the game window opened <n> ms after the process start...` and the panel closes

### Requirement: Loading time kept for the next start
When the loading window closes after the game window opened, the runtime SHALL write `<profile>/loading-time.txt` with the start's length as the mean of this start and the one kept before, or this start alone when none was kept.

#### Scenario: Second start
- **GIVEN** `loading-time.txt` has `start_ms 20000`
- **WHEN** the game window opens 10000 ms after the process start and the loading window closes
- **THEN** `loading-time.txt` has `start_ms 15000`

### Requirement: Closing the loading window ends the game
When the player closes the loading window (its close button, Alt+F4 or the taskbar) before the game window opens and no failure is shown, the game SHALL exit with status 0.

#### Scenario: Closed by the player
- **WHEN** the player closes the loading window during the start
- **THEN** the log has `loadwin: the player closed the loading window; the game exits`
- **AND** the process exits with status 0

### Requirement: Loading window shows a failure
In a run without `--seconds`, a fatal error or a crash while the loading window is open SHALL turn the panel into a report with the fatal message (a hint for a crash) and the log.

#### Scenario: Fatal error at start
- **WHEN** the start stops through the fatal path (diagnostics) while the loading window is open
- **THEN** the panel shows the fatal message and opens its Details with the log

### Requirement: Console detached for a loading window
On Windows, when the loading window opened and the process is the only one on its console, the runtime SHALL close that console and send the C streams to `NUL`, with a log line.

#### Scenario: Started from Explorer
- **WHEN** the game is started from a shortcut and the loading window opens
- **THEN** the log has `loadwin: the console window is closed; the log is in the loading window's Details and in the log file (console = 1 keeps the console)`

#### Scenario: Started from a terminal
- **WHEN** the game is started from a terminal that other processes share
- **THEN** the console stays

## Open Questions
- An unparsable or out-of-range `window_size` falls back to the settings table's 1920x1080 (`runtime/gfx_present.c` `gfx_cfg_window_size` reads `cfg_meta("WINDOW_SIZE")->def`), also under the Steam Deck profile, whose own value differs (`runtime/cfg.c` `DECK`). Should the fallback be the profile's value?
- The display-shape default of `output_res` (`runtime/cfg.c` `screen_default`) works on Windows only: `runtime/platform/linux.c` `plat_screen_size` returns 0. `totk.ini.example` (`output_res`) does not say so. Intended for now?
- `totk.ini.example` names 21:9, 32:9, 16:10, 3:2 and 4:3 displays for the display-shape default, but `runtime/cfg.c` `SHAPED` also lists 19.5:9 and 20:9 sizes, so a primary display of those shapes gets a default too. Should the comment list them?
- `runtime/romfs.c` `overlay_init` has a branch that logs `the UI keeps its 16:9 layout` when no shaped folder is found, but `runtime/resolution.c` `shape_fallback` already turns such a resolution into 16:9 with the same lookup before `overlay_init` runs. Is the branch still reachable?
- For a mod's archive (`--archive`) at a shape wider than 16:9, `tools/ultrawide_layout.py` `wide_anim` and `loading_anim` raise SystemExit instead of going through `stop()`, while every other check of `apply` lists the edit as skipped (and `tall_anim` is wrapped for narrower shapes). Should a mod's other minimap or loading-screen keys be skipped instead of stopping the run?
