# shader-pipeline Specification

## Purpose
Turning the game's Maxwell shaders into Vulkan pipelines: the `totk_xlate` translator service and its protocol, the
shader cache (keys, translator identity, stored inputs, `shader-cache.pack`), background translation, the Vulkan
pipeline cache, pipeline keys and the boot prewarm, graphics pipeline libraries, which draws are skipped or wait while
their shaders or pipelines build, shader preparation (`tools/prepare_shaders.py`, `--prepare-shaders`,
`--warm-shaders`), the shader census and the SPIR-V rewrites applied to translated shaders. Building the translator
exe is `native-build`'s, the settings file and its defaults table are `settings`'s, the installer's prepare and pack
steps are `installer`'s, the `--probe-*` and `--selftest` modes are `diagnostics`'s, and device choice, descriptor
layouts and dynamic state are `vulkan-renderer`'s.

## Requirements

### Requirement: Translator processes on demand
The runtime MUST translate shaders through `totk_xlate --serve` child processes that start at the first request and
are kept for later ones, with at most `TOTK_XLATE_PROCS` of them during play (default 2, clamped to 1..32); the boot
prewarm and preparation set their own limit (`TOTK_PREWARM_XLATE`) while they run.

#### Scenario: Default process count
- **GIVEN** `TOTK_XLATE_PROCS` is unset
- **WHEN** the game meets many new shaders during play
- **THEN** no more than 2 translator processes run at once

#### Scenario: Out-of-range value
- **WHEN** `TOTK_XLATE_PROCS` is `0`
- **THEN** one translator process is allowed

### Requirement: Translator location
The runtime MUST use the translator named by `TOTK_XLATE`, else `totk_xlate` next to `totk.exe`, else
`build/xlate/totk_xlate` under the nearest parent folder of `totk.exe` that holds it, and log "translator not found"
and fail the translation when none exists.

#### Scenario: Packaged folder
- **GIVEN** `TOTK_XLATE` is unset and `totk_xlate.exe` sits next to `totk.exe`
- **WHEN** a shader is translated
- **THEN** that translator runs

#### Scenario: No translator
- **GIVEN** no translator exists at any of the three places
- **WHEN** a shader that is not cached is needed
- **THEN** the log has "translator not found" and the translation fails

### Requirement: Translator service protocol
`totk_xlate --serve` MUST answer each non-empty stdin line with one stdout line, `ok <key>` after writing
`<out>/<key>.spv` and `<out>/<key>.res.json`, or `fail <key> <message>`, and keep reading after a failed or malformed line.

#### Scenario: Malformed line between two jobs
- **WHEN** the service receives a valid job, then the line `this is not json`, then another valid job
- **THEN** it replies `ok <key>`, then a line starting with `fail ?`, then `ok <key>` for the second job

### Requirement: Shader cache location
The runtime MUST keep translated shaders in the folder `TOTK_SHADER_CACHE` names, else in `shader-cache` next to
`totk.exe`, so every build folder has a cache of its own.

#### Scenario: Default folder
- **GIVEN** `TOTK_SHADER_CACHE` is unset
- **WHEN** a shader is translated
- **THEN** its `.spv` and `.res.json` are written under `shader-cache` next to `totk.exe`

### Requirement: Translator identity in cache keys
Every shader cache key MUST include the translator identity, taken from `TOTK_XLATE_ID` (64 hex digits, any other text
hashed), else from the `.id` file next to the translator, else from the sha256 of the translator exe.

#### Scenario: Rebuilt translator
- **GIVEN** a shader cache filled by one translator build
- **WHEN** the translator is rebuilt from changed sources, so its `totk_xlate.id` changes
- **THEN** the old entries no longer match and shaders are translated again
- **AND** the log has "translator identity" with `(totk_xlate.id)`

#### Scenario: No id file
- **GIVEN** no `totk_xlate.id` next to the translator and `TOTK_XLATE_ID` unset
- **WHEN** the paths are set up
- **THEN** the identity is the sha256 of the translator exe

