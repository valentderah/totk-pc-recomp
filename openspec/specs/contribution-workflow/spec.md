# contribution-workflow Specification

## Purpose
How a change reaches the project: the pull request rules CONTRIBUTING.md states as hard rules (target branch,
licences of copied code with THIRD_PARTY_NOTICES.md, commit messages), the pull request template, the issue forms,
the test runner `tests/run_all.py` and which tests its default quick set runs, the task worktrees of
`tools/worktree.py`, and the upstream checkouts of `tools/fetch_refs.sh`. What may be tracked and the content check
are `content-boundary`'s, the performance measurements a pull request carries are `frame-rate-and-performance`'s,
what each test checks belongs to the capability of the code it tests, and the factory gate that runs the quick set is
`factory`'s.

## Requirements

### Requirement: Pull requests target dev
A pull request MUST target the `dev` branch and be branched from and rebased on the current `dev`.

#### Scenario: Opening a pull request
- **WHEN** a contributor opens a pull request
- **THEN** its base branch is `dev`
- **AND** the tip of `dev` at that moment is an ancestor of its head commit

### Requirement: Licences of copied code
Code copied from another project MUST come from a project under MIT, BSD, ISC, zlib or Apache-2.0, keep its original
header, and have a row in `THIRD_PARTY_NOTICES.md` naming the source, the commit, the licence and the files it went
into.

#### Scenario: Copying an MIT function
- **WHEN** a pull request copies a function from an MIT project
- **THEN** the copy keeps its header and `THIRD_PARTY_NOTICES.md` gains a row with the source commit and the target file

#### Scenario: Licence column of a new row
- **WHEN** a pull request adds a row for copied code to `THIRD_PARTY_NOTICES.md`
- **THEN** the row's License column is one of MIT, BSD, ISC, zlib or Apache-2.0

### Requirement: Commit messages
A commit message subject MUST be a plain English sentence without a type prefix such as `feat:` or `fix:`, and a
commit that works on an issue ends its subject with the issue numbers in parentheses.

#### Scenario: A commit for an issue
- **WHEN** a commit works on issues 998 and 536
- **THEN** its subject reads like `Render the handheld scene at the asked size on 1.4.3 (#998, #536)` and has no prefix

### Requirement: Pull request template
`.github/pull_request_template.md` MUST give a new pull request the sections Problem, Change, Where it reproduces,
Proof, Checks run, Measurements and Not run, with the unchecked items `python tools/check_content.py --staged` and
`totk.exe --selftest` under Checks run.

#### Scenario: New pull request on GitHub
- **WHEN** a contributor opens a pull request in the web interface
- **THEN** the description starts with a hidden comment naming `dev` as the target branch, followed by the seven
  sections
- **AND** the Checks run section asks for the matching rows of CONTRIBUTING.md "Checks by what you changed" with their
  results

### Requirement: Issues go through the forms
The issue chooser MUST offer the issue forms without a blank issue, with a link that sends questions about
installing, updating and configuring to the repository's Discussions.

#### Scenario: Opening an issue
- **WHEN** a user clicks New issue
- **THEN** the choices are the forms Crash, Graphics glitch, Performance, Other bug and Feature request, plus the
  Discussions link for questions

### Requirement: Required fields of the bug forms
The Crash, Graphics glitch, Performance and Other bug forms MUST require the confirmation that pinned and existing
issues were searched, the version from the settings menu title line, the system info, the mods and cheats in use, and
the log.

#### Scenario: Submitting a crash without a log
- **WHEN** a user leaves the Log field of the Crash form empty
- **THEN** GitHub does not submit the issue

#### Scenario: Graphics glitch
- **WHEN** a user files a Graphics glitch
- **THEN** a screenshot or video and a description of what looks wrong are also required

### Requirement: Feature request form
The Feature request form MUST require the confirmation that open and closed issues and the README's Planned section
were searched, and a text saying what is wanted and why.

#### Scenario: Filing a feature request
- **WHEN** a user files a Feature request with the description empty
- **THEN** GitHub does not submit it

### Requirement: Issue form labels
Each issue form MUST label the new issue by kind: Crash with `bug` and `crash`, Graphics glitch with `bug` and
`graphics`, Performance with `performance`, Other bug with `bug`, and Feature request with `enhancement`.

