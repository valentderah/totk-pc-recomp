# settings Specification

## Purpose
How the runtime reads its settings: the `TOTK_*` environment variables, `totk.ini` next to the executable, the
device-profile and display-shape defaults, and the defaults table in `runtime/cfg.c`; how live changes are kept and
written back; and the checks that keep `totk.ini.example`, `docs/settings.md` and the code in step. What each key does
belongs to the capability that consumes it; the menu rows that show and change settings are `settings-ui`'s, the
display-shape sizes and layout folders are `display`'s, the system info report is `diagnostics`'.

## Requirements

### Requirement: Settings file next to the executable
The runtime MUST read `totk.ini` from the folder of the running executable once at start, before the first setting is read, and log the path and its key count.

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
A line whose first non-blank character is `#`, `;` or `[` MUST set nothing, so comments and `[section]` headers only group lines.

#### Scenario: Comment and section lines
- **GIVEN** the lines `# comment`, `; another comment` and `[Display]`
- **WHEN** the file is loaded
- **THEN** no setting is set by them
- **AND** a key line after `[Display]` is read as if the header were absent

### Requirement: No inline comments
The parser MUST keep a `#` or `;` that follows a value as part of that value.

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

### Requirement: Malformed and unknown lines are logged
The loader MUST log a key line without `=`, and a non-empty key that is neither in the `known[]` list of `runtime/cfg.c` nor starts with `CHEAT_`, while still reading the unknown key's value.

#### Scenario: No equals sign
- **GIVEN** line 13 of `totk.ini` is `no equals sign`
- **WHEN** the file is loaded
- **THEN** the log has `cfg: totk.ini line 13: no '=' in 'no equals sign'`

#### Scenario: Unknown key
- **GIVEN** the line `no_such_setting = 1`
- **WHEN** the file is loaded
- **THEN** the log has a line `cfg: totk.ini line <n>: unknown key 'NO_SUCH_SETTING'`
- **AND** `TOTK_NO_SUCH_SETTING` reads `1`

### Requirement: Environment wins over the file
A `TOTK_*` environment variable MUST take precedence over the `totk.ini` key of the same name and over a value the menu set, and the start log names each `totk.ini` key the environment overrides.

#### Scenario: Both set
- **GIVEN** `fps60 = 0` in `totk.ini` and the environment variable `TOTK_FPS60=1`
- **WHEN** `TOTK_FPS60` is read
- **THEN** it reads `1`
- **AND** the start log has `cfg: <variable> is set in the environment and overrides totk.ini` for `TOTK_FPS60`

#### Scenario: Variable removed
- **GIVEN** the same file and the variable removed
- **WHEN** `TOTK_FPS60` is read
- **THEN** it reads `0` again

### Requirement: Empty environment variable is set
A `TOTK_*` variable the process environment holds with an empty value MUST count as set: it hides the `totk.ini` value of the key, and the typed reads give the defaults table's value.

