#!/usr/bin/env python3
"""First-run build pipeline for the release installer and the portable zip.

Runs the checks, then lifts and compiles the port on the player's machine, as a table of steps (name, weight, command
builder, done-marker). Standard library only, Python 3.11+, Windows and Linux.

    firstrun.py --dump DIR|ISO --update DIR [--eboot FILE] [--root DIR] [--build DIR] [--jobs N] [--toolchain DIR]
                [--log-dir DIR] [--log-name NAME] [--dry-run]
    firstrun.py --interactive [--portable] [same options; --dump/--update/--eboot become the defaults it offers]

  --root       the install (or source tree) holding the toolkit and our tools; default: two folders above this script
  --build      where everything generated goes; default launch.build_dir(root): <root>/build on Windows/portable,
               XDG data/project-helghast/build on native Linux (the dump is never written to, plan 4.4)
  --jobs       compile/lift job count; default from free RAM: (available - 8 GB) / 1.5 GB, clamped 1..8 (build-kz3.sh)
  --low-memory auto|on|off  one compile job, one lift worker, low priority (Linux: OOM score 1000; Windows: BELOW_NORMAL
               class + low memory priority) so the build is the first to give way; slower (step 9u). auto (default) = on
               when the PC has 8 GiB of physical RAM or less, said in the log; other PCs keep the free-RAM formula above
  --toolchain  an llvm-mingw folder (bin/x86_64-w64-mingw32-clang[.exe]), built with cmake/llvm-mingw.cmake; default:
               the payload's <root>/toolchain/llvm-mingw when present (pass 8), else cmake/mingw-w64.cmake (NixOS cross).
               The payload's toolchain/cmake, toolchain/ninja and (Windows) toolchain/python are used when present.
  --dump       the decrypted disc dump folder (holds PS3_GAME), or a decrypted disc ISO file. For an ISO the check step
               first checks the image (firstrun_check.py), then copies PS3_DISC.SFB and everything under PS3_GAME out of
               it into <root>/game/disc (the folder the installer's "copy the game files" uses) and the rest of the build
               uses that folder as the dump; the ISO is only read. Files already extracted with the same size are kept;
               not enough free disk space (the missing bytes + 1 GiB) stops with a message before anything is written.
  --log-dir    folder the setup.exe / zip was started from (Inno passes {src}); not writable -> the temp folder
  --log-name   default names.SETUP_LOG (Project-Helghast-setup.log); an earlier log of the same name is renamed with its start time
  --status-file  also keep the LOG line and the latest PROGRESS/RESULT line in this file (for the Inno wizard); after
                 RESULT ok=0 the REASON lines follow
  --stop-file    stop when this file appears (the wizard's Stop button): the running tool's process tree ends,
                 its step leaves no marker, RESULT step=cancelled, exit 130; the next start resumes there
  --dry-run    print the plan (steps, weights, done or pending, commands) and the log location; runs and writes nothing
  --interactive  the portable zip's text UI (run.cmd): asks for the dump, update and EBOOT
               (defaults: the arguments, else the last run's build/paths.json, else RPCS3's usual folder), runs the
               check until it passes (or the player quits), offers the one-shot version check (opt-in, asks first),
               writes kz3-install.ini, then builds with one console progress bar instead of the raw lines
  --portable   with --interactive: saves and settings stay in the install folder (kz3-install.ini portable=1)
  --bar        the console progress bar without the questions (the launcher's resume/rebuild in a console window)
  --font-dir   the player's PS3 firmware dev_flash/data/font folder (kz3.ini font_dir = KZ3_FONT_DIR; optional, pass 26;
               "-" = none, "auto" = font_guess beside the update); --interactive asks for it (default: RPCS3's
               folder beside the update when it holds the fonts)
  --font-copy  yes (default) | no: copy that folder's font files into <build>/fonts/ps3 and point kz3.ini there
               (step 9s), so the original may go; no = kz3.ini keeps pointing at the original folder
  --lang, --window-size  kz3.ini lang (KZ3_LANG) and window_size (KZ3_WINDOW_SIZE), optional
  --spu-fma    auto (default) = cpu_fma(): AVX + FMA3 -> the default build, else configure with -DKZ3_SPU_FMA=OFF
  --cleanup    ask|yes|no: delete the build intermediates (obj, recomp, spu, analysis) after a finished build;
               ask = a question with --interactive (default keep), else no. A later rebuild is then a full build.

After the build (stamp step) kz3.ini is written next to kz3.exe (launch.game_ini), so kz3.exe starts with no launch
options (pass 26; the runtime side is port/kz3/kz3_ini.h). The configure step links the EBOOT.elf it lifted into
kz3.exe (-DKZ3_EMBED_EBOOT, step 9s; port/kz3/kz3_embed.h): the exe checks its hash at start and needs no eboot line.
On native Linux, launch.state_root selects the separate XDG settings folder for kz3.ini; start through the launcher
so it passes KZ3_CONFIG_DIR. The install payload is read-only, including across upgrades: changed payload hashes
invalidate writable build objects instead of updating source timestamps.

Machine-readable lines on stdout, for the Inno wizard's output page and the zip's console:
  LOG path=<file>
  PROGRESS step=N/M name=<step> done=X total=Y elapsed=S pct=P      (P = whole pipeline, weights applied)
  REASON <text>                        (before RESULT ok=0, one per reason: the failing check's own message)
  RESULT ok=1|0 step=<failed step or -> elapsed=S
The compile step's done/total come from Ninja's "[x/y]" status lines. Every other line is the step's own output.

Resume: each finished step writes <build>/.firstrun/<NN>-<name>.done (JSON: the inputs fingerprint, duration). A
cancel (Ctrl+C, the wizard's Cancel = terminate) writes nothing for the running step, so the next start resumes at
the first unfinished step. The check step (firstrun_check.py) always runs first; if its facts change (another EBOOT,
other folders) every later marker is stale and the build starts over.

Exit 0 = built, 1 = a step failed, 2 = usage, 130 = cancelled.
Pass 12 (stage B, plan 4.11): every step ran through this file on the payload's Windows Python under Proton on
the 1.00 tree (lift byte-identical to the Linux one apart from CRLF; the exe boots like main's GCC build). The 1.14
tree (the default) went through it on native Windows 11: the installer built the
game in 422 s on a 16-core PC and the game reached the menus (docs/PROGRESS.md).
Weights: stage B at 4 jobs (pass 12, plan 4.11, measured on the 1.00 tree; not re-measured on 1.14); the shader
step's is an estimate.
"""
import argparse
import dataclasses
import datetime
import hashlib
import json
import os
import platform
import re
import urllib.parse
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field
from typing import Callable

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import firstrun_result  # noqa: E402  (the RESULT/REASON emitter and the launcher.log line, shared with KZ2)
import pathrules  # noqa: E402  (the one path-redaction rule of every log)
import names  # noqa: E402  (product name, file names, links: tools/release/names.py)

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_LOG_NAME = names.SETUP_LOG
MARKER_DIR = ".firstrun"
KEEP_LOG_COPIES = 5                      # the install's logs\ keeps the last five (plan 9.11)
NINJA_RE = re.compile(r"^\[(\d+)/(\d+)\]")
REASON_MAX = 900       # characters of one REASON line (a message box paragraph, not a log dump; pass 64: an input's
                       # line names its path, what is there and what it must hold)

# Lift constants per EBOOT version (tools/lift.sh: kz3ver.py DEFAULT, 114 by default; KZ3_EBOOT_VER=100 selects 1.00). The tree being built
# decides which one (tree_eboot_ver, pass 12): its runtime glue (port/) is written for one EBOOT's addresses, so a
# 1.14 lift under main's 1.00 glue (or the reverse) would build but not boot.
CODE_END_114 = "0xe753f4"
TOC_114 = "0x139fe40"
EBOOT_VERS = {"114": {"code_end": CODE_END_114, "toc": TOC_114, "check": "1.14"},
              "100": {"code_end": "0xdfbbd4", "toc": "0x132c960", "check": "1.00"}}
GIB = 1 << 30
# Release without debug info, at the verified build's optimisation level: the developer builds are RelWithDebInfo
# (-O2 -g); CMake's Release default is -O3, untried on the lifted chunks (more compile memory and time, ASSUMPTION).
RELEASE_FLAGS = "-O2 -DNDEBUG"
# tools/lift.sh's KZ3_LIFT_CHUNKS default (patch 3005): 64 chunks of 51-73k lines, ~1.5 GB per compile job instead of
# 4.4-6.7 GB for the lifter's default 8 (build-kz3.sh header). Pass 8: firstrun.py did not pass it before.
LIFT_CHUNKS = 64
# The lifts' worker count is capped (pass 12): stage B measured them at -j4 (PPU lift 30 s, its main process 2.3 GB;
# SPU lift 103 s, small workers); more workers were never measured and gain little on steps this short.
LIFT_JOBS_MAX = 4


# ---------------------------------------------------------------------------------------------------------- context
@dataclass
class Ctx:
    root: str
    build: str
    dump: str = ""
    iso: str = ""                   # the decrypted ISO the player picked, until the check step has extracted it
    progress: Callable | None = field(default=None, repr=False)   # (done, total) -> PROGRESS line, set by the Runner
    say: Callable | None = field(default=None, repr=False)        # line -> the run's output and log, set by the Runner
    update: str = ""
    eboot: str = ""
    jobs: int = 1
    toolchain: str = ""
    python: str = sys.executable
    cmake: str = "cmake"
    ninja: str = ""
    facts: dict = field(default_factory=dict)
    cache: dict = field(default_factory=dict, repr=False)
    font_dir: str = ""              # the player's firmware fonts (KZ3_FONT_DIR), optional (pass 26)
    lang: str = ""                  # KZ3_LANG, optional
    window_size: str = ""           # KZ3_WINDOW_SIZE, optional
    spu_fma: bool | None = None     # -DKZ3_SPU_FMA=ON/OFF from the CPU check (pass 26); None = CMake's default
    font_copy: bool = True          # copy font_dir into <build>/fonts/ps3 (step 9s); False = point at the original
    font_src: str = ""              # the folder the copy came from (paths.json, the log)
    low_memory: bool = False        # step 9u: one compile job, one lift worker, low priority (see low_memory_for)
    portable: bool | None = None   # Linux writable roots; None uses the saved mode / portable.txt

    def tool(self, *rel):
        """Our tools: <root>/kz3-setup/... in the release (plan 3, ASSUMPTION), <root>/tools/... in the source tree."""
        for base in ("kz3-setup", "tools"):
            p = os.path.join(self.root, base, *rel)
            if os.path.exists(p):
                return p
        return os.path.join(self.root, "tools", *rel)

    @property
    def ps3recomp(self):
        """The patched toolkit: <root>/ps3recomp in the release, work/ps3recomp-patched in the source tree."""
        for rel in ("ps3recomp", os.path.join("work", "ps3recomp-patched")):
            p = os.path.join(self.root, rel)
            if os.path.isdir(p):
                return p
        return os.path.join(self.root, "ps3recomp")

    @property
    def py(self):
        """The Python command for the steps' scripts: UTF-8 mode (pass 12, stage B: Windows Python's default text
        encoding is the ANSI code page, so the PPU lifter wrote its comments' em dashes as cp1252 0x97 where the Linux
        lift writes UTF-8; the C was otherwise identical). PYTHONUTF8 in env() as well; -X works in the embeddable
        Python's isolated mode, where environment variables may be ignored."""
        return [self.python, "-X", "utf8"]

    @property
    def ver(self):
        """The EBOOT version this tree is built for ("100" or "114"): tree_eboot_ver, read once."""
        if "ver" not in self.cache:
            self.cache["ver"] = tree_eboot_ver(self)
        return self.cache["ver"]

    def b(self, *rel):
        return os.path.join(self.build, *rel)

    def rooted(self, p):
        """A path for the fingerprint: one inside the install root is keyed relative to it ("<root>/game/disc"), so a
        moved or renamed install folder keeps its finished lift steps; an outside path is keyed as is."""
        rel = path_under(p, self.root)
        return p if rel is None else "<root>/" + rel

    def env(self):
        """Child environment: the bundled compiler, CMake and Ninja first on PATH (release layout, plan 3)."""
        extra = [os.path.join(self.toolchain, "bin")] if self.toolchain else []
        extra += [os.path.join(self.root, "toolchain", *d) for d in (("cmake", "bin"), ("ninja",))]
        e = dict(os.environ)
        e["PATH"] = os.pathsep.join([d for d in extra if os.path.isdir(d)] + [e.get("PATH", "")])
        e["PYTHONIOENCODING"] = "utf-8"
        e["PYTHONUTF8"] = "1"
        e["KZ3_EBOOT_VER"] = self.ver                                # the tree's EBOOT version (pass 12)
        e["KZ3_EBOOT_ELF"] = self.eboot
        e["KZ3_ANALYSIS_DIR"] = self.b("analysis")
        if fixups_file(self):
            e["PPU_JT_HINTS"] = self.b("analysis", "jt_hints.txt")    # written by lift_fixups.py before the lift
        return e

    def parts(self):
        """The build's inputs as three hashes (pass 4, plan 7): `base` = the folders and the EBOOT's identity from
        the check; `lift` = what the lifts read besides the EBOOT (lift_inputs_hash); `runtime` = the port version
        (VERSION.txt). A new release that changes only the runtime glue recompiles without lifting again."""
        key = {"dump": self.rooted(self.dump), "update": self.rooted(self.update), "eboot": self.rooted(self.eboot),
               "eboot_elf": self.facts.get("eboot_elf"), "update_sfo": self.facts.get("update")}
        if "lift" not in self.cache:
            self.cache["lift"] = lift_inputs_hash(self)
        return {"base": _h16(json.dumps(key, sort_keys=True)), "lift": self.cache["lift"],
                "runtime": _h16(port_version(self.root))}

    def fingerprint(self, keys=()):
        """One hash of `base` plus the named extra parts ("lift", "runtime"); a step's marker stores the one for
        its Step.keys, so a lift-input change re-runs the lifts but not the load and inventory steps."""
        p = self.parts()
        return p["base"] if not keys else _h16("|".join([p["base"]] + [p[k] for k in keys]))


# ------------------------------------------------------------------------------------------------- moved install folder
CMAKE_BAD = "[];"   # CMake treats these as list/bracket syntax in paths (firstrun_check.CMAKE_BAD_CHARS)


def _norm(p):
    return os.path.normcase(os.path.normpath(p)) if p else ""


def path_under(p, root):
    """The part of `p` below `root` with forward slashes ("" for the root itself), or None when it is outside."""
    a, b = _norm(os.path.abspath(p)) if p else "", _norm(os.path.abspath(root)) if root else ""
    if not a or not b:
        return None
    if a == b:
        return ""
    if a.startswith(b.rstrip(os.sep) + os.sep):
        # compare case-folded, return the original case (normcase lowercases on Windows; same length)
        return os.path.normpath(os.path.abspath(p))[len(b.rstrip(os.sep)) + 1:].replace(os.sep, "/")
    return None


def same_dir(a, b):
    """The same folder: equal after normalising, or (both exist) the same file system object."""
    if _norm(a) == _norm(b):
        return True
    try:
        return os.path.samefile(a, b)
    except OSError:
        return False


