"""Compile the generated C for one game version and link it with the runtime into build/<version>/totk.exe.

Writes build/<version>/build.ninja and runs MSYS2 UCRT64 Ninja on it. Ninja keeps the build incremental: a chunk is
recompiled only when it, a header it includes or its flags change.

On Linux the same steps make build/<version>/totk with the clang, lld and ninja on PATH (or the clang and lld in --toolchain DIR/bin): the
runtime's *_sdl.* and platform/linux.c take the place of its *_win.*, platform/win32.c and totk.rc, the libraries are
the system's (Vulkan, SDL3, Opus, libvpx, zstd; libstdc++ static), and the executable finds a libSDL3.so.0 beside it
first (rpath $ORIGIN). docs/building.md lists the packages.

    .venv\\Scripts\\python tools\\build_game.py                     # generated/v121 -> build/v121/totk.exe
    .venv\\Scripts\\python tools\\build_game.py --modules subsdk0   # one module (links if it has no calls into others)
    .venv\\Scripts\\python tools\\build_game.py --jobs 8
    .venv\\Scripts\\python tools\\build_game.py --out build/v121-t2   # a separate build directory
    .venv\\Scripts\\python tools\\build_game.py --toolchain toolchain/llvm-mingw-<version>/llvm-mingw-<version>-ucrt-x86_64 \\
        --out build/v121-llvmmingw                                    # llvm-mingw instead of MSYS2 UCRT64

Every runtime/*.c is compiled. build/<version>/modules.c carries the layout, the linked function tables, the
expected SHA-256 of each ExeFS file (tools/data/expected-<display version>.json) and the default game paths
(--exefs, --romfs, --profile), which totk.exe uses unless its own command line names others. --exefs and --romfs
default to extracted/<version> in the work folder: the [work] dir of config.local.toml, where tools/extract.py writes
them, else build/. tools/romfs_index.py writes build/<version>/romfs-index.bin and romfs_config.h from the RomFS
directory's index.json (runtime/romfs.c reads the index next to totk.exe). Without that index.json the build stops:
the exe would stop at start. --no-romfs builds it anyway.

Private builds reuse the main build's objects. When --out differs from build/<version>, build_game.py hardlinks into
<out>/obj every generated object of build/<version> whose compile is provably the one ours would run, and compiles the
rest (main_objects): the main build.ninja has the same compiler, flags and rule, the main generated objects are up to
date (a dry run of its build.ninja), and every file the main compile read (its Ninja deps log: the .c, the runtime/ and
generated headers, the system headers) is byte-identical on our side and unchanged since the object was written, and
so is the compiler. --gen may name another generated C directory, such as a private lift of a patch: only the chunks
that differ from generated/<version> compile. A hardlink is a snapshot: clang and Ninja replace an object by renaming
a new file over it, so a later main rebuild leaves the linked copies alone. The build prints `reused N of M generated
objects ..., compiling K`, --verbose lists the K with the reason; when nothing can be reused (other flags, a stale main
build) it prints one line saying why. --full-build skips the check.

Object manifest. A flipped bit in an object written by an earlier build stays forever, because Ninja rebuilds an object
only when its inputs change, and forks hardlink the object into every private build. So each build dir keeps
obj/objects.sha256 (SHA-256, size and mtime of every object it compiled). After Ninja finishes and before the link,
build_game.py hashes the objects, compares each one whose size and mtime match its manifest entry, and records the
objects Ninja just rebuilt (new mtime). A mismatch deletes the object, Ninja recompiles it, and the build prints the
summary line. A fork checks the hardlinked generated objects against build/<version>/obj/objects.sha256 (read-only; a
bad shared object stops the fork and asks for a main build run, which recompiles it and breaks the shared inode).

Compile jobs share a memory budget (compile_budget: the smaller of MEM_BUDGET = 50 GiB, 80% of RAM and, on Windows,
80% of the memory free at the start) at JOB_MEM per job, so a big machine does not run out of memory on the largest
chunks, nor a small one already running a browser and the setup. Each phase reports its wall time and the peak memory
of its processes (Windows job object accounting: committed private bytes).

--ninja PATH names the Ninja to run; without MSYS2 the bin/ninja.exe of the release folder (tools/make_release.py) is used.
--portable (the setup's builds, installer/steps.py build_args) writes every path on the tools' drive relative to the
folder above tools/, through '..' where needed, so the install folder that holds the build kit, the generated C and the
build folder can move and the next build stays incremental (PORTABLE).
--toolchain DIR builds with an llvm-mingw tree (DIR/bin/clang.exe) instead of MSYS2 UCRT64 clang. Ninja still comes
from MSYS2. The libraries and headers MSYS2 supplies (Vulkan, SDL3, Opus, libvpx, VMA) then come from --deps DIR
(default toolchain/deps-mingw: include/, lib/ with the import libraries and libvpx.a, bin/ with the DLLs copied next to
totk.exe: SDL3.dll, libopus-0.dll and, when SDL3.dll comes from MSYS2, the libiconv-2.dll it imports, without which
the exe stops at start with 0xc000007b or a missing-DLL error), and the C++ runtime is libc++ from llvm-mingw. Such a build never reuses another build's generated objects.

Split build. --make-runtime-lib compiles only runtime/ into <out>/libtotkrt.a (what CI prebuilds). --runtime-lib PATH
then compiles only the generated C and the install-time files (modules.c and INSTALL_SIDE, which bake the player's
game hashes and version in) and links them with that library. The library holds no game-derived data.

Standard library only.
"""
import argparse
import ctypes
import ctypes.wintypes as wt   # the job-object structures below; importing it works on every OS
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

import check_isa
import hostmem
import romfs_index
from build_shaders import stale as stale_shaders
from check_content import GENERATED_MARKER

WIN = os.name == 'nt'
if not WIN:
    import resource
ROOT = Path(__file__).resolve().parent.parent
# In a git worktree (tools/worktree.py) build/ and generated/ are junctions into the main checkout, and resolve() follows
# them. MAIN_ROOT is where they land, so resolved paths still print and compare relative to a root.
MAIN_ROOT = (ROOT / 'build').resolve().parent
UCRT = Path(r'C:\msys64\ucrt64\bin')
EXE = 'totk.exe' if WIN else 'totk'
CONFIG_SOURCE = 'configurator/launch.c'
CONFIG_FLAGS = ['-O2', '-fuse-ld=lld', '-mwindows' if WIN else '-no-pie']


def on_path(name):
    """name on PATH, else a path that does not exist (the tool check below names it)."""
    found = shutil.which(name)
    return Path(found) if found else Path('/usr/bin') / name


CLANG = UCRT / 'clang.exe' if WIN else on_path('clang')
NINJA = UCRT / 'ninja.exe' if WIN else on_path('ninja')


def _renhdrum_dll():
    candidates = []
    if os.environ.get('RENHDRUM_DLL'):
        candidates.append(Path(os.environ['RENHDRUM_DLL']))
    candidates += [
        ROOT / 'bin' / 'renhdrum.dll',   # the release folder (tools/make_release.py)
        ROOT / 'runtime' / 'renhdrum.dll',
        ROOT / 'toolchain' / 'deps-mingw' / 'bin' / 'renhdrum.dll',
        ROOT.parent.parent / 'RenHDrum' / 'target' / 'release' / 'renhdrum.dll',
        UCRT / 'renhdrum.dll',
    ]
    for p in candidates:
        if p.is_file():
            return p
    return None


def _renhdrum_so():
    name = 'librenhdrum-linux-x64.so'
    candidates = []
    for env_key in ('RENHDRUM_SO', 'RENHDRUM_DLL'):
        if os.environ.get(env_key):
            candidates.append(Path(os.environ[env_key]))
    candidates += [
        ROOT / 'bin' / name,
        ROOT / 'runtime' / name,
        ROOT.parent.parent / 'RenHDrum' / 'target' / 'release' / name,
    ]
    for p in candidates:
        if p.is_file():
            return p
    return None


_RH_DLL = _renhdrum_dll() if WIN else _renhdrum_so()
SDL3_DLLS = (
    [UCRT / 'SDL3.dll', UCRT / 'libiconv-2.dll', UCRT / 'libopus-0.dll', *([_RH_DLL] if _RH_DLL else [])]
    if WIN else ([_RH_DLL] if _RH_DLL else [])
)

# Flags for generated code as LAS Recomp builds it (Makefile GENFLAGS, Windows), plus -march for the FP/SIMD lowering.
# --cpu v2 replaces the level for CPUs without AVX2/FMA; runtime/fma.c then supplies the correctly rounded fma the
# lowering needs (runtime/simd.h).
GEN_FLAGS = ['-O1', '-fno-strict-aliasing', '-Wno-return-type', '-Wno-unused-label', '-fvisibility=hidden',
             '-march=x86-64-v3']
RT_FLAGS = ['-O2', '-g', '-Wall', '-fno-strict-aliasing', '-march=x86-64-v3']


def set_cpu(cpu):
    """Target x86-64-v3 (the default) or x86-64-v2. RT_CPU_LEVEL lets runtime/main.c's self-test check the same
    instruction set the build was compiled for."""
    march = f'-march=x86-64-{cpu}'
    GEN_FLAGS[GEN_FLAGS.index('-march=x86-64-v3')] = march
    RT_FLAGS[RT_FLAGS.index('-march=x86-64-v3')] = march
    RT_FLAGS.append(f'-DRT_CPU_LEVEL={3 if cpu == "v3" else 2}')


# CodeGenPrepare folds a field address such as &c->x[20] (the base register plus a displacement) into each load and
# store only after scanning every user of the address, and gives up past 100 users. In a large lifted function the
# address of a hot field, of a V register's slot in c->v or of the Cpu pointer itself has hundreds of users, so it
# stays a value of its own, live across the function: a register while there is one, then a stack slot reloaded
# before each access (2026-12-06, the top 20 guest functions of the fort profile: 45% of their host stack traffic at
# -O1, 78% at -O2). A higher limit lets every access take the displacement form. The option is LLVM's own; a clang
# that does not know it (older LLVM) builds without it.
CGP_SCAN = ['-mllvm', '-cgp-max-address-users-to-scan=100000']


