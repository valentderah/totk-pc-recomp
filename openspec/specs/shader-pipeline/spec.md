# shader-pipeline Specification

## Purpose
Turning the game's Maxwell shaders into Vulkan pipelines: the `totk_xlate` translator service and its protocol, the
shader cache (keys, translator identity, stored inputs, `shader-cache.pack`), background translation, the Vulkan
pipeline cache, pipeline keys and the boot prewarm, graphics pipeline libraries, which draws are skipped or wait while
their shaders or pipelines build, shader preparation (`tools/prepare_shaders.py`, `--prepare-shaders`,
`--warm-shaders`), the shader census and the SPIR-V rewrites applied to translated shaders. Building the translator
exe is `native-build`'s, the settings file and its defaults table are `settings`'s, the installer's prepare and pack
steps are `installer`'s, the `--probe-*` and `--selftest` modes, the `[host] ` log prefix and the fatal path are
`diagnostics`'s, and device choice, descriptor layouts and dynamic state are `vulkan-renderer`'s. Quoted log lines are
the text after `[host] `.

## Requirements

### Requirement: Translator processes on demand
During play the runtime MUST translate shaders through `totk_xlate --serve` child processes that start at the first
request and are kept for later ones, with at most `TOTK_XLATE_PROCS` of them (default 2, clamped to 1..32).

#### Scenario: Default process count
- **GIVEN** `TOTK_XLATE_PROCS` is unset and the boot prewarm has ended
- **WHEN** the game meets many new shaders during play
- **THEN** no more than 2 translator processes run at once

#### Scenario: Out-of-range value
- **WHEN** `TOTK_XLATE_PROCS` is `0`
- **THEN** one translator process is allowed

### Requirement: Translator location
The runtime MUST use the translator named by `TOTK_XLATE`, else `totk_xlate` (`totk_xlate.exe` on Windows) next to
`totk.exe`, else `build/xlate/totk_xlate` under the nearest parent folder of `totk.exe` that holds it.

#### Scenario: Packaged folder
- **GIVEN** `TOTK_XLATE` is unset and `totk_xlate.exe` sits next to `totk.exe` on Windows
- **WHEN** a shader is translated
- **THEN** that translator runs

### Requirement: Missing translator fails the translation
When the chosen translator file does not exist, the runtime MUST log that it is not found and fail the translation
instead of starting a process.

#### Scenario: No translator
- **GIVEN** `TOTK_XLATE` is unset and no translator exists at the other two places
- **WHEN** a shader that is not cached is needed
- **THEN** the log has a line `gfx_shader: translator not found (<none>); set TOTK_XLATE`
- **AND** the log has a line `gfx_shader: translation failed (<key>): translator unavailable`

### Requirement: Translator service protocol
`totk_xlate --serve` MUST answer each non-empty stdin line with one stdout line, `ok <key>` after writing
`<out>/<key>.spv` and `<out>/<key>.res.json`, or `fail <key> <message>`, and keep reading after a failed or malformed
line.

#### Scenario: Malformed line between two jobs
- **WHEN** the service receives a valid job, then the line `this is not json`, then another valid job
- **THEN** it replies `ok <key>`, then a line `fail ? ...`, then `ok <key>` for the second job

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
- **AND** the log has a line `gfx_shader: translator identity <16 hex digits> (totk_xlate.id)`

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
- **THEN** the log has a line `gfx_shader: host options <answers>: own shader cache keys` whose answers hold
  `gather=<bits>`
- **AND** the log has a line `vk caps: gather coordinates biased for <bits> sub-texel bits (TOTK_GATHER_BIAS)`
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
- **WHEN** a draw needs that shader, the first such file of the run
- **THEN** the log has a line `gfx_shader: <key>.res.json is malformed, translating again (1 so far)`
- **AND** new loose files are written for that key

### Requirement: Failed translations skip their draws
When a shader's translation fails, the runtime MUST log the failure and skip the draws that use that shader.

#### Scenario: Translator error
- **WHEN** the translator replies `fail` for a fragment shader
- **THEN** the log has a line `gfx_shader: translation failed (<key>): fail <key> <message>`
- **AND** the draws with that shader are not recorded
- **AND** for the first such shader of the run the log has a line
  `vk: a stage <n> shader of program <serial> failed to translate: draws with it are skipped (logged once)`

### Requirement: Failed background translations not retried
A graphics shader whose translation failed on a background worker MUST NOT be sent to the translator again in the same
run.