#### Scenario: Empty variable over a file value
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_VOLUME` set to the empty string
- **WHEN** the volume is read through the typed reads
- **THEN** it gives the table default `100`, not `40`

### Requirement: Defaults table
For a key with a row in the `metas[]` table of `runtime/cfg.c`, the typed reads MUST return the row's default when neither the environment, `totk.ini`, a device profile nor the display-shape default gives a non-empty value.

#### Scenario: Unset keys
- **GIVEN** no device profile, and no environment variable, `totk.ini` line or menu change for `vk_present` and `split_draws`
- **WHEN** they are read
- **THEN** `TOTK_VK_PRESENT` gives `mailbox` and `TOTK_SPLIT_DRAWS` gives 64

#### Scenario: A read of a key without a row
- **GIVEN** code that reads a key through `cfg_value` that has no `metas[]` row
- **WHEN** the key is unset or empty
- **THEN** the log has `FATAL: cfg: <name> has no row in the settings table`, followed by the fatal handler's `fatal: memory commit:` line
- **AND** the process exits with code 70 (after the player closes the loading window, when it shows the report)

### Requirement: Typed reads of bad values
The typed reads MUST give the row's default number for a set value that does not parse as a number, and for a boolean false for exactly `0` and true for any other value.

#### Scenario: Number that does not parse
- **GIVEN** `TOTK_MOUSE_SENS=fast`
- **WHEN** the mouse sensitivity is read as a number
- **THEN** it reads 1, the table default

#### Scenario: Boolean
- **GIVEN** `free_cores` set to `0`, then to `1`, then unset
- **WHEN** it is read as a boolean
- **THEN** it reads false, true, false

### Requirement: Steam Deck device profile
On the Steam Deck profile, the keys `fullscreen`, `window_size`, `output_res`, `render_scale`, `vk_present` and `fps_limit` MUST default to `1`, `1280x800`, `1280x800`, `game`, `fifo` and `40` while neither the environment, `totk.ini` nor a menu change sets them.

#### Scenario: Deck with no totk.ini line
- **GIVEN** the Steam Deck profile and no `fps_limit` in the environment or `totk.ini`
- **WHEN** the frame limit is read
- **THEN** it reads `40`
- **AND** the start log has a line beginning `cfg: device profile Steam Deck`

#### Scenario: Player value wins
- **GIVEN** the Steam Deck profile and `fps_limit = 60` in `totk.ini`
- **WHEN** the frame limit is read
- **THEN** it reads `60`

### Requirement: Device profile choice
`device_profile` MUST pick the Steam Deck profile for `deck`, no profile for any other non-empty value than `auto`, and for `auto` or unset the Steam Deck profile only when the variable `SteamDeck` is `1` or the DMI board vendor is `Valve` with product `Jupiter` or `Galileo`.

#### Scenario: Forced off
- **GIVEN** `TOTK_DEVICE_PROFILE=desktop` on a Steam Deck
- **WHEN** the game starts
- **THEN** no profile default applies

#### Scenario: Detected
- **GIVEN** no `device_profile` setting and `SteamDeck=1` in the environment
- **WHEN** the game starts
- **THEN** the Steam Deck profile is in use

### Requirement: Display-shape default for the game resolution
Without a device profile, while neither the environment nor `totk.ini` sets `output_res` and the primary display is not 16:9 within 1%, `output_res` MUST default to one of the sizes `runtime/cfg.c` lists for the display's shape (within 1%) that fits it, when there is one and the button prompts in effect have their folder at that size.

#### Scenario: Ultrawide display
- **GIVEN** a 3440x1440 primary display, the Nintendo prompts and no `output_res` setting
- **WHEN** the game starts
- **THEN** `output_res` reads a 21:9 size instead of 1920x1080
- **AND** the log has a line `cfg: the display is 3440x1440: output_res defaults to <size>, its shape (totk.ini output_res sets another)`

#### Scenario: Prompts folder missing
- **GIVEN** the same display, Xbox prompts and no Xbox prompts folder for that shape
- **WHEN** `output_res` is read
- **THEN** it falls back to the table default 1920x1080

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
The scene upscaler the settings name MUST be, while `scene_upscaler` is unset, `dlss` when `dlaa` reads true and `off` otherwise, and with `scene_upscaler` set, its value when that is `dlss`, `fsr3` or `fsr4` and `off` for any other.

#### Scenario: totk.ini before scene_upscaler
- **GIVEN** `dlaa = 1` and no `scene_upscaler` line
- **WHEN** the scene upscaler setting is read
- **THEN** it is `dlss`

#### Scenario: Unknown value
- **GIVEN** `scene_upscaler = xess`
- **WHEN** it is read
- **THEN** it is `off`

### Requirement: Live changes in memory
A change the menu makes through `cfg_set` MUST be readable at once by later reads of the key unless the environment sets that key, and it advances the settings version counter that consumers compare.

#### Scenario: Set without the environment
- **GIVEN** no `TOTK_VOLUME` variable
- **WHEN** the menu sets volume to 40
- **THEN** `TOTK_VOLUME` reads `40` and the version counter has moved

#### Scenario: Set under the environment
- **GIVEN** `TOTK_VOLUME=70`
- **WHEN** the menu sets volume to 90
- **THEN** `TOTK_VOLUME` reads `70` while the variable is set and `90` once it is removed

### Requirement: Save changes only the changed lines
A save MUST rewrite only the keys changed since the last save: the last active line of a changed key gets the new value with its indentation and key spelling kept, and every other byte of the file stays as it was, including comments, the byte order mark and the CR LF or LF line endings.

#### Scenario: One value changed
- **GIVEN** a file with a BOM, CR LF endings, comments and the line `  FPS60 = 1`
- **WHEN** fps60 is set to 0 and the settings are saved
- **THEN** that line becomes `  FPS60 = 0`
- **AND** the comments, the BOM and the other lines are unchanged

#### Scenario: Nothing changed
- **GIVEN** no change since the last save
- **WHEN** the settings are saved
- **THEN** the file is not rewritten and the save reports success

### Requirement: Placement of a new key
A save MUST write a changed key that has no active line as `key = value` with the key in lower case: after the key's last commented example line in its section (the `sections[]` table of `runtime/cfg.c`), else after that section's last non-blank line, else at the end of the file under a new header of that section (with no header for a key the table gives no section).

#### Scenario: Commented example present
- **GIVEN** an `[input]` section with the line `# motion = 1` and no active `motion` line
- **WHEN** motion is set to 0 and saved
- **THEN** `motion = 0` follows `# motion = 1`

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
When a save cannot read an existing non-empty `totk.ini` or cannot write it, the save MUST report failure, keep the changed values in memory and pending, and leave a later save free to write them.

#### Scenario: Read-only file
- **GIVEN** a read-only `totk.ini` and volume set to 21
- **WHEN** the settings are saved
- **THEN** the save fails, the last-save status is failed, the log has `cfg: cannot write <path>` and volume still reads `21`

#### Scenario: Retry
- **GIVEN** the file made writable again
- **WHEN** the settings are saved
- **THEN** the save succeeds and the file has `volume = 21`