def cmake_cache_dirs(obj):
    """-> (CMAKE_HOME_DIRECTORY, CMAKE_CACHEFILE_DIR) of <obj>/CMakeCache.txt, "" for a missing entry or file."""
    home = cdir = ""
    try:
        with open(os.path.join(obj, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for ln in f:
                if ln.startswith("CMAKE_HOME_DIRECTORY:"):
                    home = ln.split("=", 1)[1].strip()
                elif ln.startswith("CMAKE_CACHEFILE_DIR:"):
                    cdir = ln.split("=", 1)[1].strip()
    except OSError:
        pass
    return home, cdir


def root_moved(ctx):
    """Public issue 20 follow-up: was <build>/obj (or the last finished build) made under another install
    folder? obj/CMakeCache.txt and build.ninja hold absolute paths: cmake refuses a cache from another folder and ninja
    would create the old output folders again, so the tree must not be reused. Compares the cache's source and cache
    folders with this root's, and the stamp's recorded root. -> (moved, old root or ""). The old root comes from the
    cache's source folder (<old>/port/kz3), else its build folder (<old>/build/obj), else the stamp's recorded root;
    "" only when none of them has the expected shape (then paths below the old folder cannot be rebased)."""
    home, cdir = cmake_cache_dirs(ctx.b("obj"))
    rec = (load_stamp(ctx) or {}).get("root")
    stamp_old = rec if rec and not same_dir(rec, ctx.root) else ""
    if home or cdir:   # the cache decides while obj/ has one: a cache made here is current, whatever the stamp says
        if home and not same_dir(home, os.path.join(ctx.root, "port", "kz3")):
            ok = _norm(home).endswith(_norm(os.path.join("port", "kz3")))
            return True, (os.path.dirname(os.path.dirname(home)) if ok else stamp_old)
        if cdir and not same_dir(cdir, ctx.b("obj")):
            ok = _norm(cdir).endswith(_norm(os.path.join("build", "obj")))
            return True, (os.path.dirname(os.path.dirname(cdir)) if ok else stamp_old)
        return False, ""
    # No cmake cache (obj/ never shipped or emptied): nothing absolute is left to go stale, the built exe is still
    # valid and a later compile configures afresh. The stamp's old root is only reported by old_root() for the paths.
    return False, ""


def _la():
    import launch   # here, not at the top: launch imports this module
    return launch


def old_root(ctx):
    """The folder this install was built in when it differs from ctx.root (cache first, else the stamp), or ""."""
    moved, old = root_moved(ctx)
    if moved:
        return old
    rec = (load_stamp(ctx) or {}).get("root")
    return rec if rec and not same_dir(rec, ctx.root) else ""


def rebase_path(p, old, new):
    """`p` with the leading folder `old` replaced by `new` when it lies below `old`, else `p`."""
    rel = path_under(p, old) if (p and old) else None
    return p if rel is None else os.path.normpath(os.path.join(new, *rel.split("/"))) if rel else new


def heal_moved_paths(root, build):
    """The recorded paths below the old install folder (an ISO copied to <root>/game/disc, the copied game files, the
    font copy) are rewritten in build/paths.json for the new folder; folders outside the install stay. Idempotent and
    quiet. The file is replaced whole (written aside, then swapped in). -> the old root when the install was moved,
    else "". When the install moved but the old folder cannot be derived (root_moved gives ""), nothing is rewritten:
    the recorded folders stay as they were and the launcher's decide() names any that are gone (missing-inputs), so
    the player picks them again. The launcher calls it before it decides, firstrun at its start."""
    ctx = Ctx(root=root, build=build)
    moved, old = root_moved(ctx)
    old = old or old_root(ctx)
    if not old:
        return ""
    p = os.path.join(build, "paths.json")
    try:
        with open(p, encoding="utf-8") as f:
            j = json.load(f)
    except (OSError, ValueError):
        return old
    ch = False
    for k in ("dump", "iso", "update", "eboot", "font_dir", "font_src"):
        if isinstance(j.get(k), str) and j[k] and _la().is_abs(j[k]):   # a root-relative path needs no rebasing
            n = rebase_path(j[k], old, root)
            ch |= n != j[k]
            j[k] = n
    if ch:
        if same_dir(build, _la().build_dir(root)):
            j = _la().paths_rel(j, root)
        tmp = p + ".tmp"   # written whole, then swapped in: a kill in between leaves the old file, never a cut one
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(j, f, indent=2)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, p)
    if not moved:   # nothing to rebuild: the stamp now records this folder, so the next start finds no move
        sp = os.path.join(build, "build-stamp.json")
        try:
            with open(sp, encoding="utf-8") as f:
                st = json.load(f)
            st["root"] = root
            with open(sp + ".tmp", "w", encoding="utf-8") as f:
                json.dump(st, f, indent=2)
            os.replace(sp + ".tmp", sp)
        except (OSError, ValueError):
            pass
    return old


def handle_moved_root(ctx, steps):
    """The first run's side of root_moved: empty obj/ through the clean path and drop the configure, compile and stamp
    markers, so those three run again (the lifted and analysis sources hold no absolute
    path, so they stay).
    -> the line for the console, or "" when the root did not move."""
    moved, old = root_moved(ctx)
    if not moved:
        return ""
    safe_clean(ctx, ctx.b("obj"))
    for i, st in enumerate(steps):
        if st.name in ("configure", "compile", "stamp"):
            try:
                os.remove(marker_path(ctx, i, st))
            except OSError:
                pass
    return ("The install folder was moved or renamed" + (f" (it was {old})" if old else "") +
            ": the compiler's files in build/obj name the old folder, so configure and compile run again "
            "(the lifted code is kept).")



# A child that cannot load a runtime library (vekta issue 94: a program ended with code 0 and wrote nothing after a
# "runtime DLL" error; here the code is read too, never only "non-zero"). Windows NTSTATUS values of the loader.
DLL_CODES = {0xC0000135: "a library (DLL) it needs was not found",                      # STATUS_DLL_NOT_FOUND
             0xC0000142: "a library (DLL) it needs failed to start",                    # STATUS_DLL_INIT_FAILED
             0xC000007B: "it or a library it needs is the wrong kind for this Windows",  # STATUS_INVALID_IMAGE_FORMAT
             0xC0000139: "a library it needs lacks a function it calls"}                # STATUS_ENTRYPOINT_NOT_FOUND
DLL_TEXT = re.compile(r"incorrectly installed|\.dll\b[^\n]{0,80}(was not found|not found|is missing|could not be loaded"
                      r"|failed to load)|(cannot|can't|unable to) (find|load) [^\n]{0,80}\.dll|code execution cannot proceed",
                      re.I)
DLL_ADVICE = ("Usually the antivirus removed or blocked a file of the bundled toolchain, or the install is incomplete: "
              "add the install folder to the antivirus exceptions, then reinstall Project Helghast and run it again.")


def child_dll_problem(prog, rc, text=""):
    """-> a player message naming the program when its exit code is a Windows library-load failure or its output says
    one (even with exit code 0), else "". prog: the program's path or name."""
    name = os.path.basename(str(prog)) or str(prog)
    code = (rc or 0) & 0xFFFFFFFF
    if code in DLL_CODES:
        return f"{name} could not start: {DLL_CODES[code]} (Windows code 0x{code:08X}). {DLL_ADVICE}"
    m = next((ln.strip() for ln in str(text).splitlines() if DLL_TEXT.search(ln)), "")
    if m:
        return f"{name} reported a runtime library problem: {m[:140]}. {DLL_ADVICE}"
    return ""


@dataclass
class Step:
    name: str                                   # short id, also the marker file name
    label: str                                  # what the wizard shows ("Lifting PPU code")
    weight: float                               # share of the whole bar (normalised over the table)
    commands: Callable[[Ctx], list]             # -> list of argv lists, run in order
    always: bool = False                        # run even when its marker exists (the check)
    ninja: bool = False                         # parse "[x/y]" for progress
    clean: Callable[[Ctx], list] = lambda c: []  # folders under <build> removed before a (re)run
    after: Callable[[Ctx], None] | None = None  # in-process work after the commands (record, stamp)
    keys: tuple = ()                            # extra fingerprint parts its marker depends on (Ctx.parts)
    optional: bool = False                      # a failure is logged, the result stays ok (the port is built)
    outputs: Callable[[Ctx], list] = lambda c: []   # files that must exist once its commands ended 0 (an exit code alone proves nothing)


def _h16(text):
    return hashlib.sha256(text.encode()).hexdigest()[:16]


LIFT_INPUTS = [   # (base: "root" | "tools" | "toolkit", glob) : what the PPU and SPU lifts read besides the EBOOT
    ("root", "port/spu/ppu_overrides.txt"), ("root", "port/spu/ppu_lift_fixups-*.txt"),
    ("root", "re/data/overrides/ppu_overrides-*.txt"), ("root", "re/data/overrides/ppu_lift_fixups-*.txt"),
    ("root", "re/data/spu_map_114.tsv"), ("root", "re/data/spu_seeds_114.tsv"),
    ("root", "re/data/spu_coverage_seeds.tsv"), ("root", "re/spu/native_gates.tsv"),
    ("tools", "jobmods.py"), ("tools", "elf_info.py"), ("tools", "spu/lift_spu.py"),
    ("tools", "spu/gen_spu_register.py"), ("tools", "spu/kz3ver.py"), ("tools", "release/lift_fixups.py"),
    ("toolkit", "tools/*.py"), ("toolkit", ".kz3-patchset"),
]


def lift_inputs_hash(c):
    """SHA-256 (16 hex) over the lift inputs' relative names and contents; a missing file counts as missing."""
    import glob
    tools = os.path.dirname(os.path.dirname(c.tool("release", "firstrun.py")))
    bases = {"root": c.root, "tools": tools, "toolkit": c.ps3recomp}
    h = hashlib.sha256()
    for base, pat in LIFT_INPUTS:
        hits = sorted(glob.glob(os.path.join(glob.escape(bases[base]), pat)))
        h.update(f"{base}:{pat}:{len(hits)}\n".encode())
        for p in hits:
            h.update(os.path.relpath(p, bases[base]).replace(os.sep, "/").encode() + b"\0")
            with open(p, "rb") as f:
                h.update(hashlib.sha256(f.read()).digest())
    return h.hexdigest()[:16]


# ------------------------------------------------------------------------------------------------- the step table
def cmd_check(c):
    a = [*c.py, c.tool("release", "firstrun_check.py"), "--dump", c.dump, "--json",
         "--target", EBOOT_VERS[c.ver]["check"], "--root", c.root, "--build", c.build, "--progress"]
    if c.iso and c.dump == c.iso:
        a.append("--skip-archive-hash")      # an ISO's archive is hashed after its files are extracted (iso_extract)
    if c.update:
        a += ["--update", c.update]
    if c.eboot:
        a += ["--eboot", c.eboot]
    return [a]


STAGED_EBOOT = "EBOOT.elf"   # the name the loader's outputs (EBOOT.imports.json, EBOOT.functions.json) and the lifts assume


def stage_eboot(c):
    """-> the path of the player's EBOOT under the fixed name EBOOT.elf in <build>/analysis (a copy; a hard link is
    not used, the source may be on another drive). ppu_loader names its outputs after the input file and the later
    steps read EBOOT.*.json, so a dump's "EBOOT (1).elf" or EBOOT-114.elf failed the lift (pass 53). c.eboot itself
    stays the player's file (hash, embed, KZ3_EBOOT_ELF)."""
    an = c.b("analysis")
    dst = os.path.join(an, STAGED_EBOOT)
    if os.path.abspath(c.eboot) == os.path.abspath(dst) or not os.path.isfile(c.eboot):
        return c.eboot   # (dry run: a placeholder; a missing file is the check step's error, not ours)
    os.makedirs(an, exist_ok=True)
    shutil.copyfile(c.eboot, dst)
    return dst


def cmd_load(c):
    pt, an = c.ps3recomp, c.b("analysis")
    staged = stage_eboot(c)
    return [[*c.py, os.path.join(pt, "tools", "ppu_loader.py"), staged, "-o", an],
            [*c.py, os.path.join(pt, "tools", "find_functions.py"), c.eboot,
             "--seed-json", os.path.join(an, "EBOOT.functions.json"), "--output", os.path.join(an, "functions.json")]]


def cmd_inventory(c):
    an = c.b("analysis")
    return [[*c.py, c.tool("jobmods.py"), c.eboot, "--out", os.path.join(an, "jobmods"),
             "--tsv", os.path.join(an, "jobmods.tsv")],
            [*c.py, c.tool("elf_info.py"), c.eboot, "--imports", os.path.join(an, "imports.tsv"),
             "--spu-dir", os.path.join(an, "spu_images")]]


def tree_eboot_ver(c):
    """The EBOOT version the tree's glue is written for: `DEFAULT = "100"|"114"` in its tools/spu/kz3ver.py (the
    one-word switch tools/lift.sh reads too), else "114" ('s target).
    Pass 12: firstrun.py assumed 114 everywhere, so on a 1.00 tree it lifted the wrong EBOOT layout."""
    try:
        with open(c.tool("spu", "kz3ver.py"), encoding="utf-8") as f:
            m = re.search(r'^DEFAULT = "(100|114)"', f.read(), re.M)
        return m.group(1) if m else "114"
    except OSError:
        return "114"


def version_table(c, name):
    """A per-version lift table: port/spu/<name>, else re/data/overrides/<name> (tools/lift.sh's order), or ""."""
    for p in (os.path.join(c.root, "port", "spu", name), os.path.join(c.root, "re", "data", "overrides", name)):
        if os.path.isfile(p):
            return p
    return ""


def fixups_file(c):
    """ppu_lift_fixups-<ver>.txt (the file tools/lift.sh uses), or "" when this tree has none."""
    return version_table(c, f"ppu_lift_fixups-{c.ver}.txt")


def overrides_file(c):
    """The PPU override table for this tree's EBOOT version, as tools/lift.sh picks it: port/spu/ppu_overrides.txt
    for 1.00, ppu_overrides-<ver>.txt for the others. The tables hold function addresses, so another version's
    table replaces the wrong functions and leaves the right ones lifted (issue #3: the 1.14 fiber scheduler ran as
    lifted code in every installer build); a missing table stops the lift instead of falling back."""
    p = (os.path.join(c.root, "port", "spu", "ppu_overrides.txt") if c.ver == "100"
         else version_table(c, f"ppu_overrides-{c.ver}.txt"))
    if not p or not os.path.isfile(p):
        raise StepFailed(f"the {c.ver} PPU override table (ppu_overrides-{c.ver}.txt) is missing from this install; "
                         "reinstall Project Helghast")
    return p


def lift_jobs(c):
    """Lift workers: the job count capped at LIFT_JOBS_MAX; one in the low-memory mode."""
    return 1 if c.low_memory else min(c.jobs, LIFT_JOBS_MAX)


def cmd_ppu_lift(c):
    # The 1.14 lift fixups (plan 10.3, pass 4): lift_fixups.py writes functions.fixed.json and jt_hints.txt (the
    # lifter reads the hints through PPU_JT_HINTS, set in Ctx.env); without a fixups file the list is lifted as is.
    an = c.b("analysis")
    funcs, cmds = os.path.join(an, "functions.json"), []
    if fixups_file(c):
        cmds.append([*c.py, c.tool("release", "lift_fixups.py"), "--fixups", fixups_file(c), "--functions", funcs,
                     "--out", os.path.join(an, "functions.fixed.json"), "--jt-hints", os.path.join(an, "jt_hints.txt")])
        funcs = os.path.join(an, "functions.fixed.json")
    return cmds + [[*c.py, os.path.join(c.ps3recomp, "tools", "ppu_lifter.py"), c.eboot,
                    "--functions", funcs,
                    "--hle-stubs", os.path.join(an, "EBOOT.imports.json"), "--toc", EBOOT_VERS[c.ver]["toc"],
                    "--code-end", EBOOT_VERS[c.ver]["code_end"],
                    "--overrides", overrides_file(c),
                    "-j", str(lift_jobs(c)), "--chunks", str(LIFT_CHUNKS), "--output", c.b("recomp")]]


def cmd_spu_lift(c):
    # The SPU tools read their inputs through tools/spu/kz3ver.py; KZ3_EBOOT_VER=114, KZ3_EBOOT_ELF and
    # KZ3_ANALYSIS_DIR (Ctx.env) point it at this build's EBOOT and analysis folder. ASSUMPTION: kz3ver.py reads the
    # last two once the requested SPU change lands (pass 4); until then it reads
    # work/analysis-114.
    return [[*c.py, c.tool("spu", "lift_spu.py"), "--ps3recomp", c.ps3recomp, "--out", c.b("spu"),
             "-j", str(lift_jobs(c))],
            [*c.py, c.tool("spu", "gen_spu_register.py"), "--lift", c.b("spu"), "--out", c.b("spu", "gen")]]


def payload_tools(root):
    """The release's bundled tools that exist (plan 3: <root>/toolchain/...; fetched by fetch_toolchain.py and copied
    by assemble_payload.py --toolchain): llvm_mingw (folder), cmake, ninja, python (Windows only: python.exe)."""
    exe = ".exe" if os.name == "nt" else ""
    t = os.path.join(root, "toolchain")
    found = {}
    lm = os.path.join(t, "llvm-mingw")
    if os.path.isfile(os.path.join(lm, "bin", "x86_64-w64-mingw32-clang" + exe)):
        found["llvm_mingw"] = lm
    for k, p in (("cmake", os.path.join(t, "cmake", "bin", "cmake" + exe)), ("ninja", os.path.join(t, "ninja", "ninja" + exe)),
                 ("python", os.path.join(t, "python", "python.exe"))):
        if os.path.isfile(p) and (k != "python" or os.name == "nt"):
            found[k] = p
    return found


def cm_path(p, sep=os.sep):
    """A path for a CMake -D value: forward slashes on Windows (pass 11). A backslash in a -D value that a CMake
    file later expands inside a string (LLVM_MINGW_ROOT -> CMAKE_C_COMPILER, RECOMP_DIR) can be read as an escape
    (ASSUMPTION: not seen yet; stage A runs the Windows CMake); forward slashes work on every Windows CMake.
    A no-op on Linux."""
    return p.replace("\\", "/") if sep == "\\" else p


def cmd_configure(c):
    refuse_future_files(c)
    a = [c.cmake, "-S", os.path.join(c.root, "port", "kz3"), "-B", c.b("obj"), "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_C_FLAGS_RELEASE={RELEASE_FLAGS}",
         f"-DCMAKE_CXX_FLAGS_RELEASE={RELEASE_FLAGS}", f"-DPS3RECOMP_DIR={cm_path(c.ps3recomp)}",
         f"-DRECOMP_DIR={cm_path(c.b('recomp'))}", f"-DKZ3_SPU_DIR={cm_path(c.b('spu'))}",
         f"-DPython3_EXECUTABLE={cm_path(c.python)}"]
    if c.ninja:
        a.append(f"-DCMAKE_MAKE_PROGRAM={cm_path(c.ninja)}")
    if c.toolchain:     # llvm-mingw: the release's compiler, cmake/llvm-mingw.cmake (pass 8)
        a += [f"-DCMAKE_TOOLCHAIN_FILE={cm_path(os.path.join(c.root, 'cmake', 'llvm-mingw.cmake'))}",
              f"-DLLVM_MINGW_ROOT={cm_path(c.toolchain)}"]
    else:
        a += [f"-DCMAKE_TOOLCHAIN_FILE={cm_path(os.path.join(c.root, 'cmake', 'mingw-w64.cmake'))}"]
    if c.eboot and embed_supported(c.root):   # step 9s: the EBOOT this build lifted, linked into kz3.exe (port/kz3/kz3_eboot_blob.c, .incbin)
        a.append(f"-DKZ3_EMBED_EBOOT={cm_path(c.eboot)}")
    if c.spu_fma is not None:   # patch 1097: -mfma for the lifted SPU code needs AVX + FMA3 (cpu_fma below)
        a.append(f"-DKZ3_SPU_FMA={'ON' if c.spu_fma else 'OFF'}")
    return [a]


def _clang(toolchain):
    for n in ("x86_64-w64-mingw32-clang.exe", "clang.exe", "x86_64-w64-mingw32-clang", "clang"):
        p = os.path.join(toolchain, "bin", n)
        if toolchain and os.path.isfile(p):
            return p
    return ""


def cpu_fma(toolchain="", run=subprocess.run, system=None, cpuinfo="/proc/cpuinfo", pf=None):
    """Does this CPU (and OS) run AVX + FMA3 code? -> (True/False/None, how). Standard library only.

    1. the bundled compiler's own host probe: `clang -march=native -dM -E -` defines __AVX__ and __FMA__ only when
       the CPU has them and the OS saves the AVX state (LLVM checks XGETBV); the same facts kz3_cpu_check.c asks for.
    2. Windows without it: IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE = 40). ASSUMPTION: AVX2 implies
       FMA3 (true of every Intel and AMD CPU with AVX2); an AVX + FMA3 CPU without AVX2 (AMD Piledriver) gets the
       slower OFF build, which still runs.
    3. elsewhere: the avx and fma flags of /proc/cpuinfo.
    None = unknown: CMake's default (ON) stays and kz3.exe's own check says so if the CPU lacks them."""
    cc = _clang(toolchain)
    if cc:
        try:
            r = run([cc, "-march=native", "-dM", "-E", "-x", "c", "-"], input="", capture_output=True, text=True,
                    timeout=120)
            if r.returncode == 0 and "__x86_64__" in r.stdout:
                d = set(re.findall(r"#define (__\w+__) ", r.stdout))
                return ("__AVX__" in d and "__FMA__" in d), f"{os.path.basename(cc)} -march=native"
        except (OSError, subprocess.SubprocessError):
            pass
    system = system or platform.system()
    if system == "Windows":
        try:
            if pf is None:
                import ctypes
                pf = ctypes.windll.kernel32.IsProcessorFeaturePresent
            return bool(pf(40)), "IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)"
        except (OSError, AttributeError, ImportError):
            return None, "unknown (no compiler probe, no IsProcessorFeaturePresent)"
    try:
        with open(cpuinfo, encoding="utf-8", errors="replace") as f:
            flags = next((ln.split(":", 1)[1].split() for ln in f if ln.startswith("flags")), None)
        if flags is not None:
            return ("avx" in flags and "fma" in flags), cpuinfo
    except OSError:
        pass
    return None, "unknown"


SOURCES_RECORD = ("_firstrun_sources.json",)   # under <build>: the payload hashes of the last finished build


def payload_hashes(root):
    """{path: sha256} of the payload's own files from <root>/manifest.json (assemble_payload.py); {} for a source
    tree (no manifest)."""
    try:
        with open(os.path.join(root, "manifest.json"), encoding="utf-8") as f:
            return {e["path"]: e["sha256"] for e in json.load(f).get("files", [])}
    except (OSError, ValueError, KeyError, TypeError):
        return {}


def prepare_sources(c):
    """configure's clean hook (pass 18, plan 4.17). Installing over an earlier version keeps each payload file's
    own time stamp (Inno), so a source that changed can be older than the object built from the old one and ninja
    skips it (pass 18 under Proton: a changed port/kz3/main.cpp, "ninja: no work to do"). So, against the hashes
    recorded by the last finished build: every changed payload file gets the current time (ninja then rebuilds what
    depends on it), and a changed toolchain/ file empties obj/ (ninja does not track the compiler binary).
    No record (first build, a source tree) touches nothing. -> folders to clean."""
    cur = payload_hashes(c.root)
    try:
        with open(c.b(*SOURCES_RECORD), encoding="utf-8") as f:
            prev = json.load(f)
    except (OSError, ValueError):
        return []
    if not cur or not isinstance(prev, dict):
        return []
    if _la().linux_layout():
        # An AppImage's payload is immutable, and timestamps can go backwards on an
        # upgrade. Invalidate objects through the writable build tree instead of
        # touching payload sources. The lift output and its fingerprints stay intact.
        c.touched = []
        return [c.b("obj")] if cur != prev else []
    now, touched, tool = time.time(), [], False
    for path, h in sorted(cur.items()):
        if prev.get(path) == h:
            continue
        if path.startswith("toolchain/"):
            tool = True
            continue
        f = os.path.join(_la().state_root(c.root, c.portable), *path.split("/"))
        if os.path.isfile(f):
            os.utime(f, (now, now))
            touched.append(path)
    c.touched = touched
    return [c.b("obj")] if tool else []


def record_sources(c):
    cur = payload_hashes(c.root)
    if cur:
        with open(c.b(*SOURCES_RECORD), "w", encoding="utf-8") as f:
            json.dump(cur, f, indent=0, sort_keys=True)


FUTURE_SLACK_S = 120   # a file this far past the clock counts as future-dated


def future_files(c, now=None):
    """Port files dated in the future (by more than FUTURE_SLACK_S): ninja regenerates build.ninja forever when a CMake
    input is newer than anything it writes ("manifest 'build.ninja' still dirty after 100 tries"). Seen 2026-10-28 with
    an installer that kept the build machine's UTC times as local times (fixed: kz3.iss TimeStampsInUTC=yes). Scans the
    installed sources (not build/, game/ or the toolchain) and the EBOOT the build embeds. -> (count, newest path)."""
    now = time.time() if now is None else now
    n, worst, worst_t = 0, None, 0.0
    paths = []
    for top in ("port", "cmake", "ps3recomp", "re", "tools"):
        for d, dirs, files in os.walk(os.path.join(c.root, top)):
            paths += [os.path.join(d, f) for f in files]
    if c.eboot:
        paths.append(c.eboot)
    for p in paths:
        try:
            t = os.stat(p).st_mtime
        except OSError:
            continue
        if t > now + FUTURE_SLACK_S:
            n += 1
            if t > worst_t:
                worst, worst_t = p, t
    return n, worst


def refuse_future_files(c):
    n, worst = future_files(c)
    if n:
        raise StepFailed(
            f"{n} file(s) of the port are dated in the future (newest: {worst}), so the build cannot settle. Check that "
            "the PC's date, time and time zone are right; then reinstall with the current installer, or wait until "
            "that time has passed and run the setup again.")


def cmd_compile(c):
    refuse_future_files(c)
    return [[c.cmake, "--build", c.b("obj"), "-j", str(c.jobs)]]


FONT_EXTS = (".ttf", ".ttc", ".otf", ".pgf")   # what a firmware dev_flash/data/font folder holds


def ps3_font_dest(build):
    return os.path.join(build, "fonts", "ps3")


def copy_ps3_fonts(src, dest):
    """Mirror the font files at the top of src (an already-extracted firmware font folder, never PS3UPDAT.PUP) into
    dest: copies a missing or different-size file, removes font files src no longer has. -> (copied, removed)."""
    want = {n for n in os.listdir(src) if n.lower().endswith(FONT_EXTS) and os.path.isfile(os.path.join(src, n))}
    os.makedirs(dest, exist_ok=True)
    copied = removed = 0
    for n in sorted(want):
        a, b = os.path.join(src, n), os.path.join(dest, n)
        if os.path.isfile(b) and os.path.getsize(a) == os.path.getsize(b):
            continue
        shutil.copyfile(a, b)
        copied += 1
    for n in os.listdir(dest):
        if n not in want and n.lower().endswith(FONT_EXTS):
            os.remove(os.path.join(dest, n))
            removed += 1
    return copied, removed


def place_ps3_fonts(c):
    """Step 9s: the chosen font folder copied into the install (<build>/fonts/ps3), kz3.ini then points there and
    the original may go; with font_copy off, kz3.ini keeps the original. A folder that is already the copy (a resume
    reads it back from paths.json) is left as is. -> the folder kz3.ini names."""
    if not c.font_dir:
        return ""
    dest = ps3_font_dest(c.build)
    if os.path.normcase(os.path.abspath(c.font_dir)) == os.path.normcase(os.path.abspath(dest)):
        return dest
    c.font_src = c.font_dir
    if not c.font_copy:
        return c.font_dir
    copied, removed = copy_ps3_fonts(c.font_dir, dest)
    print(f"firmware fonts: {copied} copied, {removed} removed -> {dest}", flush=True)
    return dest


class StepFailed(Exception):
    """A step's in-process work failed; the message is for the player (the Runner logs it and ends with RESULT ok=0)."""


ISO_NAMES = {n.lower(): n for n in ("PS3_DISC.SFB", "PS3_GAME/PARAM.SFO", "PS3_GAME/USRDIR/EBOOT.BIN",
                                     "PS3_GAME/USRDIR/data_ps3.psarc")}   # the disc's own spelling
ISO_MARGIN = 1 << 30           # free space kept beyond the bytes still to copy out of the ISO


def iso_dest(c):
    """Where an ISO's files go: the folder the installer's "copy the game files" uses for a folder dump."""
    return os.path.join(_la().state_root(c.root, c.portable), "game", "disc")


def iso_extract(c, say=print, progress=None, free=None, hash_psarc=False):
    """Copy PS3_DISC.SFB and every file under PS3_GAME out of the decrypted ISO c.iso into iso_dest(c), then point
    c.dump there. Files already there with the size the ISO says are kept (a half copy resumes; a copy is written as
    <name>.part and renamed). The runtime reads PARAM.SFO, USRDIR/data_ps3.psarc, the patch folders, the trophy files
    (TROPDIR) and the icon from PS3_GAME; the EBOOT.BIN is the check's. hash_psarc: after the copy, A1 (firstrun_check)
    hashes the extracted data_ps3.psarc, on the same progress scale (so the image is read once). Raises StepFailed with a
    plain message."""
    import iso9660
    dest = iso_dest(c)
    try:
        with iso9660.Iso(c.iso) as im:
            files = [("PS3_DISC.SFB", e) for e in [im.lookup("PS3_DISC.SFB")] if e is not None and not e.is_dir]
            files += [("PS3_GAME/" + rel, e) for rel, e in im.walk("PS3_GAME")]
            if not any(r == "PS3_GAME/PARAM.SFO" for r, _ in files):
                raise StepFailed("the ISO holds no PS3_GAME/PARAM.SFO")
            for _, e in files:
                if not im.in_image(e):
                    raise StepFailed("the ISO is truncated (a file reaches past the end of the image); get a complete copy")
            total = sum(e.size for _, e in files)

            def target(rel):      # the runtime opens these by their disc names; ISO 9660 stores upper case
                rel = ISO_NAMES.get(rel.lower(), rel)
                return os.path.join(dest, *rel.split("/"))

            def have(rel, e):
                p = target(rel)
                return os.path.isfile(p) and os.path.getsize(p) == e.size
            todo = [(r, e) for r, e in files if not have(r, e)]
            need = sum(e.size for _, e in todo)
            if need:
                os.makedirs(dest, exist_ok=True)
                avail = (free or shutil.disk_usage)(dest).free
                if avail < need + ISO_MARGIN:
                    raise StepFailed(
                        f"Not enough free disk space to copy the game files out of the ISO: {(need + ISO_MARGIN) / GIB:.1f} GiB "
                        f"are needed (the copy is {need / GIB:.1f} GiB) and {avail / GIB:.1f} GiB are free on the drive of "
                        f"{dest}. Free some space, or install into a folder on a drive with more room, and run the setup again")
            extra = 0
            if hash_psarc:
                extra = next((e.size for rel, e in files if rel.lower() == "ps3_game/usrdir/data_ps3.psarc"), 0)
            say(f"iso: {len(files)} files, {total / GIB:.2f} GiB from {os.path.basename(c.iso)}; "
                f"{len(files) - len(todo)} already extracted, {need / GIB:.2f} GiB to copy into {dest}")
            done = total - need
            for rel, e in todo:
                p = target(rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                base = done

                def cb(d, t, base=base):
                    if progress:
                        progress(base + d, total + extra)
                im.copy(rel, p, cb)
                done += e.size
            if progress and not extra:
                progress(total, total)
    except iso9660.IsoEncrypted as e:
        raise StepFailed(str(e))
    except iso9660.IsoError as e:
        raise StepFailed(f"cannot read the ISO: {e}")
    except OSError as e:
        raise StepFailed(f"copying out of the ISO failed: {e.strerror or e} ({e.filename or dest})")
    c.dump = dest
    say(f"iso: extracted; the dump is now {dest}")
    if hash_psarc and extra:
        import firstrun_check as fc
        rep = fc.Report()
        fc.check_psarc_hash(rep, target("PS3_GAME/USRDIR/data_ps3.psarc"), (c.facts.get("disc") or {}).get("TITLE_ID"),
                            cache_dir=c.build, progress=(lambda d, t: progress(total + d, total + extra)) if progress else None)
        if progress:
            progress(total + extra, total + extra)
        for chk in rep.checks:
            say(f"{chk['level']:4} {chk['code']}: {chk['message']}")
        if not rep.passed:
            raise StepFailed(next(chk["message"] for chk in rep.checks if chk["level"] == "FAIL"))
        c.facts.setdefault("psarc", {}).update(rep.facts.get("psarc", {}))


def after_check(c):
    if c.iso and c.dump == c.iso:
        iso_extract(c, say=c.say or (lambda s: print(s, flush=True)), progress=c.progress, hash_psarc=True)
    after_record(c)


def after_record(c):
    """Write paths.json (the launcher reads it): the three paths and the check's facts."""
    os.makedirs(c.build, exist_ok=True)
    try:
        c.font_dir = place_ps3_fonts(c)
    except OSError as e:   # a font folder that cannot be read: the fonts are optional, keep the original
        print(f"firmware fonts: not copied ({e.strerror}); kz3.ini points at the original folder", flush=True)
    j = {"dump": c.dump, "iso": c.iso, "update": c.update, "eboot": c.eboot, "facts": c.facts,
         "font_dir": c.font_dir, "font_src": c.font_src, "lang": c.lang, "window_size": c.window_size}
    if os.path.exists(c.build) and same_dir(c.build, _la().build_dir(c.root, c.portable)):
        j = _la().paths_rel(j, c.root)   # paths inside the install are stored relative to it (la.load_json expands them)
    with open(c.b("paths.json"), "w", encoding="utf-8") as f:
        json.dump(j, f, indent=2)


def eboot_stat(path):
    """[size, whole-second mtime] of the EBOOT, or None: the launcher's cheap "did it change since the build"."""
    try:
        st = os.stat(path)
        return [st.st_size, int(st.st_mtime)]
    except OSError:
        return None


NOTICE_FONTS = ("Rajdhani-Medium.ttf", "Rajdhani-Bold.ttf", "NotoSans-Regular.ttf")   # + the Cyrillic/Greek fallback (#60)


SDL3_PAYLOAD = "runtime/SDL3.dll"


def place_sdl3(root, build):
    """Copy <root>/runtime/SDL3.dll (shipped in the payload, assemble_payload SDL3_DEST) next to <build>/kz3.exe: the game
    loads it from its own folder for native pads (patch 4010; without it pads fall back to XInput). Copies only a missing
    or different file (size, then hash); -> True when it copied. Called after every build and by the launcher."""
    src, dst = os.path.join(root, *SDL3_PAYLOAD.split("/")), os.path.join(build, "SDL3.dll")
    if not os.path.isfile(src):
        return False
    if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src) and file_sha256(dst) == file_sha256(src):
        return False
    os.makedirs(build, exist_ok=True)
    shutil.copyfile(src, dst)
    return True


def place_fonts(root, build):
    """Copy <root>/fonts/Rajdhani-*.ttf and NotoSans-Regular.ttf (shipped in the payload, assemble_payload FONTS) to <build>/fonts/, next to
    kz3.exe: the runtime's error notice loads them privately from <exe dir>\\fonts (RSX pass 38; without them it
    falls back to the Windows UI font). Copies only a missing or different-size file; -> names copied. Called after
    every build and by the launcher before each start (an install from before the fonts shipped gets them too)."""
    done = []
    for fn in NOTICE_FONTS:
        src, dst = os.path.join(root, "fonts", fn), os.path.join(build, "fonts", fn)
        if not os.path.isfile(src):
            continue
        if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src):
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        done.append(fn)
    return done


