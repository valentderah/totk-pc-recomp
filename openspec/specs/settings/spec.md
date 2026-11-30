# settings Specification

## Purpose
How the runtime reads its settings: the `TOTK_*` environment variables, `totk.ini` next to the executable, the
Steam Deck device profile and the defaults table in `runtime/cfg.c`; how live changes are kept and written back; and
the checks that keep `totk.ini.example`, `docs/settings.md` and the code in step. What each key does belongs to the
capability that consumes it; the menu rows that show and change settings are `settings-ui`'s; the display-shape
default of `output_res` and the layout folders are `display`'s; the system info report and the fatal path are
`diagnostics`'.

## Requirements

### Requirement: Settings file next to the executable
At start the runtime MUST read `totk.ini` from the folder of the running executable and log the path with its key count, or that no file is there.

#### Scenario: File present
- **GIVEN** a `totk.ini` next to `totk.exe` with three key lines of three different keys, each with a value
- **WHEN** the game starts
- **THEN** the log has `cfg: read <path>: 3 keys`
- **AND** the three keys are readable as settings

#### Scenario: File missing
- **GIVEN** no `totk.ini` next to `totk.exe`
- **WHEN** the game starts
- **THEN** the log has `cfg: no settings file at <path>`
- **AND** no setting takes a value from a file

### Requirement: Key and value syntax
A `totk.ini` line of the form `key = value` MUST set the setting named by the key, the key read case-insensitively with an optional `TOTK_` prefix and the value trimmed of blanks and of one pair of surrounding double quotes.

#### Scenario: Case, prefix and quotes
- **GIVEN** the lines `  fps60 = 0  `, `Realtime=0`, `GPU_name = "My GPU 1"` and `TOTK_Locale = de-DE`
- **WHEN** the file is loaded
- **THEN** `TOTK_FPS60` reads `0`, `TOTK_REALTIME` reads `0`, `TOTK_GPU_NAME` reads `My GPU 1` and `TOTK_LOCALE` reads `de-DE`

#### Scenario: Byte order mark and CRLF
- **GIVEN** a file that starts with a UTF-8 byte order mark and ends its lines with CR LF
- **WHEN** it is loaded
- **THEN** the first key and every value read without the mark and without the CR

### Requirement: Comments and sections
A line whose first non-blank character is a hash, a semicolon or an opening bracket MUST set nothing, so comments and `[section]` headers only group lines.

#### Scenario: Comment and section lines
- **GIVEN** the lines `# comment`, `; another comment` and `[Display]`
- **WHEN** the file is loaded
- **THEN** no setting is set by them
- **AND** a key line after `[Display]` is read as if the header were absent

### Requirement: No inline comments
The parser MUST keep a hash or semicolon that follows a value as part of that value.

#### Scenario: Trailing hash
- **GIVEN** the line `fps_limit = 60 # my limit`
- **WHEN** the file is loaded
- **THEN** `TOTK_FPS_LIMIT` reads `60 # my limit`

### Requirement: Empty file value is unset
A `totk.ini` key line with an empty value MUST leave the setting unset.

#### Scenario: key with nothing after the equals sign
- **GIVEN** the line `lang =`
- **WHEN** the file is loaded
- **THEN** `TOTK_LANG` reads as unset and its consumer uses its default

### Requirement: Later line wins
When a key appears on more than one line of `totk.ini`, the value of the last such line with a non-empty value MUST be the one read.

#### Scenario: Repeated key
- **GIVEN** the lines `trace = a` and later `trace = b`
- **WHEN** the file is loaded
- **THEN** `TOTK_TRACE` reads `b`

#### Scenario: Later empty line
- **GIVEN** the lines `trace = a` and later `trace =`
- **WHEN** the file is loaded
- **THEN** `TOTK_TRACE` reads `a`

### Requirement: Line without an equals sign is logged
The loader MUST log a non-blank `totk.ini` line that is not a comment or section line and has no `=`, with its line number, and set nothing from it.

