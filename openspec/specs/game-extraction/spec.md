# game-extraction Specification

## Purpose
Turning the player's base game, update and keys file into the verified inputs under `build/`: `tools/extract.py` with
the vendored MacNativeGames extractors, the hactool BKTR merge and its build (`tools/build_hactool.py`), NSZ and XCZ
unpacking (`tools/ncz.py`) and the RomFS index the runtime reads (`tools/romfs_index.py`). Which updates a build
supports and how a build knows its version are `game-versions`'s; the installer's steps around these functions are
`installer`'s; what may be tracked and the general rule that keys are never printed are `content-boundary`'s; how the
runtime reads the RomFS and its index is `host-runtime`'s.

## Requirements

### Requirement: Inputs from the local config
`tools/extract.py` SHALL take the base game, the update list and the keys file from the `[input]` table of
`config.local.toml` (or of `--config`) and the work folder from `[work] dir` (default `build`, below the repository
root), each overridden by `--base`, `--update` (repeatable), `--keys` and `--work`.

#### Scenario: Config only
- **GIVEN** a `config.local.toml` with `base`, `updates` and `keys` under `[input]` and no `[work]` table
- **WHEN** `tools/extract.py` runs without arguments
- **THEN** it reads those files and writes below `build/extracted` and `build/logs` of the repository

#### Scenario: Every input on the command line
- **WHEN** `--base`, `--update`, `--keys` and `--work` are all given
- **THEN** the config file is not read

### Requirement: Output folders per version
`tools/extract.py` SHALL write the base game's ExeFS and RomFS to `<work>/extracted/v0/` and each update's to
`<work>/extracted/v<digits of its version>/` (for example `v143` for 1.4.3), each with `exefs/` and `romfs/` (the
base without `romfs/` under `--skip-base-romfs`), and the logs of the tools it runs to `<work>/logs/`.

#### Scenario: Base game and a 1.4.3 update
- **WHEN** the extraction of a base game and an update identified as 1.4.3 succeeds
- **THEN** `extracted/v0/exefs` and `extracted/v143/exefs` hold the code modules
- **AND** `extracted/v143/romfs` holds `romfs.bin` and `index.json`

### Requirement: ExeFS verified block by block
The ExeFS extraction SHALL check the section's FS header hash, the ExeFS hash table and the hash of every ExeFS data
block before it writes any ExeFS file.

#### Scenario: A damaged ExeFS block
- **WHEN** one ExeFS data block of the game file does not match its hash
- **THEN** no ExeFS file is written
- **AND** the run stops with the damaged-file error naming that game file

### Requirement: Base game must be 1.0.0
`tools/extract.py` SHALL stop with `Base game is not TotK 1.0.0: <modules> differ` when any of `main`, `sdk`,
`subsdk0` and `rtld` of the extracted base game ExeFS differs from the hashes in `tools/data/expected-v1.0.0.json`, with or
without `--skip-base-romfs`.

#### Scenario: Another base game
- **GIVEN** the ExeFS extraction of the base game file succeeded
- **WHEN** the extracted `main` has another SHA-256 than the 1.0.0 one
- **THEN** the run stops with an error that has `Base game is not TotK 1.0.0`

### Requirement: A different main.npdm is reported, not fatal
When the four code modules match their version and only `main.npdm` differs from its expected hash, `tools/extract.py`
SHALL print a line saying so and go on to the RomFS.

#### Scenario: Re-signed npdm
- **GIVEN** an update whose four code modules match 1.2.1 and whose `main.npdm` does not
- **WHEN** the extraction runs
- **THEN** it prints `  main.npdm differs from the reference 1.2.1 dump; only the code modules are used` and goes on to the RomFS

### Requirement: Update identified by the hash of its main
`tools/extract.py` SHALL identify each update's version by the SHA-256 of its extracted `main` among the
`tools/data/expected-v*.json` files with a non-zero `version`, never by the file name, and stop with
`Update main <16 hex digits>... matches no supported version (<versions>)` when none matches.

#### Scenario: Renamed update file
- **WHEN** a 1.4.3 update NSP is named like another version
- **THEN** it is extracted to `extracted/v143`

#### Scenario: Unknown update
- **WHEN** the update's `main` matches no expected file
- **THEN** the run stops with an error that has `matches no supported version`

### Requirement: Update code modules must match
After identifying an update, `tools/extract.py` SHALL stop with `Update <version>: <modules> differ` when any of
`main`, `sdk`, `subsdk0` and `rtld` differs from that version's expected hashes.

#### Scenario: Mismatching sdk
- **GIVEN** an update whose `main` matches 1.4.3 and whose `sdk` does not
- **WHEN** the extraction runs
- **THEN** it stops with `Update 1.4.3: sdk differ`