def place_lang(root, build):
    """Copy <root>/lang/port_ui.tsv (shipped in the payload, assemble_payload RULES) to <build>/lang/, next to kz3.exe: the
    runtime's port UI text (kz3_tr.h) reads <exe dir>\\lang\\port_ui.tsv cell by cell before its embedded copy, so a
    table newer than the exe still applies. Copies only a missing or different file; -> names copied. Called after every
    build and by the launcher before each start (network pass 45)."""
    done = []
    src, dst = os.path.join(root, "lang", "port_ui.tsv"), os.path.join(build, "lang", "port_ui.tsv")
    if not os.path.isfile(src):
        return done
    if os.path.isfile(dst) and file_sha256(dst) == file_sha256(src):
        return done
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    return ["port_ui.tsv"]


def embed_supported(root):
    """The payload's runtime can link the EBOOT into kz3.exe (step 9s: port/kz3/kz3_eboot_blob.c). An older payload
    cannot; its exe still needs kz3.ini's eboot line."""
    return os.path.isfile(os.path.join(root, "port", "kz3", "kz3_eboot_blob.c"))


def cache_root_supported(root):
    """The payload's runtime reads kz3.ini cache_root (KZ3_CACHE_ROOT): the dump is the VFS root, read in place, and
    every write goes to the cache root, so no directory junction is needed (port/kz3/kz3_ini.h)."""
    try:
        with open(os.path.join(root, "port", "kz3", "kz3_ini.h"), encoding="utf-8", errors="replace") as f:
            return "KZ3_CACHE_ROOT" in f.read()
    except OSError:
        return False