#### Scenario: A performance report
- **WHEN** a user submits the Performance form
- **THEN** the issue carries the `performance` label

### Requirement: Game files in bug reports
The four bug forms MUST tell the reporter that issues attaching or linking game files, keys, firmware or builds are
closed.

#### Scenario: Reading the form
- **WHEN** a user opens any of the Crash, Graphics glitch, Performance or Other bug forms
- **THEN** the form's opening text block says not to attach or link game files, keys, firmware or builds, and that
  issues that do are closed

### Requirement: Quick set of run_all
The quick set, `python tests/run_all.py` without `--all`, MUST leave out every listed test with a need among `exefs`,
`exe`, `romfs`, `embed` and `gui`, reporting it as SKIP with the note `needs <needs>: <why> (--all)`, and keep the
tests with no need or only `cc` or `ninja`.

#### Scenario: Default run
- **GIVEN** a compiler and Ninja that run_all finds
- **WHEN** `python tests/run_all.py` runs
- **THEN** tests without needs and those needing only `cc` or `ninja` run, for example `ncz_test`, `flags_check`,
  `romfs_shapes_check` and `diff/simd`
- **AND** `diff/lift`, `diff/func`, `jumptables_check`, `mods_romfs_check`, `installer_e2e` and `installer_gui_test`
  are SKIP with `(--all)` at the end of the note

#### Scenario: Compiler tests without a compiler
- **GIVEN** no compiler that run_all finds
- **WHEN** `python tests/run_all.py` runs
- **THEN** `romfs_shapes_check`, `flags_check` and the other `cc` tests are SKIP, so the quick set holds them only on a
  machine with a compiler

### Requirement: Full run with game files
`python tests/run_all.py --all` MUST also run the tests that need an unpacked ExeFS, a built executable, an extracted
RomFS or the embeddable Python when run_all finds them.

#### Scenario: Full run on a machine with an extracted 1.4.3
- **GIVEN** an unpacked 1.4.3 ExeFS where run_all looks for it, and a compiler it finds
- **WHEN** `python tests/run_all.py --all` runs
- **THEN** `diff/lift`, `diff/func` and `jumptables_check` run with `--exefs` set to that folder

### Requirement: Window tests are not run
`tests/run_all.py` MUST NOT run a test that needs `gui`, with or without `--all`.

#### Scenario: Installer window test under --all
- **WHEN** `python tests/run_all.py --all` runs
- **THEN** `installer_gui_test` is SKIP with the note `drives a window; run it by hand on a desktop session`

### Requirement: Unmet needs are SKIP
`tests/run_all.py` MUST report a test with a need it cannot meet on the machine as SKIP, with the reasons of all its
unmet needs joined by a semicolon as the note, and not count it as failed.

#### Scenario: No compiler
- **GIVEN** no `CC` variable, no MSYS2 UCRT64 clang on Windows and no `clang` on PATH
- **WHEN** the quick set runs
- **THEN** `flags_check` and `excl_mt` are SKIP with `no clang (MSYS2 UCRT64 on Windows)`
- **AND** they do not count as failed

#### Scenario: No ExeFS
- **GIVEN** no unpacked 1.4.3 ExeFS where run_all looks for it
- **WHEN** `python tests/run_all.py --all --only jumptables_check` runs
- **THEN** `jumptables_check` is SKIP with `no unpacked exefs (run tools/extract.py)` and the exit status is 0

#### Scenario: Two unmet needs
- **GIVEN** Windows, no built `totk.exe` and no extracted RomFS that run_all finds
- **WHEN** `python tests/run_all.py --all --only mods_romfs_check` runs
- **THEN** the note names both `no built build/v143/totk.exe` and `no extracted romfs index (run tools/extract.py)`

### Requirement: Tests missing on the branch
`tests/run_all.py` MUST report a listed test whose script is not under `tests/` as SKIP with the note
`not on this branch`.

#### Scenario: Older branch
- **WHEN** run_all runs on a branch where `tests/pgo_test.py` does not exist
- **THEN** `pgo_test` is SKIP with `not on this branch`

### Requirement: Compiler lookup of run_all
For the `cc` need, `tests/run_all.py` MUST use the program named by the `CC` variable when it is set (SKIP when it is
not found), else `C:\msys64\ucrt64\bin\clang.exe` on Windows when it exists, else `clang` from PATH.