def set_cgp_scan():
    """Add CGP_SCAN to the generated code's flags when CLANG accepts it."""
    r = subprocess.run([str(CLANG)] + CGP_SCAN + ['-x', 'c', '-S', '-o', os.devnull, '-'], input='',
                       capture_output=True, text=True)
    if r.returncode == 0:
        GEN_FLAGS.extend(CGP_SCAN)
    else:
        print(f'build_game: {CLANG} does not take {" ".join(CGP_SCAN)}; generated code builds without it', flush=True)


# Profile-guided optimisation (--pgo). Both modes compile the generated code at -O2, the level the profile's inlining and
# hot/cold layout work at. A static function's profile name carries its source path by default; the base name alone
# keeps the names equal between the training build and a build from another tree (a worktree, an install).
PGO_NAMES = ['-mllvm', '-static-func-full-module-prefix=false']
PGO_INPUT = None   # the .profdata of --pgo FILE: every compile depends on it, so a new profile rebuilds them
# --portable (the setup's builds in an install folder, installer/steps.py build_args): build.ninja names every path on
# ROOT's drive relative to ROOT, the compiler too. clang names its own headers by its absolute folder whatever argv[0]
# says, so with --toolchain the compiles also get -resource-dir and --sysroot relative to ROOT (the folders clang would
# take itself); the Ninja deps log then holds no absolute path. Ninja runs in ROOT, so a folder that holds ROOT, the
# generated C and the build folder (the install folder with build-kit/ and build-cache/work/) can move without a full
# recompile.
PORTABLE = False


def set_sysroot(sysroot_dir):
    """Linux --sysroot: compile and link every target against the bundled sysroot's glibc instead of the host's."""
    flags = ['--target=x86_64-linux-gnu', f'--sysroot={cmd_path(Path(sysroot_dir).resolve())}']
    for target in (GEN_FLAGS, RT_FLAGS, LINK_FLAGS, CONFIG_FLAGS):
        target[:0] = flags


def set_pgo(pgo, out):
    """--pgo gen: instrument the generated code and the runtime; totk.exe adds its counts to
    out/pgo/default_<id>.profraw every minute and at exit (runtime/platform win32.c), across runs. --pgo FILE: compile
    with that merged profile (tools/pgo.py merge). Functions the profile never saw run are optimised for size."""
    global PGO_INPUT
    GEN_FLAGS[GEN_FLAGS.index('-O1')] = '-O2'
    if pgo == 'gen':
        # absolute: the instrumented exe resolves the directory against its own working directory
        flags = [f'-fprofile-generate={cmd_arg((out / "pgo").resolve().as_posix())}']
        RT_FLAGS.append('-DTOTK_PGO_GEN')
        LINK_FLAGS.append('-fprofile-generate')   # links clang_rt.profile
    else:
        PGO_INPUT = Path(pgo).resolve()
        if not PGO_INPUT.is_file():
            sys.exit(f'--pgo {pgo}: no such profile')
        # unprofiled: chunks the training never entered; out-of-date and backend-plugin: functions whose code changed
        # since the training, which then compile without a profile
        flags = [f'-fprofile-use={cmd_path(PGO_INPUT)}', '-Wno-profile-instr-unprofiled',
                 '-Wno-profile-instr-out-of-date', '-Wno-backend-plugin']
        if not WIN:
            # ELF: lld places the .text.hot and .text.unlikely sections of profiled functions apart from plain .text,
            # so lifted code ends up on both sides of the runtime and runtime/kernel.c ap_init turns asynchronous
            # preemption off. One .text keeps the runtime after the lifted code, as without a profile.
            flags += ['-mllvm', '-profile-guided-section-prefix=false']
            LINK_FLAGS.append('-Wl,--call-graph-profile-sort=none')
    GEN_FLAGS.extend(flags + PGO_NAMES)
    RT_FLAGS.extend(flags + PGO_NAMES)
if WIN:
    # _WIN32_WINNT: Windows 10, the port's minimum. MSYS2's headers default to it, llvm-mingw's (the release toolchain)
    # to Windows 7, which hides the per-monitor DPI functions gfx_window_win.c and dpi_probe_win.c call.
    RT_FLAGS.append('-D_WIN32_WINNT=0x0A00')
    LINK_FLAGS = ['-fuse-ld=lld', '-Wl,--stack,16777216']
    LINK_LIBS = ['-lpsapi', '-lbcrypt', '-lws2_32', '-lvulkan-1', '-luser32', '-lgdi32', '-ldwmapi', '-limm32', '-lwinmm', '-lole32', '-lshell32', '-luuid', '-lSDL3', '-lopus', '-l:libvpx.a', '-l:libzstd.a', '-l:libstdc++.a', '-l:libwinpthread.a']   # Vulkan back end; libvpx static (movies); libzstd static (resolution.c)
    VMA_INCLUDE = UCRT.parent / 'include' / 'vma'   # vk_mem_alloc.h; MSYS2 package vulkan-memory-allocator
else:
    # -no-pie: the lifted modules' function tables (hundreds of thousands of pointers) need no load-time relocation.
    # $ORIGIN: a libSDL3.so.0 next to totk comes before the system's (the release's portable folder).
    LINK_FLAGS = ['-fuse-ld=lld', '-no-pie', '-Wl,-z,noexecstack', "'-Wl,-rpath,$$ORIGIN'"]
    LINK_LIBS = ['-lvulkan', '-lSDL3', '-lopus', '-lvpx', '-lzstd', '-l:libstdc++.a', '-lm', '-lpthread', '-ldl']
    VMA_INCLUDE = Path('/usr/include')   # vk_mem_alloc.h; Arch (AUR) vulkan-memory-allocator, Debian libvulkan-memory-allocator-dev
# Without a system vk_mem_alloc.h, the header the Windows release pins (tools/make_release.py, VMA 3.4.0) is fetched once
# into toolchain/vma: one MIT header (THIRD_PARTY_NOTICES.md), checked against its hash.
VMA_FETCH = ('https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/v3.4.0/include/vk_mem_alloc.h',
             '8487b7995ad3b263eb73bc5b9a77d71aa69b6bef5d58a715c02d2663afd81f1a')
VMA_LOCAL = ROOT / 'toolchain' / 'vma'


def vma_include():
    """The directory holding vk_mem_alloc.h: the system's, else toolchain/vma, fetched there on first use."""
    if (VMA_INCLUDE / 'vk_mem_alloc.h').is_file():
        return VMA_INCLUDE
    dst = VMA_LOCAL / 'vk_mem_alloc.h'
    if not dst.is_file():
        url, sha = VMA_FETCH
        print(f'build_game: no {VMA_INCLUDE / "vk_mem_alloc.h"}; fetching VMA 3.4.0 into {VMA_LOCAL}')
        try:
            data = urllib.request.urlopen(url, timeout=60).read()
        except OSError as e:
            sys.exit(f'build_game: fetching {url} failed ({e}); install VMA or put vk_mem_alloc.h in {VMA_LOCAL}')
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit(f'build_game: {url} does not match the pinned hash')
        VMA_LOCAL.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
    return VMA_LOCAL


# --toolchain: an llvm-mingw tree. The libraries, headers and DLLs MSYS2 supplies come from the deps directory instead.
LLVM_LINK_LIBS = ['-lpsapi', '-lbcrypt', '-lws2_32', '-luser32', '-lgdi32', '-ldwmapi', '-limm32', '-lwinmm', '-lole32', '-lshell32', '-luuid', '-lvulkan-1', '-lSDL3', '-lopus',
                  '-l:libvpx.a', '-l:libzstd.a', '-l:libc++.a', '-l:libc++abi.a', '-l:libunwind.a', '-l:libwinpthread.a']
DEFAULT_DEPS = ROOT / 'toolchain' / 'deps-mingw'
# Runtime sources compiled per install, not in the library: romfs.c includes romfs_config.h, patches.c and ov_zstd.c
# the patches.h of the player's game version (its patch page is the page after that version's main; ov_zstd.c's host
# functions sit on it). mouse_direct.c, ov_ability.c, freecam.c, exit_buttons.c and frame_rate.c also register host callbacks
# relative to that version's patch page. plugin_init.c reads the install's own plugin records from patches.h (RT_PLUGINS, RT_PLUGIN_WRITES): a mod plugin
# the rebuild built in. A library source that includes one of PER_VERSION_HEADERS stops the library build
# (library_sources).
INSTALL_SIDE = {'romfs.c', 'patches.c', 'ov_zstd.c', 'mouse_direct.c', 'ov_ability.c', 'plugin_init.c', 'freecam.c',
                'exit_buttons.c', 'frame_rate.c'}
PER_VERSION_HEADERS = ('"patches.h"', '"romfs_config.h"')
LIB_NAME = 'libtotkrt.a'
AR = UCRT / 'llvm-ar.exe' if WIN else on_path('llvm-ar')
WINDRES = UCRT / 'windres.exe'   # runtime/totk.rc: the manifest of totk.exe
TOOLCHAIN_BIN = None   # llvm-mingw bin directory, set by main() for --toolchain
DEPS = None            # the deps directory of an llvm-mingw build
# tools/data/expected-<display version>.json for each build version name.
DISPLAY_VERSIONS = {'v0': '1.0.0', 'v110': '1.1.0', 'v111': '1.1.1', 'v112': '1.1.2', 'v121': '1.2.1', 'v143': '1.4.3'}

GiB = 1 << 30
# Peak commit of one compile, 1.2.1 at -O1 (2026-10-20): 120-180 MiB per ~3 MiB chunk, 568 MiB for main_table.c
# (295k-entry tables). 768 MiB leaves headroom for the largest file.
JOB_MEM = 768 << 20
MEM_BUDGET = 50 * GiB  # total for all compile jobs
MEM_SHARE = 0.8        # of the RAM, and of the free memory, the compile jobs may take