#### Scenario: Same shader drawn again
- **GIVEN** a background worker's translation of a fragment shader failed
- **WHEN** later draws use the same shader with the same answers
- **THEN** no new request for its key reaches the translator, and the draws are skipped

### Requirement: Stored inputs
Every successful translation MUST also store its inputs (stage, answers, control section, code, c1) as
`in/<input id>.in` in the shader cache unless the pack or a loose file already holds them.

#### Scenario: New translator at boot
- **GIVEN** a `pipeline-keys.bin` with records and stored inputs written under an older translator
- **WHEN** the game boots with background pipeline builds on, `TOTK_PIPE_PREBUILD` not `0` and a new translator
- **THEN** the boot prewarm translates the shaders the records name, and every other stored input not cached under the
  new translator, from their `.in` files

### Requirement: Cache pack read first
The runtime MUST look up a cached file in `<cache>/shader-cache.pack` first and read the loose file when the pack lacks
the key or holds a damaged copy.

#### Scenario: Pack plus newer loose files
- **GIVEN** a valid pack and loose files translated since it was written
- **WHEN** a shader is looked up
- **THEN** a valid packed copy is used first, and a key the pack lacks or holds damaged is read from its loose files

### Requirement: Unusable cache pack ignored
The runtime MUST ignore the whole pack when its header, index size, index read, an entry's bounds or the index order
fails a check.

#### Scenario: Broken pack
- **GIVEN** a `shader-cache.pack` whose index is out of order
- **WHEN** the paths are set up
- **THEN** the log has a line `gfx_shader: <path> is not a usable cache pack (index order); reading the loose files`
- **AND** only the loose files are read

### Requirement: New translations written as loose files
The runtime MUST write each new translation as loose files in the shader cache and never write to `shader-cache.pack`.

#### Scenario: Translation with a pack present
- **GIVEN** a valid `shader-cache.pack`
- **WHEN** a shader the pack lacks is translated
- **THEN** its `.spv`, `.res.json` and `in/<input id>.in` appear as loose files and the pack file is unchanged

### Requirement: Packing the shader cache
`tools/pack_shader_cache.py <cache>` MUST merge the existing pack and the valid loose `.spv`, `.res.json`, `.use` and
`in/*.in` files into a new `shader-cache.pack`, a valid loose file winning over its packed copy, and delete the folded
loose files unless `--keep` is given.

#### Scenario: Second run
- **GIVEN** a pack and new loose files, one of them with the name of a packed entry
- **WHEN** the tool runs
- **THEN** the new pack holds every entry, with the loose file's bytes for that name, and the loose files are gone

#### Scenario: Damaged loose file
- **GIVEN** a packed `.spv` entry and an empty loose `.spv` file of the same name
- **WHEN** the tool runs
- **THEN** the new pack keeps the packed bytes for that name and the empty loose file stays on disk

#### Scenario: Keep
- **WHEN** the tool runs with `--keep`
- **THEN** the new pack is written and every loose file stays

#### Scenario: Nothing loose
- **WHEN** the tool runs on a cache with no loose files
- **THEN** the existing pack is not rewritten

### Requirement: Background translation of graphics shaders
With background pipeline builds on, a graphics shader in neither cache MUST be queued to background translation workers,
one per allowed translator process, and the draw that asked for it treated as one whose shader is pending.

#### Scenario: New fragment shader in a per-frame pass
- **GIVEN** background pipeline builds are on
- **WHEN** a draw into a pass whose targets the previous frame rendered needs a fragment shader not yet translated
- **THEN** the draw is skipped while a worker translates the shader
- **AND** the log has a line `gfx_shader: graphics shaders are translated by 2 background workers (TOTK_XLATE_PROCS)`
  when the workers start with `TOTK_XLATE_PROCS` unset

### Requirement: Compute work never skipped for building
A dispatch MUST NOT be skipped because its compute shader or compute pipeline is not ready: both are translated and
built on the thread that records the dispatch before it is recorded.

#### Scenario: New compute shader
- **WHEN** a dispatch uses a compute shader that is not cached and translates and builds without error
- **THEN** the recording thread waits for its translation and its pipeline build, and the dispatch is recorded in the
  same frame

### Requirement: Pending draws in recent passes are skipped
While a draw's shader or graphics pipeline is being built, the replay MUST skip the draw when its pass counts as
recently rendered under `TOTK_PIPE_SKIP`, and draw it once the build is ready.