#### Scenario: CC names a missing program
- **WHEN** `CC` is set to a name that is not on PATH
- **THEN** the `cc` tests are SKIP, even when MSYS2 clang exists

#### Scenario: A test that takes the compiler as an argument
- **WHEN** `cheats_vm_check` runs
- **THEN** it gets `--cc` with the path of the compiler found

### Requirement: Interpreter per test
`tests/run_all.py` MUST run each test with the Python of the environment the test declares (`.venv`, `.venv-py314`,
or the base interpreter for `system`), and with the Python running run_all when that environment folder has no
interpreter.

#### Scenario: Both environments present
- **GIVEN** `.venv` and `.venv-py314` in the checkout, each with its interpreter
- **WHEN** run_all runs the quick set
- **THEN** `ncz_test` and `installer_test` run under `.venv-py314` and `spin_waits_test` under `.venv`

#### Scenario: No .venv-py314
- **WHEN** `.venv-py314` has no interpreter
- **THEN** the tests declared for it run under the interpreter that started run_all

### Requirement: Executable lookup of run_all
For the `exe` need, `tests/run_all.py` MUST use `build/v143/totk.exe` (`totk` off Windows) when it exists, else the
most recently modified `build/v143-*/totk.exe` (`totk` off Windows).

#### Scenario: Only a variant build
- **GIVEN** on Windows only `build/v143-heropath/totk.exe` exists and an extracted RomFS is found
- **WHEN** `python tests/run_all.py --all` runs
- **THEN** `mods_romfs_check` gets `--exe` set to that file

### Requirement: ExeFS lookup of run_all
For the `exefs` need, `tests/run_all.py` MUST use the first of `<work>/exefs-v143`, `<work>/extracted/v143/exefs`
and `build/extracted/v143/exefs` that contains a file `main`, where `<work>` is the `[work]` `dir` of
`config.local.toml` or `build`.

#### Scenario: Default extraction
- **WHEN** `tools/extract.py` wrote `build/extracted/v143/exefs/main`
- **THEN** the `exefs` tests get that folder

### Requirement: Per-test timeout
`tests/run_all.py` MUST stop a test that runs longer than `--timeout` seconds (default 1800) and report it as FAIL
with the note `timed out after <n>s`.

#### Scenario: A hanging test
- **WHEN** `--timeout 5` is given and a test does not exit within 5 seconds
- **THEN** its line is FAIL with `timed out after 5s` and it counts as failed

### Requirement: Result lines of run_all
After running the selected tests, `tests/run_all.py` MUST print one line per test with PASS, FAIL or SKIP and its
note, then a summary `<n> passed, <n> failed, <n> skipped`, and a line `failed: <names>` when any test failed.

#### Scenario: One failure
- **WHEN** one test exits with status 3
- **THEN** its line is FAIL with the note `exit 3`, followed by the last 12 lines of its output
- **AND** the summary counts it and `failed: <name>` follows

### Requirement: Exit status of run_all
After running the selected tests, `tests/run_all.py` MUST exit with status 1 when at least one test is FAIL and with
status 0 when none is.

#### Scenario: Skips only
- **WHEN** no test failed and some were SKIP
- **THEN** the exit status is 0

#### Scenario: A failure
- **WHEN** one test is FAIL
- **THEN** the exit status is 1

### Requirement: Test selection
With `--only <a,b>`, `tests/run_all.py` MUST run only the named tests, in the given order.

#### Scenario: Two named tests
- **WHEN** `python tests/run_all.py --only ncz_test,spin_waits_test` runs
- **THEN** only those two tests run, `ncz_test` first

### Requirement: Unknown test names
`tests/run_all.py` MUST exit with status 2 before running any test, printing `unknown test(s): <names>` on standard
error, when a name given to `--only` is not in its table.

#### Scenario: Typo in --only
- **WHEN** `python tests/run_all.py --only ncz_tset` runs
- **THEN** it prints `unknown test(s): ncz_tset` on standard error and exits with status 2 without running a test

### Requirement: Test listing
With `--list`, `tests/run_all.py` MUST print each test of its table with its environment, needs and reason and exit
with status 0 without running a test.