def compile_budget(total, free):
    """Bytes the compile jobs may take together: MEM_BUDGET, MEM_SHARE of the RAM (total) and MEM_SHARE of the memory
    free now (free: hostmem.available_ram, None when unknown). The total alone counted the RAM other programs hold: on
    an 8 GiB PC with 3 GiB free it allowed 8 jobs of JOB_MEM (6 GiB), so the compile paged or a job ran out of memory.
    recomp/gen.py sizes the lift workers from the free memory the same way."""
    budget = min(MEM_BUDGET, int(total * MEM_SHARE))
    if free is not None:
        budget = min(budget, int(max(0, free) * MEM_SHARE))
    return budget


def below_root(p):
    """Resolved p relative to ROOT, else to MAIN_ROOT (the same relative path through the worktree's junctions), else
    absolute; with --portable relative to ROOT through '..' when it is on ROOT's drive."""
    p = Path(p).resolve()
    for root in (ROOT, MAIN_ROOT):
        if p.is_relative_to(root):
            return p.relative_to(root)
    if PORTABLE:
        try:
            return Path(os.path.relpath(p, ROOT))
        except ValueError:   # another drive
            pass
    return p


def tool_arg(p):
    """A program for a Ninja command line: relative like the other paths with --portable (with backslashes on Windows:
    CreateProcess does not find a relative program named with forward slashes), else absolute."""
    if not PORTABLE:
        return cmd_arg(p.as_posix())
    return cmd_arg(str(below_root(p)) if WIN else below_root(p).as_posix())


def ninja_path(p):
    """A path for a build line: relative to the repo root where possible, forward slashes, Ninja-escaped."""
    return below_root(p).as_posix().replace('$', '$$').replace(' ', '$ ').replace(':', '$:')


def flag_path(p):
    return below_root(p).as_posix()


def cmd_arg(s):
    """One command argument: quote for the host's command parser, then escape Ninja's dollar signs."""
    if not WIN:   # Ninja runs Unix commands through sh: double quotes alone still expand $ and command substitutions
        s = shlex.quote(s)
    elif ' ' in s:
        s = f'"{s}"'
    return s.replace('$', '$$')


def cmd_path(p):
    return cmd_arg(flag_path(p))


def read_layout(gen):
    """[(name, base, size)] from layout.json (same format as recomp/layout.py read(), without its NSO dependency)."""
    data = json.loads((gen / 'layout.json').read_text())
    return [(m['name'], int(m['base'], 16), int(m['size'], 16)) for m in data]


def read_plugin_files(gen):
    """{plugin<N>: (NSO path, SHA-256)} from layout.json: the mod code modules recomp/layout.py placed after sdk. They
    are no ExeFS files, so the runtime reads each from its path and checks it against this hash."""
    data = json.loads((gen / 'layout.json').read_text())
    return {m['name']: (m['file'], m['sha256']) for m in data if 'file' in m}


def chunk_files(gen, mod):
    """The C files of one module: the chunks listed in <mod>/manifest.json, then <mod>_table.c."""
    d = gen / mod
    data = json.loads((d / 'manifest.json').read_text())
    entries = data if isinstance(data, list) else data.get('chunks', data.get('files'))
    if entries is None:
        sys.exit(f'{d / "manifest.json"}: no "chunks" or "files" list')
    names = []
    for e in entries:
        name = e if isinstance(e, str) else e.get('file', e.get('path', e.get('name')))
        names.append(Path(name).name)
    table = f'{mod}_table.c'
    if table not in names:
        names.append(table)
    files = [d / n for n in names]
    missing = [str(f) for f in files if not f.is_file()]
    if missing:
        sys.exit(f'{mod}: {len(missing)} files listed in manifest.json are missing, first {missing[0]}')
    return files


def write_if_changed(path, text):
    """Keep the mtime of an unchanged file so Ninja does not rebuild from it."""
    if path.exists() and path.read_text(encoding='utf-8', errors='replace') == text:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')   # Ninja and clang read UTF-8; paths may be non-ASCII


def copy_romfs_patches(version, out):
    """totk.exe loads romfs-patches beside romfs-index.bin (runtime/romfs.c overlay_init). tools/make_romfs_patches.py
    writes them into build/<version> only, so a build in another directory ran without the 60 fps overlay (the quick
    menus' captured background turned black). Copies every romfs-patches* folder of build/<version> that has a
    manifest, the same way when it differs: romfs-patches, romfs-patches-xbox, romfs-patches-xbox-label and
    romfs-patches-pc (the same with Xbox or keyboard and mouse button prompts, make_romfs_patches.py --prompts) and
    the ones of another shape, romfs-patches-<w>x<h> and romfs-patches-<style>-<w>x<h> (make_romfs_patches.py
    --aspect), which runtime/romfs.c overlay_init needs for a game resolution that is not 16:9. The <name>.part-<pid>
    folders a make_romfs_patches.py run writes before it renames them into place are no overlay and stay behind."""
    names = sorted(p.name for p in (ROOT / 'build' / version).glob('romfs-patches*')
                   if p.is_dir() and '.part-' not in p.name)
    for name in names:
        src = ROOT / 'build' / version / name
        dst = out / name
        if src.resolve() == dst.resolve() or not (src / 'manifest.tsv').is_file():
            continue
        if (dst / 'manifest.tsv').is_file() and (dst / 'manifest.tsv').read_bytes() == (src / 'manifest.tsv').read_bytes():
            continue
        shutil.rmtree(dst, ignore_errors=True)
        shutil.copytree(src, dst)
        print(f'romfs patches: copied {name} from {src}')


def work_dir():
    """The work folder: the [work] dir of config.local.toml (relative to the checkout), where tools/extract.py writes
    extracted/; build/ without the file or the key."""
    cfg = ROOT / 'config.local.toml'
    if not cfg.is_file():
        return ROOT / 'build'
    import tomllib
    return ROOT / tomllib.loads(cfg.read_text(encoding='utf-8')).get('work', {}).get('dir', 'build')