def file_sha256(path):
    """-> the file's SHA-256 (hex), or "" (no file): build-stamp.json's eboot_embedded, the EBOOT linked into kz3.exe."""
    if not path or not os.path.isfile(path):
        return ""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def after_stamp(c):
    exe = c.b("obj", "kz3.exe")
    if os.path.isfile(exe):
        shutil.copy2(exe, c.b("kz3.exe"))
    place_fonts(c.root, c.build)
    place_lang(c.root, c.build)
    place_sdl3(c.root, c.build)
    record_sources(c)
    stamp = {"inputs": c.fingerprint(("lift", "runtime")), "parts": c.parts(), "version": port_version(c.root),
             "eboot_stat": eboot_stat(c.eboot), "facts": c.facts, "jobs": c.jobs,
             "toolchain": c.toolchain or "cross", "root": c.root, "spu_fma": c.spu_fma, "eboot_embedded": file_sha256(c.eboot) if embed_supported(c.root) else "",
             "cache_root": cache_root_supported(c.root),
             "built": datetime.datetime.now().isoformat(timespec="seconds")}
    pf = os.path.join(c.ps3recomp, ".kz3-patchset")
    if os.path.isfile(pf):
        with open(pf, encoding="utf-8", errors="replace") as f:
            stamp["patchset"] = f.read().strip()
    with open(c.b("build-stamp.json"), "w", encoding="utf-8") as f:
        json.dump(stamp, f, indent=2)
    write_game_ini(c)


def write_game_ini(c):
    """kz3.ini next to kz3.exe (pass 26): kz3.exe then starts with no launch options (a double-click, a Steam
    shortcut). The same values the launcher writes before each start (launch.game_ini); here too so the exe works
    before the launcher ever ran. In an install (no .git beside it) the writable VFS folder is made as well."""
    import launch as la   # here, not at the top: launch imports this module
    paths = la.load_paths(c.root, c.build) or {"dump": c.dump, "update": c.update, "eboot": c.eboot}
    if not os.path.exists(os.path.join(c.root, ".git")):
        _, err = la.ensure_vfs(c.root, c.dump, la.link_free(c.root, c.build), c.portable)
        print(f"vfs folder: {err or 'ok'}", flush=True)
    portable = c.portable if c.portable is not None else la.read_ini(c.root)["portable"]
    p = la.write_game_ini(c.root, la.game_ini(c.root, paths, portable, os.environ,
                                                   build=c.build), build=c.build, portable=portable)
    print(f"kz3.ini: {p}", flush=True)


STEPS = [   # weights: % of stage B at 4 jobs (pass 12, plan 4.11): load 20 s, ppu 30, SPU pass 103, compile 312 of 469 s
    Step("check", "Checking the game files", 1, cmd_check, always=True, after=after_check),
    Step("load", "Loading the EBOOT", 4, cmd_load, clean=lambda c: [c.b("analysis")],
         outputs=lambda c: [c.b("analysis", "EBOOT.imports.json"), c.b("analysis", "functions.json")]),
    Step("inventory", "Finding SPU programs", 1, cmd_inventory,
         clean=lambda c: [c.b("analysis", "jobmods"), c.b("analysis", "spu_images")],
         outputs=lambda c: [c.b("analysis", "jobmods.tsv"), c.b("analysis", "imports.tsv")]),
    Step("ppu-lift", "Lifting PPU code", 7, cmd_ppu_lift, clean=lambda c: [c.b("recomp")], keys=("lift",),
         outputs=lambda c: [c.b("recomp", "ppu_recomp.h")]),
    Step("spu-lift", "Lifting SPU code", 22, cmd_spu_lift, clean=lambda c: [c.b("spu")], keys=("lift",),
         outputs=lambda c: [c.b("spu", "gen")]),
    # configure re-runs in place (no clean of obj\): a runtime-only update then recompiles only what changed
    # (ninja, with prepare_sources' touch of the changed payload files); a changed toolchain empties obj\.
    Step("configure", "Configuring the build", 1, cmd_configure, clean=prepare_sources, keys=("lift", "runtime"),
         outputs=lambda c: [c.b("obj", "build.ninja")]),
    Step("compile", "Compiling", 63, cmd_compile, ninja=True, keys=("lift", "runtime"),
         outputs=lambda c: [c.b("obj", "kz3.exe")]),
    Step("stamp", "Finishing", 1, lambda c: [], after=after_stamp, keys=("lift", "runtime")),
]


def cmd_shaders(c):
    """shaders.py decides itself whether the cache is warm for this exe and version."""
    argv = [*c.py, c.tool("release", "shaders.py"), "--root", c.root]
    if _la().linux_layout() and c.portable is not None:
        argv.append("--portable" if c.portable else "--appdata")
    return [argv]


# Optional, after the build (wizard checkbox / --interactive question, kz3-install.ini [shaders] prepare): one
# unattended warm-up session; its own "[elapsed/total]" lines drive the bar. Weight 280: measured in release pass 17
# (plan 4.16) the first-boot session takes 1,020 s against ~360 s for load + lifts + compile at 16 jobs (weights 100).
SHADER_STEP = Step("shaders", "Preparing shaders", 280, cmd_shaders, always=True, ninja=True, optional=True)


def shaders_wanted(root, choice):
    """--shaders on|off|auto; auto = kz3-install.ini [shaders] prepare (default off since pass 17, as the wizard's
    "Warm it while playing" choice: plan 4.16)."""
    if choice in ("on", "off"):
        return choice == "on"
    return _la().install_parser(root).get("shaders", "prepare", fallback="0").strip() == "1"


ISO_CHECK_WEIGHT = 8    # the check step also copies ~10 GiB out of an ISO: a bigger share of the bar than the plain check


def steps_for(root, choice, steps=None, iso=False):
    steps = list(STEPS if steps is None else steps)
    if iso:
        steps = [dataclasses.replace(s, weight=max(s.weight, ISO_CHECK_WEIGHT)) if s.name == "check" else s for s in steps]
    return steps + [SHADER_STEP] if shaders_wanted(root, choice) else steps


# ----------------------------------------------------------------------------------------------------- helpers
def available_ram():
    """Available RAM in bytes, or None. /proc/meminfo on Linux, GlobalMemoryStatusEx on Windows."""
    try:
        if os.name == "nt":
            import ctypes

            class MS(ctypes.Structure):
                _fields_ = [("len", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                            ("avail", ctypes.c_ulonglong), ("tpf", ctypes.c_ulonglong), ("apf", ctypes.c_ulonglong),
                            ("tv", ctypes.c_ulonglong), ("av", ctypes.c_ulonglong), ("ext", ctypes.c_ulonglong)]
            m = MS()
            m.len = ctypes.sizeof(MS)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)):
                return m.avail
            return None
        with open("/proc/meminfo") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) * 1024
    except (OSError, ValueError, AttributeError):
        pass
    return None


def jobs_for(avail, clang=False, cores=None):
    """Compile jobs from available RAM. GCC (the source tree's mingw-w64 cross build): build-kz3.sh's 64-chunk rule,
    (available - 8 GB) / 1.5 GB, 1..8 (GCC peak 1.32 GB per job, pass 9). llvm-mingw clang (the release's compiler,
    pass 12 from measured peaks: 785 MB per job Linux-hosted, 738 / 741 MB per job Windows-hosted under Proton in
    stages A and B; the lift's largest process 2.3 GB; Wine's own processes ~0.6 GB): (available - 3 GiB) / 1 GiB,
    1..min(cores, 16). The 3 GiB covers the lift (one process, before the compile) and the link; 1 GiB per job is
    the measured 0.74 GB plus ~35 %."""
    if not avail:
        return 1
    if clang:
        return max(1, min(cores or 8, 16, int((avail - 3 * GIB) / GIB)))
    return max(1, min(8, int((avail - 8 * GIB) / (1.5 * GIB))))


def total_ram():
    """Physical RAM in bytes, or None (GlobalMemoryStatusEx ullTotalPhys on Windows, /proc/meminfo MemTotal)."""
    try:
        if os.name == "nt":
            import ctypes

            class MS(ctypes.Structure):
                _fields_ = [("len", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                            ("avail", ctypes.c_ulonglong), ("tpf", ctypes.c_ulonglong), ("apf", ctypes.c_ulonglong),
                            ("tv", ctypes.c_ulonglong), ("av", ctypes.c_ulonglong), ("ext", ctypes.c_ulonglong)]
            m = MS()
            m.len = ctypes.sizeof(MS)
            return m.total if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)) else None
        with open("/proc/meminfo") as f:
            for line in f:
                if line.startswith("MemTotal:"):
                    return int(line.split()[1]) * 1024
    except (OSError, ValueError, AttributeError):
        pass
    return None


LOW_MEMORY_RAM = 8 * GIB


def low_memory_for(choice, total):
    """(on, why) for --low-memory auto|on|off: auto turns it on at <= 8 GiB of physical RAM (an 8 GB PC reports
    about 7.9 GiB), and stays off when the RAM is unknown."""
    if choice == "on":
        return True, "--low-memory on"
    if choice == "off":
        return False, "--low-memory off"
    if total is None:
        return False, "auto: physical RAM unknown"
    if total <= LOW_MEMORY_RAM:
        return True, f"auto: {total / GIB:.1f} GiB of RAM is 8 GiB or less"
    return False, f"auto: {total / GIB:.1f} GiB of RAM is more than 8 GiB"


def lower_priority(run=None):
    """Make this process and every build process it starts the system's first victim (low-memory mode). Linux: the
    OOM killer's score 1000 and nice 10, both inherited. Windows: BELOW_NORMAL priority class and low memory priority
    (its pages are trimmed before other programs'), both inherited by the children. Returns what was set."""
    done = []
    try:
        if os.name == "nt":
            import ctypes
            k = ctypes.WinDLL("kernel32", use_last_error=True)
            k.GetCurrentProcess.restype = ctypes.c_void_p   # the 64-bit pseudo handle must not be cut to an int
            h = ctypes.c_void_p(k.GetCurrentProcess())
            k.SetPriorityClass.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
            k.SetProcessInformation.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_ulong]
            if k.SetPriorityClass(h, 0x4000):          # BELOW_NORMAL_PRIORITY_CLASS
                done.append("BELOW_NORMAL priority")
            prio = ctypes.c_ulong(2)                    # MEMORY_PRIORITY_LOW (ProcessMemoryPriority = 0)
            if k.SetProcessInformation(h, 0, ctypes.byref(prio), 4):
                done.append("low memory priority")
        else:
            with open("/proc/self/oom_score_adj", "w") as f:
                f.write("1000")
            done.append("oom_score_adj 1000")
            os.nice(10)
            done.append("nice 10")
    except (OSError, AttributeError):
        pass
    return done


