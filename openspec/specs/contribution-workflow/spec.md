# contribution-workflow Specification

## Purpose
How a change reaches the project: the pull request rules CONTRIBUTING.md states as hard rules (target branch,
licences of copied code with THIRD_PARTY_NOTICES.md, commit messages), the pull request template, the issue forms,
the test runner `tests/run_all.py` and its quick set, the task worktrees of `tools/worktree.py`, and the upstream
checkouts of `tools/fetch_refs.sh`. What may be tracked and the content check are `content-boundary`'s, the
performance measurements a pull request carries are `frame-rate-and-performance`'s, what each test checks belongs to
the capability of the code it tests, and the factory gate that runs the quick set is `factory`'s.

## Requirements

### Requirement: Pull requests target dev
A pull request MUST target the `dev` branch, and `main` receives `dev` only at a release.

#### Scenario: Opening a pull request
- **WHEN** a contributor opens a pull request
- **THEN** its base is `dev`, branched from and rebased on the current `dev`

#### Scenario: A pull request against main
- **WHEN** a pull request targets `main`
- **THEN** a maintainer retargets it to `dev` before review

### Requirement: Licences of copied code
Code copied from another project MUST come from a project under MIT, BSD, ISC, zlib or Apache-2.0, keep its original
header, and have a row in `THIRD_PARTY_NOTICES.md` naming the source, the commit, the licence and the files it went
into.

#### Scenario: Copying an MIT function
- **WHEN** a pull request copies a function from an MIT project
- **THEN** the copy keeps its header and `THIRD_PARTY_NOTICES.md` gains a row with the source commit and the target file

#### Scenario: GPL source
- **WHEN** the behaviour to match lives in a GPL project such as yuzu or suyu
- **THEN** that code is read for behaviour and the pull request contains code written for this project, not a copy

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
- **THEN** the description starts from the seven sections and a hidden comment naming `dev` as the target branch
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
- **THEN** the first text block says not to attach or link game files, keys, firmware or builds

### Requirement: Quick set of run_all
`python tests/run_all.py` without `--all` MUST report each listed test whose needs include one of `exefs`, `exe`,
`romfs`, `embed` or `gui` as SKIP with the note `needs <needs>: <why> (--all)`, and run the others whose script is
on the branch and whose needs are met.

#### Scenario: Default run
- **WHEN** `python tests/run_all.py` runs on a machine with clang and Ninja
- **THEN** the tests without needs and those needing only `cc` or `ninja` run, for example `ncz_test`, `flags_check`
  and `diff/simd`
- **AND** `diff/lift`, `diff/func`, `jumptables_check`, `mods_romfs_check`, `installer_e2e` and `installer_gui_test`
  are SKIP with `(--all)` in the note

### Requirement: Full run with game files
`python tests/run_all.py --all` MUST also run the tests that need an unpacked ExeFS, a built executable, an extracted
RomFS or the embeddable Python when those are found, while a test that needs `gui` stays SKIP with the note
`drives a window; run it by hand on a desktop session`.

#### Scenario: Full run on a machine with an extracted 1.4.3
- **GIVEN** an unpacked 1.4.3 ExeFS and clang are present
- **WHEN** `python tests/run_all.py --all` runs
- **THEN** `diff/lift`, `diff/func` and `jumptables_check` run with `--exefs` set to that folder
- **AND** `installer_gui_test` is SKIP

### Requirement: Unmet needs are SKIP
`tests/run_all.py` MUST report a test whose need cannot be met on the machine as SKIP with the reason, not as a
failure, using the reasons `no clang (MSYS2 UCRT64 on Windows)`, `no Ninja on PATH or in MSYS2 UCRT64`,
`no unpacked exefs (run tools/extract.py)`, `no built build/v143/totk` (with `.exe` on Windows),
`no extracted romfs index (run tools/extract.py)` and `no build/py314-embed (tools/make_release.py makes it)`.

#### Scenario: No compiler
- **GIVEN** no `CC` variable, no MSYS2 UCRT64 clang and no `clang` on PATH
- **WHEN** the quick set runs
- **THEN** `flags_check`, `excl_mt` and the other `cc` tests are SKIP with `no clang (MSYS2 UCRT64 on Windows)`
- **AND** they do not count as failed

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
- **WHEN** `.venv` and `.venv-py314` exist in the checkout
- **THEN** `ncz_test` and `installer_test` run under `.venv-py314` and `spin_waits_test` under `.venv`

#### Scenario: No .venv-py314
- **WHEN** `.venv-py314` does not exist
- **THEN** the tests declared for it run under the interpreter that started run_all

### Requirement: Executable lookup of run_all
For the `exe` need, `tests/run_all.py` MUST use `build/v143/totk.exe` (`totk` off Windows) when it exists, else the
most recently modified `build/v143-*/totk.exe`.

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
- **WHEN** a test runs for more than 1800 seconds in a run without `--timeout`
- **THEN** it is FAIL with `timed out after 1800s` and counts as failed