def c_string(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


RUNTIME = ROOT / 'runtime'   # --runtime: a copy of runtime/ lets a task build without touching the shared tree


def other_os(name):
    """A runtime file for another OS: Win32 ones (*_win.*, platform/win32.c, totk.rc) off Windows, the SDL window's
    (*_sdl.*) and platform/linux.c on Windows."""
    stem = name.rsplit('.', 1)[0]
    if WIN:
        return stem.endswith('_sdl') or name == 'linux.c'
    return stem.endswith('_win') or name in ('win32.c', 'totk.rc')


def runtime_sources(skip=()):
    """Every runtime/*.c, *.cpp, platform/*.c, *.rc, the in-game menu (ui/*.cpp) and Dear ImGui of this OS except the
    names in skip, so a task adds a file without editing this script."""
    pats = ('*.c', '*.cpp', 'platform/*.c', '*.rc', 'ui/*.cpp', 'third_party/imgui/*.cpp',
            'third_party/imgui/backends/*.cpp', 'third_party/FidelityFX/sdk/src/shared/*.cpp', 'third_party/FidelityFX/sdk/src/backends/vk/*.cpp',
            'third_party/FidelityFX/sdk/src/components/*/*.cpp')
    return sorted(p for pat in pats for p in RUNTIME.glob(pat) if p.name not in skip and not other_os(p.name))


def library_sources(sources):
    """The runtime sources of libtotkrt.a: all but INSTALL_SIDE. The library is built once per release from one game
    version's generated headers, so a source that includes a per-version header there bakes that version's addresses
    into every install: a host function on the 1.2.1 patch page lies inside 1.4.3's sdk and the game stops at start."""
    lib = [p for p in sources if p.name not in INSTALL_SIDE]
    baked = [p.name for p in lib if p.suffix in ('.c', '.cpp')
             and any(h in p.read_text(encoding='utf-8', errors='replace') for h in PER_VERSION_HEADERS)]
    if baked:
        sys.exit(f'build_game: library sources with a per-version header ({", ".join(PER_VERSION_HEADERS)}): {", ".join(baked)}; '
                 'add them to INSTALL_SIDE')
    return lib


def install_stamp(out, runtime_lib):
    """Write obj/runtime/inputs.sha256, one hash over the runtime library, the INSTALL_SIDE sources and every runtime
    header, and return its path. The release zip dates every file 1980-01-01 (make_release.py write_zip), so a new
    release extracted over an old Setup folder has sources and a library older than the objects and the totk.exe the
    last install left there. Ninja compares mtimes only: it kept the old install-side objects and linked them with the
    new library (undefined symbols), or skipped the link and kept the old totk.exe. The install-side objects and the
    link depend on this file, which is rewritten only when the hash changes, so new contents rebuild them whatever the
    file dates are."""
    files = sorted((p for p in RUNTIME.rglob('*') if p.is_file() and
                    (p.suffix in ('.h', '.inc') or (p.parent == RUNTIME and p.name in INSTALL_SIDE)
                     or p == RUNTIME / CONFIG_SOURCE)),
                   key=lambda p: p.relative_to(RUNTIME).as_posix())
    h = hashlib.sha256()
    for p in files:
        h.update(f'{p.relative_to(RUNTIME).as_posix()} {file_sha256(p)}\n'.encode())
    h.update(f'{LIB_NAME} {file_sha256(runtime_lib)}\n'.encode())
    path = out / 'obj' / 'runtime' / 'inputs.sha256'
    write_if_changed(path, h.hexdigest() + '\n')
    return path


def runtime_object(out, src):
    """obj/runtime/<path below runtime>.o, so platform/win32.c cannot collide with a top-level win32.c."""
    src = Path(src)
    rel = src.relative_to(RUNTIME) if src.is_relative_to(RUNTIME) else Path(src.name)
    return out / 'obj' / 'runtime' / rel.with_suffix('.o')


def plt_bound_modules(gen, linked):
    """The linked modules whose lift bound PLT stubs (recomp/gen.py --plt-direct writes plt_bound into
    <mod>/manifest.json, and <mod>_plt_bound[] / <mod>_plt_bound_count into <mod>_table.c when it is above 0)."""
    out = set()
    for m in linked:
        path = gen / m / 'manifest.json'
        if path.is_file():
            data = json.loads(path.read_text())
            if isinstance(data, dict) and data.get('plt_bound', 0) > 0:
                out.add(m)
    return out


def module_glue(layout, linked, hashes, paths, version, plugins=None, plt=()):
    """C for build/<version>/modules.c: the layout table, the linked modules' function tables (dispatch.h), the
    expected ExeFS hashes, the game version and the default game paths (host.h). plugins: read_plugin_files(); a plugin
    row of the layout table also names its file and hash. plt: plt_bound_modules(), whose RtModule gets its bound PLT
    stubs for the boot check (runtime/dispatch.c rt_plt_check); the others leave those fields 0."""
    plugins = plugins or {}
    out = [f'// Module glue written by tools/build_game.py; do not edit. {GENERATED_MARKER}',
           '#include "dispatch.h"', '#include "host.h"', '#include "layout.h"', '']
    for name, base, size in layout:
        u = name.upper()
        out.append(f'_Static_assert(MOD_{u}_BASE == {base:#x}ull && MOD_{u}_SIZE == {size:#x}ull, '
                   f'"layout.h and layout.json disagree on {name}");')
    out += ['', 'const RtLayoutEntry rt_layout[] = {']
    out += [f'    {{"{n}", MOD_{n.upper()}_BASE, MOD_{n.upper()}_SIZE' +
            (f', {c_string(plugins[n][0])}, {c_string(plugins[n][1])}' if n in plugins else '') + '},'
            for n, _, _ in layout]
    out += ['};', f'const int rt_layout_count = {len(layout)};', '']
    for name in linked:
        out += [f'extern const uint64_t {name}_fn_addrs[];', f'extern const GuestFn {name}_fn_ptrs[];',
                f'extern const uint64_t {name}_fn_count;']
        if name in plt:
            out += [f'extern const uint64_t {name}_plt_bound[];', f'extern const uint64_t {name}_plt_bound_count;']
    out += ['', 'int rt_linked_modules(RtModule *out, int max) {', '    int n = 0;']
    for name in linked:
        u = name.upper()
        bound = f', {name}_plt_bound, {name}_plt_bound_count' if name in plt else ''
        out.append(f'    if (n < max) out[n++] = (RtModule){{"{name}", MOD_{u}_BASE, MOD_{u}_SIZE, {name}_fn_addrs, '
                   f'{name}_fn_ptrs, {name}_fn_count{bound}}};')
    out += ['    return n;', '}', '']
    out += ['const RtFileHash rt_exefs_sha256[] = {']
    out += [f'    {{{c_string(f)}, {c_string(h)}}},' for f, h in sorted(hashes.items())]
    out += ['};', f'const int rt_exefs_sha256_count = {len(hashes)};', '']
    for name in ('exefs', 'romfs', 'profile'):
        out.append(f'const char rt_default_{name}[] = {c_string(paths[name].as_posix())};')
    number = int(DISPLAY_VERSIONS[version].replace('.', '')) if version in DISPLAY_VERSIONS else 0   # 1.4.3 -> 143
    out += [f'const int rt_game_version = {number};', f'const char rt_port_version[] = {c_string(port_version())};', '']
    return '\n'.join(out)


def port_version():
    """VERSION at the root: the repository's semver, or in a release folder the release string (make_release.py
    version)."""
    path = ROOT / 'VERSION'
    return path.read_text(encoding='utf-8').strip() if path.is_file() else 'unknown'


def cc_line():
    """The cc binding of build.ninja. A compiler cache (sccache) may front clang: every lift rewrites the generated
    chunks with the same contents, so the cached objects save the compile step on the next build."""
    cache = f'{cmd_arg(os.environ["SCCACHE"])} ' if os.environ.get('SCCACHE') else ''
    return f'cc = {cache}{tool_arg(CLANG)}'


def genflags_line(rt, gen):
    """The genflags binding of build.ninja for runtime directory rt and generated C directory gen."""
    return f'genflags = {" ".join(GEN_FLAGS)} -I {cmd_path(rt)} -I {cmd_path(gen)}'


# The compile rule of the generated C; main_objects compares the main build's copy of it with this one.
CC_GEN_RULE = ['rule cc_gen',
               '  command = $cc $genflags -MD -MF $out.d -c $in -o $out',
               '  deps = gcc',
               '  depfile = $out.d',
               '  description = CC $in']
GEN_EDGE_BINDINGS = ['  pool = gen']   # the only per-edge binding of a cc_gen edge


def pgo_dep():
    """The implicit input every compile edge carries under --pgo FILE: the profile."""
    return f' | {ninja_path(PGO_INPUT)}' if PGO_INPUT else ''


def gen_object(mod, f):
    """The object of generated file f of module mod, relative to the build directory."""
    return Path('obj') / mod / (f.stem + '.o')


def ninja_file(gen, out, mods, pool_depth, skip=(), prebuilt=(), runtime_lib=None, make_lib=False, stamp=None):
    """build.ninja text, and the object lists per module. prebuilt: generated objects (gen_object paths) that already
    exist in out/obj and are link inputs without a compile edge. runtime_lib: a prebuilt library replaces the runtime
    objects except INSTALL_SIDE. make_lib: build only that library, from the runtime objects except INSTALL_SIDE.
    stamp: the install_stamp file, an extra input of the runtime objects and of the link."""
    inc = f'-I {cmd_path(RUNTIME)} -I {cmd_path(gen)}'
    vma = f'{cmd_path(DEPS / "include")} -I {cmd_path(DEPS / "include" / "vma")}' if DEPS else cmd_path(vma_include())
    imgui = cmd_path(RUNTIME / 'third_party' / 'imgui')
    ffx = RUNTIME / 'third_party' / 'FidelityFX'
    ffx_inc = ' '.join(f'-I {cmd_path(d)}' for d in (ffx / 'sdk' / 'include', ffx / 'sdk' / 'src' / 'backends' / 'shared',
                                                     ffx / 'spirv'))   # FidelityFX/host headers, ffx_shader_blobs.h, ffx_shaders_vk.h
    rt_inc = f'{inc} -I {cmd_path(out)} -I {vma} -I {imgui} {ffx_inc}'   # romfs_config.h, vk_mem_alloc.h (+ deps headers), imgui.h
    libs = [f'-L {cmd_path(DEPS / "lib")}'] + (LLVM_LINK_LIBS if WIN else LINK_LIBS) if DEPS else LINK_LIBS
    # The map feeds tools/prof_report.py. Quote its literal path before Ninja expansion; -Xlinker preserves commas.
    map_arg = cmd_arg('--Map=' + flag_path(out / 'totk.map'))
    lines = [
        '# Written by tools/build_game.py; do not edit.',
        'ninja_required_version = 1.10',
        f'builddir = {ninja_path(out)}',
        cc_line(),
        genflags_line(RUNTIME, gen),
        f'rtflags = {" ".join(RT_FLAGS)} {rt_inc}',
        f'ldflags = {" ".join(LINK_FLAGS)} -Xlinker {map_arg}',
        f'libs = {" ".join(libs)}',
        '',
        'pool gen',
        f'  depth = {pool_depth}',
        '',
        *CC_GEN_RULE,
        '',
        'rule cc_rt',
        '  command = $cc $rtflags -MD -MF $out.d -c $in -o $out',
        '  deps = gcc',
        '  depfile = $out.d',
        '  description = CC $in',
        '',
        # AMD's FidelityFX SDK sources (runtime/third_party/FidelityFX/sdk/src): ffx_compat.h is force-included so they
        # build with clang (what MSVC's headers bring in on their own, the _s string functions); -w: AMD's code is not ours to fix
        'rule cc_ffx',
        f'  command = $cc $rtflags -include ffx_compat.h -I {cmd_path(ffx)} -I {cmd_path(ffx / "sdk" / "src" / "shared")} -w -MD -MF $out.d -c $in -o $out',
        '  deps = gcc',
        '  depfile = $out.d',
        '  description = CC $in',
        '',
        'rule rc',
        f'  command = {tool_arg(WINDRES)} -I {cmd_path(RUNTIME)} -O coff $in -o $out',
        '  description = RC $in',
        '',
        'rule link',
        '  command = $cc $ldflags @$out.rsp $libs -o $out',
        '  rspfile = $out.rsp',
        '  rspfile_content = $in_newline',
        '  description = LINK $out',
        '',
    ]
    objs = {}
    pgo = pgo_dep()
    for mod, files in mods.items():
        objs[mod] = []
        for f in files:
            o = out / gen_object(mod, f)
            if gen_object(mod, f) not in prebuilt:
                lines.append(f'build {ninja_path(o)}: cc_gen {ninja_path(f)}{pgo}')
                lines += GEN_EDGE_BINDINGS
            objs[mod].append(o)
    rt = []
    sources = runtime_sources(skip)
    if make_lib:
        sources = library_sources(sources)
    elif runtime_lib:
        sources = [p for p in sources if p.name in INSTALL_SIDE] + [out / 'modules.c']
    else:
        sources += [out / 'modules.c']
    for src in sources:
        o = runtime_object(out, src)
        if src.suffix == '.rc':   # windres writes no depfile: the files totk.rc embeds are listed by hand
            lines.append(f'build {ninja_path(o)}: rc {ninja_path(src)} | {ninja_path(RUNTIME / "totk.manifest")} '
                         f'{ninja_path(RUNTIME / "totk.ico")}')
        else:
            stamp_dep = (' | ' if not pgo else ' ') + ninja_path(stamp) if stamp else ''
            rule = 'cc_ffx' if src.is_relative_to(ffx / 'sdk') else 'cc_rt'
            lines.append(f'build {ninja_path(o)}: {rule} {ninja_path(src)}{pgo}{stamp_dep}')
        rt.append(o)
    objs['runtime'] = rt
    every = [o for v in objs.values() for o in v]
    exe = out / EXE
    if make_lib:
        exe = out / LIB_NAME
        lines += ['', 'rule ar', f'  command = {tool_arg(AR)} rcs $out $in', '  description = AR $out', '', f'build {ninja_path(exe)}: ar ' + ' '.join(ninja_path(o) for o in every),
                  'build objects: phony ' + ' '.join(ninja_path(o) for o in every), f'default {ninja_path(exe)}', '']
        return '\n'.join(lines), objs, exe, None
    rule = 'link'
    if runtime_lib:
        # Whole archive: the runtime's weak defaults (nvn_procs.c, nvn_api_core.c, vk_sync.c) would otherwise satisfy
        # references before the linker pulls the members with the strong definitions, which would stay out of totk.exe.
        rule = 'link_lib'
        lines += ['', 'rule link_lib',
                  f'  command = $cc $ldflags @$out.rsp -Wl,--whole-archive {cmd_path(runtime_lib)} -Wl,--no-whole-archive $libs -o $out',
                  '  rspfile = $out.rsp', '  rspfile_content = $in_newline', '  description = LINK $out']
    launch_src = RUNTIME / CONFIG_SOURCE
    launch = out / ('totk-config.exe' if WIN else 'totk-config')
    launch_dep = f' | {ninja_path(stamp)}' if stamp else ''
    lines += ['', 'rule link_cfg',
              f'  command = {tool_arg(CLANG)} {" ".join(CONFIG_FLAGS)} $in -o $out',
              '  description = LINK $out', '',
              f'build {ninja_path(launch)}: link_cfg {ninja_path(launch_src)}{launch_dep}']
    lines += ['', f'build {ninja_path(exe)}: {rule} ' + ' '.join(ninja_path(o) for o in every) +
              (f' | {ninja_path(runtime_lib)}' if runtime_lib else '') + (f' {ninja_path(stamp)}' if stamp else ''),
              'build objects: phony ' + ' '.join(ninja_path(o) for o in every),
              f'default {ninja_path(exe)} {ninja_path(launch)}', '']
    return '\n'.join(lines), objs, exe, launch


# Environment variables through which clang adds include directories or options that build.ninja does not show.
CLANG_ENV = ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'OBJC_INCLUDE_PATH', 'CCC_OVERRIDE_OPTIONS')
# Names a preprocessor probe looks up: a new file of that name in our tree could change the compile.
HAS_INCLUDE = re.compile(rb'__has_include(?:_next)?\s*\(\s*[<"]([^>"]+)[>"]')
REUSED_LIST = 'reused.txt'   # obj/reused.txt: the objects the last build hardlinked or copied from the main build