### Requirement: Verified ExeFS is reused
`tools/extract.py` SHALL skip extracting an ExeFS whose four code modules already match their expected hashes, for an
update only in an `extracted/v*` folder whose `extraction-manifest.json` names the same update file path.

#### Scenario: Second run
- **GIVEN** a complete earlier extraction of the same files at the same paths
- **WHEN** `tools/extract.py` runs again
- **THEN** it prints no `extracting ExeFS` line and prints the `ExeFS <version>: main, sdk, subsdk0, rtld match` lines again

#### Scenario: Update file moved
- **GIVEN** an earlier extraction of an update from another path
- **WHEN** `tools/extract.py` runs with the same update file at a new path
- **THEN** it extracts that update's ExeFS again

### Requirement: Verified RomFS is reused
`tools/extract.py` SHALL skip extracting or merging a RomFS whose readable `index.json` records the expected size and
SHA-256 of its version beside an existing `romfs.bin`, and extract or merge it again when `index.json` is not valid JSON.

#### Scenario: Recorded hash matches
- **GIVEN** an `extracted/v143/romfs` whose `index.json` records 1.4.3's size and SHA-256 and a `romfs.bin`
- **WHEN** `tools/extract.py` runs on the same update
- **THEN** it prints no `merging RomFS with the update` line and prints the `RomFS 1.4.3:` line

#### Scenario: Damaged index file
- **WHEN** `index.json` of a RomFS is not valid JSON
- **THEN** that RomFS is extracted again instead of the run failing

### Requirement: Base RomFS verified through six IVFC levels
Unless `--skip-base-romfs` is given, `tools/extract.py` SHALL extract the base game's RomFS through a check of all six
IVFC levels block by block and then stop with `RomFS does not match 1.0.0` when its size or SHA-256 differs from the
expected ones.

#### Scenario: Intact base RomFS
- **WHEN** every IVFC block of the base game matches its hash
- **THEN** `extracted/v0/romfs` holds `romfs.bin` and `index.json`
- **AND** the run prints a line `  RomFS 1.0.0: <size> bytes, <count> files, hash matches`

### Requirement: Skipping the base RomFS
With `--skip-base-romfs`, `tools/extract.py` SHALL neither extract nor check the base game's RomFS while still checking
the base game's ExeFS.

#### Scenario: Flag given
- **WHEN** `--skip-base-romfs` is given for a 1.0.0 base game
- **THEN** the run prints `RomFS skipped (--skip-base-romfs)` and the ExeFS match line
- **AND** writes no base RomFS

### Requirement: Update must be an NSP
The update merge SHALL stop with `Update must be an NSP` when the update file is not an NSP (PFS0) file.

#### Scenario: XCI update
- **GIVEN** an update given as an XCI whose ExeFS step passed
- **WHEN** the merge starts
- **THEN** it stops with `Update must be an NSP`

### Requirement: Free space checked before the merge
The update merge SHALL stop with `Need <N> GiB free in <folder>` before copying anything unless the folder that will
hold the update's `romfs` has more free space than the base and update Program NCAs together plus 18 GiB.

#### Scenario: Small disk
- **WHEN** the work folder's disk has less free space than that
- **THEN** the merge stops with the `Need` error and no Program NCA is copied

### Requirement: Merged RomFS requires all six IVFC levels
When hactool exits 0 with no hash failure or error line, the update merge SHALL fail with
`hactool did not verify all six IVFC levels` and leave no update RomFS unless the hactool output reports
`Level 0 (GOOD)` through `Level 5 (GOOD)`.

#### Scenario: A level missing
- **WHEN** hactool exits 0 with no failure or error line but its output lacks one of the six `Level <n> (GOOD)` lines
- **THEN** the merge fails with that message
- **AND** the RomFS is not indexed and the output folder does not exist

### Requirement: Signature warnings do not fail the merge
The update merge SHALL ignore `Fixed-Key Signature (FAIL)`, `NPDM Signature (FAIL)` and the NPDM ACID
`Signature (FAIL)` lines of hactool when all six IVFC levels are good, the exit code is 0 and no other error line is
present.

#### Scenario: ACID signature warning
- **WHEN** hactool reports a failed ACID signature and six good IVFC levels
- **THEN** the merge writes `romfs.bin` and an `index.json` with status `pass`

### Requirement: Other hactool errors fail the merge
When hactool's output has no level, superblock or hash-table failure, the update merge SHALL fail with a
`hactool merge failed` message naming its log if hactool exits non-zero or a line other than a signature warning has
`(FAIL)`, `(INVALID)`, `Failed to` or `Error:`.

#### Scenario: Non-zero exit
- **WHEN** hactool exits with code 1 and its output has no level, superblock or hash-table failure
- **THEN** the merge fails with `hactool merge failed; see <work>/logs/merge_romfs-<version folder>.log` and the output folder does not exist