#### Scenario: Per-frame pass
- **GIVEN** `TOTK_PIPE_SKIP` unset
- **WHEN** a draw into a pass whose targets were all rendered in the previous frame has a pipeline still building and
  no fast-linked one
- **THEN** the draw is skipped and comes back once the pipeline is ready

### Requirement: Recent passes under strict
With `TOTK_PIPE_SKIP=strict` (or `0`), a pass MUST count as recently rendered only when it has a target and every
colour and depth target it has was rendered in the previous presented frame.

#### Scenario: One new target
- **GIVEN** `TOTK_PIPE_SKIP=strict`
- **WHEN** a draw with a pipeline still building goes into a pass with one target from the previous frame and one
  target not rendered then
- **THEN** the draw is treated as one-shot and waits

### Requirement: Recent passes under any and fullscreen
With `TOTK_PIPE_SKIP` at `any`, `fullscreen` (the default) or another value than `strict` and `0`, a pass MUST count
as recently rendered when a colour target was rendered in the previous frame, or the depth target was while no colour
target is rendered for the first time.

#### Scenario: Recent depth and a first-time colour target
- **GIVEN** `TOTK_PIPE_SKIP` unset
- **WHEN** a draw with a pipeline still building goes into a pass whose depth target the previous frame rendered and
  whose colour target no earlier frame rendered
- **THEN** the draw is treated as one-shot and waits

### Requirement: One-shot draws wait
A draw whose pass does not count as recently rendered MUST wait for its pending shader until the translation ends, and
for its building pipeline for up to 30 s (`ONESHOT_WAIT_MS`), and is skipped only when it is still pending then.

#### Scenario: One-shot pass
- **WHEN** a draw into a pass whose targets the previous frame did not render has a pipeline still building
- **THEN** the draw waits for the pipeline and is recorded with it once it is built within the 30 s

### Requirement: Full-screen draw budget
With `TOTK_PIPE_SKIP` set to `strict` or `any`, a draw in a recent pass with at most 6 vertices and a scissor covering
at least half the pass MUST wait for its building pipeline from a 50 ms budget shared per presented frame.

#### Scenario: Strict mode
- **GIVEN** `TOTK_PIPE_SKIP=strict`
- **WHEN** a full-screen triangle's pipeline is building
- **THEN** the draw waits until the pipeline is ready or the frame's 50 ms are spent, and is skipped in the second case

### Requirement: No full-screen budget under fullscreen
With `TOTK_PIPE_SKIP=fullscreen`, the default, a full-screen draw in a recent pass MUST get no wait budget and follow
the skip rule of other draws.

#### Scenario: Default
- **GIVEN** `TOTK_PIPE_SKIP` unset
- **WHEN** a full-screen draw into a per-frame pass has a pipeline still building and no fast-linked one
- **THEN** the draw is skipped without waiting

### Requirement: Background pipeline builds
Graphics pipelines a draw needs MUST be built on 2 to 4 background workers (a quarter of the usable logical processors)
unless `TOTK_PIPE_SYNC` holds a value other than `0` or the run takes a `--shot` image.

#### Scenario: Default
- **WHEN** the game draws with a pipeline not yet built
- **THEN** a worker builds it and the log has a line `vk_pipeline: <n> background graphics pipeline workers` with n
  from 2 to 4

#### Scenario: Synchronous builds
- **GIVEN** `TOTK_PIPE_SYNC=1`
- **WHEN** a draw needs a new pipeline
- **THEN** the drawing thread builds it before the draw is recorded

### Requirement: Fast-linked pipelines with pipeline libraries
Where the driver has `graphicsPipelineLibrary` with fast linking, `TOTK_GPL` is not `0` and background builds are on,
a new graphics pipeline without a feedback loop MUST first be fast-linked from per-stage libraries and drawn with that.

#### Scenario: Library available
- **GIVEN** the log has a line `vk_pipeline: graphics pipeline library on: ...`
- **WHEN** a draw meets new state for shaders whose stage libraries exist
- **THEN** it draws with a fast-linked pipeline until a worker finishes the optimised one

#### Scenario: Libraries off
- **GIVEN** `TOTK_GPL=0`
- **WHEN** a draw needs a new pipeline
- **THEN** the pipeline is built whole and the draw waits or is skipped by the skip rule