class FileBasicInfo(ctypes.Structure):
    _fields_ = [('CreationTime', ctypes.c_longlong), ('LastAccessTime', ctypes.c_longlong),
                ('LastWriteTime', ctypes.c_longlong), ('ChangeTime', ctypes.c_longlong), ('FileAttributes', wt.DWORD)]


def change_time_ns(path):
    """The last time path's contents or metadata changed, in ns since 1970, or None when it cannot be read. On Windows
    the NTFS ChangeTime (also the write and creation times, whichever is latest): a package manager restores a file's
    old mtime on install, and Windows gives a file created under a just-deleted name the old file's creation time, but
    either write moves ChangeTime. Elsewhere st_ctime, which a write or a replacement moves too."""
    if not WIN:
        try:
            st = os.stat(path)
        except OSError:
            return None
        return max(st.st_ctime_ns, st.st_mtime_ns)
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.CreateFileW.restype = wt.HANDLE
    k32.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, ctypes.c_void_p, wt.DWORD, wt.DWORD, wt.HANDLE]
    k32.GetFileInformationByHandleEx.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    # FILE_READ_ATTRIBUTES, share read/write/delete, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS
    h = k32.CreateFileW(str(path), 0x80, 7, None, 3, 0x02000000, None)
    if h is None or h == wt.HANDLE(-1).value:
        return None
    info = FileBasicInfo()
    ok = k32.GetFileInformationByHandleEx(h, 0, ctypes.byref(info), ctypes.sizeof(info))   # FileBasicInfo
    k32.CloseHandle(h)
    if not ok:
        return None
    return (max(info.ChangeTime, info.LastWriteTime, info.CreationTime) - 116444736000000000) * 100


def compiler_files():
    """The clang binary and the LLVM libraries beside it (MSYS2 and llvm-mingw: bin/; Linux: lib/) that hold the
    compiler: a new compiler replaces one of them."""
    c = CLANG.resolve()
    files = [c]
    for d in (c.parent, c.parent.parent / 'lib'):
        for pat in ('libclang-cpp*', 'libLLVM*'):
            files += sorted(p for p in d.glob(pat) if p.is_file())
    return files


def same_bytes(a, b):
    """a and b hold the same bytes."""
    if a.stat().st_size != b.stat().st_size:
        return False
    with open(a, 'rb', buffering=0) as fa, open(b, 'rb', buffering=0) as fb:
        while True:
            x, y = fa.read(1 << 20), fb.read(1 << 20)
            if x != y:
                return False
            if not x:
                return True


def new_names(mine, theirs):
    """Lower-case base names of the files below mine that have no counterpart below theirs."""
    if mine == theirs:
        return set()
    return {p.name.lower() for p in mine.rglob('*') if p.is_file() and not (theirs / p.relative_to(mine)).exists()}


def main_objects(gen, main_out, rt_dir, mods):
    """Which of the main build's generated objects can stand in for ours. Returns ({gen_object path: the main build's
    object}, '', [(gen_object path, why it compiles)]), or (None, why, []) when none can.

    An object is reused only when its compile is provably the one the main build ran: the main build.ninja has the
    same compiler, flags and rule (with the main runtime/ and generated/<version> in place of ours) and a plain edge
    for the object; the main generated objects are up to date (a dry run of the main build.ninja); and every file the
    main compile read (its record in the main Ninja deps log: the .c, the runtime and generated headers, the system
    headers) has the same bytes on our side and has not changed since the object was written, nor have the compiler's
    binaries. A file new on our side whose name one of those compiles included or probed with __has_include could
    change what an include finds, so it blocks the reuse too. Anything unknown compiles."""
    main_ninja = main_out / 'build.ninja'
    if not main_ninja.is_file():
        return None, f'{flag_path(main_ninja)} not found', []
    env_set = [v for v in CLANG_ENV if os.environ.get(v)]
    if env_set:
        return None, f'{env_set[0]} is set', []
    main_gen = (ROOT / 'generated' / main_out.name).resolve()
    main_rt = (MAIN_ROOT / 'runtime').resolve()
    lines = main_ninja.read_text(encoding='utf-8').splitlines()
    if cc_line() not in lines or genflags_line(main_rt, main_gen) not in lines:
        return None, 'main build uses another compiler or other compile flags', []
    i = lines.index(CC_GEN_RULE[0]) if CC_GEN_RULE[0] in lines else -1
    if i < 0 or lines[i:i + len(CC_GEN_RULE) + 1] != CC_GEN_RULE + ['']:
        return None, 'main build has another compile rule', []
    edges = {}   # main object -> (inputs, edge bindings)
    for j, l in enumerate(lines):
        if l.startswith('build ') and ': cc_gen ' in l:
            o, src = l[6:].split(': cc_gen ', 1)
            k = j + 1
            while k < len(lines) and lines[k].startswith('  '):
                k += 1
            edges[o] = (src, lines[j + 1:k])

    candidates, skipped = {}, []
    for mod, files in mods.items():
        for f in files:
            o = gen_object(mod, f)
            theirs = main_out / o
            try:
                main_src = main_gen / f.relative_to(gen)
            except ValueError:
                skipped.append((o, f'{f} is outside {flag_path(gen)}'))
                continue
            if edges.get(ninja_path(theirs)) != (ninja_path(main_src) + pgo_dep(), GEN_EDGE_BINDINGS):
                skipped.append((o, f'main build has no plain edge for {flag_path(main_src)}'))
            elif not theirs.is_file():
                skipped.append((o, f'main object {flag_path(theirs)} is missing'))
            else:
                candidates[o] = (theirs, f, main_src)
    if not candidates:
        return {}, '', skipped

    # Ninja runs in the main checkout: the main build.ninja is relative to it, and the worktree's runtime/ files carry
    # newer mtimes that would make every object look stale. Equality of what we compile is checked byte for byte below.
    env = dict(os.environ, PATH=str(UCRT) + os.pathsep + os.environ.get('PATH', '')) if WIN else dict(os.environ)
    targets = [ninja_path(t) for t, _, _ in candidates.values()]
    for i in range(0, len(targets), 200):
        r = subprocess.run([str(NINJA), '-f', str(main_ninja), '-n', '-d', 'explain'] + targets[i:i + 200], cwd=MAIN_ROOT,
                           env=env, capture_output=True, text=True)
        if r.returncode or 'no work to do' not in r.stdout:
            return None, f'main generated objects are stale ({flag_path(main_out)} needs a build)', []
    r = subprocess.run([str(NINJA), '-f', str(main_ninja), '-t', 'deps'], cwd=MAIN_ROOT, env=env, capture_output=True,
                       text=True)
    if r.returncode:
        return None, f'cannot read the Ninja deps log of {flag_path(main_out)}', []
    deps, cur = {}, None   # main object -> ([files its compile read], record valid)
    for l in r.stdout.splitlines():
        if l.startswith(' '):
            if cur is not None and l.strip():
                deps[cur][0].append(l.strip())
        elif ': #deps ' in l:
            cur = l.split(': #deps ')[0]
            deps[cur] = ([], l.rstrip().endswith('(VALID)'))
        else:
            cur = None

    compiler = [change_time_ns(p) for p in compiler_files()]
    compiler_ns = None if None in compiler else max(compiler)
    added = new_names(gen, main_gen) | new_names(rt_dir, main_rt)
    seen = {}   # dep as the deps log names it -> (problem or '', change time, names it includes or probes)

    def check_dep(h):
        p = (Path(h) if Path(h).is_absolute() else MAIN_ROOT / h).resolve()
        if p.is_relative_to(main_gen):
            mine = gen / p.relative_to(main_gen)
        elif p.is_relative_to(main_rt):
            mine = rt_dir / p.relative_to(main_rt)
        elif p.is_relative_to(MAIN_ROOT) or p.is_relative_to(ROOT):
            return f'{h} is neither generated C nor runtime/', 0, set()
        else:
            mine = p   # a system header: both compiles read this file
        ct = change_time_ns(p)
        if ct is None:
            return f'cannot read {h}', 0, set()
        if not mine.is_file() or (mine != p and not same_bytes(mine, p)):
            return f'{flag_path(mine)} differs from {h}', ct, set()
        names = {p.name.lower()}
        if p.suffix.lower() not in ('.c', '.cpp'):
            names |= {Path(n.decode(errors='replace')).name.lower() for n in HAS_INCLUDE.findall(p.read_bytes())}
        return '', ct, names

    pairs = {}
    for o, (theirs, f, main_src) in candidates.items():
        rec, valid = deps.get(flag_path(theirs), (None, False))
        if not rec or not valid:
            skipped.append((o, 'no valid record in the main Ninja deps log'))
            continue
        written = theirs.stat().st_mtime_ns
        if compiler_ns is None or compiler_ns >= written:
            skipped.append((o, 'the compiler changed after the main object was written'))
            continue
        if (main_src.resolve().as_posix().lower() not in
                {(Path(h) if Path(h).is_absolute() else MAIN_ROOT / h).resolve().as_posix().lower() for h in rec[:1]}):
            skipped.append((o, f'the main deps log names another source than {flag_path(main_src)}'))
            continue
        why, names = '', set()
        for h in rec:
            if h not in seen:
                seen[h] = check_dep(h)
            problem, ct, n = seen[h]
            if problem:
                why = problem
            elif ct >= written:
                why = f'{h} changed after the main object was written'
            names |= n
            if why:
                break
        if not why and names & added:
            why = f'new file {sorted(names & added)[0]} could change what an include finds'
        if why:
            skipped.append((o, why))
        else:
            pairs[o] = theirs
    return pairs, '', skipped