#### Scenario: No equals sign
- **GIVEN** line 13 of `totk.ini` is `no equals sign`
- **WHEN** the file is loaded
- **THEN** the log has `cfg: totk.ini line 13: no '=' in 'no equals sign'`

### Requirement: Unknown key is logged and kept
The loader MUST log a non-empty key that is neither in the `known[]` list of `runtime/cfg.c` nor starts with `CHEAT_`, and still keep its value readable.

#### Scenario: Unknown key
- **GIVEN** the line `no_such_setting = 1`
- **WHEN** the file is loaded
- **THEN** the log has `cfg: totk.ini line <n>: unknown key 'NO_SUCH_SETTING'`
- **AND** `TOTK_NO_SUCH_SETTING` reads `1`

### Requirement: Environment wins over the file
A `TOTK_*` environment variable MUST take precedence over the `totk.ini` value of the same key and over a value set through `cfg_set`.

#### Scenario: Both set
- **GIVEN** `fps60 = 0` in `totk.ini` and the environment variable `TOTK_FPS60=1`
- **WHEN** `TOTK_FPS60` is read
- **THEN** it reads `1`

#### Scenario: Variable removed
- **GIVEN** the same file and the variable removed
- **WHEN** `TOTK_FPS60` is read
- **THEN** it reads `0` again

### Requirement: Overridden file keys are logged
At start the runtime MUST log each key `totk.ini` gives a non-empty value for that a `TOTK_*` environment variable also sets.

#### Scenario: Both set at start
- **GIVEN** `fps60 = 0` in `totk.ini` and `TOTK_FPS60=1` in the environment
- **WHEN** the game starts
- **THEN** the log has `cfg: TOTK_FPS60 is set in the environment and overrides totk.ini`

### Requirement: Empty environment variable is set
A `TOTK_*` variable the process environment holds with an empty value MUST count as set: it hides the `totk.ini` value of the key, and the typed reads give the defaults table's value.