### Requirement: Optimised build replaces the fast link
After a fast link, a worker MUST build the optimised pipeline, use it in place of the fast-linked one when it is
built, and keep the fast-linked one when that build fails.

#### Scenario: Optimised build fails
- **GIVEN** a pipeline drawn with its fast-linked version
- **WHEN** the optimised build fails
- **THEN** the log has a line `vk_pipeline: graphics pipeline not built: pipeline creation failed`
- **AND** later draws keep using the fast-linked pipeline

### Requirement: Persistent Vulkan pipeline cache
The runtime MUST load the Vulkan pipeline cache from `TOTK_PIPELINE_CACHE`, else `pipeline-cache.bin` next to
`totk.exe`, and start empty when the file's header has another header version, vendor, device or pipeline cache UUID.

#### Scenario: Other GPU
- **GIVEN** a `pipeline-cache.bin` written on another GPU or driver
- **WHEN** the device is set up
- **THEN** the log has a line `vk_pipeline: <path> was written by another device or driver; starting empty`

### Requirement: Pipeline cache autosave
During play an autosave thread MUST write the pipeline cache at most every 20 s, and only after new graphics or compute
pipelines were built since its last save.

#### Scenario: Play session
- **WHEN** new pipelines are built during play
- **THEN** the autosave thread replaces `pipeline-cache.bin`, at most once per 20 s
- **AND** the log has a line `vk_pipeline: cache autosave: ...` for each such save

### Requirement: Pipeline cache saved at exit
The runtime MUST write the pipeline cache, the pending pipeline keys and the shader answer records when the window
closes, when the game calls ExitProcess and when a `--seconds` run ends.

#### Scenario: Window closed
- **WHEN** the player closes the window
- **THEN** the pipeline cache, the pending pipeline keys and the shader answer records are written before the exit
- **AND** the log has a line `vk_pipeline: cache save: ...`

### Requirement: Pipeline key file
With background pipeline builds on, each distinct graphics pipeline built for a draw MUST be appended once to
`pipeline-keys.bin` next to the pipeline cache, naming its shaders by input id, except one with a fragment shader of
the runtime's own.

#### Scenario: Next boot
- **GIVEN** a run that built new pipelines for draws and ended normally
- **WHEN** the game starts again
- **THEN** `pipeline-keys.bin` holds one record per such pipeline and the boot prewarm reads them

### Requirement: Key file of another format rewritten
A `pipeline-keys.bin` with another magic, version or record size MUST be ignored and rewritten from the records of the
current run.

#### Scenario: Older key file
- **GIVEN** a `pipeline-keys.bin` with another version
- **WHEN** the device is set up
- **THEN** the log has a line `vk_pipeline: <path> has another format or version; it is rewritten`

### Requirement: Boot pipeline prewarm
With background builds on, `TOTK_PIPE_PREBUILD` not `0` and `TOTK_GPU` not `null`, the boot MUST load or translate the
shaders `pipeline-keys.bin` names and build its pipelines on one thread per usable processor (at most 64) before the
guest starts.

#### Scenario: Second launch
- **GIVEN** a previous run recorded pipeline keys
- **WHEN** the game starts
- **THEN** the log has a line `vk_pipeline: prewarm: <n> records in <path>: <b> pipelines built, <f> failed, ...`
  before the line `boot: guest starts ...`
- **AND** a record whose shader is neither cached nor stored is counted as dropped

#### Scenario: Prebuild off
- **GIVEN** `TOTK_PIPE_PREBUILD=0`
- **WHEN** the game starts with a key file holding records
- **THEN** the log has a line `vk_pipeline: prebuild off (TOTK_PIPE_PREBUILD=0); <n> records not built`

### Requirement: Prewarm translator count
The boot prewarm and `--prepare-shaders` MUST allow up to `TOTK_PREWARM_XLATE` translator processes while they
translate (default half the usable processors, at most 16, at least 1), and return to the play limit afterwards.

#### Scenario: Prewarm with the default
- **GIVEN** `TOTK_PREWARM_XLATE` unset on a machine with 16 usable processors
- **WHEN** the boot prewarm translates shaders
- **THEN** the log has a line `gfx_shader: prewarm: ... with up to 8 translators and ...`

### Requirement: Boot compute pipeline prebuild
With background builds on and `TOTK_LIB_PREBUILD` not `0`, the boot MUST build the compute pipelines of every recorded
and prepared compute shader on idle-priority threads (`TOTK_LIB_PREBUILD_THREADS`, default a quarter of the usable
processors, clamped to 1..16).