### Requirement: Host answers get their own cache keys
When the device's answers to the translator differ from the defaults (Float64 available, exact storage buffer offsets,
32 lanes on every stage, no gather bias, undefined locals), the runtime MUST mix them into the translator identity.

#### Scenario: Gather bias on a non-NVIDIA GPU
- **GIVEN** a GPU whose vendor is not NVIDIA, with a non-zero `subTexelPrecisionBits`, and `TOTK_GATHER_BIAS` unset
- **WHEN** the device is created
- **THEN** the log has "own shader cache keys" and the gather bias line
- **AND** translations are cached under keys different from those of a GPU with default answers

#### Scenario: Mesa driver
- **GIVEN** a RADV, ANV or NVK driver and `TOTK_ZERO_LOCALS` unset
- **WHEN** the device is created
- **THEN** jobs carry `zero_locals` and the cache keys differ from the defaults

### Requirement: Damaged cache entries are translated again
A cached translation whose `.res.json` is not one JSON object naming stage `vs`, `ps` or `cs`, or whose SPIR-V is
missing, not word-aligned, without the SPIR-V magic or not complete, MUST be ignored and the shader translated again.

#### Scenario: Zero-filled reflection file
- **GIVEN** a `.res.json` in the cache that an interrupted write left zero-filled
- **WHEN** a draw needs that shader
- **THEN** the log has "is malformed, translating again" and new loose files are written

### Requirement: Failed translations skip their draws
A shader whose translation fails MUST be logged with "translation failed" and the draws that use it skipped, and a
graphics shader that failed on a background worker is not sent to the translator again in that run.

#### Scenario: Translator error
- **WHEN** the translator replies `fail` for a fragment shader
- **THEN** the log has `gfx_shader: translation failed (` with the key and the message
- **AND** the log has "failed to translate: draws with it are skipped"

### Requirement: Stored inputs
Every successful translation MUST also store its inputs (stage, answers, control section, code, c1) as `in/<input id>.in` in the
shader cache unless the pack or a loose file already holds them, so the shader can be translated again by another
translator without guest memory.

#### Scenario: New translator at boot
- **GIVEN** a `pipeline-keys.bin` with records and stored inputs written under an older translator
- **WHEN** the game boots with background pipeline builds on and a new translator
- **THEN** the boot prewarm translates the shaders the records name, and every other stored input not cached under the
  new translator, from their `.in` files

### Requirement: Cache pack read first
The runtime MUST look up cached files in `<cache>/shader-cache.pack` before the loose files and ignore the whole pack
when its header, index size, entry bounds or index order fail a check, while new translations are always written as
loose files.

#### Scenario: Broken pack
- **GIVEN** a `shader-cache.pack` whose index is out of order
- **WHEN** the paths are set up
- **THEN** the log has "is not a usable cache pack" and only the loose files are read

#### Scenario: Pack plus newer loose files
- **GIVEN** a valid pack and loose files translated since it was written
- **WHEN** a shader is looked up
- **THEN** a valid packed copy is used first, and a key the pack lacks or holds damaged is read from its loose files

### Requirement: Packing the shader cache
`tools/pack_shader_cache.py <cache>` MUST merge the existing pack and the loose `.spv`, `.res.json`, `.use` and
`in/*.in` files into a new `shader-cache.pack`, a valid loose file winning over its packed copy, and delete the folded
loose files unless `--keep` is given.

#### Scenario: Second run
- **GIVEN** a pack and new loose files, one of them with the name of a packed entry
- **WHEN** the tool runs
- **THEN** the new pack holds every entry, with the loose file's bytes for that name, and the loose files are gone

#### Scenario: Nothing loose
- **WHEN** the tool runs on a cache with no loose files
- **THEN** the existing pack is not rewritten

#### Scenario: Unit test
- **WHEN** `python tests/pack_shader_cache_test.py` runs (stdlib only, no game files; `.venv` in `tests/run_all.py`)
- **THEN** it checks the layout the runtime reads, merging, `--keep`, malformed files and the parallel reads

### Requirement: Background translation of graphics shaders
With background pipeline builds on, a graphics shader in neither cache MUST be queued to background translation workers,
one per allowed translator process, and the draw that asked for it treated as one whose shader is pending.