#### Scenario: Empty variable over a file value
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_VOLUME` held in the environment as the empty string
- **WHEN** the volume is read through the typed reads
- **THEN** it gives the table default `100`, not `40`

### Requirement: Defaults table
For a key with a row in the `metas[]` table of `runtime/cfg.c`, the typed reads MUST return the row's default when neither the environment, `totk.ini`, `cfg_set`, the device profile nor the display-shape default (`display`) gives a non-empty value.

#### Scenario: Unset keys
- **GIVEN** no device profile, and no environment variable, `totk.ini` line or `cfg_set` for `vk_present` and `split_draws`
- **WHEN** they are read
- **THEN** `TOTK_VK_PRESENT` gives `mailbox` and `TOTK_SPLIT_DRAWS` gives 64

### Requirement: Typed read of a key without a row stops the game
`cfg_value` and the typed reads over it MUST stop the game through the fatal path (`diagnostics`) when they read a key that is unset or empty and has no `metas[]` row.

#### Scenario: A read of a key without a row
- **GIVEN** code that reads a key through `cfg_value` that has no `metas[]` row
- **WHEN** the key is unset or empty
- **THEN** the log has `FATAL: cfg: <name> has no row in the settings table`
- **AND** the process stops through the fatal path (`diagnostics`)

### Requirement: Number read of a bad value
The number reads MUST give the row's default number for a set value that does not parse in full, as a base-10 integer for `cfg_int` or as a number other than NaN for `cfg_double`.

#### Scenario: Number that does not parse
- **GIVEN** `TOTK_MOUSE_SENS=fast`
- **WHEN** the mouse sensitivity is read as a number
- **THEN** it reads 1, the table default

### Requirement: Boolean read
`cfg_bool` MUST read false for a value of exactly `0` and true for any other value, the row's default standing in for an unset value.

#### Scenario: Boolean
- **GIVEN** `free_cores` set to `0`, then to `1`, then unset
- **WHEN** it is read as a boolean
- **THEN** it reads false, true, false

### Requirement: Steam Deck device profile
Under the Steam Deck profile, the keys `fullscreen`, `window_size`, `output_res`, `render_scale`, `vk_present` and `fps_limit` MUST default to `1`, `1280x800`, `1280x800`, `game`, `fifo` and `40` while neither the environment, `totk.ini` nor `cfg_set` sets them.

#### Scenario: Deck with no totk.ini line
- **GIVEN** the Steam Deck profile and no `fps_limit` in the environment or `totk.ini`
- **WHEN** the frame limit is read
- **THEN** it reads `40`
- **AND** the log has a line `cfg: device profile Steam Deck: ...`

#### Scenario: Player value wins
- **GIVEN** the Steam Deck profile and `fps_limit = 60` in `totk.ini`
- **WHEN** the frame limit is read
- **THEN** it reads `60`

### Requirement: Device profile setting
`device_profile` MUST pick the Steam Deck profile for `deck`, no profile for any other non-empty value than `auto`, and the detected one for `auto`, an empty value or no value.

#### Scenario: Forced off
- **GIVEN** `TOTK_DEVICE_PROFILE=desktop` and `SteamDeck=1`
- **WHEN** the game starts
- **THEN** no profile default applies

#### Scenario: Forced on
- **GIVEN** `device_profile = deck` in `totk.ini` on a desktop PC
- **WHEN** the frame limit is read with no `fps_limit` setting
- **THEN** it reads `40`

### Requirement: Steam Deck detection
The detection MUST find a Steam Deck when the environment variable `SteamDeck` is `1`, or, on Linux, when the DMI board vendor is `Valve` and the product `Jupiter` or `Galileo`.

#### Scenario: Detected through the variable
- **GIVEN** no `device_profile` setting and `SteamDeck=1` in the environment
- **WHEN** the game starts
- **THEN** the Steam Deck profile is in use

#### Scenario: Not detected
- **GIVEN** no `device_profile` setting, no `SteamDeck` variable and a machine whose DMI board vendor is not `Valve`
- **WHEN** the game starts
- **THEN** no profile default applies

### Requirement: Old pad layout value migrates
A `totk.ini` with `pad_layout = xbox_prompts` MUST be read as `pad_layout = nintendo` plus `prompts = xbox`, unless the file has its own `prompts` line with a value, which then keeps it.

#### Scenario: Old file
- **GIVEN** a `totk.ini` with only `pad_layout = xbox_prompts`
- **WHEN** it is loaded and the settings are saved
- **THEN** `TOTK_PAD_LAYOUT` reads `nintendo` and `TOTK_PROMPTS` reads `xbox`
- **AND** the saved file has `pad_layout = nintendo` and `prompts = xbox` and no `xbox_prompts`

#### Scenario: File with its own prompts
- **GIVEN** `pad_layout = xbox_prompts` and `prompts = nintendo`
- **WHEN** it is loaded
- **THEN** `TOTK_PROMPTS` reads `nintendo`

### Requirement: Old DLAA switch names the scene upscaler
While the environment does not hold `TOTK_SCENE_UPSCALER` and neither `totk.ini` nor `cfg_set` gives it a value, the scene upscaler the settings name MUST be `dlss` when `dlaa` reads true and `off` otherwise.

#### Scenario: totk.ini before scene_upscaler
- **GIVEN** `dlaa = 1` and no `scene_upscaler` line
- **WHEN** the scene upscaler setting is read
- **THEN** it is `dlss`

#### Scenario: Neither set
- **GIVEN** no `dlaa` and no `scene_upscaler` setting
- **WHEN** the scene upscaler setting is read
- **THEN** it is `off`

### Requirement: Unknown scene upscaler is off
With `scene_upscaler` set, the scene upscaler the settings name MUST be its value when that is `dlss`, `fsr3` or `fsr4`, and `off` for any other value.

#### Scenario: Unknown value
- **GIVEN** `scene_upscaler = xess` and `dlaa = 1`
- **WHEN** it is read
- **THEN** it is `off`

### Requirement: Live changes in memory
A value set through `cfg_set` MUST be readable at once by later reads of the key while the environment does not set that key (and the key is held or fewer than 512 keys are), and each such call advances the settings version counter that consumers compare.

#### Scenario: Set without the environment
- **GIVEN** no `TOTK_VOLUME` variable
- **WHEN** `cfg_set` sets volume to 40
- **THEN** `TOTK_VOLUME` reads `40` and the version counter has moved
- **AND** `totk.ini` does not have `volume = 40` before a save runs

#### Scenario: Set under the environment
- **GIVEN** `TOTK_VOLUME=70`
- **WHEN** `cfg_set` sets volume to 90
- **THEN** `TOTK_VOLUME` reads `70` while the variable is set and `90` once it is removed

### Requirement: Save rewrites the changed key's line
A save MUST give a changed key that has an active line the new value on its last active line, written as the line's indentation and key spelling, ` = ` and the value, closed with the file's line ending when the line had one.

#### Scenario: One value changed
- **GIVEN** a file with a BOM, CR LF endings, comments and the line `  FPS60 = 1`
- **WHEN** fps60 is set to 0 and the settings are saved
- **THEN** that line becomes `  FPS60 = 0` with CR LF

### Requirement: Save keeps the other lines
A save MUST copy byte for byte each line of `totk.ini` that is not the rewritten line of a changed key and not an active line of a reset key, the byte order mark included.

#### Scenario: Comments kept
- **GIVEN** a file with a BOM, CR LF endings, comments and the line `  FPS60 = 1`
- **WHEN** fps60 is set to 0 and the settings are saved
- **THEN** the BOM, the comments and the other lines are unchanged

#### Scenario: Nothing changed
- **GIVEN** no change since the last save
- **WHEN** the settings are saved
- **THEN** the file is not rewritten and the save reports success

### Requirement: New key after its commented example
A save MUST write a changed key that has no active line as `key = value`, with the key in lower case, right after the last commented example line of that key inside the key's section of the `sections[]` table of `runtime/cfg.c`.

#### Scenario: Commented example present
- **GIVEN** an `[input]` section with the line `# motion = 1` and no active `motion` line
- **WHEN** motion is set to 0 and saved
- **THEN** `motion = 0` follows `# motion = 1`

