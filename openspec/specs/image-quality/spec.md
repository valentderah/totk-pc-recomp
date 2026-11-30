# image-quality Specification

## Purpose
How sharp and smooth the picture is: the game resolution and the 3D scene's size (`output_res`, `render_scale`,
`dynamic_res`), the present's FSR 1 upscaler and `sharpness`, the temporal scene upscalers (NVIDIA DLSS/DLAA, AMD FSR
3.1, AMD FSR 4) with their modes and options, the game's FXAA switch, anisotropic filtering and FSR 3 frame generation.
The settings file, its defaults table, the Steam Deck profile and which engine `scene_upscaler` and the older `dlaa`
switch name are `settings`'s; the display-shape default of `output_res`, the HUD layouts and the camera's shape are
`display`'s; frame pacing and `fps_limit` are `frame-rate-and-performance`'s; the installer's DLSS and FSR 4 downloads
are `installer`'s; the menu rows for these settings are `settings-ui`'s.

## Requirements

### Requirement: Game resolution from output_res
The runtime SHALL ask for the game resolution `output_res` gives when it reads `<w>x<h>` within 1280x720 to 7680x4320, each side rounded down to an even number, and for 1920x1080 when the value is outside that range or does not parse (the 16:9 size drawn instead at a shape without a HUD layout is `display`'s).

#### Scenario: Value out of range
- **WHEN** `output_res = 1024x768`
- **THEN** the game resolution asked for is 1920x1080
- **AND** the log has `resolution: TOTK_OUTPUT_RES=1024x768 is not <width>x<height> in 1280x720..7680x4320; 1920x1080`

#### Scenario: Odd size
- **WHEN** `output_res = 2561x1081`
- **THEN** the game resolution asked for is 2560x1080

### Requirement: Scene size from render_scale
Where no upscaling mode replaces it, the runtime SHALL size the 3D scene at 5/6 of the game resolution for `render_scale = game` and at the given percentage for a number from 25 to 400, and treat any other value as `game` with a log line.

#### Scenario: Default
- **WHEN** `render_scale` is unset and the game resolution is 1920x1080
- **THEN** the scene is the game's own 1600x900

#### Scenario: Supersampling
- **WHEN** `render_scale = 150` and the game resolution is 1920x1080
- **THEN** the scene is 2880x1620

#### Scenario: Not a percentage in range
- **WHEN** `render_scale = 500`
- **THEN** the scene is 5/6 of the game resolution
- **AND** the log has `resolution: TOTK_RENDER_SCALE=500 is not game or a percentage 25..400; game`

### Requirement: Scene size limits
The runtime SHALL keep the scene within 8192 pixels a side and, down to 4096 pixels a side, within a texture heap under 2 GiB, with a log line when the scene was made smaller than asked.

#### Scenario: Too large a scene
- **WHEN** `output_res = 7680x4320`, `render_scale = 200` and `shadow_res = game`
- **THEN** the scene is 4096x2304
- **AND** the log has `resolution: a 15360x8640 scene is larger than the port allows (8192 a side, a texture heap under 2 GiB past 4096 a side); 4096x2304`

### Requirement: Larger sizes need the grown heap table
The runtime SHALL keep the game's own resolution when the output or scene needs a texture heap above the shipped one and the RomFS did not serve the grown HeapDef table.

#### Scenario: HeapDef table not grown
- **GIVEN** `output_res = 2560x1440`
- **WHEN** the HeapDef table cannot be read or lacks the DynamicTextureAllocatorMem or Graphics size
- **THEN** the log has `resolution: no grown HeapDef table; the game keeps its own resolution`
- **AND** the output and scene patch sets stay off

### Requirement: Shipped sizes keep the game's own
With a 1920x1080 game resolution, the game's own scene share, the game's shadow size and no scene upscaler able to resize the scene at run time, the runtime SHALL leave the game's resolution patches off.

#### Scenario: Shipped sizes
- **WHEN** the game resolution is 1920x1080, `render_scale = game`, `shadow_res = game` and no scene upscaler is picked
- **THEN** the log has `resolution: the game's own (output 1920x1080, scene 1600x900)`

### Requirement: Dynamic resolution switch
The runtime SHALL hold the game's dynamic resolution at 100 percent while `dynamic_res` reads false and leave the game's own 100, 90 or 80 percent steps while it reads true and no FSR scene upscaler holds it, applying the state at the first present and a change at the next present.

#### Scenario: Held by the setting
- **GIVEN** no FSR scene upscaler picked at start
- **WHEN** `dynamic_res` is changed to `0` in the menu
- **THEN** the log has `resolution: dynamic resolution off: the scene stays at 100 %`

#### Scenario: Back on
- **GIVEN** no FSR scene upscaler picked at start and `dynamic_res = 0`
- **WHEN** `dynamic_res` is changed to `1`
- **THEN** the log has `resolution: dynamic resolution on: the game's own 100, 90 or 80 %`

### Requirement: FSR holds the dynamic resolution
While FSR 3.1 or FSR 4 is the scene upscaler picked at start and the settings still name it, the runtime SHALL hold the game's dynamic resolution at 100 percent whatever `dynamic_res` says.

#### Scenario: Held by FSR
- **WHEN** `scene_upscaler = fsr3` was picked at start and `dynamic_res = 1`
- **THEN** the log has `resolution: dynamic resolution off while FSR upscales the scene: the scene stays at 100 %`

### Requirement: FSR 1 on the present
The present SHALL scale a source image in the general layout to the window with AMD FSR 1 (EASU, then RCAS) when `upscaler = fsr`, the picture's rectangle in the window is larger than the picture on a side, the device has `VK_KHR_push_descriptor` and FSR's pipelines and images could be made, and with a bilinear blit otherwise.

#### Scenario: Window larger than the game resolution
- **WHEN** `upscaler = fsr`, `sharpness` unset, the game resolution is 1920x1080 and the window is 2560x1440
- **THEN** the log has `vk: FSR upscales 1920x1080 to 2560x1440 (sharpness 80)` at the first such present

#### Scenario: Bilinear chosen
- **WHEN** `upscaler = bilinear` is set in the menu
- **THEN** the next present scales with a linear blit

#### Scenario: No push descriptors
- **WHEN** the device lacks `VK_KHR_push_descriptor`
- **THEN** the log has `vk: FSR off: no VK_KHR_push_descriptor; the present scales bilinearly`

### Requirement: Present sharpness
The present's FSR 1 SHALL sharpen with RCAS by `sharpness`, clamped to 0..100 and read at every present it scales, and run no RCAS pass at 0.

#### Scenario: Sharpening off
- **WHEN** FSR 1 scales the picture and `sharpness = 0`
- **THEN** only the EASU pass runs before the copy into the swapchain image

### Requirement: Scene upscaler picked at start
The runtime SHALL pick the scene upscaler engine once, at start, from the engine the settings name then (`settings`), and keep it for the run.

#### Scenario: Changed while running
- **GIVEN** the settings named `dlss` at start
- **WHEN** the menu sets `scene_upscaler = fsr3`
- **THEN** the engine picked stays DLSS until the next start

### Requirement: FSR 4 off outside Windows
On a build other than Windows the runtime SHALL pick no scene upscaler when the settings name `fsr4` at start.

#### Scenario: FSR 4 on Linux
- **WHEN** `scene_upscaler = fsr4` at start on a Linux build
- **THEN** the log has `dlaa: scene_upscaler = fsr4 runs on Windows only (AMD's FSR SDK has no Linux libraries): off`

### Requirement: Scene upscaler follows the setting while running
The engine picked at start SHALL run only in frames where the settings still name it and it has not failed, switching off or on again from the next frame, so that another engine named while running runs no upscaler until the next start.

#### Scenario: Switched off in the menu
- **GIVEN** DLSS was picked at start and runs
- **WHEN** the menu sets `scene_upscaler = off`
- **THEN** the log has `dlaa: off` and the game's own scaling and FXAA draw the next frame

#### Scenario: Another engine
- **GIVEN** FSR 3.1 was picked at start
- **WHEN** the menu sets `scene_upscaler = dlss`
- **THEN** no scene upscaler runs until the game is started again

### Requirement: DLSS needs the driver's NGX and the model file
DLSS SHALL run only when the driver's NGX core loads with its Vulkan entry points, NGX comes up and reports DLSS available (it needs the model file next to the executable), and otherwise the game's own scaling stays with a `dlaa:` log line naming the cause.

#### Scenario: NGX core library cannot be opened
- **WHEN** DLSS is picked and the driver's NGX core library cannot be opened
- **THEN** the log has `dlaa: cannot load <path> (<error>; not an NVIDIA driver, or one without NGX): DLAA off`
- **AND** the game's own scaling and FXAA stay

#### Scenario: Model file missing on Windows
- **WHEN** NGX comes up without `nvngx_dlss.dll` next to `totk.exe`
- **THEN** the log has a line `dlaa: NGX up; DLSS NOT available (is nvngx_dlss.dll next to the executable?)...`

### Requirement: FSR 4 needs AMD's libraries and an FSR 4 version for the GPU
FSR 4 SHALL run only on Windows, with `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` next to `totk.exe` and an FSR 4.x version that the upscaler library offers for the device, the newest of which it uses.

#### Scenario: Loader missing
- **WHEN** `scene_upscaler = fsr4` and `amd_fidelityfx_loader_vk.dll` cannot be loaded
- **THEN** the log has `fsr4: cannot load amd_fidelityfx_loader_vk.dll next to totk.exe (error <n>): the scene upscaler is off`
- **AND** no scene upscaler runs

#### Scenario: No FSR 4 for the GPU
- **WHEN** the libraries offer only FSR 3.x versions for the device
- **THEN** the log has `fsr4: the FSR libraries offer <versions> for this device, no FSR 4: the scene upscaler is off`

### Requirement: Upscaler failure ends it for the run
The runtime SHALL turn the scene upscaler off for the rest of the run, leaving the game's own scaling and FXAA from the next frame, when one of its steps fails (among them work image creation, DLSS feature creation or evaluation, and an FSR 3.1 or FSR 4 dispatch).

#### Scenario: Scene larger than the FSR context
- **WHEN** FSR 3.1 is given a scene larger than the output its context was made for
- **THEN** the log has `fsr3: a <w>x<h> scene is larger than the <w>x<h> output: FSR 3.1 off for this run`
- **AND** the log has `dlaa: FSR 3.1 dispatch failed (00000000): DLAA off for this run`

### Requirement: Upscaling modes size the scene
While the scene upscaler picked at start is still named and its libraries were found at start (FSR 3.1 is built in), `dlss` SHALL set the scene to 2/3, 0.58, 1/2 or 1/3 of the game resolution for `quality`, `balanced`, `performance` or `ultra_performance` in place of `render_scale`, and `dlaa` leaves it at `render_scale`'s size.

#### Scenario: Quality mode
- **WHEN** DLSS was picked at start with its model file, `dlss = quality` and the game resolution is 1920x1080
- **THEN** the scene is 1280x720
- **AND** the log has `resolution: DLSS quality: the scene at 67 % of the output (render_scale ignored)`

#### Scenario: DLAA mode at the default render scale
- **WHEN** DLSS runs, `dlss = dlaa` and `render_scale = game` at 1920x1080
- **THEN** the scene is 1600x900 and DLSS scales it to the output

### Requirement: Missing upscaler libraries keep render_scale
A mode below `dlaa` SHALL leave the scene at `render_scale`'s size, logging it once, when DLSS is picked without its model file next to the executable or FSR 4 is picked on Windows without AMD's two libraries.

#### Scenario: DLSS without its DLL on Windows
- **WHEN** `scene_upscaler = dlss`, `dlss = performance` and `nvngx_dlss.dll` is not next to `totk.exe` on Windows
- **THEN** the log has `resolution: DLSS performance needs nvngx_dlss.dll next to totk.exe, which is missing: the scene follows render_scale`

### Requirement: Mode change resizes the scene on 1.4.3
On game 1.4.3 started with a scene upscaler able to run, once the game's render size setup was seen, a change of `dlss` that changes the scene's size SHALL resize the scene at the next present.

#### Scenario: 1.4.3
- **GIVEN** game 1.4.3 started with DLSS able to run and the game's render size setup seen
- **WHEN** the menu changes `dlss` from `quality` to `performance` at 1920x1080
- **THEN** the log has `resolution: DLSS performance: scene 960x540`
- **AND** then `resolution: the game set the scene size 960x540`

### Requirement: Mode change waits for the next start elsewhere
Where the port's resolution patches are on but the game is not 1.4.3 or its render size setup was not seen, a change of `dlss` that changes the scene's share SHALL leave the scene as it is until the next start, with a log line.

#### Scenario: 1.2.1
- **GIVEN** game 1.2.1 started with DLSS able to run, `dlss = quality` and the resolution patches on
- **WHEN** the menu changes `dlss` from `quality` to `performance`
- **THEN** the log has `resolution: DLSS performance takes effect at the next start (the game set its render size already)`

### Requirement: Texture detail bias while upscaling
While the scene upscaler runs, the runtime SHALL add a mip LOD bias of log2 of the `dlss` mode's scene share (0 in `dlaa` mode) for DLSS, or that minus 1 for FSR 3.1 and FSR 4, to trilinear samplers that repeat on at least one axis and compare no depth, and remove it when the upscaler stops.

#### Scenario: FSR in DLAA mode
- **WHEN** FSR 3.1 runs with `dlss = dlaa`
- **THEN** surface textures are sampled with the game's bias plus -1

#### Scenario: DLSS performance
- **WHEN** DLSS runs with `dlss = performance`
- **THEN** surface textures are sampled with the game's bias plus -1, and clamped samplers keep the game's bias

### Requirement: HUD stays out of the upscaler
When the scene is smaller than the game resolution, the scene upscaler SHALL write its picture into the game's output-sized scaling target before the HUD is drawn into it, so the HUD is neither jittered nor passed through the upscaler.

#### Scenario: Upscaled frame
- **WHEN** DLSS runs with `dlss = quality`
- **THEN** DLSS's output is copied into the output-sized target of the game's scaling pass
- **AND** the HUD drawn afterwards into that target is drawn at the output size as the game draws it

### Requirement: DLSS model preset
DLSS SHALL create its features with NVIDIA's model per mode (K for DLAA, quality and balanced, M for performance, L for ultra performance) unless `dlss_preset` is a single letter `a` to `m`, whose model it then uses in every mode.

#### Scenario: Default preset
- **WHEN** DLSS runs with `dlss_preset = default` and `dlss = performance`
- **THEN** the log has a line `dlaa: DLSS feature created at ...` with `preset M`

### Requirement: Fixed DLSS exposure
DLSS SHALL create its features with auto exposure while `dlss_fixed_exposure` reads false and with an exposure of 1 while it reads true.

#### Scenario: Fixed exposure
- **WHEN** DLSS runs with `dlss_fixed_exposure = 1`
- **THEN** its features are created without the auto exposure flag

### Requirement: DLSS option changes recreate the features
A change of the model `dlss_preset` names or of `dlss_fixed_exposure` SHALL make DLSS create its features again with a new history at its next run, logging it once DLSS has run.

#### Scenario: Preset changed in the menu
- **GIVEN** DLSS has run
- **WHEN** `dlss_preset` changes from `default` to `j`
- **THEN** the log has `dlaa: DLSS preset J in every mode; the features are created again`

#### Scenario: Exposure turned on in the menu
- **GIVEN** DLSS has run
- **WHEN** `dlss_fixed_exposure` changes to `1`
- **THEN** the log has `dlaa: DLSS exposure fixed at 1; the features are created again`

### Requirement: Characters' bias mask strength
DLSS SHALL weight the current frame on characters, and where they were the frame before, by `dlss_char_mask` percent (65 when unset, the full weight at 100 or more), read at every evaluation, in frames where the scene's object-class target was found, and use no such mask at 0 or less.

#### Scenario: Off
- **WHEN** DLSS runs with `dlss_char_mask = 0`
- **THEN** DLSS gets no character bias mask

### Requirement: Effects after the scene upscaler
With `dlaa_effects_after = 1`, a running scene upscaler and a scene as wide as the game resolution, the upscaler SHALL run in place before the first pass with a depth after the first full-size composite without depth into the light target that follows the lighting, once that point has held for 60 frames in a row.

#### Scenario: Point held
- **GIVEN** `dlaa_effects_after = 1`, `dlss = dlaa`, `render_scale = 100` and DLSS running in a scene with that composite in every frame
- **WHEN** 60 frames have passed
- **THEN** the periodic `dlaa: <n> frames anti-aliased ...` line counts frames before the effects

### Requirement: Effects point needs a full-size scene
With a scene narrower than the game resolution, the scene upscaler SHALL run at the game's scaling pass whatever `dlaa_effects_after` says.

#### Scenario: Scene smaller than the output
- **WHEN** `dlaa_effects_after = 1`, `dlss = dlaa` and `render_scale = game`
- **THEN** the upscaler runs at the game's scaling pass, after the effects, as with `dlaa_effects_after = 0`

### Requirement: FSR sharpness
While FSR 3.1 or FSR 4 runs, it SHALL sharpen its own output by `fsr_sharpness`, clamped to 0..100 and read at every dispatch.

#### Scenario: Out of range
- **WHEN** FSR 3.1 runs with `fsr_sharpness = 150`
- **THEN** it sharpens as with 100

### Requirement: FSR in place skips the game's FXAA
In a frame where FSR 3.1 or FSR 4 ran in place (a scene as large as the output), the runtime SHALL skip the game's known FXAA draw that has the depth target attached.

#### Scenario: FSR in place
- **WHEN** FSR 3.1 runs with a scene as large as the output
- **THEN** the game's FXAA draw is skipped and the log has a line `dlaa: FSR skips the game's FXAA (fragment shader <hash>) and sharpens its own picture (fsr_sharpness)` once

### Requirement: Game FXAA switch
With `fxaa = 0`, read once a frame, the runtime SHALL skip the game's in-place FXAA draws, those with the depth target attached whose fragment shader hash it knows.

#### Scenario: Turned off
- **WHEN** `fxaa = 0` and the game draws its FXAA with the depth target attached
- **THEN** that draw is skipped and the log has a line `dlaa: fxaa = 0 skips the game's FXAA (fragment shader <hash>)` once

### Requirement: FXAA scaling draw stays
A draw of a known FXAA shader into a pass without depth (the scaling into the output-sized target) SHALL be drawn whatever `fxaa` says, unless the scene upscaler already wrote that target in this frame.

#### Scenario: fxaa off with the game's 5/6 scene
- **WHEN** `fxaa = 0`, no scene upscaler runs and `render_scale = game`
- **THEN** the game's scaling draw into the output-sized target is drawn

### Requirement: Unknown FXAA shader is reported
With `fxaa = 0`, when no skipped FXAA draw has been found in 3600 frames, the runtime SHALL log once that the switch found no draw.

#### Scenario: Shader not known
- **WHEN** `fxaa = 0` and no skipped draw was found in 3600 frames
- **THEN** the log has `dlaa: fxaa = 0 found no draw of the game's FXAA in 3600 frames (its fragment shader is not in FXAA_FS): the FXAA stays on`

### Requirement: Anisotropic filtering
With `aniso` set to a number, read once at the first sampler, the runtime SHALL raise to that level, capped at the device's maximum, the anisotropy of samplers that filter linearly with mipmaps, repeat on both axes and compare no depth, where it is above the game's level, and keep the game's level elsewhere.

#### Scenario: 16x
- **WHEN** `aniso = 16`
- **THEN** the log has `vk: anisotropic filtering: 16`
- **AND** shadow map, clamped and unmipmapped samplers keep the game's level

#### Scenario: Game
- **WHEN** `aniso = game`
- **THEN** the log has `vk: anisotropic filtering: the game's`

### Requirement: Frame generation setting
The runtime SHALL read `frame_gen` at every settings change and treat any value other than `fsr3` as `off`, logging a new value other than `off` and `fsr3`.

#### Scenario: Unknown value
- **WHEN** `frame_gen = dlssg`
- **THEN** the log has `fg: frame_gen = dlssg is not off or fsr3: off`

### Requirement: Frame generation contexts
The runtime SHALL first make the FSR 3 frame interpolation contexts at device start with `frame_gen = fsr3`, or else at the first frame after `frame_gen` turns to `fsr3` while no FSR scene upscaler runs.

#### Scenario: On at start
- **WHEN** `frame_gen = fsr3` at start
- **THEN** the log has a line `fg: FSR 3 frame interpolation contexts created at <w>x<h> (FidelityFX SDK 1.1.4)...` with the size `output_res` names

### Requirement: Frame generation off with a scene upscaler
With `frame_gen = fsr3`, frame generation SHALL generate no picture while a scene upscaler runs, logging the cause once.

#### Scenario: DLSS running
- **WHEN** `frame_gen = fsr3` and DLSS runs
- **THEN** the log has `fg: frame generation off while DLSS runs (dlaa = 1)`

#### Scenario: FSR running
- **WHEN** `frame_gen = fsr3` and FSR 3.1 runs
- **THEN** the log has `fg: frame generation off while FSR 3.1 upscales the scene (scene_upscaler = fsr3)`

### Requirement: Frame generation off with chunked replay or HDR
With `frame_gen = fsr3`, frame generation SHALL generate no picture when `replay_workers` was above 0 or `hdr` read true when its contexts were made, logging the cause once.

#### Scenario: HDR setting
- **WHEN** `frame_gen = fsr3` and `hdr = 1` at start
- **THEN** the log has `fg: frame generation off while HDR output (hdr = 1)`

### Requirement: Frame generation pauses on game screens
While frame generation runs, it SHALL generate no picture while the game shows a menu background, a loading fade or an event fade, logging each change of those screens.

#### Scenario: Pause menu
- **WHEN** the pause menu's background is open while frame generation runs
- **THEN** no picture is generated and the log has a line `fg: screens open: menu background (map, pause menu) ...`

### Requirement: Frame generation stops on SDK failures
Frame generation SHALL stop for the rest of the run when its contexts cannot be made, its pictures cannot be allocated, or the SDK's prepare, optical flow or interpolation fails.

#### Scenario: Prepare fails
- **WHEN** the SDK's prepare returns an error
- **THEN** the log has `fg: the SDK's prepare failed (<code>): frame generation off for this run` and no later frame gets a generated picture

### Requirement: Frame generation presents two pictures per frame
Each frame whose generated picture and game frame were both blitted SHALL go out as two presents: the generated picture once the GPU has drawn the frame and the pacer's time has come, then the game's frame once its blit is drawn and half the smoothed interval between generated pictures has passed.

#### Scenario: Generated frame
- **WHEN** a frame has a generated picture
- **THEN** the generated picture is presented first and the game's frame after it

### Requirement: Extra swapchain image for frame generation
While `frame_gen` names a generator, the swapchain SHALL be made with one image more than without it, within the surface's maximum and at most 8, and be made again when the setting changes.

#### Scenario: Held off by DLSS
- **WHEN** `frame_gen = fsr3` while DLSS runs
- **THEN** the swapchain still has the extra image
- **AND** the log has `gfx: swapchain of <n> images (minimum <m>; one more for frame generation's pair)`

## Open Questions
- With a mode below `dlaa` in effect, turning the scene upscaler off in the menu leaves the scene at that mode's share (with the game's plain scaling) until `dlss` changes or the game restarts: `runtime/vk_dlaa.c` `dlss_mode` calls `res_dlss_mode` only when the `dlss` string changes, and `runtime/resolution.c` `dlss_share` is not evaluated again on the switch. Is that intended?
- `totk.ini.example` describes `dlss = dlaa` as "native: the 3D scene at full size", but `runtime/resolution.c` `decide` and `dlss_share` keep the scene at `render_scale`'s size in that mode (5/6 by default), so DLSS upscales from 5/6 and `dlaa_effects_after` (`runtime/vk_dlaa.c` `effects_point`) does nothing at the default render scale. Should `dlaa` force a full-size scene, or should the docs name `render_scale = 100`?
- `dlaa_effects_after` is documented for DLAA only, and the comment at `runtime/vk_dlaa.c` `vk_dlaa_frame` says "DLSS's point alone", but `D.fx_on` uses `dl_active()`, which is also true while FSR 3.1 or FSR 4 runs. Is the effects point meant for FSR too?
- `runtime/resolution.c` `res_dynres_live` holds the dynamic resolution at 100 percent whenever FSR 3.1 or FSR 4 is picked and set (`vk_upscaler_on`), also when FSR 4 is not offered for the GPU and nothing upscales. Intended?
- Frame generation is held off by the `hdr = 1` setting (`runtime/vk_fg.cpp` `start` reads `vk_hdr_wanted`), also when the display offers no HDR10 format and the swapchain stays SDR; `docs/settings.md` says "HDR output". Which is meant?
- `docs/settings.md` (`frame_gen`) names DLSS and FSR 3.1 as the upscalers that keep frame generation off; the code (`runtime/vk_dlaa.c` `vk_dlaa_frame`) also keeps it off with FSR 4, as `totk.ini.example` says. Should the settings page name FSR 4 too?
- `totk.ini.example` says a `dlss` mode change applies at once on 1.4.3 and at the next start on 1.2.1; `runtime/resolution.c` `res_dlss_mode` also defers it on 1.1.0, which the file does not name.