#### Scenario: New fragment shader in a per-frame pass
- **GIVEN** background pipeline builds are on
- **WHEN** a draw into a pass whose targets the previous frame rendered needs a fragment shader not yet translated
- **THEN** the draw is skipped while a worker translates the shader
- **AND** the log has "graphics shaders are translated by" when the workers start

### Requirement: Compute work never skipped for building
A dispatch MUST NOT be skipped because its compute shader or compute pipeline is not ready: both are translated and
built on the thread that records the dispatch before it is recorded.

#### Scenario: New compute shader
- **WHEN** a dispatch uses a compute shader that is not cached
- **THEN** the recording thread waits for its translation and its pipeline build, and the dispatch runs in the same frame

### Requirement: Draws skipped or waited for while building
While a draw's shaders or graphics pipeline are being built, the replay MUST skip it when its pass targets count as
recently rendered under `TOTK_PIPE_SKIP` (`strict`: all targets rendered in the previous frame; `any` and `fullscreen`,
the default: a colour target, or the depth target while no colour target is drawn for the first time) and otherwise
wait for it as a one-shot draw (for a pipeline, at most 30 s).

#### Scenario: Per-frame pass
- **GIVEN** `TOTK_PIPE_SKIP` unset
- **WHEN** a draw into a pass whose targets were all rendered in the previous frame has a pipeline still building
- **THEN** the draw is skipped and comes back once the pipeline is ready

#### Scenario: One-shot pass
- **WHEN** a draw into a pass whose targets the previous frame did not render has a pipeline still building
- **THEN** the draw waits for the pipeline and is skipped only if it is still building after 30 s

### Requirement: Full-screen draw budget
With `TOTK_PIPE_SKIP` set to `strict` or `any`, a draw of at most 6 vertices whose scissor covers at least half the pass
MUST wait for its building pipeline from a budget of 50 ms shared per presented frame, while with `fullscreen` such a
draw gets no budget.

#### Scenario: Strict mode
- **GIVEN** `TOTK_PIPE_SKIP=strict`
- **WHEN** a full-screen triangle's pipeline is building
- **THEN** the draw waits until the pipeline is ready or the frame's 50 ms are spent

#### Scenario: Default
- **GIVEN** `TOTK_PIPE_SKIP` unset
- **WHEN** a full-screen draw into a per-frame pass has a pipeline still building
- **THEN** the draw is skipped without waiting

### Requirement: Background pipeline builds
Graphics pipelines a draw needs MUST be built on 2 to 4 background workers (a quarter of the usable logical processors)
unless `TOTK_PIPE_SYNC` holds a value other than `0` or the run takes a `--shot` image, which build them on the drawing
thread.

#### Scenario: Default
- **WHEN** the game draws with a pipeline not yet built
- **THEN** a worker builds it and the log has "background graphics pipeline workers"

#### Scenario: Synchronous builds
- **GIVEN** `TOTK_PIPE_SYNC=1`
- **WHEN** a draw needs a new pipeline
- **THEN** the drawing thread builds it before the draw is recorded

### Requirement: Fast-linked pipelines with pipeline libraries
Where the driver has `graphicsPipelineLibrary` with fast linking, `TOTK_GPL` is not `0` and background builds are on, a
new graphics pipeline MUST first be fast-linked from per-stage libraries and later replaced by its optimised build,
keeping the fast-linked one if that build fails; feedback-loop pipelines get no fast link.

#### Scenario: Library available
- **GIVEN** the log has "graphics pipeline library on"
- **WHEN** a draw meets new state for shaders whose stage libraries exist
- **THEN** it draws with a fast-linked pipeline until a worker finishes the optimised one

#### Scenario: Libraries off
- **GIVEN** `TOTK_GPL=0`
- **WHEN** a draw needs a new pipeline
- **THEN** the pipeline is built whole and the draw waits or is skipped by the skip rule

### Requirement: Persistent Vulkan pipeline cache
The runtime MUST load the Vulkan pipeline cache from `TOTK_PIPELINE_CACHE`, else `pipeline-cache.bin` next to
`totk.exe`, and start empty when the file's header has another header version, vendor, device or pipeline cache UUID.