#### Scenario: Defaults
- **WHEN** the game boots with a shader cache and recorded or prepared compute shaders
- **THEN** the log has a line `vk_pipeline: stage library prebuild: <n> compute pipelines and 0 recorded variants'
  libraries ...`

### Requirement: Kept stage libraries at boot
With pipeline libraries on, the boot prebuild MUST also build and keep the stage libraries of the first
`TOTK_LIB_PREBUILD_KEEP` (default 0) graphics variants that play recorded.

#### Scenario: Keep set
- **GIVEN** `TOTK_LIB_PREBUILD_KEEP=100`, pipeline libraries on and more than 100 recorded graphics variants
- **WHEN** the game boots
- **THEN** the `stage library prebuild:` line counts 100 recorded variants' libraries

### Requirement: Boot prebuild cap
A `TOTK_LIB_PREBUILD` value above 1 MUST cap the boot prebuild list at that many entries.

#### Scenario: Cap
- **GIVEN** `TOTK_LIB_PREBUILD=50`
- **WHEN** the boot prebuild starts with more than 50 entries
- **THEN** it builds the first 50 entries only

### Requirement: Seed files for preparation
`tools/prepare_shaders.py <build>` MUST write `seed-programs.bin` and `seed-answers.bin` into the build folder from the
shader list's variants found in the game's RomFS and ExeFS plus each shader's default variant, ordered by priority
(title, warm-up, rest).

#### Scenario: Seed only
- **GIVEN** `build/extracted/<version>` with a verified RomFS and `.venv-py314`
- **WHEN** `tools/prepare_shaders.py build/<dir> --version <version> --no-run` runs
- **THEN** it writes the seed files into `build/<dir>`, does not start the game exe and exits with status 0

### Requirement: Preparation run after the seed
Unless `--no-run` is given, `tools/prepare_shaders.py` MUST run `totk.exe --prepare-shaders` (`totk` on Linux) in the
build folder after writing the seed, and exit with the return code of its last game-exe run.

#### Scenario: Normal run
- **GIVEN** `build/extracted/<version>` with a verified RomFS and `.venv-py314`
- **WHEN** `tools/prepare_shaders.py build/<dir> --version <version>` runs and the preparation succeeds
- **THEN** `totk.exe --prepare-shaders` runs in `build/<dir>` and the script exits with status 0

### Requirement: Driver crash retries
After a non-zero return code that leaves a journal naming a variant, `tools/prepare_shaders.py` MUST run
`totk.exe --warm-shaders` again, at most 3 times, while that condition holds.

#### Scenario: Driver crash during preparation
- **GIVEN** the driver crashed while building a vertex library during `--prepare-shaders`
- **WHEN** `tools/prepare_shaders.py` sees the non-zero return code and a journal naming a variant
- **THEN** it prints a line `prepare_shaders: the graphics driver crashed while building shaders (rc=<n>); ...` and
  runs `totk.exe --warm-shaders`
- **AND** that run prints a line `prepare-shaders: <n> variants skipped: the graphics driver crashed while building
  them in an earlier run ...`

### Requirement: Shader list source
`tools/prepare_shaders.py` MUST read the shader list from `--list` when given, else from `tools/data/shader_list.tsv`
(or `data/shader_list.tsv` in a release folder) when it exists, else from `refs/MacNativeGames` through git with the
variant rows its history dropped.

#### Scenario: Installer archive
- **GIVEN** the bundled `tools/data/shader_list.tsv` exists and no `--list`
- **WHEN** the script runs
- **THEN** it reads that file and needs neither git nor `refs/`

#### Scenario: Shallow reference clone
- **GIVEN** no bundled list and a shallow `refs/MacNativeGames` clone
- **WHEN** the script runs
- **THEN** it exits with status 1 and a message `<repo> is a shallow clone without the shader list's history; run
  tools/fetch_refs.sh`

### Requirement: Prepare-shaders translates the seed
`totk.exe --prepare-shaders` MUST translate every record of the seed files in its pipeline cache folder into the shader
cache and write `shader-prepared.bin` there with one record per input id, in priority order.

#### Scenario: Preparation
- **GIVEN** the seed files next to `totk.exe` and a Vulkan device
- **WHEN** `totk.exe --prepare-shaders` runs
- **THEN** `shader-prepared.bin` is written and stdout has a line `gfx_shader: prepared <n> shader variants ...`