# Any Windows user folder, also in CMake's object-path form (C_/Users/name/..., ':' and spaces become '_'): the user
# name is replaced, so a dump in another account's folder or a mangled build path does not put a name in the log
# (a tester's log showed both after the home folder itself had been redacted).
# Also the JSON/repr-escaped form (doubled backslashes) and the URL-encoded form (%3A, %5C, %2F), reported by
# @feanor-noldorin (issue #9; KZ2 5b0cf61).
_SEP = r"(?:\\{1,2}|/|%5C|%2F)"
_USERS_RX = re.compile(r"(\b[A-Za-z](?::|_|%3A)" + _SEP + r"Users" + _SEP + r")(?!%USERPROFILE%)"
                       r"((?:(?!%5C|%2F)[^\\/\r\n\"'])+)", re.IGNORECASE)


# The Unix home as a Windows program sees it under Proton/Wine: Z:/home/<name>, Z:\\home\\<name> (any drive letter,
# doubled backslashes, %2F/%5C/%3A forms, CMake's mangled Z_/home/<name>) and the plain /home/<name>. The name becomes
# <user> with or without HOME/WINEHOMEDIR being known. A "/home" that is part of a longer path (/mnt/x/home/y) is not one.
_HOME_RX = re.compile(r"(?<![\w.\-])((?:[A-Za-z](?::|_|%3A)" + _SEP + r"|" + _SEP + r")home" + _SEP + r")"
                      r"((?:(?!%5C|%2F)[^\\/\r\n\"'])+)", re.IGNORECASE)


def _spellings(h):
    """Every spelling of folder h a log may hold: as set, both slash styles, doubled backslashes (repr, json.dumps),
    CMake's mangled object-path form and the URL-encoded forms."""
    h = h.rstrip("\\/")
    mangled = h.replace(":", "_").replace(" ", "_").replace("\\", "/")
    back = h.replace("/", "\\")
    fwd = h.replace("\\", "/")
    return {h, fwd, back, back.replace("\\", "\\\\"), mangled,
            urllib.parse.quote(fwd, safe="/:"), urllib.parse.quote(fwd, safe=""),
            urllib.parse.quote(back, safe=":"), urllib.parse.quote(back, safe="")}


def _folder_rx(folders, boundary=False):
    """One regex for the spellings of all folders (longest first); None without folders. boundary: the folder name
    ends there (C:\\KZ3 does not match C:\\KZ3-old)."""
    pats = []
    for h in sorted({f for f in folders if f and len(f) > 3}, key=len, reverse=True):
        for v in sorted(_spellings(h), key=len, reverse=True):
            pats.append(re.escape(v))
    if not pats:
        return None
    return re.compile("(?:" + "|".join(pats) + ")" + (r"(?![\w.\-])" if boundary else ""),
                      re.IGNORECASE if os.name == "nt" else 0)


def redactor(install=None):
    """The one path rule of every log (tools/release/pathrules.py): the install folder (install=) becomes %INSTALL%,
    %LOCALAPPDATA% / %APPDATA% keep their names, the user's home becomes %USERPROFILE% (both slash styles, any case
    on Windows, CMake's mangled form), any other user folder's name becomes <user>, and every other absolute path
    becomes <path>\\ plus its last component."""
    wine = (os.environ.get("WINEHOMEDIR") or "")
    wine = wine[4:] if wine.startswith("\\??\\") else wine   # Wine's own spelling of the Unix home: \\??\\Z:\\home\\name
    # The Unix homes (~, HOME, Wine's WINEHOMEDIR) are literals only when the generic /home/<name> rule does not cover them.
    unix = [h for h in (os.path.expanduser("~"), os.environ.get("HOME"), wine) if h and not _HOME_RX.match(h)]
    homes = [h for h in (os.environ.get("USERPROFILE"), *unix) if h and len(h) > 3]
    steps = [(_folder_rx([install] if install else [], True), "%INSTALL%"),
             (_folder_rx([os.environ.get("LOCALAPPDATA")]), "%LOCALAPPDATA%"),
             (_folder_rx([os.environ.get("APPDATA")]), "%APPDATA%"),
             (_folder_rx(homes), "%USERPROFILE%")]
    def red(s):
        for rx, label in steps:
            if rx is not None:
                s = rx.sub(lambda m, label=label: label, s)
        s = _USERS_RX.sub(lambda m: m.group(1) + "<user>", s)
        s = _HOME_RX.sub(lambda m: m.group(1) + "<user>", s)
        return pathrules.redact_paths(s)
    return red


def merge_inno_log(src, dest, redact=None, install=None):
    """Append the installer's own log (src) to the install log (dest) under a header line, user folders redacted by
    the same rules as the rest of the install log (redactor()). The installer calls this through the bundled Python,
    which opens its still-running log with shared access. -> True when the text was appended."""
    red = redact or redactor(install)
    try:
        with open(src, encoding="utf-8-sig", errors="replace") as f:
            t = f.read()
        with open(dest, "a", encoding="utf-8", newline="\r\n") as f:
            f.write("\n# --- Inno Setup log ---\n" + red(t))
        return True
    except OSError:
        return False


def writable(d):
    try:
        os.makedirs(d, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=d, prefix=".kz3w", delete=True):
            pass
        return True
    except OSError:
        return False


def would_write(d):
    """writable() without creating anything (for --dry-run): the folder, or its nearest existing parent."""
    d = os.path.abspath(d)
    while not os.path.exists(d) and os.path.dirname(d) != d:
        d = os.path.dirname(d)
    return os.path.isdir(d) and os.access(d, os.W_OK)


def pick_log(log_dir, name, probe=None):
    """The log file: <log_dir>/<name>, else <temp>/<name> (TEMP on Windows, TMPDIR on Linux)."""
    if log_dir and (probe or writable)(log_dir):
        return os.path.join(log_dir, name), False
    # fallback flag only when a folder was asked for (pass 12: without --log-dir the header claimed "not writable")
    return os.path.join(tempfile.gettempdir(), name), bool(log_dir)


def started_at(path):
    """Start time of an earlier log: its '# started <iso>' first line, else its mtime."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            m = re.match(r"# started (\S+)", f.readline())
        if m:
            return datetime.datetime.fromisoformat(m.group(1))
    except (OSError, ValueError):
        pass
    return datetime.datetime.fromtimestamp(os.path.getmtime(path))


def rotate(path):
    """Rename an earlier log to <stem>-<YYYYmmdd-HHMMSS><ext> (its start time), so each run keeps one file."""
    if not os.path.exists(path):
        return None
    stem, ext = os.path.splitext(path)
    new = f"{stem}-{started_at(path):%Y%m%d-%H%M%S}{ext}"
    n = 1
    while os.path.exists(new):
        new = f"{stem}-{started_at(path):%Y%m%d-%H%M%S}-{n}{ext}"
        n += 1
    os.replace(path, new)
    return new


class Log:
    def __init__(self, path, redact):
        self.path, self.redact = path, redact
        self.f = open(path, "w", encoding="utf-8", newline="\n")

    def write(self, line):
        self.f.write(self.redact(line.rstrip("\r\n")) + "\n")
        self.f.flush()

    def close(self):
        self.f.close()


def copy_to_install_logs(log_path, logs_dir):
    """A copy in <install>/logs, keeping the last KEEP_LOG_COPIES firstrun-*.log."""
    try:
        os.makedirs(logs_dir, exist_ok=True)
        dst = os.path.join(logs_dir, f"firstrun-{datetime.datetime.now():%Y%m%d-%H%M%S}.log")
        shutil.copy2(log_path, dst)
        old = sorted(n for n in os.listdir(logs_dir) if n.startswith("firstrun-") and n.endswith(".log"))
        for n in old[:-KEEP_LOG_COPIES]:
            os.remove(os.path.join(logs_dir, n))
    except OSError:
        pass


def marker_path(ctx, i, step):
    return ctx.b(MARKER_DIR, f"{i + 1:02d}-{step.name}.done")


def is_done(ctx, i, step):
    try:
        with open(marker_path(ctx, i, step), encoding="utf-8") as f:
            return json.load(f).get("inputs") == ctx.fingerprint(step.keys)
    except (OSError, ValueError):
        return False


def mark_done(ctx, i, step, secs):
    p = marker_path(ctx, i, step)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        json.dump({"inputs": ctx.fingerprint(step.keys), "seconds": round(secs, 1)}, f)


def safe_clean(ctx, d):
    """Remove a step's old outputs, only inside <build> (never the dump or anything else)."""
    b = os.path.realpath(ctx.build)
    r = os.path.realpath(d)
    if r != b and r.startswith(b + os.sep) and os.path.isdir(r):
        shutil.rmtree(r)


# ------------------------------------------------------------------------------------------------------ runner
class Cancelled(Exception):
    pass


CANCEL_REASON = "the setup was cancelled; start it again to resume where it stopped"


class Runner:
    def __init__(self, ctx, steps, log, out=sys.stdout, status_file=None, fin=None):
        self.ctx, self.steps, self.log, self.out = ctx, steps, log, out
        self.codes = []        # the failing checks' ids (launcher.log's fails=)
        self.status_file, self.status_head = status_file, ""
        self.fin = fin or firstrun_result.Finisher(out=out)
        self.fin.emit = self.emit          # one stream: the status file and the log see the RESULT line too
        self.t0 = self.fin.t0 = time.monotonic()   # elapsed= counts from the runner's start, not from the questions asked before
        tot = sum(s.weight for s in steps) or 1.0
        self.frac = [s.weight / tot for s in steps]
        self.proc = None
        self.stop_requested = False

    @property
    def reasons(self):
        """why the build stopped: the REASON lines before RESULT ok=0 (the wizard's and console's box); the Finisher's list,
        so a reason given to finish() directly (cancel, internal error) reaches the status file too"""
        return self.fin.reasons

    def watch_stop(self, path, poll=0.25):
        """--stop-file: a daemon thread that ends the running tool once the file appears; run_cmd then raises
        Cancelled (reading the child's pipe cannot be interrupted, so the child has to go first)."""
        def loop():
            while not os.path.exists(path):
                time.sleep(poll)
            self.stop_requested = True
            self.stop_child()
        threading.Thread(target=loop, name="stop-file", daemon=True).start()

    def emit(self, line, to_log=True):
        print(line, file=self.out, flush=True)
        if to_log and self.log:
            self.log.write(line)
        if self.status_file and line.startswith(("LOG ", "PROGRESS ", "RESULT ")):
            self.status(line)

    def status(self, line):
        """--status-file: the LOG line plus the latest PROGRESS/RESULT line, replaced atomically (the Inno wizard
        polls it; a reader holding it open only costs one update)."""
        if line.startswith("LOG "):
            self.status_head = line
        tmp = self.status_file + ".tmp"
        try:
            tail = "".join(f"REASON {r}\n" for r in self.reasons) if line.startswith("RESULT ok=0") else ""
            with open(tmp, "w", encoding="utf-8") as f:
                f.write(self.status_head + "\n" + (line if line != self.status_head else "") + "\n" + tail)
            os.replace(tmp, self.status_file)
        except OSError:
            pass

    def progress(self, i, done, total):
        part = (done / total) if total else 0.0
        pct = 100.0 * (sum(self.frac[:i]) + self.frac[i] * min(1.0, part))
        self.emit(f"PROGRESS step={i + 1}/{len(self.steps)} name={self.steps[i].name} done={done} total={total} "
                  f"elapsed={int(time.monotonic() - self.t0)} pct={pct:.1f}")
        if os.environ.get("RECOMPLAUNCHER") == "1":
            # RecompLauncher's setup step shows "progress <0..1> <text>" lines; only when it runs us, never in the log
            self.emit(f"progress {pct / 100:.3f} {self.steps[i].label}", to_log=False)

    def progress_due(self, done, total):
        """At most one hash PROGRESS line per 0.5 %, and the last one."""
        v = int(200 * done / total)
        if v != getattr(self, "_hash_v", -1) or done >= total:
            self._hash_v = v
            return True
        return False

    last_prog = ""
    last_out = ()

    def run_cmd(self, i, argv):
        step = self.steps[i]
        self.log.write(f"$ {subprocess.list2cmdline(argv)}")
        self.last_prog = argv[0]
        self.last_out = []
        t = time.monotonic()
        kw = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == "nt" else {}
        captured = []
        # a known working directory: the install folder, never whatever the launcher or a shortcut happened to start in
        cwd = self.ctx.root if os.path.isdir(self.ctx.root) else None
        try:
            self.proc = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                         encoding="utf-8", errors="replace", bufsize=1, env=self.ctx.env(), cwd=cwd, **kw)
        except OSError as e:
            line = f"cannot start {argv[0]}: {e}"
            self.emit(line)
            captured.append(line)
            return 127, captured
        try:
            for line in self.proc.stdout:
                line = line.rstrip("\r\n")
                captured.append(line)
                if line.startswith("ARCHIVE-HASH "):    # firstrun_check A1: the archive's SHA-256, on the check step's permille scale
                    m = re.match(r"ARCHIVE-HASH done=(\d+) total=(\d+)", line)
                    if m and int(m.group(2)) and self.progress_due(int(m.group(1)), int(m.group(2))):
                        self.progress(i, int(1000 * int(m.group(1)) / int(m.group(2))), 1000)
                    continue
                self.emit(line)
                m = NINJA_RE.match(line) if step.ninja else None
                if m:
                    self.progress(i, int(m.group(1)), int(m.group(2)))
            rc = self.proc.wait()
            if self.stop_requested:
                raise Cancelled()
        except KeyboardInterrupt:
            self.stop_child()
            raise Cancelled()
        finally:
            self.proc = None
        self.log.write(f"# exit {rc} after {time.monotonic() - t:.1f} s")
        self.last_out = captured
        return rc, captured

    def stop_child(self):
        p = self.proc
        if p and p.poll() is None:
            if os.name == "nt":   # the whole tree: cmake -> ninja -> clang would outlive a terminate()
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True,
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            p.terminate()
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()

    def run(self):
        ctx, n = self.ctx, len(self.steps)
        try:
            for i, step in enumerate(self.steps):
                if self.stop_requested:
                    raise Cancelled()
                if not step.always and is_done(ctx, i, step):
                    self.log.write(f"## step {i + 1}/{n} {step.name}: done earlier, skipped")
                    self.progress(i, 1, 1)
                    continue
                self.log.write(f"## step {i + 1}/{n} {step.name}: {step.label}")
                t = time.monotonic()
                for d in step.clean(ctx):
                    safe_clean(ctx, d)
                try:
                    cmds = step.commands(ctx)
                except StepFailed as e:
                    return self.failed(step.name, str(e))
                iso_copy = step.name == "check" and bool(ctx.iso) and ctx.dump == ctx.iso   # permille scale: 10 = checked
                units = 1000 if (iso_copy or step.name == "check") else (len(cmds) or 1)
                ctx.say = self.emit
                ctx.progress = self.iso_progress(i)
                self.progress(i, 0, units)
                failed = False
                for k, argv in enumerate(cmds):
                    rc, out = self.run_cmd(i, argv)
                    if rc != 0 and step.optional:
                        self.emit(f"step {step.name} did not finish (exit {rc}); optional, the port is built")
                        failed = True
                        break
                    if rc != 0:
                        self.emit(f"step {step.name} failed: exit {rc}")
                        return self.failed(step.name, *self.why_failed(step, out, rc))
                    if step.name == "check":
                        self.take_check(out)
                        bad = self.version_mismatch()
                        if bad:
                            return self.failed(step.name, bad)
                    if not step.ninja:
                        self.progress(i, 10 if iso_copy else 1000 if step.name == "check" else k + 1, units)
                if not failed:
                    gone = [p for p in step.outputs(ctx) if not os.path.exists(p)]
                    if gone:   # exit 0 and nothing written (vekta 94): say what is missing, and a library problem if the output names one
                        names = ", ".join(os.path.relpath(p, ctx.root) if path_under(p, ctx.root) is not None else p for p in gone)
                        self.emit(f"step {step.name} failed: exit 0 but no {names}")
                        dll = child_dll_problem(self.last_prog, 0, "\n".join(self.last_out))
                        return self.failed(step.name, dll or (
                            f"the step \"{step.label}\" ended without an error but did not write {names}. "
                            "Run the setup again; if it happens again, send the log."))
                if step.after and not failed:
                    try:
                        step.after(ctx)
                    except StepFailed as e:
                        return self.failed(step.name, str(e))
                if not cmds or step.ninja or failed:
                    self.progress(i, 1, 1)
                if failed:
                    continue
                self.log.write(f"## step {step.name} done in {time.monotonic() - t:.1f} s")
                mark_done(ctx, i, step, time.monotonic() - t)
            return self.result(True, "-")
        except (Cancelled, KeyboardInterrupt):
            self.stop_child()
            self.log.write("## cancelled: the running step left no marker, the next start resumes here")
            self.fin.finish(False, "cancelled", [CANCEL_REASON])
            return 130

    def iso_progress(self, i):
        """(done, total) bytes of the ISO copy -> PROGRESS lines on the check step's permille scale (10..1000), at most
        one per 0.5 %; a Stop request ends the copy."""
        last = [-1]

        def cb(done, total):
            if self.stop_requested:
                raise Cancelled()
            v = 10 + int(990 * done / total) if total else 1000
            if v - last[0] >= 5 or v >= 1000:
                last[0] = v
                self.progress(i, v, 1000)
        return cb

    def take_check(self, out):
        """Keep the check's facts (EBOOT size/hash) so a changed input invalidates the later markers."""
        try:
            j = json.loads("\n".join(ln for ln in out if not ln.startswith("ARCHIVE-HASH ")))
            self.ctx.facts = j.get("facts", {})
            if not self.ctx.eboot:   # the checker picked it (update's EBOOT.elf, else the dump's)
                self.ctx.eboot = self.ctx.facts.get("eboot_elf", {}).get("path", "")
        except (ValueError, AttributeError):
            pass

    def version_mismatch(self):
        """A message when the decrypted EBOOT is another version than the one this release is built for (pass 12):
        the lift would succeed and the game would not start. "" when it matches or the check did not say."""
        got = (self.ctx.facts.get("eboot_elf") or {}).get("version")
        want = EBOOT_VERS[self.ctx.ver]["check"]
        if not got or got == want:
            return ""
        return (f"the decrypted EBOOT is the {got} one, this release is built for the {want} EBOOT: "
                f"choose the {want} EBOOT.elf (the decrypted EBOOT.BIN of that version)")

    def why_failed(self, step, out, rc):
        """The reason lines of a failed command (issue #8: the wizard showed only where the log is). The check step:
        firstrun_check's FAIL messages, as the log has them; another step: its last error line, else its last line."""
        if step.name == "check":
            try:
                j = json.loads("\n".join(ln for ln in out if not ln.startswith("ARCHIVE-HASH ")))
                # issues #8, #10: per failing input its path, what is there, what it must hold; which inputs passed
                self.codes = sorted({c.get("code", "") for c in j.get("checks", []) if c.get("level") == "FAIL"} - {""})
                fails = (j.get("facts") or {}).get("reasons") or \
                    [c["message"] for c in j.get("checks", []) if c.get("level") == "FAIL"]
                if fails:
                    return fails
            except (ValueError, AttributeError, KeyError, TypeError):
                pass
        dll = child_dll_problem(self.last_prog, rc, "\n".join(out))
        if dll:
            return [dll]
        lines = [ln.strip() for ln in out if ln.strip()]
        last = next((ln for ln in reversed(lines) if re.search(r"\berror\b", ln, re.I)), lines[-1] if lines else "")
        head = f"the step \"{step.label}\" failed (exit {rc})"
        return [head + (f": {last[:REASON_MAX]}" if last else "")]

    def failed(self, step, *reasons):
        """End with RESULT ok=0 and say why: each reason goes to the log as a plain line and, as REASON <text>, to stdout
        and the status file, so the wizard's and the console's failure message show it (pass 63)."""
        reasons = self.fin.normalise(reasons)
        if not self.fin.done:
            for r in reasons:
                if self.log:
                    self.log.write(r)
        self.fin.finish(False, step, reasons, self.codes)   # REASON lines, then the one RESULT (firstrun_result)
        return 1

    def result(self, ok, step):
        self.fin.finish(ok, step, codes=self.codes)
        return 0 if ok else 1