#### Scenario: Other GPU
- **GIVEN** a `pipeline-cache.bin` written on another GPU or driver
- **WHEN** the device is set up
- **THEN** the log has "was written by another device or driver; starting empty"

### Requirement: Pipeline cache saving
The runtime MUST write the pipeline cache when the window closes or the game calls ExitProcess, and during play from an
autosave thread at most every 20 s and only after new pipelines were built.

#### Scenario: Play session
- **WHEN** new pipelines are built during play
- **THEN** the autosave thread replaces `pipeline-cache.bin`, at most once per 20 s

#### Scenario: Window closed
- **WHEN** the player closes the window
- **THEN** the pipeline cache, the pending pipeline keys and the shader answer records are written before the exit

### Requirement: Pipeline key file
With background pipeline builds on, every graphics pipeline built for a draw MUST be appended once to
`pipeline-keys.bin` next to the pipeline cache, naming its shaders by input id (not one with a fragment shader of the
runtime's own), and a key file with another magic, version or record size is rewritten.

#### Scenario: Older key file
- **GIVEN** a `pipeline-keys.bin` with another version
- **WHEN** the device is set up
- **THEN** the log has "has another format or version; it is rewritten"

### Requirement: Boot pipeline prewarm
With background builds on and `TOTK_PIPE_PREBUILD` not `0`, the boot MUST load or translate the shaders that
`pipeline-keys.bin` names and build its pipelines on every usable processor before the guest starts, with up to
`TOTK_PREWARM_XLATE` translators (default half the processors, at most 16).

#### Scenario: Second launch
- **GIVEN** a previous run recorded pipeline keys
- **WHEN** the game starts
- **THEN** the log has a `vk_pipeline: prewarm:` summary of pipelines built, failed and dropped before the guest starts
- **AND** a record whose shader is neither cached nor stored is dropped

#### Scenario: Prebuild off
- **GIVEN** `TOTK_PIPE_PREBUILD=0`
- **WHEN** the game starts with a key file
- **THEN** the log has "prebuild off" and the records are not built

### Requirement: Boot stage library prebuild
With background builds on and `TOTK_LIB_PREBUILD` not `0`, the boot MUST build, on idle-priority threads
(`TOTK_LIB_PREBUILD_THREADS`, default a quarter of the processors, 1..16), the compute pipelines of every recorded and
prepared compute shader and, with pipeline libraries on, the stage libraries of the first `TOTK_LIB_PREBUILD_KEEP`
(default 0) graphics variants met in play.

#### Scenario: Defaults
- **WHEN** the game boots with a shader cache and recorded or prepared compute shaders
- **THEN** the log has a `stage library prebuild:` line counting compute pipelines and 0 recorded variants' libraries

#### Scenario: Cap
- **GIVEN** `TOTK_LIB_PREBUILD=50`
- **WHEN** the boot prebuild starts with more than 50 entries
- **THEN** it builds the first 50 entries only

### Requirement: Seed files for preparation
`tools/prepare_shaders.py <build>` MUST write `seed-programs.bin` and `seed-answers.bin` next to the build's `totk.exe`
from the shader list's variants found in the game's extracted RomFS and ExeFS plus each shader's default variant,
ordered by priority (title, warm-up, rest), and then run `totk.exe --prepare-shaders` there unless `--no-run` is given.

#### Scenario: Normal run
- **GIVEN** `build/extracted/<version>` with a verified RomFS and `.venv-py314`
- **WHEN** `tools/prepare_shaders.py build/<dir> --version <version>` runs
- **THEN** the seed files are written and `totk.exe --prepare-shaders` runs in `build/<dir>`
- **AND** the script exits with the return code of its last `totk.exe` run

#### Scenario: Seed only
- **WHEN** it runs with `--no-run`
- **THEN** it writes the seed files and does not start `totk.exe`

### Requirement: Shader list source
`tools/prepare_shaders.py` MUST read the shader list from `--list` when given, else from `tools/data/shader_list.tsv` (or
`data/shader_list.tsv` in a release folder) when it exists, else from `refs/MacNativeGames` through git with the variant
rows its history dropped.

#### Scenario: Installer archive
- **GIVEN** the bundled `tools/data/shader_list.tsv` exists and no `--list`
- **WHEN** the script runs
- **THEN** it reads that file and needs neither git nor `refs/`

#### Scenario: Shallow reference clone
- **GIVEN** no bundled list and a shallow `refs/MacNativeGames` clone
- **WHEN** the script runs
- **THEN** it exits with a message telling to run `tools/fetch_refs.sh`

### Requirement: Prepare-shaders mode
`totk.exe --prepare-shaders` MUST translate every seed record on every usable processor, write `shader-prepared.bin`
with one record per input id in priority order, and build each prepared variant's stage library (pipeline libraries
on) or compute pipeline once into the driver's own cache without keeping it.