def link_objects(out, pairs):
    """Hardlink the main build's objects into out. Clang and Ninja replace an object by renaming a new file over it,
    so a link keeps the old bytes after a main rebuild. Copies where linking fails. obj/reused.txt lists them, so a
    later build that compiles one of them deletes it first (a copy is no hardlink unlink_shared would see)."""
    for o, theirs in pairs.items():
        dst = out / o
        dst.parent.mkdir(parents=True, exist_ok=True)
        if dst.exists():
            if os.path.samefile(dst, theirs):
                continue
            dst.unlink()
        try:
            os.link(theirs, dst)
        except OSError:
            shutil.copy2(theirs, dst)
    write_if_changed(out / 'obj' / REUSED_LIST, ''.join(f'{o.as_posix()}\n' for o in sorted(pairs)))


def unlink_shared(out, mods, keep=()):
    """Drop the generated objects outside keep that are still hardlinked to another build or were copied from one, so
    the next compile writes a new file."""
    listed = out / 'obj' / REUSED_LIST
    reused = set(listed.read_text(encoding='utf-8').split()) if listed.is_file() else set()
    for mod, files in mods.items():
        for f in files:
            o = gen_object(mod, f)
            if o in keep:
                continue
            p = out / o
            if p.exists() and (p.stat().st_nlink > 1 or o.as_posix() in reused):
                p.unlink()
    if not keep:
        listed.unlink(missing_ok=True)


MANIFEST = 'objects.sha256'


def file_sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb', buffering=0) as f:
        buf = bytearray(1 << 20)
        while n := f.readinto(buf):
            h.update(memoryview(buf)[:n])
    return h.hexdigest()


def read_manifest(path):
    """{object path below obj/: (sha256, size, mtime_ns)}; empty when the file is missing."""
    man = {}
    if path.is_file():
        for line in path.read_text(encoding='utf-8').splitlines():
            sha, size, mtime, rel = line.split(' ', 3)
            man[rel] = (sha, int(size), int(mtime))
    return man


def write_manifest(path, man):
    write_if_changed(path, ''.join(f'{sha} {size} {mtime} {rel}\n' for rel, (sha, size, mtime) in sorted(man.items())))


def check_objects(out, objects, man, record):
    """Compare objects with the manifest man. An object whose size and mtime match its entry is hashed and must equal
    it; any other object was just (re)built, so with record its hash enters man. Returns (verified, bad, unrecorded):
    the objects with a wrong hash, and with record False the ones without a current entry."""
    verified, bad, unrecorded = 0, [], []
    for o in objects:
        rel = o.relative_to(out / 'obj').as_posix()
        st = o.stat()
        e = man.get(rel)
        if e and e[1] == st.st_size and e[2] == st.st_mtime_ns:
            if file_sha256(o) == e[0]:
                verified += 1
            else:
                bad.append(o)
        elif record:
            man[rel] = (file_sha256(o), st.st_size, st.st_mtime_ns)
            verified += 1
        else:
            unrecorded.append(o)
    return verified, bad, unrecorded


def ninja_build(base, targets, env):
    for i in range(0, len(targets), 200):
        code = subprocess.run(base + targets[i:i + 200], cwd=ROOT, env=env).returncode
        if code:
            sys.exit(code)


def verify_objects(out, objs, main_out, pairs, base, env):
    """Verify every object before the link; see the module docstring. pairs: the generated objects hardlinked from
    main_out (main_objects; checked against its manifest, never recorded); the others belong to out."""
    t0 = time.monotonic()
    pairs = pairs or {}
    owned = [o for v in objs.values() for o in v if o.relative_to(out) not in pairs]
    shared = [o for v in objs.values() for o in v if o.relative_to(out) in pairs]
    man_path = out / 'obj' / MANIFEST
    man = read_manifest(man_path)
    for o in shared:   # an entry of an object this build compiled before it was reused
        man.pop(o.relative_to(out / 'obj').as_posix(), None)
    verified, bad, _ = check_objects(out, owned, man, True)
    recompiled = 0
    if bad:
        for o in bad:
            print(f'build_game: object {flag_path(o)} does not match its hash; deleting it to recompile')
            o.unlink()
        ninja_build(base, [ninja_path(o) for o in bad], env)
        recompiled = len(bad)
        verified += check_objects(out, bad, man, True)[0]
    write_manifest(man_path, man)
    if shared:
        main_man = read_manifest(main_out / 'obj' / MANIFEST)
        theirs = [pairs[o.relative_to(out)] for o in shared]
        v, bad, unrecorded = check_objects(main_out, theirs, main_man, False)
        verified += v
        if bad:
            for b in bad:
                print(f'build_game: shared object {flag_path(b)} does not match its hash in '
                      f'{flag_path(main_out / "obj" / MANIFEST)}', file=sys.stderr)
            sys.exit(f'build_game: run tools/build_game.py for {flag_path(main_out)} (it recompiles them), then rebuild '
                     f'{flag_path(out)}')
        if unrecorded:
            print(f'build_game: warning: {len(unrecorded)} shared objects have no current hash in '
                  f'{flag_path(main_out / "obj" / MANIFEST)}; build {flag_path(main_out)} once to record them')
    print(f'objects verified: {verified}, recompiled after a hash mismatch: {recompiled} ({time.monotonic() - t0:.1f} s)')


# ---- Windows job object: peak memory of a process tree
class IoCounters(ctypes.Structure):
    _fields_ = [(n, ctypes.c_ulonglong) for n in ('r_ops', 'w_ops', 'o_ops', 'r_bytes', 'w_bytes', 'o_bytes')]


class BasicLimits(ctypes.Structure):
    _fields_ = [('PerProcessUserTimeLimit', ctypes.c_longlong), ('PerJobUserTimeLimit', ctypes.c_longlong),
                ('LimitFlags', wt.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wt.DWORD),
                ('Affinity', ctypes.c_size_t), ('PriorityClass', wt.DWORD), ('SchedulingClass', wt.DWORD)]


class ExtendedLimits(ctypes.Structure):
    _fields_ = [('BasicLimitInformation', BasicLimits), ('IoInfo', IoCounters),
                ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]


JOB_OBJECT_EXTENDED_LIMIT_INFORMATION = 9
JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
CREATE_SUSPENDED = 0x4


def run_measured(cmd, env):
    """Run cmd in its own job object. Returns (exit code, seconds, peak bytes of one process, peak bytes of all).
    Off Windows: the largest resident set of one child process, and 0 for all of them (no job accounting)."""
    if not WIN:
        t0 = time.monotonic()
        code = subprocess.call(cmd, cwd=ROOT, env=env)
        peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024   # KiB on Linux
        return code, time.monotonic() - t0, peak, 0
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.CreateJobObjectW.restype = wt.HANDLE
    k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wt.LPCWSTR]
    k32.SetInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
    k32.QueryInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
    k32.AssignProcessToJobObject.argtypes = [wt.HANDLE, wt.HANDLE]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    ntdll = ctypes.WinDLL('ntdll')
    ntdll.NtResumeProcess.argtypes = [wt.HANDLE]

    job = k32.CreateJobObjectW(None, None)
    info = ExtendedLimits()
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE   # Ctrl+C stops every compile
    k32.SetInformationJobObject(job, JOB_OBJECT_EXTENDED_LIMIT_INFORMATION, ctypes.byref(info), ctypes.sizeof(info))
    t0 = time.monotonic()
    # Suspended until it is in the job, so the compilers it starts are counted from the first one.
    proc = subprocess.Popen(cmd, cwd=ROOT, env=env, creationflags=CREATE_SUSPENDED)
    if not k32.AssignProcessToJobObject(job, int(proc._handle)):
        print(f'build_game: cannot track memory (error {ctypes.get_last_error()})', file=sys.stderr)
    ntdll.NtResumeProcess(int(proc._handle))
    try:
        code = proc.wait()
    except KeyboardInterrupt:
        k32.CloseHandle(job)
        raise
    dt = time.monotonic() - t0
    k32.QueryInformationJobObject(job, JOB_OBJECT_EXTENDED_LIMIT_INFORMATION, ctypes.byref(info),
                                  ctypes.sizeof(info), None)
    k32.CloseHandle(job)
    return code, dt, info.PeakProcessMemoryUsed, info.PeakJobMemoryUsed


