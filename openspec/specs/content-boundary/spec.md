# content-boundary Specification

## Purpose
What may be tracked in this public repository and how that is enforced: `tools/check_content.py` (blocked file types
and names, the size limit, the generated-code marker, key lines), the pre-commit hook in `.githooks/`, the
`Content guard` CI workflow, the `.gitignore` rules for game inputs, derived files and `config.local.toml`, and the
marker in generated files. Pull request rules are `contribution-workflow`'s, the release-folder scan of
`tools/make_release.py` is `release`'s, the factory gate's run of the check is `factory`'s; how extraction reads
`config.local.toml` and the keys, and what `romfs_config.h` holds (`ROMFS_MISSING` included), are `game-extraction`'s;
where the lifter and the build write their output is `recompiler`'s and `native-build`'s.

## Requirements

### Requirement: Blocked file types
`tools/check_content.py` MUST report each listed file whose extension, compared in lower case, is one of the Switch
container, executable and game data types of `BLOCKED_SUFFIXES` (among them `.nsp`, `.xci`, `.nca`, `.keys`, `.nso`,
`.bfres`, `.sarc`, `.zs`, `.msbt`, `.webm`) with the problem `blocked file type <extension as written>`.

#### Scenario: A container is listed
- **WHEN** a file `base.NSP` is force-added and staged and `python tools/check_content.py --staged` runs
- **THEN** the check prints `base.NSP: blocked file type .NSP`

#### Scenario: A blocked extension that does not exist on disk
- **GIVEN** a staged path `x.sarc` that is no longer a file in the working tree
- **WHEN** the check runs on it
- **THEN** the extension problem is still reported, without reading content

### Requirement: Switch executable module names
`tools/check_content.py` MUST report each listed file whose name, compared in lower case, is `main`, `sdk`, `rtld`,
`subsdk0`, `subsdk1` or `main.npdm` with the problem `name of a Switch executable module`.