### Requirement: Damaged merge input is named
When a RomFS level, `Superblock Hash` or `Hash Table` check of the merge fails, the update merge SHALL check the base
Program NCA alone and raise the damaged-file error for the base game file if that check has a hash failure, for the
update file if that check shows all six levels good, else a `ValueError` naming both files.

#### Scenario: Damaged update
- **WHEN** a merged level fails and the base Program NCA alone has six good levels
- **THEN** the damaged-file error names the update file

#### Scenario: Damaged base game
- **WHEN** a merged level fails and the base Program NCA alone fails a level
- **THEN** the damaged-file error names the base game file

### Requirement: Damaged game files are reported as such
`tools/extract.py` SHALL raise an error `<file> is damaged or incomplete (<detail>). Copy that file again from its
source (or dump it again) and retry.` when an extractor's log reports a hash mismatch, a failed IVFC block, a
truncated read or an out-of-bounds section of a game file, or the file ends inside its Program NCA.

#### Scenario: Truncated copy
- **WHEN** the base game file was copied only partly
- **THEN** the run stops with the damaged-or-incomplete error naming that file

### Requirement: ValueError failures exit with an error line
`tools/extract.py` SHALL print `error: ` followed by the message on stderr and exit with status 1 when the run fails with
a `ValueError`, which includes the damaged-file error, the `require` checks of the extraction and a TOML syntax error in the config.

#### Scenario: Unknown update
- **WHEN** the update matches no supported version
- **THEN** the process prints `error: Update main` and the rest of the message, and its exit status is 1

#### Scenario: Config without a base game
- **WHEN** the config file has no `base` under `[input]` and `--base` is not given
- **THEN** the run ends with a KeyError traceback and no `error: ` line

### Requirement: Merged RomFS appears only after its checks
The update merge SHALL build the merged image and its `index.json` in a temporary `update-merge-*` folder beside the
output and move it to `<version>/romfs` only after the hactool checks and the indexing succeed, having removed any
earlier output when the merge started.

#### Scenario: Failed merge
- **WHEN** a hactool check fails
- **THEN** `<version>/romfs` does not exist after the merge

### Requirement: Long hex strings removed from the merge log
The update merge SHALL write hactool's output to `<work>/logs/merge_romfs-<version folder>.log` with every run of 32 or
more hexadecimal digits replaced by `<hex removed>`.

#### Scenario: hactool prints a key-sized value
- **WHEN** hactool's output has a 32-digit hexadecimal string
- **THEN** the merge log has `<hex removed>` in its place

### Requirement: Merge key files stay private and temporary
The update merge SHALL hand hactool the title keys and its copy of the keys file as files created exclusively (mode
0600 on POSIX systems) in the temporary `update-merge-*` folder, passed by path (`-k` and `MNG_TITLE_KEYS`), and remove
that folder when the merge returns or raises.

#### Scenario: Merge finished
- **WHEN** a merge succeeds or fails with an error
- **THEN** no `title.keys` or `hactool.keys` file remains beside the output
- **AND** no key value appears on hactool's command line

#### Scenario: Key file mode on Linux
- **WHEN** hactool runs during a merge on Linux
- **THEN** `title.keys` and `hactool.keys` in the `update-merge-*` folder have mode 0600

### Requirement: Keys file adapted for hactool
The copy of the keys file made for hactool SHALL keep only `name = value` lines without comments, cut the trailing
`00` byte Lockpick_RCM adds to `master_kek_source_<nn>` and `mariko_master_kek_source_<nn>`, and stop with
`<name> must be 16 bytes` for any other length of those keys.

#### Scenario: Keys file with comments
- **WHEN** a line of the keys file ends with a `# note`
- **THEN** hactool's copy has that line without the comment and the player's file is unchanged

### Requirement: NSZ and XCZ unpacked to an NSP
`tools/ncz.py` SHALL turn an NSZ, or an XCZ's secure partition, into a plain NSP with every `.ncz` entry written back as
the original `.nca` (sections re-encrypted), written through `<target>.part` and renamed to the target when done.

#### Scenario: NSZ with one zstd stream or with blocks
- **WHEN** `ncz.py <file.nsz> <out.nsp>` runs on an intact NSZ
- **THEN** `out.nsp` holds the NCAs byte for byte and no `.part` file remains

#### Scenario: Plain NSP
- **WHEN** `ncz.compressed` is asked about an NSP without `.ncz` entries
- **THEN** it returns None

### Requirement: Unpacked NCAs checked against their names
`tools/ncz.py` SHALL raise its damaged-file error, without renaming its `.part` file to the target, when an unpacked NCA
whose name is 32 hex digits does not match the first half of its SHA-256, when a block decompresses to another size
than its header declares, or when its zstd data is damaged or ends before its end-of-frame marker.