def total_ram():
    if not WIN:
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES')

    class MemStatus(ctypes.Structure):
        _fields_ = [('dwLength', wt.DWORD), ('dwMemoryLoad', wt.DWORD)] + \
                   [(n, ctypes.c_ulonglong) for n in ('total', 'avail', 'tpf', 'apf', 'tv', 'av', 'aev')]
    s = MemStatus()
    s.dwLength = ctypes.sizeof(s)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
    return s.total


def pe_sections(path):
    """{section name: virtual size} and SizeOfImage of a PE32+ file."""
    data = path.read_bytes()[:4096]
    pe = int.from_bytes(data[0x3C:0x40], 'little')
    nsec = int.from_bytes(data[pe + 6:pe + 8], 'little')
    opt = pe + 24
    image = int.from_bytes(data[opt + 56:opt + 60], 'little')
    table = opt + int.from_bytes(data[pe + 20:pe + 22], 'little')
    out = {}
    for i in range(nsec):
        s = data[table + 40 * i:table + 40 * (i + 1)]
        out[s[:8].rstrip(b'\0').decode(errors='replace')] = int.from_bytes(s[8:12], 'little')
    return out, image


def elf_sections(path):
    """{section name: size} of the allocated sections of an ELF64 file, and the extent they span in memory."""
    with open(path, 'rb') as f:
        head = f.read(64)
        shoff = int.from_bytes(head[0x28:0x30], 'little')
        shentsize, shnum, shstrndx = (int.from_bytes(head[o:o + 2], 'little') for o in (0x3A, 0x3C, 0x3E))
        f.seek(shoff)
        table = f.read(shentsize * shnum)
        sh = [table[i * shentsize:(i + 1) * shentsize] for i in range(shnum)]
        f.seek(int.from_bytes(sh[shstrndx][0x18:0x20], 'little'))
        names = f.read(int.from_bytes(sh[shstrndx][0x20:0x28], 'little'))
    out, lo, hi = {}, None, 0
    for s in sh:
        flags = int.from_bytes(s[0x08:0x10], 'little')
        addr, size = int.from_bytes(s[0x10:0x18], 'little'), int.from_bytes(s[0x20:0x28], 'little')
        if not flags & 2 or not size:   # SHF_ALLOC
            continue
        name = names[int.from_bytes(s[0:4], 'little'):].split(b'\0', 1)[0].decode(errors='replace')
        out[name] = out.get(name, 0) + size
        lo = addr if lo is None else min(lo, addr)
        hi = max(hi, addr + size)
    return out, hi - (lo or 0)


def objdump_tool():
    """The disassembler for tools/check_isa.py: llvm-objdump of --toolchain, else MSYS2's or the one on PATH."""
    suffix = '.exe' if WIN else ''
    for d in (TOOLCHAIN_BIN, UCRT if WIN else None):
        for name in ('llvm-objdump', 'objdump'):
            if d and (d / (name + suffix)).is_file():
                return str(d / (name + suffix))
    return check_isa.find_objdump()