def header(ctx, log_path, fallback):
    du = shutil.disk_usage(ctx.build if os.path.isdir(ctx.build) else ctx.root)
    ram = available_ram()
    return [f"# started {datetime.datetime.now().isoformat(timespec='seconds')}",
            f"# firstrun.py, Python {platform.python_version()}, {platform.platform()}",
            f"# cores {os.cpu_count()}, available RAM {ram / GIB:.1f} GiB" if ram else f"# cores {os.cpu_count()}",
            f"# free disk {du.free / GIB:.1f} GiB on the build drive, jobs {ctx.jobs}",
            f"# root {ctx.root}", f"# build {ctx.build}",
            f"# toolchain {ctx.toolchain or 'cmake/mingw-w64.cmake (cross)'}, cmake {ctx.cmake}, "
            f"ninja {ctx.ninja or '(PATH)'}, python {ctx.python}",
            f"# dump {ctx.dump}" + (f" (decrypted ISO; its files are copied to {iso_dest(ctx)})"
                                  if ctx.iso and ctx.dump == ctx.iso else ""),
            f"# update {ctx.update}", f"# eboot {ctx.eboot or '(auto)'}",
            f"# tree built for the {EBOOT_VERS[ctx.ver]['check']} EBOOT"] + \
        ([f"# log folder not writable, using {os.path.dirname(log_path)}"] if fallback else [])


def dry_run(ctx, steps, log_path, fallback, out=sys.stdout):
    tot = sum(s.weight for s in steps) or 1.0
    if not ctx.eboot:
        ctx.eboot = "<EBOOT.elf the check picks>"
    print(f"LOG path={log_path}{' (fallback)' if fallback else ''}", file=out)
    for i, s in enumerate(steps):
        state = "always" if s.always else ("done" if is_done(ctx, i, s) else "pending")
        print(f"{i + 1}/{len(steps)} {s.name:10} {100 * s.weight / tot:5.1f}%  {state:7} {s.label}", file=out)
        try:
            cmds = s.commands(ctx)
        except StepFailed as e:     # e.g. a missing lift table: the real run stops at this step with the same text
            print(f"    STOP: {e}", file=out)
            continue
        for argv in cmds:
            print("    " + subprocess.list2cmdline(argv), file=out)
    return 0


# ------------------------------------------------------------------------------------- portable zip: text UI
NOTICE_TEXT = f"""{names.PRODUCT}: first run
This checks your own Killzone 3 disc dump (US BCUS98234; EU BCES01007, Asian BCAS25008 and Japanese BCJS30066 are accepted as untested regions), the 1.14 update and the decrypted EBOOT, then lifts and
compiles the game on this computer (5-30 minutes; Ctrl+C stops it, the next start resumes). Nothing is downloaded unless
you agree to fetch Sony's official 1.14 update, and nothing of the game is copied; the files it generates are your own and must not be shared."""
EBOOT_AGAIN = ("The EBOOT must be the {want} update's one, not the disc's: EBOOT.elf, the decrypted form of EBOOT.BIN in "
               "the update's USRDIR folder ({usrdir}), made from your own copy.")
UPDATE_HELP = """The 1.14 update is required, the complete installed folder: PARAM.SFO and the whole USRDIR (EBOOT.BIN,
added_data_ps3.psarc.edat and the folders patch_data_ps3_sp and patch_data_ps3_mp). Use the update from your
own console, or the one installed in RPCS3 (see RPCS3's documentation). The port also needs EBOOT.elf, the decrypted
form of the update's USRDIR/EBOOT.BIN, made from your own copy (this project includes no decryption tools)."""
# ASSUMPTION: RPCS3's usual game folders (Linux XDG config; Windows: RPCS3 is portable, so only a guess next to the
# player's profile). Shown as a default only if it exists.
RPCS3_UPDATE_GUESSES = [os.path.join("~", base, "dev_hdd0", "game", tid)
                        for tid in ("BCUS98234", "BCES01007", "BCAS25008", "BCJS30066")
                        for base in (os.path.join(".config", "rpcs3"), "RPCS3")]


def port_version(root):
    """The payload's VERSION.txt (assemble_payload.py --version), else 0.0.0-dev (a source tree)."""
    try:
        with open(os.path.join(root, "VERSION.txt"), encoding="utf-8") as f:
            return f.read().strip() or "0.0.0-dev"
    except OSError:
        return "0.0.0-dev"


def ini_text(path):
    """-> (text, codec) of an ini file the player may have edited by hand: UTF-8 (with or without BOM), else the ANSI code
    page the file is in ("mbcs" on Windows, latin-1 elsewhere: every byte maps, so nothing is replaced and a write back
    gives the same bytes). A missing or unreadable file -> ("", "utf-8"). One rule for every reader and writer."""
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError:
        return "", "utf-8"
    try:
        t = raw.decode("utf-8-sig")
        return t, ("utf-8-sig" if raw.startswith(b"\xef\xbb\xbf") else "utf-8")
    except UnicodeDecodeError:
        return raw.decode("mbcs" if os.name == "nt" else "latin-1", "replace"), "mbcs" if os.name == "nt" else "latin-1"


def ini_parser(path):
    """A ConfigParser over ini_text(path) that does not raise on what a hand edit can leave: duplicate keys or sections
    (the last one wins, as the lenient parser does), no interpolation (a '%' in a path), and a file it cannot parse at
    all reads as empty."""
    import configparser
    cp = configparser.ConfigParser(strict=False, interpolation=None)
    try:
        cp.read_string(ini_text(path)[0])
    except configparser.Error:
        return configparser.ConfigParser(strict=False, interpolation=None)
    return cp


def _ini_set_one(lines, section, key, value):
    cur, last_in, hit = None, None, False
    for i, ln in enumerate(lines):
        s = ln.strip()
        if s.startswith("[") and "]" in s:
            cur = s[1:s.index("]")].strip().lower()
            if cur == section.lower():
                last_in = i
            continue
        if cur != section.lower():
            continue
        if s and s[0] not in ";#":
            last_in = i
            if "=" in s and s.split("=", 1)[0].strip().lower() == key.lower():
                lines[i] = f"{ln.split('=', 1)[0].rstrip()} = {value}"   # every duplicate gets the value: whichever one wins
                hit = True
    if hit:
        return
    if last_in is not None:
        lines.insert(last_in + 1, f"{key} = {value}")
    else:
        if lines and lines[-1].strip():
            lines.append("")
        lines += [f"[{section}]", f"{key} = {value}"]


def ini_set(path, items):
    """Set [(section, key, value), ...] in an ini file by editing its lines: comments, blank lines, other keys and
    sections stay as the player left them (duplicate keys of an edited key all get the value). Read and written in the
    same code page (ini_text); a value the code page cannot hold makes the file UTF-8. Written to a .tmp and swapped in,
    so a kill leaves the old file. -> path."""
    text, codec = ini_text(path)
    eol = "\r\n" if "\r\n" in text or (not text and os.name == "nt") else "\n"
    lines = text.splitlines()
    for sec, key, val in items:
        _ini_set_one(lines, sec, key, val)
    out = eol.join(lines) + eol
    try:
        data = out.encode(codec)
    except UnicodeEncodeError:
        data = out.encode("utf-8")
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    return path


def write_install_ini(root, portable, check_updates, shaders=None):
    """kz3-install.ini, the same keys the Inno script writes ([install] portable, [online] check_updates,
    [shaders] prepare). A file the player edited keeps its comments and other keys (ini_set)."""
    items = [("online", "check_updates", "1" if check_updates else "0")]
    if portable is not None:      # None = the run was not told: the stored portable value (installer's, player's) stays
        items.insert(0, ("install", "portable", "1" if portable else "0"))
    if shaders is not None:
        items.append(("shaders", "prepare", "1" if shaders else "0"))
    return _la().write_install_settings(root, items, portable=portable)


def _same_file(a, b):
    try:
        return bool(a and b) and os.path.samefile(a, b)
    except OSError:
        return False


def _check_files(dump, update, eboot, target="1.14"):
    """Run firstrun_check in-process for the tree's EBOOT version; -> (exit code, its text lines)."""
    import contextlib
    import io
    sys.path.insert(0, HERE)
    import firstrun_check
    buf = io.StringIO()
    args = ["--dump", dump, "--skip-archive-hash", "--target", target] + (["--update", update] if update else []) + \
        (["--eboot", eboot] if eboot else [])
    with contextlib.redirect_stdout(buf):
        rc = firstrun_check.main(args)
    return rc, buf.getvalue()


def _version_check(current):
    sys.path.insert(0, HERE)
    import version_check
    return version_check.check(current)


MAX_REASK = 5     # identical empty answers in a row to a question that has no default = input ended