### Requirement: New key at the end of its section
A save MUST write a changed key that has no active line and no commented example in its section after that section's last non-blank line, or after the header when the section has none.

#### Scenario: Section without the example
- **GIVEN** an `[audio]` section whose last line is `volume_music = 50` and no `volume` line
- **WHEN** volume is set to 40 and saved
- **THEN** `volume = 40` follows `volume_music = 50`

### Requirement: New key in a new section
A save MUST append a changed key whose section the file lacks at the end of the file under a new header of that section, after a blank line when the file is not empty, and a key the `sections[]` table gives no section at the end with no header.

#### Scenario: Section missing
- **GIVEN** a non-empty file without an `[audio]` section and no other change
- **WHEN** volume is set to 40 and saved
- **THEN** the file's old lines are followed by a blank line, `[audio]` and `volume = 40`, each closed with the file's line ending (CR LF when the file has one, else LF), and nothing after them
- **AND** a last old line without a line ending gets one first

#### Scenario: File missing
- **GIVEN** no `totk.ini` and no other change
- **WHEN** volume is set to 90 and saved
- **THEN** a file is created whose whole content is `[audio]` and `volume = 90`, each closed with LF

### Requirement: Failed save keeps the values
When a save cannot read an existing non-empty `totk.ini` or cannot write it, the save MUST report failure and keep the changed values in memory and pending for a later save.