def mib(n):
    return f'{n / (1 << 20):,.1f} MiB'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--version', default='v121', help='game version (default v121)')
    ap.add_argument('--cpu', choices=('v2', 'v3'), default='v3',
                    help='target CPU level: v3 (AVX2/FMA, default) or v2 (SSE4.2, for older CPUs; slower)')
    ap.add_argument('--gen', type=Path, help='generated C directory (default generated/<version>)')
    ap.add_argument('--out', type=Path, help='build directory (default build/<version>)')
    ap.add_argument('--modules', help='comma-separated subset of the layout modules (default all)')
    ap.add_argument('--jobs', type=int, help='parallel compiles (default: by memory budget and CPU count)')
    ap.add_argument('--compile-only', action='store_true', help='compile, do not link')
    ap.add_argument('--runtime', type=Path, help='runtime source directory (default runtime)')
    ap.add_argument('--full-build', action='store_true',
                    help="compile the generated C even where build/<version>'s objects could be reused")
    ap.add_argument('--verbose', action='store_true',
                    help="list the generated objects that do not reuse build/<version>'s, and why")
    ap.add_argument('--skip-runtime', default='',
                    help='comma-separated runtime/*.c names to leave out (the link needs another definition of what they '
                         'define)')
    ap.add_argument('--exefs', type=Path,
                    help="totk.exe's default ExeFS directory (default <work dir>/extracted/<version>/exefs, the work "
                         "dir being the [work] dir of config.local.toml, else build)")
    ap.add_argument('--romfs', type=Path, help="totk.exe's default RomFS directory with romfs.bin and index.json "
                                               '(default <work dir>/extracted/<version>/romfs)')
    ap.add_argument('--no-romfs', action='store_true',
                    help='build even when the RomFS directory has no index.json (the exe then stops at start)')
    ap.add_argument('--profile', type=Path, help="totk.exe's default profile directory (default build/profile for v121, "
                                                 "build/profile-<version> otherwise, so trying another version leaves "
                                                 "the main profile alone; saves load on 1.2.1 and 1.4.3 alike)")
    ap.add_argument('--toolchain', type=Path, help='llvm-mingw directory (with bin/clang.exe) to build with instead of '
                                                   'MSYS2 UCRT64 clang; on Linux an LLVM directory (bin/clang, '
                                                   'bin/llvm-ar) instead of the clang on PATH')
    ap.add_argument('--ninja', type=Path, help='ninja.exe to build with (default: MSYS2 UCRT64, else bin/ninja.exe of the '
                                               'release folder)')
    ap.add_argument('--sysroot', type=Path, help='Linux: the glibc headers and libraries to compile and link against '
                                                 'instead of the host\'s (the release\'s llvm/sysroot)')
    ap.add_argument('--deps', type=Path, help=f'with --toolchain: include/, lib/ and bin/ of Vulkan, SDL3, Opus, libvpx '
                                              f'and VMA (default {DEFAULT_DEPS.relative_to(ROOT).as_posix()})')
    ap.add_argument('--make-runtime-lib', action='store_true',
                    help=f'build only <out>/{LIB_NAME} from runtime/ (no generated C, no totk.exe)')
    ap.add_argument('--runtime-lib', type=Path, help=f'link against this {LIB_NAME} instead of compiling runtime/ '
                                                    f'({", ".join(sorted(INSTALL_SIDE))} and modules.c still compile)')
    ap.add_argument('--pgo', metavar='gen|FILE',
                    help='profile-guided optimisation, generated code at -O2: gen builds an instrumented totk.exe '
                         '(needs --toolchain on Windows: MSYS2 clang ships no profile runtime); FILE builds with that '
                         '.profdata (tools/pgo.py merge)')
    ap.add_argument('--gen-o2', action='store_true',
                    help='compile the generated code at -O2 without a profile (the --pgo level), for A/B builds')
    ap.add_argument('--fpform', action=argparse.BooleanOptionalAction, default=True,
                    help='compile the generated code with RT_FPFORM: cheaper exact forms of the FP result check and '
                         'FPCR tests (runtime/simd_fp.h, runtime/simd.h), bit-identical results; on by default, '
                         '--no-fpform builds the plain forms for A/B builds')
    ap.add_argument('--fpnative', action=argparse.BooleanOptionalAction, default=True,
                    help='compile the generated code with RT_FPNATIVE: skip FP result checks for IEEE add/sub/mul/div/'
                         'sqrt/madd/abd (runtime/simd_fp.h); on by default, --no-fpnative keeps the exact checks for '
                         'A/B builds')
    ap.add_argument('--expected', type=Path,
                    help='expected hashes (default tools/data/expected-<display version>.json)')
    ap.add_argument('--portable', action='store_true',
                    help='paths in build.ninja relative to the tools\' folder, also through .. (an install folder that '
                         'moves with its build kit and build folder)')
    args = ap.parse_args()
    set_cpu(args.cpu)
    if args.portable:
        global PORTABLE
        PORTABLE = True

    gen = (args.gen or ROOT / 'generated' / args.version).resolve()
    out = (args.out or ROOT / 'build' / args.version).resolve()
    if args.pgo:
        if args.pgo == 'gen' and WIN and not args.toolchain:
            sys.exit('--pgo gen: MSYS2 UCRT64 clang ships no profile runtime (clang_rt.profile); pass --toolchain with '
                     'an llvm-mingw directory')
        set_pgo(args.pgo, out)
    elif args.gen_o2:
        GEN_FLAGS[GEN_FLAGS.index('-O1')] = '-O2'
    if args.fpform:   # exact forms of runtime/simd_fp.h and simd.h, bit for bit the plain ones (tests/fpform_check.py)
        GEN_FLAGS.append('-DRT_FPFORM')
    if args.fpnative:
        GEN_FLAGS.append('-DRT_FPNATIVE')
    extracted = None if args.exefs and args.romfs else work_dir() / 'extracted' / args.version
    paths = {'exefs': (args.exefs or extracted / 'exefs').resolve(),
             'romfs': (args.romfs or extracted / 'romfs').resolve(),
             'profile': (args.profile or ROOT / 'build' / ('profile' if args.version == 'v121'
                                                           else f'profile-{args.version}')).resolve()}
    has_romfs = (paths['romfs'] / 'index.json').is_file()
    if not (has_romfs or args.no_romfs or args.make_runtime_lib or args.compile_only):
        sys.exit(f'{paths["romfs"] / "index.json"} not found: without the RomFS the game stops at start. Run '
                 'tools/extract.py (it writes extracted/<version> into the [work] dir of config.local.toml), pass '
                 '--romfs DIR, or --no-romfs to build without it')
    expected = args.expected
    if not expected:
        if args.version not in DISPLAY_VERSIONS:
            sys.exit(f'no expected hashes known for {args.version}; pass --expected')
        expected = ROOT / 'tools' / 'data' / f'expected-v{DISPLAY_VERSIONS[args.version]}.json'
    hashes = json.loads(Path(expected).read_text())['exefs_sha256']
    global CLANG, AR, WINDRES, NINJA, TOOLCHAIN_BIN, DEPS
    if args.ninja:
        NINJA = args.ninja.resolve()
    elif not NINJA.is_file() and (ROOT / 'bin' / ('ninja' + ('.exe' if WIN else ''))).is_file():
        NINJA = ROOT / 'bin' / ('ninja' + ('.exe' if WIN else ''))   # the release folder (tools/make_release.py)
    dlls = SDL3_DLLS
    suffix = '.exe' if WIN else ''
    if args.toolchain:
        TOOLCHAIN_BIN = (args.toolchain / 'bin').resolve()
        CLANG = TOOLCHAIN_BIN / f'clang{suffix}'
        AR = TOOLCHAIN_BIN / f'llvm-ar{suffix}'
        WINDRES = TOOLCHAIN_BIN / 'llvm-windres.exe'
        if PORTABLE and WIN:
            resource = sorted((TOOLCHAIN_BIN.parent / 'lib' / 'clang').glob('*'))
            if len(resource) != 1:
                sys.exit(f'--portable: {TOOLCHAIN_BIN.parent / "lib" / "clang"} holds {len(resource)} version folders')
            for flags in (GEN_FLAGS, RT_FLAGS):
                flags += ['-resource-dir', cmd_path(resource[0]), f'--sysroot={cmd_path(TOOLCHAIN_BIN.parent)}']
    if args.toolchain and WIN or args.deps and (args.toolchain or not WIN):   # Linux: --deps only, never deps-mingw
        DEPS = (args.deps or DEFAULT_DEPS).resolve()
        dlls = sorted((DEPS / 'bin').glob('*.dll')) if WIN else []
        if WIN and not any(d.name.lower() == 'renhdrum.dll' for d in dlls):
            rh = _renhdrum_dll()
            if rh and rh.is_file():
                dlls.append(rh)
        elif not WIN:
            rh = _renhdrum_so()
            if rh and rh.is_file():
                dlls.append(rh)
    if DEPS and not WIN:
        # A release (--deps): Opus, libvpx and zstd go into the executable, so it needs no more than libc, Vulkan and
        # the libSDL3.so.0 beside it
        for lib in ('opus', 'vpx', 'zstd'):
            LINK_LIBS[LINK_LIBS.index(f'-l{lib}')] = f'-l:lib{lib}.a'
    if args.sysroot and not WIN:
        # Every compile and the link: the game and totk-config then need no newer glibc than the sysroot's
        set_sysroot(args.sysroot)
    for tool in (CLANG, NINJA):
        if not tool.is_file():
            sys.exit(f'{tool} not found: install ' + ('MSYS2 UCRT64 clang, lld and ninja' if WIN else 'clang, lld and ninja')
                     + ' (docs/building.md)')
    set_cgp_scan()
    if not (gen / 'layout.json').is_file():
        sys.exit(f'{gen / "layout.json"} not found: run the generator first')

    layout = read_layout(gen)
    names = [n for n, _, _ in layout]
    wanted = args.modules.split(',') if args.modules else names
    unknown = [m for m in wanted if m not in names]
    if unknown:
        sys.exit(f'unknown modules {unknown}; the layout has {names}')
    linked = [m for m in names if m in wanted]
    # --make-runtime-lib builds runtime/ only, so it never reads the generated chunks
    mods = {} if args.make_runtime_lib else {m: chunk_files(gen, m) for m in linked}

    cpus = os.cpu_count() or 1
    free = hostmem.available_ram()
    budget = compile_budget(total_ram(), free)
    jobs = args.jobs or max(1, min(cpus, budget // JOB_MEM))
    if not args.jobs:
        print(f'build_game: {cpus} CPUs, {mib(budget)} for compile jobs'
              f'{"" if free is None else f" ({mib(free)} free memory)"}', flush=True)
    plugins = read_plugin_files(gen)
    missing = [n for n in names if n not in hashes and n not in plugins]
    if missing:
        sys.exit(f'{expected}: no exefs_sha256 for {missing}')
    write_if_changed(out / 'modules.c', module_glue(layout, linked, hashes, paths, args.version, plugins,
                                                    plt_bound_modules(gen, linked)))
    if has_romfs:
        count, size, dt = romfs_index.write(paths['romfs'], out)
        print(f'romfs index: {count} files, {mib(size)}, {dt:.1f} s')
    else:
        romfs_index.write_placeholder(out)
        print(f'build_game: warning: no {paths["romfs"] / "index.json"}; {EXE} will have no RomFS', file=sys.stderr)
    copy_romfs_patches(args.version, out)
    global RUNTIME
    RUNTIME = (args.runtime or RUNTIME).resolve()
    stale = stale_shaders(RUNTIME)
    if stale:
        sys.exit(f'{stale[0]}: its SPIR-V header no longer matches; run python tools/build_shaders.py')
    skip = {s for s in args.skip_runtime.split(',') if s}
    main_out = (ROOT / 'build' / args.version).resolve()
    pairs, skipped = None, []
    if args.make_runtime_lib:
        mods, linked, why = {}, [], ''
    elif args.full_build:
        why = '--full-build'
    elif args.toolchain:
        why = f'--toolchain {flag_path(args.toolchain)}'
    elif out == main_out:
        why = ''
    else:
        t0 = time.monotonic()
        pairs, why, skipped = main_objects(gen, main_out, RUNTIME, mods)
        dt = time.monotonic() - t0
    if out != main_out:   # forks hold hardlinks to the main build's objects; the main build keeps its own
        unlink_shared(out, mods, pairs or {})
    if pairs is not None:
        link_objects(out, pairs)
        total = sum(len(v) for v in mods.values())
        print(f'build_game: reused {len(pairs)} of {total} generated objects of {flag_path(main_out)} (hardlinks), '
              f'compiling {total - len(pairs)} ({dt:.1f} s to check)' +
              (' (--verbose lists them)' if skipped and not args.verbose else ''))
        if args.verbose:
            for o, reason in skipped:
                print(f'  compiles {o.as_posix()}: {reason}')
    elif why:
        print(f'build_game: compiling all generated C: {why}')
    runtime_lib = args.runtime_lib.resolve() if args.runtime_lib else None
    if runtime_lib and not runtime_lib.is_file():
        sys.exit(f'{runtime_lib} not found: build it with --make-runtime-lib')
    # The library leaves INSTALL_SIDE out, so a release that ships without one of them links with undefined symbols.
    missing = sorted(n for n in INSTALL_SIDE - skip if not (RUNTIME / n).is_file())
    if runtime_lib and missing:
        sys.exit(f'build_game: {", ".join(missing)} missing from {flag_path(RUNTIME)}: the release must ship every '
                 f'INSTALL_SIDE source beside {runtime_lib.name}')
    stamp = install_stamp(out, runtime_lib) if runtime_lib else None
    text, objs, exe, launch = ninja_file(gen, out, mods, jobs, skip, pairs or {}, runtime_lib, args.make_runtime_lib, stamp)
    write_if_changed(out / 'build.ninja', text)

    env = dict(os.environ)
    if WIN or TOOLCHAIN_BIN:
        env['PATH'] = str(TOOLCHAIN_BIN or UCRT) + os.pathsep + os.environ.get('PATH', '')
    base = [str(NINJA), '-f', str(out / 'build.ninja'), '-j', str(jobs)]
    nfiles = sum(len(v) for v in mods.values())
    print(f'build_game: {nfiles} generated files in {len(linked)} modules ({", ".join(linked)}), {jobs} jobs', flush=True)

    code, dt, peak_one, peak_all = run_measured(base + ['objects'], env)
    print(f'compile: {dt:.1f} s, peak {mib(peak_one)} per process' + (f', {mib(peak_all)} all processes' if WIN else ''))
    if code:
        sys.exit(code)
    for mod, files in objs.items():
        size = sum(o.stat().st_size for o in files)
        print(f'  {mod:8} {len(files):5} objects {mib(size):>14}')
    verify_objects(out, objs, main_out, pairs, base, env)
    if args.cpu == 'v2':
        # Inline assembly, target attributes and intrinsics pass -march=x86-64-v2 by; one vmovdqa of a YMM register
        # stops a CPU without AVX (tools/check_isa.py)
        fail = check_isa.check_objects(objs['runtime'], objdump_tool(), out / 'obj' / 'runtime' / 'isa-v2.json')
        if fail:
            sys.exit(f'build_game: {fail}')
    if args.compile_only:
        return
    if args.make_runtime_lib:
        exe.unlink(missing_ok=True)   # ar rcs would keep members of deleted sources
    targets = [flag_path(exe)] + ([flag_path(launch)] if launch else [])
    code, dt, peak_one, _ = run_measured(base + targets, env)
    print(f'link: {dt:.1f} s, peak {mib(peak_one)}')
    if code:
        print(f'build_game: link failed, {flag_path(exe)} is the old one (a running totk.exe from this dir, or an '
              f'antivirus that holds the file, locks it)',
              file=sys.stderr)
        sys.exit(code)
    if args.make_runtime_lib:
        print(f'{below_root(exe)}: {mib(exe.stat().st_size)}')
        return
    for dll in dlls:   # dynamic SDL3 (zlib), its libiconv (LGPL, unmodified DLL), and optional RenHDrum beside totk
        shutil.copy2(dll, exe.parent / dll.name)
    sections, image = pe_sections(exe) if WIN else elf_sections(exe)
    print(f'{below_root(exe)}: file {mib(exe.stat().st_size)}, '
          f'image {mib(image)}; ' + ', '.join(f'{k} {mib(v)}' for k, v in sections.items() if k.startswith('.') and v))
    if image > 3 * GiB // 2:
        print('build_game: warning: image over 1.5 GiB; RIP-relative code reaches only 2 GiB', file=sys.stderr)


if __name__ == '__main__':
    main()