def interactive(a, root, log_path, notes, ask=input, out=sys.stdout, check=_check_files, vcheck=_version_check):
    """Fill a.dump/a.update/a.eboot from the player's answers; True = build now, False = quit. Lines for the install
    log go to `notes` (main writes them, redacted, after the log header)."""
    def say(*t):
        print(*t, file=out, flush=True)

    def yes(q, default):
        r = ask(f"{q} [{'Y/n' if default else 'y/N'}] ").strip().lower()
        return default if not r else r.startswith("y")

    def pick_eboot(default):
        """After an E1 FAIL: the EBOOT file or its folder; "" = check the same one again, "c" = change the folders,
        None = quit."""
        while True:
            r = ask(f"Decrypted EBOOT of the {target} update" + (f" [{default}]" if default else "") +
                    " (the file or its folder; Enter = check again, c = change the folders, q = quit): ").strip().strip('"')
            if r.lower() in ("q", "c"):
                return None if r.lower() == "q" else "c"
            r = os.path.expanduser(r or default)
            if not r:
                return ""
            if os.path.isfile(r):
                return os.path.abspath(r)
            hit = next((os.path.join(r, n) for n in ("EBOOT.elf", os.path.join("USRDIR", "EBOOT.elf"))
                        if os.path.isdir(r) and os.path.isfile(os.path.join(r, n))), "")
            if hit:
                say(f"  using {os.path.abspath(hit)}")
                return os.path.abspath(hit)
            say(f"  not found: {r}")

    def folder(q, default, need_dir=True, iso=False, inside=()):
        """A folder (need_dir) or a file. For a file, a folder answer is searched for the `inside` names (relative
        paths, in order): players give the folder that holds EBOOT.elf as often as the file itself."""
        same = 0
        while True:
            r = ask(f"{q}" + (f" [{default}]" if default else "") + ": ").strip().strip('"')
            r = os.path.expanduser(r or default or "")
            # A source that only ever answers "" (closed stdin wrapped by a caller, a script) would re-ask for ever
            # and fill `out`; the same invalid answer MAX_REASK times in a row is the end of the input.
            same = same + 1 if not r else 0
            if same >= MAX_REASK:
                raise EOFError(f"no answer to: {q}")
            if not r and not need_dir:
                return ""
            if r and (os.path.isdir(r) or (iso and os.path.isfile(r) and r.lower().endswith(".iso"))
                      if need_dir else os.path.isfile(r)):
                return os.path.abspath(r)
            if r and not need_dir and os.path.isdir(r):
                hit = next((os.path.join(r, n) for n in inside if os.path.isfile(os.path.join(r, n))), "")
                if hit:
                    say(f"  using {os.path.abspath(hit)}")
                    return os.path.abspath(hit)
                say(f"  not found: {r} is a folder without " + " or ".join(n.replace("/", os.sep) for n in inside)
                    + "; give the file itself, or press Enter for the path in brackets")
                continue
            say(f"  not found: {r or '(empty)'}" + ("" if need_dir else " (no such file)"))

    target = EBOOT_VERS[Ctx(root=root, build=root).ver]["check"]
    prev = {}
    try:
        prev = _la().load_paths(root, os.path.abspath(a.build or _la().build_dir(root, getattr(a, "portable", None)))) or {}
    except (OSError, ValueError):
        pass
    for k in ("dump", "update", "eboot"):   # a recorded path with [ ] ; is not offered again
        if any(c in str(prev.get(k, "")) for c in CMAKE_BAD):
            notes.append(f"# recorded {k} path dropped (holds [ ] or ;): {prev.pop(k)}")
    guess = next((os.path.expanduser(g) for g in RPCS3_UPDATE_GUESSES if os.path.isdir(os.path.expanduser(g))), "")
    say(NOTICE_TEXT)
    say(f"Log: {log_path}")
    say("")
    imp, rp = _rpcs3_offer(a, say, yes, notes)
    dump = a.dump or rp.get("disc", "") or prev.get("dump", "")
    upd = a.update or rp.get("update", "") or prev.get("update", "") or guess
    elf = a.eboot or ""
    finder_on = (getattr(a, "rpcs3", "off") or "off") != "off"     # --rpcs3 off = the plain prompts, no finder either
    if finder_on and not getattr(a, "check_first", False):
        # known places beside RPCS3's listing (install_finder.py: beside the update, Downloads, Proton/Steam prefixes);
        # each found path is only the default answer: Enter confirms it, anything typed replaces it
        try:
            import install_finder
            imp2 = imp or _rpcs3_import()
            ex = install_finder.find_defaults(rp, a.update or upd, imp2.discover if imp2 else None)
            if "rp" in ex:
                rp = ex["rp"]
            lines = install_finder.describe({k: v for k, v in ex.items() if k in ("dump", "update", "eboot")
                                             and not {"dump": dump, "update": upd, "eboot": elf}[k]})
            if lines:
                say("Found in the usual places (press Enter at each question to use them):")
                for line in lines:
                    say(line)
                say("")
            dump = dump or (ex.get("dump") or ("",))[0]
            upd = upd or (ex.get("update") or ("",))[0]
            elf = elf or (ex.get("eboot") or ("",))[0]
            notes.append("# finder defaults: " + ",".join(sorted(k for k in ("dump", "update", "eboot") if ex.get(k))))
        except Exception as e:   # a finder problem leaves the plain prompts
            notes.append(f"# finder defaults: error {type(e).__name__}")
    fetched = False
    skip = bool(getattr(a, "check_first", False) and a.dump and a.update)   # the folders from setup: check them first
    if skip:
        dump, upd = os.path.abspath(a.dump), os.path.abspath(a.update)
        elf = os.path.abspath(a.eboot) if a.eboot else ""
        notes.append("# folders from setup: checked first")
    while True:
        if not skip:
            dump = folder("Disc dump: the folder holding PS3_GAME, or a decrypted .iso file", dump, iso=True)
        if not skip:
            upd = folder("1.14 update folder (dev_hdd0/game/<title id>: BCUS98234, BCES01007, BCAS25008 or BCJS30066; an update from another region gave the same game data in our tests)", upd)
        auto = os.path.join(upd, "USRDIR", "EBOOT.elf")
        elf = elf or (prev.get("eboot", "") if prev.get("update") == upd else "") or \
            (auto if os.path.isfile(auto) else "")
        if not skip:
            elf = folder("Decrypted EBOOT: the EBOOT.elf file or the folder holding it (Enter = the path in brackets, or find it)", elf,
                         need_dir=False, inside=("EBOOT.elf", "USRDIR/EBOOT.elf"))
        while True:
            rc, text = check(dump, upd, elf, target)
            say(text.rstrip())
            notes.append("# interactive check")
            notes.extend(text.rstrip().splitlines())
            a.fail_codes, a.fail_reasons = fail_info(text) if rc else ([], [])
            if rc == 0:
                break
            guide = _rpcs3_eboot_guide(upd) if "E1" in text else ""
            fails = [ln.split()[1].rstrip(":") for ln in text.splitlines() if ln.startswith("FAIL ") and len(ln.split()) > 1]
            if fails and set(fails) == {"E1"} and elf and os.path.isfile(elf):
                # only the chosen EBOOT is wrong (issue #8: the disc's 1.00 one): ask for it again, not for the folders
                # (no EBOOT at all keeps the check-again question below: RPCS3's guidance says to put EBOOT.elf there)
                if guide:
                    say("")
                    say(guide)
                    notes.append("# RPCS3 decrypt guidance shown")
                say("")
                say(EBOOT_AGAIN.format(want=target, usrdir=os.path.join(upd, "USRDIR") if upd else "USRDIR"))
                dflt = auto if os.path.isfile(auto) and not _same_file(auto, elf) else ""
                new = pick_eboot(dflt)
                notes.append("# EBOOT asked again after E1")
                if new is None:
                    return False
                if new == "c":
                    skip, elf = False, ""
                    break
                elf = new or elf
                continue
            if not fetched and any(c in fails for c in ("U0", "U1", "U2", "U3", "U4")) and dump:
                fetched = True      # once per run, and only when no usable update was found
                got = update_fetch_offer(root, dump, rp, ask, say, notes)
                if got:
                    upd = got
                    continue
            own = bool(guide) or any(c in fails for c in ("U0", "U1", "U2", "U3", "U4", "E1"))
            try:   # one plain fix line per failing code (fail_fixes.py); the update/EBOOT codes have their paragraph below
                import fail_fixes
                fx = [(c, t) for c, t in fail_fixes.fixes_for(fails) if not (own and c[0] in "UE")]
            except ImportError:
                fx = []
            if fx:
                say("")
                say("What to change:")
                for c, t in fx:
                    say(f"  {c}: {t}")
                notes.append("# fix text shown: " + ",".join(c for c, _ in fx))
            if guide:
                say("")
                say(guide)
                notes.append("# RPCS3 decrypt guidance shown")
            elif any(c in fails for c in ("U0", "U1", "U2", "U3", "U4", "E1")):   # the FAIL codes, not OK lines (every code is in the text)
                say("")
                say(UPDATE_HELP)
            try:
                r = ask(RPCS3_TEXT.CHECK_AGAIN if guide else
                        "Fix the FAIL lines, then Enter = check again, c = change the folders, q = quit: ").strip().lower()
            except (EOFError, StopIteration):
                say("")
                say("No more input: stopping with the FAIL lines above.")
                notes.append("# interactive check stopped: input ended")
                return False
            if r.startswith("q"):
                return False
            if r.startswith("c"):
                skip = False       # change the folders: the prompts come back, starting from these answers
                elf = ""
                break
        if rc == 0:
            break
    if not elf and os.path.isfile(auto):      # made by RPCS3 while the check was repeated
        elf = auto
    a.dump, a.update, a.eboot = dump, upd, elf
    if finder_on:   # confirmed once: the next start checks these first (kz3-install.ini [paths])
        try:
            import install_finder
            if install_finder.remember(root, dump, upd, elf, getattr(a, "portable", None)):
                notes.append("# paths remembered in kz3-install.ini [paths]")
        except Exception:
            pass
    say("")
    # RPCS3 saves are no longer asked about (installer simplification pass 1): the copy stays off, as the old default
    # answer was no. rpcs3_import.import_saves stays for a caller that asks (the tests, a later settings screen).
    if imp is not None and rp.get("saves"):
        notes.append(f"# RPCS3 saves: {len(rp['saves'])} found, not asked about (copy off by default)")
    fd = (getattr(a, "font_dir", "") or earlier_fonts(os.path.abspath(a.build or _la().build_dir(root, getattr(a, "portable", None))))
          or font_guess(upd))
    given_font = bool(getattr(a, "check_first", False) and getattr(a, "font_dir_set", False))
    # The PS3 fonts are not asked about either (same as the setup's Recommended path): setup's answer ("-", auto or a
    # folder), else the folder found beside an RPCS3 update or recorded last time, else none.
    r = a.font_dir if given_font else (fd if fd and has_fonts(fd) else "")
    a.font_dir = os.path.abspath(r) if r else ""
    a.font_dir_set = True     # "-" / no answer = none, not the last run's folder
    notes.append(f"# firmware fonts: {'given' if a.font_dir else 'none'}")
    # Optional prompts removed (installer simplification pass 1): the version check, the check at every start and the
    # shader warm-up keep their kz3-install.ini keys and their old default answers (no). --shaders on still warms.
    online = False
    notes.append("# optional prompts not asked: version check, every-start check, shader warm-up (defaults: off)")
    choice = getattr(a, "shaders", "auto")
    shaders = choice == "on"
    write_install_ini(root, getattr(a, "portable", None), online, shaders)
    a.shaders = "on" if shaders else "off"
    say("Saves and settings stay in this folder (portable)." if _is_portable(a, root) else "")
    return yes("Start the build now? (usually 5-30 minutes)", True)


try:
    import rpcs3_text as RPCS3_TEXT   # every player-facing string of the RPCS3 import
except ImportError:                   # a bundle without the import files keeps the plain prompts
    RPCS3_TEXT = None


def _rpcs3_import():
    try:
        import rpcs3_import
        return rpcs3_import
    except ImportError:
        return None


def _rpcs3_offer(a, say, yes, notes):
    """(module, found) when --rpcs3 asks for it (off/absent = nothing) and an RPCS3 folder holds the game; the player
    confirms the folders as the starting answers. (None, {}) otherwise: the plain prompts stay as they are."""
    want = getattr(a, "rpcs3", "off") or "off"
    imp = _rpcs3_import() if want != "off" else None
    if imp is None:
        return None, {}
    found = imp.discover(None if want == "auto" else want)
    if not found["ok"]:
        return None, {}
    for line in imp.describe(found):
        say(line)
    notes.append(f"# RPCS3 folder found: disc={bool(found['disc'])} update={bool(found['update'])} "
                 f"saves={len(found['saves'])}")
    if (found["disc"] or found["update"]) and not yes(RPCS3_TEXT.USE_RPCS3, True):
        found = dict(found, disc="", update="")
    say("")
    return imp, found


def update_fetch_offer(root, dump, rp, ask, say, notes):
    """The opt-in update fetch (update_fetch.py), console side: offered once when the check found no usable update. Both
    questions default to no; nothing is contacted or started before a yes. -> the installed update folder when RPCS3 made one
    that passes the game's own check, else "" (the plain FAIL text and its help then stay as they are)."""
    try:
        import update_fetch as uf
    except ImportError:
        return ""
    tid = uf.disc_title_id(dump) if dump else ""
    pl = uf.plan("kz3", tid)
    if not pl["ok"]:
        say(pl["text"])
        notes.append(f"# update fetch not offered: {pl['code']}")
        return ""
    rroot = (rp or {}).get("root", "") or ""
    exe = uf.rpcs3_exe(rroot)
    say("")
    for line in uf.offer_text(pl, "kz3"):
        say(line)
    if exe:
        say(f"  Then your RPCS3 ({exe}) installs it, started by this program, with no window; RPCS3 must be closed.")
    try:
        if ask("Download the update now? [y/N] ").strip().lower()[:1] != "y":
            notes.append("# update fetch declined")
            return ""
        inst = bool(exe) and ask("Start your RPCS3 to install it afterwards? [y/N] ").strip().lower()[:1] == "y"
    except (EOFError, StopIteration):
        return ""
    r = uf.run_all("kz3", dump, os.path.join(root, "work"), rroot if inst else "", True, inst)
    for ln in r["log"]:
        notes.append("# " + ln)
    for t in r["reasons"]:
        say(t)
    notes.append(f"# update fetch: {r['code']}")
    if r["ok"]:
        return uf.update_dir_of(rroot, tid)
    return ""


def _rpcs3_eboot_guide(upd):
    imp = _rpcs3_import()
    return imp.eboot_guidance(upd) if imp and upd else ""


def _is_portable(a, root):
    """The data mode this run uses: --portable when given, else what portable.txt / kz3-install.ini say (launch.data_mode)."""
    if getattr(a, "portable", None) is not None:
        return a.portable
    import launch as la   # here, not at the top: launch imports this module
    return la.read_ini(root)["portable"]


def _save_root(a, root):
    """Where the port keeps saves and settings (the same rule as launch.data_dir)."""
    return _la().state_root(root, _is_portable(a, root), os.environ, "import")


def has_fonts(d):
    """The folder holds the firmware's SCE-PS3-*.TTF (what patch 5005 loads from KZ3_FONT_DIR)."""
    try:
        return any(n.upper().startswith("SCE-PS3-") and n.upper().endswith(".TTF") for n in os.listdir(d))
    except OSError:
        return False


def earlier_fonts(build):
    """The font folder of an earlier install (build/paths.json: the copy in <build>/fonts/ps3, else the folder the copy
    came from) when it still holds the fonts, else "". An upgrade keeps the player's fonts this way (issue #60)."""
    try:
        prev = _la().load_json(os.path.join(build, "paths.json")) or {}
    except (OSError, ValueError):
        return ""
    for k in ("font_dir", "font_src"):
        d = prev.get(k, "")
        if d and has_fonts(d):
            return d
    return ""


def font_auto(update, build):
    """The "auto" font answer: the earlier install's folder first, then RPCS3's folder beside the update, else none."""
    return earlier_fonts(build) or font_guess(update)


def font_guess(update):
    """An RPCS3 update folder <rpcs3>/dev_hdd0/game/<id> -> <rpcs3>/dev_flash/data/font when it holds the fonts."""
    if not update:
        return ""
    base = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(update))))
    d = os.path.join(base, "dev_flash", "data", "font")
    return d if has_fonts(d) else ""


CLEAN_DIRS = ("obj", "recomp", "spu", "analysis")     # the lift and the objects; kz3.exe is already copied out
CLEAN_STEPS = ("load", "inventory", "ppu-lift", "spu-lift", "configure", "compile")   # their markers go with them


def tree_size(d):
    n = 0
    for base, _, files in os.walk(d):
        for fn in files:
            try:
                n += os.lstat(os.path.join(base, fn)).st_size
            except OSError:
                pass
    return n


def cleanup_size(ctx):
    return sum(tree_size(ctx.b(d)) for d in CLEAN_DIRS)


def cleanup_build(ctx, steps):
    """Delete the build intermediates after a finished build (pass 26, optional): -> bytes freed. Kept: kz3.exe,
    kz3.ini, paths.json, build-stamp.json, the sources record, fonts, cache, logs and the check/stamp markers, i.e.
    what the launcher's start and rebuild checks read. The markers of the steps whose outputs went are removed, so a
    later rebuild (a new port version, "Verify and rebuild") runs them again from the start: a full build."""
    if not os.path.isfile(ctx.b("kz3.exe")):
        return 0
    freed = cleanup_size(ctx)
    for d in CLEAN_DIRS:
        safe_clean(ctx, ctx.b(d))
    for i, st in enumerate(steps):
        if st.name in CLEAN_STEPS:
            try:
                os.remove(marker_path(ctx, i, st))
            except OSError:
                pass
    stamp = load_stamp(ctx)
    if stamp is not None:
        stamp["cleaned"] = datetime.datetime.now().isoformat(timespec="seconds")
        with open(ctx.b("build-stamp.json"), "w", encoding="utf-8") as f:
            json.dump(stamp, f, indent=2)
    return freed