### Requirement: Reset removes a key's lines
A reset of a key MUST clear its value in memory and remove every active line of the key from `totk.ini` at the next save, keep its commented example lines, and skip a key the environment sets.

#### Scenario: Reset after a save
- **GIVEN** `volume = 40` saved under `[audio]` next to `# volume = 100`
- **WHEN** volume is reset and the settings are saved
- **THEN** volume reads as unset and the file keeps `# volume = 100` with no active volume line

#### Scenario: Line with an empty value
- **GIVEN** the line `volume =`
- **WHEN** volume is reset and saved
- **THEN** the `volume =` line is gone

#### Scenario: Environment-set key
- **GIVEN** `volume = 60` in the file and `TOTK_VOLUME=70`
- **WHEN** volume is reset
- **THEN** the reset counts 0 keys and the file keeps `volume = 60`

### Requirement: Active settings listing
The settings listing for a bug report MUST give each key with a value from `totk.ini` or a menu change, marked as not from the environment, followed by each `known[]` key the environment sets, marked as from the environment.

#### Scenario: File and environment
- **GIVEN** `volume = 40` in `totk.ini` and `TOTK_TRACE=perf`
- **WHEN** the listing is taken
- **THEN** it has `VOLUME` with `40` not from the environment and `TRACE` with `perf` from the environment

### Requirement: Settings probe
`totk.exe --probe-cfg` MUST check the parser, the environment override, save, reset, migration and the defaults table (each default one of its row's values, no key with two rows), and exit 0 after printing `probe-cfg: ok` only when every check holds.

#### Scenario: Probe run
- **GIVEN** a built `totk.exe` and no game files
- **WHEN** `totk.exe --probe-cfg` runs
- **THEN** it writes and deletes a `cfg-probe.ini` next to the executable and leaves a `cfg-probe-shapes` folder there
- **AND** prints `probe-cfg: ok` and exits 0 when every check holds

#### Scenario: Default outside its values
- **GIVEN** a `metas[]` row whose default is not in its values list
- **WHEN** the probe runs
- **THEN** it prints a `FAIL cfg: default` line for it on stderr and `probe-cfg: FAIL` on stdout, and exits 1

### Requirement: Documentation check
`tests/settings_doc_check.py` MUST print each problem and exit 1 when a `known[]` name is described in neither `totk.ini.example` nor `docs/settings.md`, when `docs/settings.md` lists a name `known[]` lacks, when a `docs/settings.md` row lacks or differs from a default the code has (`metas[]` or an `rt_knob` call), or when a runtime line reads a literal key without a `metas[]` row through the typed reads without testing `cfg_get` of it.

#### Scenario: Undocumented setting
- **GIVEN** a name added to `known[]` with no line in `totk.ini.example` and no row in `docs/settings.md`
- **WHEN** `python tests/settings_doc_check.py` runs
- **THEN** it prints `<NAME>: in runtime/cfg.c known[], described in neither totk.ini.example nor docs/settings.md` and exits 1

#### Scenario: Consistent tree
- **GIVEN** the tree as committed
- **WHEN** the check runs with plain Python and no game files or build
- **THEN** it prints a `settings_doc_check:` summary with `0 problems` and exits 0

## Open Questions
- `totk.ini.example` (header, lines 1-4) says `'#' and ';' start a comment`, but `runtime/cfg.c` `cfg_load` treats them as comments only at the start of a line; a trailing `# note` becomes part of the value (`add`). Is that intended, and should the example say so?
- `totk.ini.example` says "Each line shows the default", but its `walk_key = lshift` line differs from the `metas[]` default `none` (`runtime/cfg.c`), and the `freecam_pad` and `freecam_key` lines show examples rather than their `none` defaults; `tests/settings_doc_check.py` compares only `docs/settings.md` defaults. Should the example lines show the defaults, or the check cover the example?
- `cfg_bool` (`runtime/cfg.c`) is true for any value other than `0`, so `off`, `false` or `no` switch a boolean on. Intended?
- An empty environment variable counts as set (`raw_get`) and hides the `totk.ini` value, while an empty file value counts as unset (`add`); `runtime/cfg.h` says of `cfg_value` that "An empty value counts as unset". Is the asymmetry intended?
- The empty-variable loop of `runtime/cfg_probe.c` `probe_cfg` sets each row's variable with `plat_setenv(name, "")`, which on Windows (`runtime/platform/win32.c` `plat_setenv`, `_putenv_s`) removes the variable, so on Windows the probe does not exercise an empty but set variable. Should the probe test that case another way?
- `profile_of` in `runtime/cfg.c` compares `device_profile` case-sensitively, so `Deck` picks no profile although keys are case-insensitive. Intended?
- `add` and `cfg_set` in `runtime/cfg.c` drop keys silently once 512 keys (`CFG_MAX_KEYS`) are held. Should that be logged?
- The DMI check of `on_steam_deck` reads `/sys/class/dmi/id`, which exists on Linux only; on Windows on a Steam Deck the profile is detected only through `SteamDeck=1`. Intended?