#### Scenario: Changed byte
- **WHEN** one byte of a block stored uncompressed in an NCZ is changed
- **THEN** the error detail has `hash mismatch` and the target NSP does not exist

### Requirement: hactool built from a pinned commit
`tools/build_hactool.py` SHALL build hactool from SciresM/hactool at commit `1d64a83` with the three patches in
`tools/hactool/`, put `hactool(.exe)` and its `LICENSE` into `toolchain/hactool/`, and fail when the built binary does
not print its banner.

#### Scenario: Windows build
- **GIVEN** MSYS2 with the UCRT64 gcc and make in its default folder
- **WHEN** `tools/build_hactool.py` runs
- **THEN** `toolchain/hactool/hactool.exe` exists and the script prints the commit and the patch names

### Requirement: hactool source tree is reset
`tools/build_hactool.py` SHALL check out the pinned commit with force and delete untracked files in its source folder
(default `toolchain/src/hactool`) before applying the patches.

#### Scenario: Local edit
- **GIVEN** a local change in `toolchain/src/hactool`
- **WHEN** `tools/build_hactool.py` runs
- **THEN** the change is gone and the patched pinned commit is built

### Requirement: RomFS index for the runtime
`tools/romfs_index.py` SHALL write `romfs-index.bin` (magic `TOTKRFS1`, one row per file sorted by the UTF-8 bytes of
its path) and `romfs_config.h` (image size, image SHA-256, index SHA-256, file count) into the build folder from a
RomFS folder's `index.json`.

#### Scenario: Index from an extraction
- **WHEN** `romfs_index.py --romfs <romfs folder> --out <build folder>` runs on a verified extraction
- **THEN** both files exist in the build folder and it prints the file count

### Requirement: RomFS index refuses unverified input
`tools/romfs_index.py` SHALL exit with a `romfs_index:` message when `index.json` does not have status `pass`, when
`romfs.bin` is missing or its size differs from `index.json`, or when an entry has a malformed or duplicate path or
lies outside the image.

#### Scenario: Wrong image size
- **WHEN** `romfs.bin` is shorter than `index.json` records
- **THEN** the script exits with `is missing or its size differs from index.json`

### Requirement: Index files rewritten only on change
`tools/romfs_index.py` SHALL leave `romfs-index.bin` and `romfs_config.h` untouched when their new bytes equal the
existing ones.

#### Scenario: Unchanged RomFS
- **WHEN** the index is written twice from the same `index.json`
- **THEN** the second run does not change the files' modification times

### Requirement: Placeholder header without a RomFS
When a build has no RomFS, the placeholder writer of `tools/romfs_index.py` SHALL delete `romfs-index.bin` and write a
`romfs_config.h` that defines `ROMFS_MISSING 1` with a zero image size and file count.

#### Scenario: Build without an extraction
- **WHEN** `tools/build_game.py` runs with `--no-romfs` and no `index.json`
- **THEN** the build folder's `romfs_config.h` defines `ROMFS_MISSING`

## Open Questions
- `tools/extract.py` (`report_npdm`) and the installer's warning say that a differing `main.npdm` is fine because
  "only the code modules are used", but `runtime/boot.c` `check_npdm` reads `main.npdm` through
  `runtime/loader.c` `ldr_read_verified`, which stops the game when its SHA-256 differs from the build's expected hash.
  Does a re-signed `main.npdm` then stop the game at start, and should the extraction refuse it instead?
- `romfs_verified` in `tools/extract.py` trusts the size and SHA-256 recorded in `index.json` and does not hash
  `romfs.bin` again, so a `romfs.bin` damaged after its extraction passes a second run. Is that intended for the
  from-source path (the installer has a separate full-hash check)?
- `tools/extract.py` does not unpack NSZ or XCZ input; an NSZ given to it holds no `.nca` entries, so the vendored
  extractor fails with its Program NCA error. `docs/building.md` does not mention `tools/ncz.py`. Should the source
  build document running `ncz.py` first, or should `extract.py` unpack such files itself?
- `tools/ncz.py` `unpack` on a file without `.ncz` entries fails with a `TypeError` (it indexes the None that
  `compressed` returns) instead of a clear message. Intended?
- The `merge_update_romfs` docstring in `tools/extract.py` speaks of about 17 GB for both Program NCAs plus about 17 GB
  for the image, while the check requires both NCA sizes plus 18 GiB; which figure is the contract?
- `tools/extract.py` catches only `ValueError` at the top: a missing `config.local.toml`, or a config without `base` or
  `keys` under `[input]`, ends in a FileNotFoundError or KeyError traceback instead of an `error: ` line. Should
  `main` report those like the other failures?
- `docs/building.md` line 82 has control characters in place of the `extracted\v0\romfs` path (a vertical tab and a
  carriage return), so the path renders garbled.