def load_stamp(ctx):
    try:
        with open(ctx.b("build-stamp.json"), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def cpu_changed(ctx, steps):
    """The last build's -DKZ3_SPU_FMA differs from this CPU's answer (an install moved to another PC): drop the
    configure/compile/stamp markers so they run again. -> True when it did."""
    stamp = load_stamp(ctx)
    if not stamp or "spu_fma" not in stamp or ctx.spu_fma is None or stamp["spu_fma"] == ctx.spu_fma:
        return False
    for i, st in enumerate(steps):
        if st.name in ("configure", "compile", "stamp"):
            try:
                os.remove(marker_path(ctx, i, st))
            except OSError:
                pass
    return True


class ConsoleBar:
    """File-like sink for the runner's lines (portable zip): PROGRESS lines become one bar with the step's label,
    the count for the compile and the elapsed time; RESULT ends it; the steps' own output goes only to the log."""
    WIDTH = 30

    def __init__(self, out=sys.stdout, steps=None, tty=None):
        self.out, self.buf, self.last, self.step = out, "", "", None
        self.labels = {s.name: s.label for s in (steps or STEPS + [SHADER_STEP])}
        self.tty = out.isatty() if tty is None else tty
        self.shown_pct = -10.0
        self.reasons = []

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            self.line(line)
        return len(s)

    def flush(self):
        self.out.flush()

    def line(self, ln):
        kv = dict(x.split("=", 1) for x in ln.split()[1:] if "=" in x)
        if ln.startswith("LOG "):
            # the whole rest of the line: an install path has spaces ("Project Helghast")
            self.out.write(f"Log: {ln[len('LOG path='):] if ln.startswith('LOG path=') else ''}\n")
        elif ln.startswith("NOTE "):
            self.out.write(("\n" if self.tty and self.last else "") + ln[5:] + "\n")
        elif ln.startswith("REASON "):
            self.reasons.append(ln[len("REASON "):])
        elif ln.startswith("PROGRESS "):
            pct, name = float(kv.get("pct", 0)), kv.get("name", "")
            el = int(kv.get("elapsed", 0))
            label = self.labels.get(name, name)
            if name == "compile" and kv.get("total", "1") not in ("0", "1"):
                label += f" {int(kv['done']):,} / {int(kv['total']):,}"
            elif name == "shaders" and kv.get("total", "1") not in ("0", "1"):
                left = max(0, int(kv["total"]) - int(kv["done"]))
                label += f" (about {left // 60}:{left % 60:02d} left)"
            fill = int(self.WIDTH * pct / 100)
            text = f"[{'#' * fill}{'.' * (self.WIDTH - fill)}] {pct:5.1f}%  {label}  {el // 60}:{el % 60:02d}"
            if self.tty:
                self.out.write("\r" + text.ljust(len(self.last)))
            elif name != self.step or pct - self.shown_pct >= 5 or pct >= 100:
                self.out.write(text + "\n")
                self.shown_pct = pct
            self.last, self.step = text, name
        elif ln.startswith("RESULT "):
            el = int(kv.get("elapsed", 0))
            end = "\n" if self.tty and self.last else ""
            if kv.get("ok") == "1":
                self.out.write(f"{end}Done in {el // 60}:{el % 60:02d}: the port is built.\n")
            elif kv.get("step") == "cancelled":
                self.out.write(f"{end}Stopped. Run it again to resume where it stopped.\n")
            else:
                why = "".join(f"  {r}\n" for r in self.reasons)
                self.out.write(f"{end}The build stopped at step '{kv.get('step')}'" + (f":\n{why}" if why else ".\n")
                               + f"The log has the details; attach it to an issue: {names.ISSUES_URL}\n")
        self.out.flush()


def _ask_cleanup(ctx, ask, out):
    mib = cleanup_size(ctx) / 2**20
    try:
        r = ask(f"Delete the build's intermediate files ({mib:.0f} MiB)? The game keeps working; a later port update or "
                "\"Verify and rebuild\" then builds from the start (usually 5-30 minutes). [y/N] ").strip().lower()
    except EOFError:   # no answer is a no: the build itself succeeded
        return False
    return r.startswith("y")


def _interrupt(*_):
    raise KeyboardInterrupt()


def fail_info(text):
    """(codes, reasons) of the check text's FAIL lines: "FAIL U2: message"."""
    codes, reasons = [], []
    for ln in text.splitlines():
        m = re.match(r"FAIL\s+(\w+):?\s*(.*)", ln)
        if m:
            codes.append(m.group(1))
            if m.group(2):
                reasons.append(m.group(2))
    try:
        import fail_fixes
        reasons += [f"To fix {c}: {t}" for c, t in fail_fixes.fixes_for(codes)]
    except ImportError:
        pass
    return sorted(set(codes)), reasons


def main(argv=None, steps=None, out=sys.stdout, ask=input):
    """Every end prints one final RESULT line and leaves one line in launcher.log (firstrun_result.Finisher), also an
    internal error outside the runner and a Ctrl+C while asking."""
    box = {}
    sf = next(((sys.argv[1:] if argv is None else list(argv))[i + 1] for i, x in enumerate(sys.argv[1:] if argv is None else list(argv))
               if x == "--status-file" and i + 1 < len(sys.argv[1:] if argv is None else list(argv))), "")
    if sf:      # the wizard stops waiting once this process has exited without a RESULT line
        try:
            with open(sf + ".pid", "w") as f:
                f.write(str(os.getpid()))
        except OSError:
            pass
    try:
        return _main(argv, steps, out, ask, box)
    except (Exception, KeyboardInterrupt) as e:
        fin = box.get("fin")
        if fin is None or fin.done:
            raise
        if isinstance(e, KeyboardInterrupt):
            fin.finish(False, "cancelled", [CANCEL_REASON])
            return 130
        fin.finish(False, "internal", [f"internal error: {e!r}"])
        return 1


def _main(argv, steps, out, ask, box):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--dump", default="")
    ap.add_argument("--update", default="")
    ap.add_argument("--eboot", default="")
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(HERE)))
    ap.add_argument("--build")
    ap.add_argument("--jobs", type=int)
    ap.add_argument("--low-memory", choices=("auto", "on", "off"), default="auto",
                    help="one compile job and one lift worker, low priority; auto = on at 8 GiB of RAM or less")
    ap.add_argument("--toolchain", default="")
    ap.add_argument("--log-dir", default="")
    ap.add_argument("--log-name", default=DEFAULT_LOG_NAME)
    ap.add_argument("--status-file", default="")
    ap.add_argument("--stop-file", default="")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--interactive", action="store_true")
    ap.add_argument("--check-first", action="store_true",
                    help="with --interactive and --dump/--update (the folders from setup): check them first and ask "
                         "for folders only after a FAIL or when c is pressed")
    ap.add_argument("--rpcs3", default="auto", metavar="DIR|auto|off",
                    help="with --interactive: look in the player's RPCS3 folder (auto = the usual places) for the disc, "
                         "the 1.14 update and saves, and offer them as the answers; off = the plain prompts")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--appdata", dest="portable", action="store_const", const=False)
    mode.add_argument("--portable", action="store_const", const=True, default=None,
                    help="saves and settings stay in the install folder; without it the stored mode (kz3-install.ini, portable.txt) is kept")
    ap.add_argument("--bar", action="store_true")
    ap.add_argument("--font-dir", default="", help="the PS3 firmware's dev_flash/data/font folder (optional)")
    ap.add_argument("--font-copy", choices=("yes", "no"), default="yes",
                    help="copy the font folder into the install (default) or keep pointing at it")
    ap.add_argument("--lang", default="", help="KZ3_LANG for kz3.ini (optional)")
    ap.add_argument("--window-size", default="", help="KZ3_WINDOW_SIZE for kz3.ini (optional)")
    ap.add_argument("--spu-fma", choices=("auto", "on", "off"), default="auto",
                    help="-DKZ3_SPU_FMA; auto = this CPU has AVX + FMA3 (cpu_fma)")
    ap.add_argument("--cleanup", choices=("ask", "yes", "no"), default="ask",
                    help="delete the build intermediates after a finished build; ask = only with --interactive (default no)")
    ap.add_argument("--shaders", choices=("auto", "on", "off"), default="auto",
                    help="the optional Prepare shaders step after the build (auto = kz3-install.ini, default off)")
    a = ap.parse_args(argv)
    font_is_auto = False
    if a.font_dir == "-":     # the wizard's empty font page: none, not the last build's folder
        a.font_dir, a.font_dir_set = "", True
    elif a.font_dir == "auto":   # the wizard's Recommended type (step 9s): resolved below, once the install is healed
        a.font_dir, a.font_dir_set, font_is_auto = "", True, True
    if not a.dump and not a.interactive:
        ap.error("--dump is required (or --interactive)")
    root = os.path.abspath(a.root)
    heal_moved_paths(root, os.path.abspath(a.build or _la().build_dir(root, a.portable)))   # before anything reads paths.json
    if font_is_auto:   # the earlier install's folder (an upgrade), else RPCS3's beside the update, else none
        a.font_dir = font_auto(a.update, os.path.abspath(a.build or _la().build_dir(root, a.portable)))
    log_dir = a.log_dir or (os.path.join(_la().state_root(root, a.portable), "logs") if _la().linux_layout() else None)
    notes, quit_early = [], False
    logs_dir = os.path.join(_la().state_root(root, a.portable), "logs")
    fin = box["fin"] = firstrun_result.Finisher(logs_dir=logs_dir, redact=redactor(root), out=out, reason_max=REASON_MAX)
    if a.interactive and not a.dry_run:
        try:
            if not interactive(a, root, pick_log(log_dir, a.log_name)[0], notes, ask=ask, out=out):
                quit_early = True
        except EOFError:   # stdin ended (a file or pipe fed to run.cmd ran out): stop plainly, not with a traceback
            print("\nNo more input: stopping before the build. Start it again and answer the questions.", file=out)
            fin.finish(False, "quit", ["no more input: the setup stopped before the build; start it again and answer "
                                       "the questions"] + list(getattr(a, "fail_reasons", [])), getattr(a, "fail_codes", []))
            return 2
    import firstrun_check as fc   # a pick of PS3_GAME, PS3_GAME/USRDIR or the update's USRDIR: the folder above (pass 64)
    a.dump, a.update = fc.resolve_dump(a.dump), fc.resolve_update(a.update)
    is_iso = bool(a.dump) and os.path.isfile(a.dump)      # a decrypted disc ISO instead of a dump folder
    steps = steps_for(root, a.shaders, iso=is_iso) if steps is None else steps
    if (a.interactive or a.bar) and not a.dry_run:
        out = ConsoleBar(out, steps)
    bundled = payload_tools(root)
    toolchain = os.path.abspath(a.toolchain) if a.toolchain else bundled.get("llvm_mingw", "")
    ctx = Ctx(root=root, build=os.path.abspath(a.build or _la().build_dir(root, a.portable)),
              dump=os.path.abspath(a.dump), iso=os.path.abspath(a.dump) if is_iso else "", update=os.path.abspath(a.update) if a.update else "",
              eboot=os.path.abspath(a.eboot) if a.eboot else "",
              jobs=a.jobs or jobs_for(available_ram(), clang=bool(toolchain), cores=os.cpu_count()),
              toolchain=toolchain,
              python=bundled.get("python", sys.executable), cmake=bundled.get("cmake", "cmake"),
              ninja=bundled.get("ninja", ""), font_dir=os.path.abspath(a.font_dir) if a.font_dir else "",
              lang=a.lang, window_size=a.window_size, font_copy=a.font_copy == "yes", portable=a.portable)
    ctx.low_memory, low_why = low_memory_for(a.low_memory, total_ram())
    if ctx.low_memory:
        ctx.jobs = 1
        low_why += "; one compile job, one lift worker"
        if not a.dry_run:
            low_why += "; " + (", ".join(lower_priority()) or "no priority change possible")
    notes.append(f"# low-memory build: {'ON' if ctx.low_memory else 'off'} ({low_why})")
    if a.spu_fma == "auto":
        ctx.spu_fma, cpu_how = cpu_fma(toolchain)
    else:
        ctx.spu_fma, cpu_how = a.spu_fma == "on", "--spu-fma"
    notes.append(f"# cpu: AVX + FMA3 {dict([(True, 'yes'), (False, 'no'), (None, 'unknown')])[ctx.spu_fma]} "
                 f"({cpu_how}) -> " + ("KZ3_SPU_FMA=OFF (slower SPU code, runs on this CPU)" if ctx.spu_fma is False
                                       else "the default build (KZ3_SPU_FMA=ON)"))
    try:   # the player's choices of the last run (a resume or rebuild passes only the three game paths)
        p = _la().load_paths(ctx.root, ctx.build)
        if p is None:
            raise OSError("no paths.json")
        for k in ("font_dir", "font_src", "lang", "window_size"):
            if not getattr(ctx, k) and p.get(k) and not (k in ("font_dir", "font_src") and getattr(a, "font_dir_set", False)):
                setattr(ctx, k, p[k])
    except (OSError, ValueError):
        pass
    try:   # facts of the last check, so --dry-run and resume see the same fingerprint before the check re-runs
        p = _la().load_paths(ctx.root, ctx.build)
        if p is None:
            raise OSError("no paths.json")
        if (p.get("dump"), p.get("update")) == (ctx.dump, ctx.update) and (not ctx.eboot or ctx.eboot == p.get("eboot")):
            ctx.facts, ctx.eboot = p.get("facts", {}), p.get("eboot", "")
    except (OSError, ValueError):
        pass
    log_path, fallback = pick_log(log_dir, a.log_name, would_write if a.dry_run else None)
    if a.dry_run:
        return dry_run(ctx, steps, log_path, fallback, out)
    rotate(log_path)
    log = Log(log_path, redactor(ctx.root))
    r = Runner(ctx, steps, log, out, a.status_file or None, fin)
    r.emit(f"LOG path={log_path}", to_log=False)
    if a.stop_file:
        r.watch_stop(a.stop_file)
    for line in header(ctx, log_path, fallback) + notes:
        log.write(line)
    if quit_early:
        log.write("# the player quit before the build")
        r.codes = list(getattr(a, "fail_codes", []))
        r.failed("quit", *getattr(a, "fail_reasons", []))
        log.close()
        return 1
    if os.name != "nt":
        signal.signal(signal.SIGTERM, _interrupt)
    why_moved = handle_moved_root(ctx, steps)
    if why_moved:
        r.emit("NOTE " + why_moved)
    if cpu_changed(ctx, steps):
        log.write("# the CPU's AVX + FMA3 answer changed since the last build: configure and compile run again")
    try:
        rc = r.run()
        clean = a.cleanup == "yes" or (a.cleanup == "ask" and a.interactive and rc == 0 and _ask_cleanup(ctx, ask, out))
        if rc == 0 and clean:
            freed = cleanup_build(ctx, steps)
            r.emit(f"cleanup: removed the build intermediates, {freed / 2**20:.0f} MiB freed")
    except Exception as e:   # always end with a RESULT line: the Inno wizard waits for one
        rc = r.failed("internal", f"internal error: {e!r}")
    finally:
        log.close()
    copy_to_install_logs(log_path, os.path.join(_la().state_root(root, a.portable), "logs"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