#### Scenario: Listing
- **WHEN** `python tests/run_all.py --list` runs
- **THEN** it prints one line per table entry, for example `ncz_test` with `.venv-py314` and `-` for no needs
- **AND** it exits with status 0 and starts no test

### Requirement: run_all needs no installed packages
`tests/run_all.py` MUST import only modules of the Python standard library, `tomllib` among them, so it starts under
any Python 3.11 or later without third-party packages.

#### Scenario: Plain Python
- **WHEN** `tests/run_all.py --list` is started with a Python 3.12 that has no third-party packages
- **THEN** it prints the table and exits with status 0

### Requirement: Task worktree creation
`python tools/worktree.py new <tag>` MUST add the git worktree `.worktrees/<tag>` of the main checkout on a new branch
`task/<tag>` from `--base` (default `main`) and print the worktree path.

#### Scenario: New task
- **WHEN** `python tools/worktree.py new fix-1` runs
- **THEN** `.worktrees/fix-1` exists on branch `task/fix-1`, started from `main`, and its path is printed

### Requirement: Task worktree data links
`tools/worktree.py new` MUST link each of the main checkout's `build`, `generated`, `refs`, `toolchain`, `.venv`,
`.venv-py314`, `game`, `.claude` and `notes` folders that exists into the new worktree, and hard-link its
`config.local.toml` and `CLAUDE.local.md` where they exist.

#### Scenario: Linked build and config
- **WHEN** `python tools/worktree.py new fix-1` runs in a checkout that has `build/` and `config.local.toml`
- **THEN** the worktree's `build` is a junction (a symlink off Windows) to the main checkout's `build`
- **AND** its `config.local.toml` is the same file as the main one

### Requirement: Task worktree tag check
`tools/worktree.py new` MUST exit with an error message and create nothing when the tag does not match
`[A-Za-z0-9][A-Za-z0-9._-]*` or `.worktrees/<tag>` already exists.

#### Scenario: Bad tag
- **WHEN** `python tools/worktree.py new ../x` runs
- **THEN** it exits with `bad tag '../x'` and no worktree or branch is created

#### Scenario: Existing tag
- **WHEN** `.worktrees/fix-1` exists and `new fix-1` runs
- **THEN** it exits with a message ending in `exists` and changes nothing

### Requirement: Dirty task worktrees are kept
`python tools/worktree.py remove <tag>` MUST refuse to remove a worktree with uncommitted changes unless `--force` is
given.

#### Scenario: Dirty worktree
- **WHEN** `remove fix-1` runs on a worktree with uncommitted changes and without `--force`
- **THEN** it exits with `has uncommitted changes; commit them or pass --force` in the message and removes nothing

### Requirement: Unmerged task branches are kept
`python tools/worktree.py remove <tag> --delete-branch` MUST refuse, before removing anything, when `task/<tag>` is
not merged into `main`, unless `--force` is given.

#### Scenario: Unmerged branch
- **WHEN** `remove fix-1 --delete-branch` runs without `--force` and `task/fix-1` has commits not in `main`
- **THEN** it exits with `task/fix-1 is not merged into main; pass --force to delete it anyway` and removes nothing

### Requirement: Task worktree removal keeps the linked data
`python tools/worktree.py remove <tag>` MUST drop the worktree's data links before git deletes the worktree, so the
main checkout's linked folders and files keep their content (Python 3.12 or later, for `os.path.isjunction`).

#### Scenario: Removing a finished task
- **WHEN** `remove fix-1 --delete-branch` runs on a clean worktree whose branch is merged into `main`
- **THEN** the worktree is removed and branch `task/fix-1` is deleted
- **AND** the main checkout's `build` and `config.local.toml` keep their content

### Requirement: Task worktree listing
`python tools/worktree.py list` MUST print each worktree of the repository with its path, branch, the number of
commits it is ahead of and behind `main` (`?` for both when git cannot compare it with `main`), and `dirty` or
`clean`.

#### Scenario: A task worktree with work in progress
- **GIVEN** a task worktree one commit ahead of `main` with an uncommitted change
- **WHEN** `python tools/worktree.py list` runs
- **THEN** its line names its path and `task/<tag>`, ahead 1, behind 0, and `dirty`