#### Scenario: Read-only file
- **GIVEN** a read-only `totk.ini` and volume set to 21
- **WHEN** the settings are saved
- **THEN** the save fails, the last-save status is failed, the log has `cfg: cannot write <path>` and volume still reads `21`

#### Scenario: Retry
- **GIVEN** the file made writable again
- **WHEN** the settings are saved
- **THEN** the save succeeds and the file has `volume = 21`

### Requirement: Reset removes a key's lines
A reset of a key the environment does not set MUST clear its value in memory and, at the next save, remove every active line of the key from `totk.ini` while keeping its commented example lines.

#### Scenario: Reset after a save
- **GIVEN** `volume = 40` saved under `[audio]` next to `# volume = 100`, no device profile
- **WHEN** volume is reset and the settings are saved
- **THEN** volume reads as unset and the file keeps `# volume = 100` with no active volume line

#### Scenario: Line with an empty value
- **GIVEN** the line `volume =`
- **WHEN** volume is reset and saved
- **THEN** the `volume =` line is gone

### Requirement: Reset skips environment keys
A reset MUST leave a key the environment sets untouched, in memory and in `totk.ini`, and not count it.

#### Scenario: Environment-set key
- **GIVEN** `volume = 60` in the file and `TOTK_VOLUME=70`
- **WHEN** volume is reset and the settings are saved
- **THEN** the reset counts 0 keys and the file keeps `volume = 60`

### Requirement: Active settings listing
The settings listing for the system info report MUST give each key with a value from `totk.ini` or `cfg_set`, marked as not from the environment, followed by each `known[]` key the environment sets, marked as from the environment.