#### Scenario: No seed
- **GIVEN** a Vulkan device and no `seed-answers.bin` or no `seed-programs.bin` next to `totk.exe`
- **WHEN** `totk.exe --prepare-shaders` runs
- **THEN** the process exits with status 1 and writes no `shader-prepared.bin`

#### Scenario: No device
- **GIVEN** no usable Vulkan device
- **WHEN** `totk.exe --prepare-shaders` runs
- **THEN** stderr has `prepare-shaders: no Vulkan device` and the process exits with status 1

### Requirement: Prepared variants built into the driver cache
After a successful translation pass, `--prepare-shaders` MUST build each prepared variant's stage library (pipeline
libraries on) or compute pipeline once on one thread per usable processor (at most 64), destroying it at once, so only
the driver's own cache keeps it.

#### Scenario: Pipeline libraries with fast linking
- **GIVEN** the seed files and a device with pipeline libraries with fast linking
- **WHEN** `totk.exe --prepare-shaders` runs
- **THEN** stdout has a line `prepare-shaders: <n> variants built into the driver cache on <t> threads in <ms> ms`

#### Scenario: Pipeline libraries off
- **GIVEN** a device without pipeline libraries with fast linking
- **WHEN** preparation runs
- **THEN** only compute variants are built and stdout has a line `prepare-shaders: <n> variants on <t> threads in <ms>
  ms, <k> vertex/fragment variants skipped (graphics pipeline library off, they build at their first draw)`

### Requirement: Warm-shaders mode
`totk.exe --warm-shaders` MUST build every variant of `shader-prepared.bin` into the driver's cache again from the
shader cache, without translating the seed.

#### Scenario: Warm after another build folder
- **GIVEN** a `shader-prepared.bin` and a shader cache that holds its variants
- **WHEN** `totk.exe --warm-shaders` runs
- **THEN** no translator process starts, stdout has a `prepare-shaders: ...` summary line and the process exits with
  status 0

### Requirement: Warm-shaders without a prepared list
`totk.exe --warm-shaders` MUST stop with status 1 when `shader-prepared.bin` is missing from its pipeline cache folder.

#### Scenario: Missing prepared list
- **GIVEN** a Vulkan device
- **WHEN** `totk.exe --warm-shaders` runs in a folder without `shader-prepared.bin`
- **THEN** stderr has `warm-shaders: no <path> (tools/prepare_shaders.py writes it)` and the process exits with status 1

### Requirement: Driver crash journal
While `--prepare-shaders` or `--warm-shaders` builds variants, the runtime MUST keep the variant each worker hands to
the driver in `shader-prepare-journal.bin` and delete that file once every build returned.

#### Scenario: Finished preparation
- **WHEN** `totk.exe --prepare-shaders` finishes without a crash
- **THEN** no `shader-prepare-journal.bin` is left in its folder

### Requirement: Journal moved into the skip list
The next preparation, warm run or boot stage library prebuild MUST move the variants a leftover journal names into
`shader-prepare-skip.txt`, one line each with the input id, the stage and the GPU's vendor, device and driver version.

#### Scenario: Leftover journal
- **GIVEN** a `shader-prepare-journal.bin` naming a vertex variant, left by a crashed preparation
- **WHEN** `totk.exe --warm-shaders` runs
- **THEN** `shader-prepare-skip.txt` has a line `<input id> vertex <vendor>:<device>:<driver version>`
- **AND** the journal of the crashed run is gone

### Requirement: Skip-listed variants skipped
Preparation, warm runs and the boot stage library prebuild MUST skip the variants `shader-prepare-skip.txt` lists for
the current GPU vendor, device and driver version.

#### Scenario: Same driver
- **GIVEN** a skip list naming one variant for this GPU and driver version
- **WHEN** `totk.exe --warm-shaders` runs
- **THEN** that variant is not built and stdout has a line `prepare-shaders: 1 variants skipped: ...`

#### Scenario: New driver version
- **GIVEN** a skip list written for one driver version
- **WHEN** preparation runs under another driver version
- **THEN** those variants are built again

### Requirement: Shader census jobs
`tools/shader_census.py --version <ver>` MUST write every startup shader (every shader with `--all`) of
`build/extracted/<ver>` as translator input under `build/<ver>/shaders/`, as `code/<key>.code` files and `jobs.json`.