#### Scenario: No main branch
- **GIVEN** a repository without a `main` branch
- **WHEN** `python tools/worktree.py list` runs
- **THEN** ahead and behind are `?` on each line

### Requirement: Upstream reference checkouts
`tools/fetch_refs.sh`, run by a POSIX `sh`, MUST check out each upstream project it names into `refs/<name>` of the
repository at its pinned commit and set `refs/remotes/origin/HEAD` of that checkout to the pinned commit.

#### Scenario: First run
- **WHEN** `tools/fetch_refs.sh` runs from any directory in a clone without `refs/`
- **THEN** `refs/` gets one checkout per named project at its pinned commit, and the script prints `<name>: <commit>`
  for each

### Requirement: Shallow and full reference history
`tools/fetch_refs.sh` MUST fetch a project marked `history` with all ancestors of its pinned commit, and every other
project as a depth-1 fetch of the pinned commit.

#### Scenario: Shallow and full checkouts
- **WHEN** `tools/fetch_refs.sh` has run
- **THEN** `refs/MacNativeGames` is not a shallow repository and `refs/LASRecomp` is

### Requirement: Current reference checkouts are kept
`tools/fetch_refs.sh` MUST leave a checkout alone when its HEAD and `origin/HEAD` are the pinned commit (and, for a
`history` project, it is not shallow), and otherwise delete `refs/<name>` and fetch the pinned commit again.

#### Scenario: Already current
- **WHEN** a checkout's HEAD and `origin/HEAD` are the pinned commit (and it is not shallow, for a `history` project)
- **THEN** it prints `<name>: up to date` and leaves that checkout alone

#### Scenario: Checkout at another commit
- **WHEN** a checkout's HEAD differs from the pinned commit
- **THEN** the script deletes `refs/<name>` and fetches the pinned commit again

## Open Questions
- `tools/worktree.py` uses `main` as the default `--base` and as the branch for `list` (ahead/behind) and for the
  `--delete-branch` merged check (`MAIN_BRANCH`, `cmd_new`, `cmd_list`, `cmd_remove`), while CONTRIBUTING.md
  "Branch" and docs/pr-review-kit/01-rules.md section 6 say task branches start from a fresh `dev` and merge into
  `dev`. A later commit on `dev` ("Task worktrees branch from dev by default") changes this; until then, a task
  worktree made with defaults on this branch starts from `main`.
- The docstring of `tests/run_all.py` says the exit status is 0 or 1; `main` also exits with 2 for an unknown
  `--only` name.
- The docstring of `tests/run_all.py` says a need that cannot be met is SKIP and never a failure, but a missing
  environment is not a need: `interp` falls back to the running interpreter, so a test declared for `.venv` (which may
  need `unicorn`) can FAIL on an import instead of being SKIP.
- `load_work_dir` in `tests/run_all.py` returns a relative `[work] dir` as given, so it resolves against the current
  directory, while `work_dir` in `tools/build_game.py` and `main` in `tools/extract.py` resolve it against the
  repository root. Started from another directory with a relative work dir, run_all can miss the ExeFS.
- `find_romfs` in `tests/run_all.py` looks for `<work>/romfs/index.json`, but `tools/extract.py` writes
  `<work>/extracted/v<version>/romfs`; with a work folder other than `build`, only `build/build_gui.json` can point
  run_all at the RomFS. Is `<work>/romfs` meant to be `<work>/extracted/v143/romfs`?
- CONTRIBUTING.md "Before you start" and docs/pr-review-kit/01-rules.md tell feature authors to follow the designs in
  `docs/milestones/`, but `.gitignore` ignores `/docs/milestones/`, so contributors outside the maintainer's machine
  cannot read them.
- docs/pr-review-kit/01-rules.md "What a PR needs" lists four menu languages for player-visible text, CONTRIBUTING.md
  lists twelve; the catalog itself is `settings-ui`'s. Which list is current for review?
- THIRD_PARTY_NOTICES.md has a TOTK-Ultrawide row (GPL, data only, URL and licence version not recorded) and an SDL
  row with a release version and no commit, while CONTRIBUTING.md asks for a row with the source commit and allows no
  GPL copies. Are data-only rows and release versions accepted exceptions?
- The pull request template's "Where it reproduces" names game updates 1.2.1 and 1.4.3 only, while the project also
  supports 1.1.0 (`game-versions`).