#### Scenario: Preparation
- **GIVEN** the seed files next to `totk.exe` and a Vulkan device with pipeline libraries with fast linking
- **WHEN** `totk.exe --prepare-shaders` runs
- **THEN** stdout has a `gfx_shader: prepared` line and "variants built into the driver cache"

#### Scenario: Pipeline libraries off
- **GIVEN** a device without pipeline libraries with fast linking
- **WHEN** preparation runs
- **THEN** only compute variants are built and stdout says the vertex/fragment variants were skipped

#### Scenario: No seed
- **WHEN** it runs without `seed-answers.bin` or `seed-programs.bin`
- **THEN** the process exits with status 1

### Requirement: Warm-shaders mode
`totk.exe --warm-shaders` MUST build every variant of `shader-prepared.bin` into the driver's cache again from the
shader cache without translating the seed, and stop with status 1 when that file is missing.

#### Scenario: Missing prepared list
- **WHEN** `totk.exe --warm-shaders` runs in a folder without `shader-prepared.bin`
- **THEN** stderr has `warm-shaders: no` with the path and the process exits with status 1

### Requirement: Driver crash skip list
While `--prepare-shaders` or `--warm-shaders` builds variants, the runtime MUST keep the variant each worker hands to
the driver in `shader-prepare-journal.bin`, which the next preparation or boot prebuild moves into
`shader-prepare-skip.txt` with the GPU vendor, device and driver version; listed variants are skipped ahead of play.

#### Scenario: Driver crash during preparation
- **GIVEN** the driver crashed while building a vertex library during `--prepare-shaders`
- **WHEN** `tools/prepare_shaders.py` sees the non-zero return code and a journal naming a variant
- **THEN** it runs `totk.exe --warm-shaders`, up to 3 times, which moves the journal's variants into
  `shader-prepare-skip.txt` and skips them
- **AND** stdout has "the graphics driver crashed while building them in an earlier run"

#### Scenario: New driver version
- **GIVEN** a skip list written for one driver version
- **WHEN** preparation runs under another driver version
- **THEN** those variants are built again

### Requirement: Shader census
`tools/shader_census.py --version <ver>` MUST write every startup shader (every shader with `--all`) of
`build/extracted/<ver>` as translator input under `build/<ver>/shaders/` (`code/<key>.code`, `jobs.json`), and with `--translate` run each through the
translator and `spirv-val`, grouping failures in `failures.txt`.

#### Scenario: Translate pass
- **GIVEN** `.venv-py314` (with `lz4`), a verified extracted RomFS and ExeFS, the built translator and `spirv-val`
- **WHEN** `tools/shader_census.py --version <ver> --translate` runs
- **THEN** `build/<ver>/shaders/spv/` holds the SPIR-V and the summary counts translated, failed and spirv-val errors
- **AND** `failures.txt` exists only when a translation or a `spirv-val` check failed

#### Scenario: Unverified RomFS
- **WHEN** the RomFS `index.json` status is not `pass`
- **THEN** the census stops with an error before writing jobs

### Requirement: Translator smoke test
`tools/xlate_smoke.py` MUST check the built translator without game files: one hand-made fragment shader and a
malformed line through `--serve`, then `spirv-val` on the result, exiting 2 when `build/xlate/totk_xlate` is missing.