#### Scenario: File and environment
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_TRACE=perf`
- **WHEN** the listing is taken
- **THEN** it has `VOLUME` with `40` not from the environment and `TRACE` with `perf` from the environment

### Requirement: Settings probe
`totk.exe --probe-cfg` MUST run its checks, among them the parser, the environment override, save, reset, migration and the defaults table, and print `probe-cfg: ok` and exit 0 when none fails.

#### Scenario: Probe run
- **GIVEN** a built `totk.exe` and no game files
- **WHEN** `totk.exe --probe-cfg` runs and no check fails
- **THEN** it prints `probe-cfg: ok` and exits 0
- **AND** it has written and deleted a `cfg-probe.ini` next to the executable and left a `cfg-probe-shapes` folder there

### Requirement: Probe checks the defaults table
`totk.exe --probe-cfg` MUST fail for a `metas[]` row whose non-empty default is not one of its values (or outside its range), and for a key with two rows.

#### Scenario: Default outside its values
- **GIVEN** a `metas[]` row whose non-empty default is not in its values list
- **WHEN** the probe runs
- **THEN** it prints `FAIL cfg: default '<default>' of <KEY> is not one of its values '<values>'` on stderr and `probe-cfg: FAIL` on stdout, and exits 1

#### Scenario: Two rows
- **GIVEN** two `metas[]` rows with the same key
- **WHEN** the probe runs
- **THEN** it prints `FAIL cfg: <KEY> has two rows in the defaults table` on stderr and exits 1

### Requirement: Doc check finds undocumented settings
`tests/settings_doc_check.py` MUST print a problem and exit 1 for each `known[]` name described in neither `totk.ini.example` nor `docs/settings.md`.

#### Scenario: Undocumented setting
- **GIVEN** a name added to `known[]` with no line in `totk.ini.example` and no row in `docs/settings.md`
- **WHEN** `python tests/settings_doc_check.py` runs
- **THEN** it prints `<NAME>: in runtime/cfg.c known[], described in neither totk.ini.example nor docs/settings.md` and exits 1

#### Scenario: Consistent tree
- **GIVEN** the tree as committed
- **WHEN** the check runs with plain Python and no game files or build
- **THEN** it prints a `settings_doc_check:` summary with `0 problems` and exits 0

### Requirement: Doc check finds unknown documented names
`tests/settings_doc_check.py` MUST print a problem and exit 1 for each name a `docs/settings.md` row lists that `known[]` lacks.

#### Scenario: Stale row
- **GIVEN** a `docs/settings.md` row for `no_such_key`
- **WHEN** the check runs
- **THEN** it prints `NO_SUCH_KEY: in docs/settings.md, not in runtime/cfg.c known[]` and exits 1

### Requirement: Doc check compares defaults
`tests/settings_doc_check.py` MUST print a problem and exit 1 for a `docs/settings.md` row whose written default is missing or differs from a non-empty default the code has in `metas[]` or an `rt_knob` call.

#### Scenario: Default differs
- **GIVEN** `metas[]` gives `volume` the default 100 and the `docs/settings.md` row of `volume` gives the default 90
- **WHEN** the check runs
- **THEN** it prints a line `volume: docs/settings.md says default ...` that names 90 and 100, and exits 1

### Requirement: Doc check finds typed reads without a row
`tests/settings_doc_check.py` MUST print a problem and exit 1 for a runtime source line that reads a literal key through `cfg_value`, `cfg_int`, `cfg_double` or `cfg_bool` when the key has no `metas[]` row and the line does not test `cfg_get` of it.

#### Scenario: Unsafe read
- **GIVEN** a runtime line `int x = cfg_int("TOTK_NO_ROW");` and no `metas[]` row for `NO_ROW`
- **WHEN** the check runs
- **THEN** it prints `NO_ROW: <file> reads it through cfg_value, runtime/cfg.c metas[] has no row: the game stops when it is unset` and exits 1

## Open Questions
- `totk.ini.example` (header, lines 1-4) says `'#' and ';' start a comment`, but `runtime/cfg.c` `cfg_load` treats them as comments only at the start of a line; a trailing `# note` becomes part of the value (`add`). Is that intended, and should the example say so?
- `totk.ini.example` says "Each line shows the default", but its `walk_key = lshift` line differs from the `metas[]` default `none` (`runtime/cfg.c`), and the `freecam_pad` and `freecam_key` lines show examples rather than their `none` defaults; `tests/settings_doc_check.py` compares only `docs/settings.md` defaults. Should the example lines show the defaults, or the check cover the example?
- `cfg_bool` (`runtime/cfg.c`) is true for any value other than `0`, so `off`, `false` or `no` switch a boolean on. Intended?
- An empty environment variable counts as set (`raw_get`) and hides the `totk.ini` value, while an empty file value counts as unset (`add`); `runtime/cfg.h` says of `cfg_value` that "An empty value counts as unset". Is the asymmetry intended?
- The empty-variable loop of `runtime/cfg_probe.c` `probe_cfg` sets each row's variable with `plat_setenv(name, "")`, which on Windows (`runtime/platform/win32.c` `plat_setenv`, `_putenv_s`) removes the variable, so on Windows the probe does not exercise an empty but set variable. Should the probe test that case another way?
- `profile_of` in `runtime/cfg.c` compares `device_profile` case-sensitively, so `Deck` picks no profile although keys are case-insensitive. Intended?
- `add` and `cfg_set` in `runtime/cfg.c` drop keys silently once 512 keys (`CFG_MAX_KEYS`) are held. Should that be logged?
- The DMI check of `on_steam_deck` reads `/sys/class/dmi/id`, which exists on Linux only; on Windows on a Steam Deck the profile is detected only through `SteamDeck=1`. Intended?
- `cfg_double` and `cfg_int` (`runtime/cfg.c`) call `default_number`, which dereferences `cfg_meta(name)` without a NULL check, so a key without a `metas[]` row that is set to a value that does not parse crashes instead of reaching the `rt_fatal` of `cfg_value`. Should `default_number` check the row?
- A save rewrites a changed key's line with the file's line ending (`cfg_save_to`: CR LF when the file has any CR LF), so in a file with mixed endings an LF line becomes CR LF. Intended?