### Requirement: Result lines and exit status of run_all
After running the selected tests, `tests/run_all.py` MUST print one line per test with PASS, FAIL or SKIP, a summary
`<n> passed, <n> failed, <n> skipped`, a line `failed: <names>` when any failed, and exit with status 1 when any test
failed and 0 when none did.

#### Scenario: One failure
- **WHEN** one test exits with status 3
- **THEN** its line is FAIL with the note `exit 3`, followed by the last 12 lines of its output
- **AND** the summary counts it, `failed: <name>` follows and the exit status is 1

#### Scenario: Skips only
- **WHEN** no test failed and some were SKIP
- **THEN** the exit status is 0

### Requirement: Test selection
With `--only <a,b>`, `tests/run_all.py` MUST run the named tests in the given order, and exit with status 2 and the
message `unknown test(s): <names>` on standard error when a name is not in its table.

#### Scenario: Two named tests
- **WHEN** `python tests/run_all.py --only ncz_test,spin_waits_test` runs
- **THEN** only those two tests run, `ncz_test` first

#### Scenario: Typo in --only
- **WHEN** `python tests/run_all.py --only ncz_tset` runs
- **THEN** it prints `unknown test(s): ncz_tset` and exits with status 2 before running any test

### Requirement: Test listing
With `--list`, `tests/run_all.py` MUST print each test of its table with its environment, needs and reason and exit
with status 0 without running a test.

#### Scenario: Listing
- **WHEN** `python tests/run_all.py --list` runs
- **THEN** it prints each test with its environment, needs and reason and exits with status 0

### Requirement: run_all needs no installed packages
`tests/run_all.py` MUST import only modules of the Python standard library, `tomllib` among them, so it starts under
any Python 3.11 or later before a project environment is trusted.

#### Scenario: Plain Python
- **WHEN** run_all is started with a Python 3.12 that has no third-party packages
- **THEN** it starts and runs each test under the environment that test declares, or under itself when that
  environment has no interpreter

### Requirement: Task worktree creation
`python tools/worktree.py new <tag>` MUST create the worktree `.worktrees/<tag>` of the main checkout on a new branch
`task/<tag>` from `--base` (default `main`), link the main checkout's `build`, `generated`, `refs`, `toolchain`,
`.venv`, `.venv-py314`, `game`, `.claude` and `notes` folders and hard-link `config.local.toml` and `CLAUDE.local.md`
where they exist, and print the worktree path.

#### Scenario: New task
- **WHEN** `python tools/worktree.py new fix-1` runs in a checkout that has `build/` and `config.local.toml`
- **THEN** `.worktrees/fix-1` exists on branch `task/fix-1`, its `build` is a junction (a symlink off Windows) to the
  main checkout's `build`, and its `config.local.toml` is the same file as the main one

#### Scenario: Bad or existing tag
- **WHEN** the tag does not match `[A-Za-z0-9][A-Za-z0-9._-]*` or `.worktrees/<tag>` exists
- **THEN** the tool exits with an error message and creates nothing

### Requirement: Task worktree removal
`python tools/worktree.py remove <tag>` MUST refuse a worktree with uncommitted changes unless `--force` is given,
remove the links before git deletes the worktree, and refuse `--delete-branch` for a branch not merged into `main`
unless `--force` is given.

#### Scenario: Removing a finished task
- **WHEN** `remove fix-1 --delete-branch` runs on a clean worktree whose branch is merged into `main`
- **THEN** the links are dropped, the worktree is removed, branch `task/fix-1` is deleted
- **AND** the main checkout's `build` and `config.local.toml` keep their content

#### Scenario: Dirty worktree
- **WHEN** `remove fix-1` runs on a worktree with uncommitted changes and without `--force`
- **THEN** it exits with `has uncommitted changes; commit them or pass --force` in the message and removes nothing

### Requirement: Task worktree listing
`python tools/worktree.py list` MUST print each worktree of the repository with its path, branch, the number of
commits it is ahead of and behind `main` (`?` for both when git cannot compare it with `main`), and `dirty` or
`clean`.

#### Scenario: Listing worktrees
- **WHEN** one task worktree exists besides the main checkout
- **THEN** two lines are printed, each like `<path>  <branch>  ahead <n> behind <n>  clean`

### Requirement: Upstream reference checkouts
`tools/fetch_refs.sh` MUST check out each upstream project it names into `refs/<name>` of the repository at its
pinned commit, as a shallow fetch of that commit unless the project is marked `history`, and set
`refs/remotes/origin/HEAD` of that checkout to the pinned commit.

#### Scenario: First run
- **WHEN** `tools/fetch_refs.sh` runs from any directory in a clone without `refs/`
- **THEN** `refs/` gets one checkout per named project at its pinned commit, and the script prints `<name>: <commit>`
  for each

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