#### Scenario: An ExeFS module without extension
- **WHEN** the file list contains `exefs/main`
- **THEN** the check prints `exefs/main: name of a Switch executable module` (with `\` as the separator on Windows)

### Requirement: Size limit of a tracked file
`tools/check_content.py` MUST report a listed file larger than 1048576 bytes with the problem
`<size in KiB> KiB, over the 1024 KiB limit` and skip the content checks for that file.

#### Scenario: A file of 2 MiB
- **WHEN** a listed file holds 2097152 bytes
- **THEN** the check prints `<path>: 2048 KiB, over the 1024 KiB limit`
- **AND** the file is not scanned for the generated marker or key lines

#### Scenario: A file of exactly 1 MiB
- **WHEN** a listed file holds exactly 1048576 bytes
- **THEN** no size problem is reported and its content is scanned

### Requirement: Generated-code marker refused
`tools/check_content.py` MUST report a listed file of at most 1048576 bytes whose bytes contain `GENERATED_MARKER`
with the problem `generated from game code`.

#### Scenario: A generated chunk is staged
- **WHEN** a staged C file of at most 1 MiB starts with the comment line that `recomp/gen.py` writes into its chunks
- **THEN** the check prints `<path>: generated from game code`

### Requirement: Key lines refused
`tools/check_content.py` MUST report a listed file of at most 1048576 bytes that has a line of the form
`<name> = <hex>`, where the name is letters, digits and `_` containing `key`, `kek` or `seed` in lower case (the match
is case-sensitive) and the value has at least 32 hex digits, with the problem `contains a key in prod.keys format`.

#### Scenario: A pasted prod.keys line
- **WHEN** a staged text file has a line `header_key = ` followed by 64 hex digits
- **THEN** the check prints `<path>: contains a key in prod.keys format`

#### Scenario: A short hex value
- **WHEN** a line is `some_key = ` followed by 16 hex digits
- **THEN** no key problem is reported for that line

#### Scenario: An upper-case name
- **WHEN** a line is `HEADER_KEY = ` followed by 64 hex digits
- **THEN** no key problem is reported for that line

### Requirement: Files checked without arguments
`tools/check_content.py` run without arguments MUST check the files `git ls-files --cached --others
--exclude-standard` lists, that is the tracked files plus the untracked files that no ignore rule covers.

#### Scenario: An untracked file that is not ignored
- **GIVEN** an untracked `notes.byml` at the repository root (no `.gitignore` rule covers `.byml`)
- **WHEN** `python tools/check_content.py` runs from the repository root
- **THEN** it prints `notes.byml: blocked file type .byml` and exits 1

#### Scenario: Files under ignored folders
- **WHEN** extracted files sit under `build/`
- **THEN** they are not listed and not checked

### Requirement: Staged mode
Run from the repository root with `--staged`, `tools/check_content.py` MUST check the paths
`git diff --cached --name-only --diff-filter=ACMR` lists, that is the added, copied, modified and renamed paths of the
index, reading each file's content from the working tree.

#### Scenario: A staged deletion
- **WHEN** the only staged change deletes a file
- **THEN** that path is not checked and the exit status is 0

#### Scenario: A staged new file
- **WHEN** a new file is staged
- **THEN** its name, extension, size and working-tree content are checked

### Requirement: Problem lines and closing text
When it found a problem, `tools/check_content.py` MUST print one line `<path>: <problem>` per problem, then an empty
line and the lines `Game content, keys and generated game code never go into the repository.` and
`See CONTRIBUTING.md.`

#### Scenario: One bad file
- **WHEN** one staged file has two problems
- **THEN** two `<path>: <problem>` lines are printed, then an empty line and the two closing lines

#### Scenario: Clean tree
- **WHEN** git lists the files and no listed file has a problem
- **THEN** nothing is printed

### Requirement: Exit status of the content check
After git listed the files, `tools/check_content.py` MUST exit with status 1 when it printed a problem and with
status 0 when no listed file had a problem.

#### Scenario: One bad file
- **WHEN** one listed file has a blocked extension
- **THEN** the exit status is 1

#### Scenario: Clean tree
- **WHEN** no listed file has a problem
- **THEN** the exit status is 0

### Requirement: Git failure stops the content check
When the git command that lists the files fails, `tools/check_content.py` MUST stop with a Python traceback of
`subprocess.CalledProcessError` and exit status 1, before it checks any file.

#### Scenario: Outside a git working tree
- **WHEN** the check runs in a folder that is not in a git working tree
- **THEN** stderr has a `CalledProcessError` traceback, no `<path>: <problem>` line is printed and the exit status is 1

### Requirement: Content check needs no installed packages
`tools/check_content.py` MUST import only modules of the Python standard library and load under Python 3.9 or newer
(its `list[Path]` return annotation is evaluated when the module loads).

#### Scenario: Plain Python
- **WHEN** a Python 3.9 or newer with no third-party packages runs `python tools/check_content.py` from the root of a clean checkout
- **THEN** the check runs to its end and exits 0

### Requirement: Pre-commit hook
`.githooks/pre-commit` MUST run `python tools/check_content.py --staged` and end with that command's exit status, so
that when git runs the hook (a clone that set `git config core.hooksPath .githooks`, a commit without `--no-verify`)
a non-zero status stops the commit.

#### Scenario: Hook run with a key staged
- **GIVEN** git runs `.githooks/pre-commit` for a commit
- **WHEN** a staged file holds a prod.keys line
- **THEN** the check prints the problem, the hook exits 1 and the commit is not created

#### Scenario: Hook not enabled
- **GIVEN** a clone that never set `core.hooksPath`
- **WHEN** a commit is made with a staged `.bfres` file
- **THEN** `tools/check_content.py` does not run and prints nothing

### Requirement: Content guard in CI
The `Content guard` workflow MUST run `python tools/check_content.py` without arguments under Python 3.12 on
`ubuntu-latest` for each push and each pull request, so that a problem fails its `check` job.

#### Scenario: A pull request adds a blocked file
- **WHEN** a pull request adds a `.bfres` file
- **THEN** the `check` job of `Content guard` fails and its log has the check's `<path>: blocked file type .bfres` line

### Requirement: Game inputs and derived folders are ignored
`.gitignore` MUST ignore the folders `/game/`, `/build/` and `/generated/` at the repository root and the files with
the extensions `.xci`, `.xcz`, `.nsp`, `.nsz`, `.nca`, `.ncz`, `.tik`, `.keys`, `.nso`, `.npdm`, `.zs`, `.pack`,
`.sarc`, `.bfres`, `.bntx`, `.bnsh` and `.webm` anywhere in the tree.

#### Scenario: Files under build
- **WHEN** a file is written under `build/` at the repository root
- **THEN** `git check-ignore` names the `/build/` rule for it and `git status` does not show it

#### Scenario: A keys file dropped in a source folder
- **WHEN** a `prod.keys` file is placed in `tools/`
- **THEN** git does not list it as untracked

### Requirement: Local configuration is ignored
`.gitignore` MUST ignore `/config.local.toml`, `/refs/`, `/toolchain/`, `/.venv/` and `/.venv-py314/` at the
repository root.

#### Scenario: Personal config created from the example
- **WHEN** a contributor copies `config.example.toml` to `config.local.toml` and fills in the paths
- **THEN** `git status` does not show `config.local.toml`

### Requirement: Generated files carry the marker
The generated C chunk and function-table files of `recomp/gen.py`, the module glue that `tools/build_game.py` writes
and the `romfs_config.h` of `tools/romfs_index.py` MUST have `GENERATED_MARKER`, imported from
`tools/check_content.py`, in their first line.

#### Scenario: A generated chunk copied into the tree
- **WHEN** a chunk of at most 1 MiB from `generated/<version>` is copied into a tracked folder and staged
- **THEN** `tools/check_content.py --staged` reports `generated from game code` for it

#### Scenario: Module glue
- **WHEN** `tools/build_game.py` writes the module glue `modules.c`
- **THEN** its first line contains `GENERATED_MARKER`

## Open Questions
- The docstring of `tools/check_content.py` says that without arguments it checks "every tracked file", and
  CONTRIBUTING.md says CI runs it; `list_files` also includes untracked files that are not ignored. In CI the checkout
  has no untracked files, so the two differ only on a local run. Is the docstring meant to say so?
- `--staged` checks the working-tree content of each staged path (`problems_for` reads `path.read_bytes()`), not the
  staged blob. A file staged with a key line and then cleaned in the working tree passes the hook and still commits the
  key. Should the staged mode read the index (`git show :<path>`)?
- `KEY_LINE` needs a name containing `key`, `kek` or `seed`. Lines of a `title.keys` file (`<rights id> = <key>`, the
  format `merge_update_romfs` in `tools/extract.py` writes) have a hex rights id as the name and are not matched; only
  the `.keys` extension catches such a file. Is a hex-named line meant to be caught too?
- CONTRIBUTING.md "The one hard rule" names compiled binaries, shaders, shader caches, fonts, audio and movies, but
  `BLOCKED_SUFFIXES` has no `.exe`, `.dll`, `.spv`, cache, `.ttf`/`.otf` or common audio types; a file under 1 MiB of
  those types passes the check, and only `.gitignore` (binaries) or review stops it. The repository itself tracks
  `runtime/ui/fonts/Roboto-Medium.ttf` (listed in THIRD_PARTY_NOTICES.md). Is the narrower check intended?
- A relative `[work] dir` other than `build` (for example `work`) places extracted files and logs inside the checkout,
  where no `.gitignore` rule covers them; the check then flags them only by type, size or content. Should the docs or
  the tools require the work folder under `build/` or outside the checkout?
- `list_files` takes `git diff --cached --name-only` paths, which git prints relative to the repository root, and
  `git ls-files` paths, which are relative to the current folder and limited to it; `problems_for` resolves both
  against the current folder. Run from a subfolder, `--staged` finds no file on disk and checks names and extensions
  only, and the mode without arguments checks only that subfolder. The hook and CI run from the root; should the
  check change to the root itself (`git rev-parse --show-toplevel`)?
- `.githooks/pre-commit` runs `python` from PATH; on a system with only `python3` the hook cannot start and the commit
  is refused. Is that intended?
- `.githooks/pre-commit` is tracked with mode 100644 (not executable). Git skips a hook file it cannot execute, so on a
  checkout that keeps file modes (Linux, macOS) the hook may not run even with `core.hooksPath` set. Should the file
  be tracked as 100755?
- `KEY_LINE` uses `\s`, which also matches line breaks, so a name, `=` and hex value spread over several lines also
  match. Is a match only within one line intended?