#### Scenario: Jobs only
- **GIVEN** `.venv-py314` with `lz4` and a verified extracted RomFS and ExeFS
- **WHEN** `tools/shader_census.py --version <ver>` runs
- **THEN** `build/<ver>/shaders/jobs.json` and the `code/` files are written and no translator runs

#### Scenario: Unverified RomFS
- **WHEN** the RomFS `index.json` status is not `pass`
- **THEN** the census stops with a `ValueError` `RomFS has not passed integrity verification` before writing jobs

### Requirement: Census translate pass
With `--translate`, `tools/shader_census.py` MUST run each job through the translator and `spirv-val` and group the
failures in `failures.txt`, which it deletes when nothing failed.

#### Scenario: Translate pass
- **GIVEN** the census inputs, the built translator and `spirv-val` (on Windows at the MSYS2 UCRT64 path the script
  names)
- **WHEN** `tools/shader_census.py --version <ver> --translate` runs
- **THEN** `build/<ver>/shaders/spv/` holds the SPIR-V and the summary counts translated, failed and spirv-val errors
- **AND** `failures.txt` exists only when a translation or a `spirv-val` check failed

#### Scenario: No translator
- **WHEN** it runs with `--translate` and the translator or `spirv-val` is missing
- **THEN** it exits with status 1 and a message `missing <translator> or <spirv-val>`

### Requirement: Translator smoke test
`tools/xlate_smoke.py` MUST check the built translator without game files: one hand-made fragment shader and a
malformed line through `--serve`, then `spirv-val` on the result, exiting 2 when `build/xlate/totk_xlate` is missing.

#### Scenario: Translator built
- **GIVEN** `build/xlate/totk_xlate.exe` and `spirv-val`
- **WHEN** `python tools/xlate_smoke.py` runs
- **THEN** the replies are `ok const_ps`, a `fail` line and `ok again`, and the exit code is spirv-val's

#### Scenario: Translator missing
- **WHEN** `python tools/xlate_smoke.py` runs without a built translator
- **THEN** stderr has `missing <path>; run tools/build_xlate.py` and the exit code is 2

### Requirement: Demote switch
Discard as demote MUST be on only when the device enables `shaderDemoteToHelperInvocation` and `TOTK_DEMOTE` is set to
a value other than `0`, or is unset on an AMD GPU with a non-Mesa driver.

#### Scenario: AMD's own driver
- **GIVEN** an AMD GPU on AMD's own driver that enables the feature and `TOTK_DEMOTE` unset
- **WHEN** the first shader module is created
- **THEN** the log has a line `vk_pipeline: discard as demote: on, for discards a derivative follows ...`

#### Scenario: Other drivers
- **GIVEN** an NVIDIA GPU and `TOTK_DEMOTE` unset
- **WHEN** the first shader module is created
- **THEN** the log has a line `vk_pipeline: discard as demote: off, ...` and every `OpKill` stays

### Requirement: Discard as demote
With discard as demote on, each `OpKill` in a block one selection branches to directly, with an `OpImageQueryLod`, a
derivative or a function call later in its function, MUST become a demote plus a branch to that selection's merge
block when the shader module is created.

#### Scenario: Cloud shader on AMD's driver
- **GIVEN** discard as demote on
- **WHEN** a fragment shader discards in a selection and then takes `OpImageQueryLod`
- **THEN** the module created from it has `OpDemoteToHelperInvocation` and a branch to the merge block in place of that
  `OpKill`

#### Scenario: No derivative after the discard
- **GIVEN** discard as demote on
- **WHEN** a fragment shader discards and takes no derivative, `OpImageQueryLod` or call later in that function
- **THEN** its `OpKill` stays

### Requirement: Gradient component transpose
Unless `TOTK_TXD_TRANSPOSE` starts with `0`, gradient samples whose two gradients are two-component constructs of one
type MUST read them transposed (dx from the first components, dy from the second) in each loaded shader, in memory
only.

#### Scenario: Terrain shader
- **WHEN** a shader with such a gradient sample is loaded from the cache
- **THEN** the in-memory SPIR-V carries the transposed gradients and the shader cache files are unchanged
- **AND** for the first 4 such shaders the log has a line `gfx_shader: <n> gradient samples now read their derivatives
  per coordinate`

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
- `runtime/vk_pipeline.c` `pipe_worker` notes a pipeline key only after the optimised build succeeds, so a pipeline
  whose optimised build failed and that draws with its fast-linked version gets no record in `pipeline-keys.bin`. Is
  that intended?