#### Scenario: Translator built
- **GIVEN** `build/xlate/totk_xlate.exe` and `spirv-val`
- **WHEN** `python tools/xlate_smoke.py` runs
- **THEN** the replies are `ok const_ps`, a `fail` line and `ok again`, and the exit code is spirv-val's

### Requirement: Discard as demote
Where the device enables `shaderDemoteToHelperInvocation` and `TOTK_DEMOTE` is on (unset: on for an AMD GPU with a
non-Mesa driver, off elsewhere), each `OpKill` that a selection branches to and that a derivative, `OpImageQueryLod` or call follows in its
function MUST become a demote plus a branch to the selection's merge block when the module is created.

#### Scenario: Cloud shader on AMD's driver
- **GIVEN** an AMD GPU on AMD's own driver and `TOTK_DEMOTE` unset
- **WHEN** a fragment shader discards and then takes `OpImageQueryLod`
- **THEN** that discard is demoted and the log has "discard as demote"

#### Scenario: Other drivers
- **GIVEN** an NVIDIA GPU and `TOTK_DEMOTE` unset
- **WHEN** such a shader is built into a pipeline
- **THEN** its `OpKill` stays

### Requirement: Gradient component transpose
Unless `TOTK_TXD_TRANSPOSE` starts with `0`, every loaded shader's gradient samples whose two gradients are two-component
constructs of one type MUST read them transposed (dx from the first components, dy from the second), in memory only,
leaving the shader cache files unchanged.

#### Scenario: Terrain shader
- **WHEN** a shader with such a gradient sample is loaded from the cache
- **THEN** the in-memory SPIR-V carries the transposed gradients and the log has "gradient samples now read their
  derivatives per coordinate" for the first such shaders

#### Scenario: Off
- **GIVEN** `TOTK_TXD_TRANSPOSE=0`
- **WHEN** the same shader is loaded
- **THEN** its SPIR-V is used as translated

## Open Questions
- `totk.ini.example` describes `lib_prebuild` as building shader stage libraries ahead of time, but with
  `lib_prebuild_keep` at its default 0 the boot prebuild (`runtime/vk_pipeline.c` `lb_start`) builds compute pipelines
  only; is the example's wording meant for the preparation step (`lb_warm_prepared`)?
- `totk.ini.example` says `pipe_wait = default` waits "on a reserved worker", but `runtime/vk_pipeline.c` `pipe_worker`
  keeps a worker off the prebuild queue only with 3 or more workers (12 or more usable processors); is the 2-worker case
  intended to have no reserved worker?
- `runtime/host.h` says `--warm-shaders` is run by `tools/build_game.py`, but `tools/build_game.py` never runs it; only
  `tools/prepare_shaders.py` does. Is the header comment stale?
- `tools/xlate/Program.cs` `Translate` mentions a `--service` mode in `Service.cs`, which is not in `tools/xlate/`; only
  `--serve` and the batch mode exist.
- `docs/building.md` (step 6 and the Linux section) says preparation needs `refs/MacNativeGames`, while
  `tools/prepare_shaders.py` `read_list` reads `tools/data/shader_list.tsv` first when that file exists.
- The demote default in `runtime/vk_pipeline.c` `spirv_demote` is `vk_caps.amd && !vk_caps.mesa`, which also covers
  non-Mesa AMD drivers outside Windows, while `totk.ini.example` and `docs/maxwell.md` 3.5 speak of AMD's own Windows
  driver; is the wider condition intended?
- `runtime/vk_exec_draw.c` `pipe_skip_mode` maps any `TOTK_PIPE_SKIP` value other than `strict`, `0`, `fullscreen` and
  `2` to `any`, and `runtime/cfg.c` `cfg_value` passes a set value through without checking it against the row's
  `strict|any|fullscreen`, so a misspelt value gives `any` rather than the table default `fullscreen`. Is that intended?
- `runtime/gfx_shader.c` `gfx_shader_prewarm` translates every stored input in `in/` that is not cached under the
  current translator, not only the shaders the pipeline keys name; after a translator change this re-translates the
  whole stored set at boot. Is that cost intended?
