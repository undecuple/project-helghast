#!/usr/bin/env python3
"""Launcher logic behind the launcher exe (names.LAUNCHER_EXE).

The exe (installer/launcher/launcher.c) only starts the bundled `toolchain\\python\\pythonw.exe` on this file with
`--root <its own folder>` and its own arguments; everything it decides is here, so a host test can check it.

    launch.py --root DIR [--print] [game arguments...]

What it does, from what is on disk under DIR:
  first-build     never built (no build/paths.json): offer the first-run build (firstrun.py --interactive)
  missing-inputs  the dump, the update folder or the EBOOT named in paths.json is gone (unplugged drive, moved
                  folder): offer to pick them again (firstrun.py --interactive)
  resume          a build was started and did not finish (no build-stamp.json or no build/kz3.exe): offer to go on
                  (firstrun.py --bar with the recorded paths; finished steps are skipped by their markers)
  rebuild         built, but an input changed since: the EBOOT (size/time), the folders or the check's facts, the
                  lift inputs (lift + compile) or the port version (compile only; ninja rebuilds what changed)
  run             write build/kz3.ini (the player's paths, game_ini below) and start build/kz3.exe with no arguments

The build runs in its own console window (python.exe, not pythonw) and the launcher waits for it; when it ends
well the game starts. A "No" starts nothing.

Game environment (4.3), written to <root>/build/kz3.ini before each start (pass 26: kz3.exe reads it when started
with no arguments, port/kz3/kz3_ini.h; the launcher no longer passes the variables or the EBOOT): PS3_VFS_ROOT=<root>/vfs, a writable folder whose PS3_GAME is a directory junction to
<dump>/PS3_GAME (pass 17, ensure_vfs: the runtime inflates PSARC entries into <vfs root>/psarc-cache and maps
/dev_hdd1 to <vfs root>/cache, so a read-only or untouched dump as the root made every asset open fail); KZ3_UPDATE_DIR=<update>/USRDIR (read by the 1.14 build, main's default);
PS3_HDD0_ROOT=<...>/dev_hdd0 only when the update folder sits in an RPCS3 dev_hdd0/game/<id> tree;
PS3_EDAT_CACHE=<root>/build/cache/edat; RSX_SHADER_CACHE_DIR=<data>/cache/shaders (pass 5: the shader disk cache,
pso_keys.bin and pso_library.bin). Working folder <data> (where cellSaveData's ./gamedata lands): the install folder
when portable, else %APPDATA%/<names.DATA_FOLDER>. Portable is decided by data_mode (highest first): --portable /
--appdata (one run), a file portable.txt in the install root, kz3-install.ini portable=1/0, default AppData; the log
line and --open-data name the rule. --switch-data creates/removes portable.txt and writes the ini.
A hand-edited data_dir in kz3.ini takes precedence for the working folder. Unless the player supplied a non-empty
KZ3_KEYBINDS, the child receives keybinds.ini in that effective folder; the runtime reads/writes display.ini beside it.

Version check (opt-in, kz3-install.ini [online] check_updates=1): at most once a day, version_check.py runs in the
background (no window, 8 s timeout) and leaves its line in <root>/logs/version-check.txt; the next start shows
"a new version is out" once per version (a "No" is remembered in [online] dismissed).

Discord status (opt-in, discord_presence = 1 in kz3.ini): --discord-status ("Discord status on or off", Start menu)
shows the state and switches it. kz3.ini keeps every key the player added (write_game_ini).

--prepare-shaders: "Prepare shaders again" (Start menu entry): the warm-up session of shaders.py --force in a console
window; needs a finished build.

--repair: "Verify and rebuild" (Start menu entry; pass 6): first the install's own files against manifest.json (the
payload's SHA-256 list; a missing or changed file = "reinstall over this folder", nothing is rebuilt from a damaged
install), then firstrun.py --bar with the recorded paths: the check step always runs again (dump, update, EBOOT
hash), and every later step whose inputs fingerprint changed runs again (the others are kept; ninja recompiles what
changed). Never built or inputs gone = the same questions as a normal start. Ends with a message; does not start the game.

Under RecompLauncher (recomplauncher.json; it sets RECOMPLAUNCHER=1 and RECOMPLAUNCHER_DATA for every game it starts): saves,
settings and caches go to RECOMPLAUNCHER_DATA (caches in <data>/cache; online.ini and the shared folder move there too through
KZ3_NET_CONFIG / KZ3_SHARED_DIR), nothing moves from or to %APPDATA%, --portable/--appdata/--switch-data have no effect, and
nothing checks for or announces a new version (the launcher brings every release). --game PATH and --update DIR (its Easy
Setup picks, passed at every start) are the answers for a first build or missing inputs, ignored otherwise.

Native Linux (without APPDATA or RecompLauncher): state_root routes generated build/, vfs/, game/disc and logs/ to
$XDG_DATA_HOME/project-helghast (default ~/.local/share); shader caches to $XDG_CACHE_HOME/project-helghast (default
~/.cache); settings and kz3-install.ini to $XDG_CONFIG_HOME/project-helghast (default ~/.config). portable.txt or the
portable choice keeps these beside the install. The install remains the read-only source root. kz3.ini uses absolute
paths; the child receives KZ3_CONFIG_DIR for the runtime's reads and atomic saves. Windows/RecompLauncher keep their
existing paths and receive no computed KZ3_CONFIG_DIR override.

--print: show the decision, the command, the working folder and the variables it sets, as JSON; starts nothing. --print-file FILE also writes that JSON to FILE (the launcher exe has no console; a Wine test reads the file).
"""
import argparse
import datetime
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import firstrun as fr  # noqa: E402
import firstrun_result as frr  # noqa: E402
import firstrun_check as fc  # noqa: E402  (the same update checks the first run makes)
import names  # noqa: E402  (the product name, file names and links: one place, names.py)

TITLE = names.PRODUCT
SAVE_FOLDER = names.DATA_FOLDER         # under %APPDATA% when not portable
FIRSTRUN_LOG = names.FIRSTRUN_LOG
ISSUES_URL = names.ISSUES_URL
# UI review 26: every failure message says where to report it (the log holds no personal folders)
REPORT = f"\n\nTo report a problem, attach this log on the issues page: {ISSUES_URL}"
GAME_VARS = ("PS3_VFS_ROOT", "KZ3_UPDATE_DIR", "PS3_HDD0_ROOT", "PS3_EDAT_CACHE", "RSX_SHADER_CACHE_DIR")


# ------------------------------------------------------------------------------------------------------- reading
def load_json(path, root=None):
    """The JSON file, or None. build/paths.json comes back with its install-relative paths made absolute (PATHS_KEYS)."""
    try:
        with open(path, encoding="utf-8") as f:
            j = json.load(f)
    except (OSError, ValueError):
        return None
    if os.path.basename(path) == "paths.json" and isinstance(j, dict):
        j = paths_abs(j, root or os.path.dirname(os.path.dirname(os.path.abspath(path))))
    return j


PATHS_KEYS = ("dump", "iso", "update", "eboot", "font_dir", "font_src")   # the paths in build/paths.json


def is_abs(p):
    """A drive path (C:\\x, C:/x), a UNC or rooted path (\\\\srv, /x): what kz3_ini_resolve keeps as it is."""
    return bool(re.match(r"^([A-Za-z]:|[\\/])", p or ""))


def paths_rel(j, root):
    """A copy of paths.json's dict with every path below the install folder written relative to it (forward slashes), so
    a moved or renamed install keeps them; other paths stay absolute."""
    out = dict(j)
    for k in PATHS_KEYS:
        v = out.get(k)
        if isinstance(v, str) and v and is_abs(v):
            rel = fr.path_under(v, root)
            if rel:
                out[k] = rel
    return out


def paths_abs(j, root):
    """paths_rel's inverse: a relative path is taken from the install folder; absolute ones (and old files) stay."""
    out = dict(j)
    for k in PATHS_KEYS:
        v = out.get(k)
        if isinstance(v, str) and v and not is_abs(v):
            out[k] = os.path.normpath(os.path.join(root, v))
    return out


PORTABLE_FILE = "portable.txt"


def data_mode(root, flag=None, ini_value=None):
    """Where data goes -> (portable, rule). Precedence, highest first: a one-run flag ("portable"/"appdata"), the file
    portable.txt next to the launcher (content ignored), kz3-install.ini portable=1/0, the default (AppData)."""
    if flag in ("portable", "appdata"):
        return flag == "portable", f"--{flag} flag"
    if os.path.isfile(os.path.join(root, PORTABLE_FILE)):
        return True, PORTABLE_FILE
    if ini_value in ("0", "1"):
        return ini_value == "1", "kz3-install.ini"
    return False, "default"


RL_RULE = "RECOMPLAUNCHER_DATA"


def under_launcher(environ):
    """True when RecompLauncher started us: it sets RECOMPLAUNCHER=1 for every game it starts (its guide, "Where your
    game writes"). Then nothing updates itself and nothing is written outside the install folder and its data folder."""
    return (environ or {}).get("RECOMPLAUNCHER", "") == "1"


def launcher_data(environ):
    """The folder RecompLauncher gave as {data} (RECOMPLAUNCHER_DATA, `recompdata` in the game's folder) when started by
    it, else "". An empty or relative value is not a folder to trust: it is ignored (the usual rule applies)."""
    d = (environ or {}).get(RL_RULE, "").strip()
    return d if under_launcher(environ) and d and is_abs(d) else ""


def data_line(portable, rule):
    if rule == RL_RULE:
        return f"data: RecompLauncher folder ({RL_RULE}); caches in its cache folder"
    return f"data: {'portable' if portable else 'AppData'} ({rule})"


def read_ini(root, flag=None, environ=None):
    cp = install_parser(root, environ)
    g = lambda s, k, d="": cp.get(s, k, fallback=d).strip()  # noqa: E731
    portable, rule = data_mode(root, flag, g("install", "portable"))
    return {"portable": portable, "rule": rule, "check_updates": g("online", "check_updates", "0") == "1",
            "last_check": g("online", "last_check"), "dismissed": g("online", "dismissed")}


def write_ini(root, section, key, value, environ=None, portable=None):
    return write_install_settings(root, [(section, key, value)], environ, portable)


def version_line(root, portable=None, environ=None):
    """"version: <names.VERSION>", plus what the build recorded in build/build-stamp.json (port version, patch set,
    build time) when that file exists; nothing is invented."""
    stamp = load_json(os.path.join(build_dir(root, portable, environ), "build-stamp.json")) or {}
    rec = [f"{k} {stamp[k]}" for k in ("version", "patchset", "built") if stamp.get(k)]
    return f"version: {names.VERSION}" + (f" (build stamp: {', '.join(rec)})" if rec else "")


def _redact(text, root=None):
    """firstrun's redactor (the install log and the support bundle use it; the install folder becomes %INSTALL%, other
    absolute paths <path>\\last): the launcher log gets no user name or folder either."""
    try:
        return fr.redactor(root)(text)
    except (re.error, TypeError, ValueError):   # a broken profile variable must not stop the note
        return text


def note(root, text, portable=None, environ=None):
    """One line in <root>/logs/launcher.log (what the launcher decided; pythonw has no console). Never fails."""
    try:
        d = os.path.join(state_root(root, portable, environ), "logs")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "launcher.log"), "a", encoding="utf-8") as f:
            f.write(f"{datetime.datetime.now().isoformat(timespec='seconds')} {_redact(text, root)}\n")
    except OSError:
        pass


def _launcher_log(root, portable=None, environ=None):
    return os.path.join(state_root(root, portable, environ), "logs", "launcher.log")


def note_result(root, result, codes=(), portable=None, environ=None, out=None):
    """One redacted "first-run: RESULT ..." line in launcher.log (firstrun_result.note_result with this install's logs
    folder and rule). The first-run child writes its own; this one is for a child that ended without."""
    frr.note_result(os.path.join(state_root(root, portable, environ), "logs"), result, codes, environ, out,
                    lambda t: _redact(t, root))


def note_missing_result(root, size_before, rc, elapsed, portable=None, environ=None):
    """The first-run child ended with rc != 0 and wrote no "first-run: RESULT" line since launcher.log was
    size_before bytes (killed, crashed before its first line): note one, so the report still shows an ending."""
    try:
        with open(_launcher_log(root, portable, environ), "rb") as f:
            f.seek(size_before)
            if b"first-run: RESULT" in f.read():
                return False
    except OSError:
        pass
    note_result(root, f"RESULT ok=0 step=exit-{rc} elapsed={int(elapsed)}", (), portable, environ)
    return True


def ctx_for(root, paths, portable=None, environ=None):
    """A firstrun Ctx for the recorded paths, so the fingerprint parts are computed the same way as the build's."""
    return fr.Ctx(root=root, build=build_dir(root, portable, environ), dump=paths.get("dump", ""),
                  update=paths.get("update", ""), eboot=paths.get("eboot", ""), facts=paths.get("facts") or {})


# ------------------------------------------------------------------------------------------------------ deciding
def update_problem(update):
    """"" when the recorded update folder still holds the update (firstrun_check's update checks U1-U4: PARAM.SFO,
    USRDIR/EBOOT.BIN, the update's data archive and the two patch folders), else one plain sentence that names the fix. A folder that exists
    but was emptied, or replaced by something else, would otherwise build or start into a game that stops at the menu."""
    if not update or not os.path.isdir(update):
        return ""
    r = fc.Report()
    try:
        fc.check_update(r, update)
    except OSError as e:
        r.fail("U1", f"unreadable ({e})")
    fails = [c["message"] for c in r.checks if c["level"] == "FAIL"]
    if not fails:
        return ""
    listed = "".join(f"\n- {m}" for m in fails)   # every FAIL, not only the first (issue #47: two patch folders can both be missing)
    return (f"The 1.14 update folder {update} does not hold the complete update:{listed}\n"
            "Pick the folder of the complete installed update again")


# ---------------------------------------------------------------------------------------- the game ended: why (B2)
GAME_LOG_GLOB = "Killzone3-PC-[0-9]*.log"   # the game's own log; Killzone3-PC-crash-*.txt and the setup/launcher logs differ
LOG_READ_BYTES = 4_000_000                  # the cause lines are written at start-up; read the head, and the tail for the end


def newest_game_log(exe_dir, since):
    """The game's log file written by this run (<exe dir>/logs, modified at or after `since`, newest first), or ''."""
    import glob
    best = ""
    for p in glob.glob(os.path.join(exe_dir, "logs", GAME_LOG_GLOB)):
        try:
            if os.path.getmtime(p) >= since - 2 and (not best or os.path.getmtime(p) > os.path.getmtime(best)):
                best = p
        except OSError:
            pass
    return best


def read_log(path):
    try:
        with open(path, "rb") as f:
            head = f.read(LOG_READ_BYTES)
            size = f.seek(0, 2)
            tail = b""
            if size > LOG_READ_BYTES:
                f.seek(max(LOG_READ_BYTES, size - 400_000))
                tail = f.read()
        return (head + tail).decode("utf-8", "replace")
    except OSError:
        return ""


OVERLAY_RX = re.compile(r"^\[overlay\] .*?: added (yes|no), patches (yes|no) -> (on|init FAILED)", re.M)
NO_DEVICE = "[D3D12] ERROR: no D3D12 device"
SOFTWARE_RX = re.compile(r"\[D3D12\] device \(.*?\bsoftware=1\b|D3D12 adapter: .*software \(WARP\)")


def log_causes(text):
    """[(code, plain sentence)] for the known causes the game wrote to its log. Pure: the text is the only input.
    code: no-device, software, patches, added, overlay."""
    out = []
    if NO_DEVICE in text:
        out.append(("no-device", "Windows found no Direct3D 12 graphics device. Install the newest driver for your graphics "
                                 "card (an NVIDIA card is needed, see the requirements) and start again"))
    elif SOFTWARE_RX.search(text):
        out.append(("software", "The game ran on Windows' software renderer (WARP), not on your graphics card, which is far "
                                "too slow to play. Install the newest graphics driver and start again"))
    for m in OVERLAY_RX.finditer(text):
        added, patches, state = m.groups()
        if patches == "no" or added == "no" or state != "on":
            what = []
            if added == "no":
                what.append("the update's data archive USRDIR\\added_data_ps3.psarc.edat")
            if patches == "no":
                what.append("the update's patch folders USRDIR\\patch_data_ps3_sp and USRDIR\\patch_data_ps3_mp")
            if what:
                out.append(("patches" if patches == "no" else "added",
                            "The game did not find " + " and ".join(what) + " in your 1.14 update folder, so the menu stays black. "
                            "Copy the complete installed update folder (every folder inside USRDIR) and pick it as the update "
                            "again (Repair, or the first-run questions)"))
            else:
                out.append(("overlay", "The game could not load the 1.14 update's files. Pick the complete installed update "
                                       "folder again"))
        break
    return out


def game_exit_message(rc, log_path, causes):
    """The dialog text for a game run that ended, or '' when nothing is worth saying: a clean exit with no known cause, or a
    console closed by the player. Names the log file and, from the log, the likely cause."""
    if rc in CONSOLE_CLOSED:
        return ""
    bad = [c for c in causes if rc != 0 or c[0] in ("no-device", "patches", "added", "overlay")]   # a clean exit: only black-screen causes
    if rc == 0 and not bad:
        return ""
    dll = fr.child_dll_problem("The game (kz3.exe)", rc)
    head = (f"The game closed with code {rc}. {dll}" if dll else f"The game closed with code {rc}.") if rc != 0 else "The game closed, and its log shows a problem that leaves the screen black."
    why = "".join(f"\n\n- {t}." for _, t in bad) if bad else "\n\nThe log does not name a cause."
    where = f"\n\nThe game's log is {log_path}." if log_path else "\n\nNo game log was written (the game stopped before it started its log)."
    return head + why + where + REPORT


def decide(root, portable=None, environ=None):
    """-> (action, reason); action is one of first-build, missing-inputs, resume, rebuild, run."""
    build = build_dir(root, portable, environ)
    fr.heal_moved_paths(root, build)   # a moved install: recorded paths below the old folder follow it (issue 20 follow-up)
    paths = load_paths(root, build)
    if not paths or not paths.get("dump"):
        return "first-build", "The port is not built on this computer yet"
    gone = [paths[k] for k in ("dump", "update", "eboot") if paths.get(k) and not os.path.exists(paths[k])]
    if gone:
        return "missing-inputs", "These game folders or files are not found any more: " + ", ".join(gone)
    bad = update_problem(paths.get("update"))
    if bad:
        return "missing-inputs", bad
    stamp = load_json(os.path.join(build, "build-stamp.json"))
    if not stamp or not os.path.isfile(os.path.join(build, "kz3.exe")):
        return "resume", "The last build did not finish"
    if fr.root_moved(fr.Ctx(root=root, build=build))[0]:
        return "rebuild", "The install folder was moved or renamed since the port was built (configure and compile again)"
    if paths.get("eboot") and stamp.get("eboot_stat") != fr.eboot_stat(paths["eboot"]):
        return "rebuild", "The EBOOT changed since the port was built (lift and compile again)"
    now, then = ctx_for(root, paths, portable, environ).parts(), stamp.get("parts") or {}
    if now["base"] != then.get("base"):
        return "rebuild", "The game folders changed since the port was built (lift and compile again)"
    if now["lift"] != then.get("lift"):
        return "rebuild", "This version changes the lift (lift and compile again)"
    if now["runtime"] != then.get("runtime"):
        return "rebuild", "The port was updated (compile again; usually minutes)"
    return "run", ""


def rpcs3_hdd0(update):
    """<x>/dev_hdd0 when the update folder is <x>/dev_hdd0/game/<title id> (RPCS3's layout), else ""."""
    parent = os.path.dirname(os.path.normpath(update))
    hdd0 = os.path.dirname(parent)
    if os.path.basename(parent).lower() == "game" and os.path.basename(hdd0).lower() == "dev_hdd0":
        return hdd0
    return ""


_KNOWN_FOLDERS = {"AppData": "{3EB685DB-65F9-4CF6-A03A-E3EF65729F3D}",       # FOLDERID_RoamingAppData
                  "LocalAppData": "{F1B32785-6FBA-4FCF-9D55-7B8E7F157091}"}   # FOLDERID_LocalAppData


def known_folder(name):
    """The Windows known folder "AppData" or "LocalAppData" from SHGetKnownFolderPath, which holds when the
    environment variable is missing or was changed. "" when not on Windows or the call fails."""
    if sys.platform != "win32":
        return ""
    try:
        import ctypes
        from ctypes import wintypes

        class GUID(ctypes.Structure):
            _fields_ = [("a", wintypes.DWORD), ("b", wintypes.WORD), ("c", wintypes.WORD), ("d", ctypes.c_ubyte * 8)]
        g = GUID()
        if ctypes.oledll.ole32.CLSIDFromString(_KNOWN_FOLDERS[name], ctypes.byref(g)) != 0:
            return ""
        out = ctypes.c_wchar_p()
        if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(g), 0, None, ctypes.byref(out)) != 0:
            return ""
        try:
            return out.value or ""
        finally:
            ctypes.windll.ole32.CoTaskMemFree(out)
    except Exception:
        return ""


def user_folder(environ, name):
    """%APPDATA% (name "AppData") or %LOCALAPPDATA% ("LocalAppData"): the Windows known folder, else the environment
    variable, else "" (not Windows)."""
    return known_folder(name) or environ.get("APPDATA" if name == "AppData" else "LOCALAPPDATA", "")


def on_linux():
    return sys.platform.startswith("linux")


def linux_layout(environ=None):
    """Native Linux only. Windows profiles and RecompLauncher keep their existing layout."""
    e = os.environ if environ is None else environ
    return on_linux() and not under_launcher(e) and not user_folder(e, "AppData")


def xdg_dir(environ, kind):
    """Ignore empty/relative XDG bases; never fall back to writing inside an AppImage."""
    value = environ.get("XDG_" + kind.upper() + "_HOME", "")
    if not os.path.isabs(value):
        home = environ.get("HOME") or os.path.expanduser("~")
        if not os.path.isabs(home):
            raise ValueError("Linux state folders require an absolute HOME or XDG base")
        value = os.path.join(home, {"data": ".local/share", "cache": ".cache", "config": ".config"}[kind])
    return os.path.abspath(os.path.join(value, "project-helghast"))


def install_parser(root, environ=None):
    """Read install defaults, then native Linux's saved choices; portable.txt always wins."""
    e = os.environ if environ is None else environ
    cp = fr.ini_parser(os.path.join(root, "kz3-install.ini"))
    if linux_layout(e) and not os.path.isfile(os.path.join(root, PORTABLE_FILE)):
        # A portable install's own settings travel with it.
        if cp.get("install", "portable", fallback="").strip() != "1":
            saved = fr.ini_parser(os.path.join(xdg_dir(e, "config"), "kz3-install.ini"))
            for section in saved.sections():
                if not cp.has_section(section):
                    cp.add_section(section)
                for key, value in saved.items(section):
                    cp.set(section, key, value)
    return cp


def state_root(root, portable=None, environ=None, kind="state", appdata=None, localappdata=None):
    """The single writable-root policy. Install sources are always read through `root`.

    Linux: state/data under XDG data, settings under XDG config, shaders under XDG cache.
    Portable Linux: all three next to the install. Other platforms and RecompLauncher keep
    their old build/VFS/install-settings roots and their existing save/cache folder rules.
    This function computes paths; it creates nothing.
    """
    e = os.environ if environ is None else environ
    if portable is None:
        portable = read_ini(root, environ=e)["portable"]
    native = linux_layout(e) and appdata is None and localappdata is None
    if native:
        return root if portable else xdg_dir(e, "data" if kind in ("state", "import") else kind)
    if kind == "state":
        return root
    if kind == "import":
        # Preserve firstrun's older save-import rule, including its raw APPDATA
        # precedence under Windows and RecompLauncher.
        return os.path.join(e["APPDATA"], SAVE_FOLDER) if not portable and e.get("APPDATA") else root
    if launcher_data(e):
        return launcher_data(e)
    if portable:
        return root
    if kind == "cache":
        local = localappdata if localappdata is not None else user_folder(e, "LocalAppData")
        if local:
            return os.path.join(local, SAVE_FOLDER)
    roaming = appdata if appdata is not None else user_folder(e, "AppData")
    return os.path.join(roaming, SAVE_FOLDER) if roaming else root


def build_dir(root, portable=None, environ=None):
    return os.path.join(state_root(root, portable, environ), "build")


def config_dir(root, portable=None, environ=None):
    return state_root(root, portable, environ, "config")


def install_ini_path(root, portable=None, environ=None):
    folder = config_dir(root, portable, environ) if linux_layout(environ) else state_root(root, portable, environ)
    return os.path.join(folder, "kz3-install.ini")


def write_install_settings(root, items, environ=None, portable=None):
    p = install_ini_path(root, portable, environ)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    original = os.path.join(root, "kz3-install.ini")
    if p != original and not os.path.exists(p) and os.path.isfile(original):
        import shutil
        shutil.copyfile(original, p)
    fr.ini_set(p, items)
    if linux_layout(environ) and p != original and ("install", "portable", "0") in items:
        old = fr.ini_parser(original).get("install", "portable", fallback="").strip()
        if old == "1":
            # An explicit change back to XDG must also release the old portable
            # record, or it would mask the newly written configuration forever.
            fr.ini_set(os.path.join(state_root(root, True, environ), "kz3-install.ini"), [("install", "portable", "0")])
    return p


def game_ini_path(root, build=None, portable=None, environ=None):
    folder = config_dir(root, portable, environ) if linux_layout(environ) else (build or build_dir(root, portable, environ))
    return os.path.join(folder, GAME_INI)


def load_paths(root, build=None, portable=None, environ=None):
    """paths.json is relative to the install, even when build output lives elsewhere."""
    p = os.path.join(build or build_dir(root, portable, environ), "paths.json")
    return load_json(p, root if linux_layout(environ) else None)


def data_dir(root, portable, environ, appdata=None):
    """Where saves, logs and caches of play go: RecompLauncher's {data} when it started us, else the install folder
    when portable, else %APPDATA%/SAVE_FOLDER."""
    return state_root(root, portable, environ, "data", appdata=appdata)


def cache_dir(root, portable, environ, localappdata=None, appdata=None):
    """Where the caches go (shader cache, warm-up output): the install folder when portable, else
    %LOCALAPPDATA%/SAVE_FOLDER (not the roaming %APPDATA%, which a roaming profile would sync; pass 32).
    No %LOCALAPPDATA% (not Windows): the data folder."""
    return state_root(root, portable, environ, "cache", appdata=appdata, localappdata=localappdata)


DATA_ENTRIES = ("gamedata", "keybinds.ini", "display.ini", "online.ini")   # saves and settings (the rest of the data folder is ours)
CACHE_ENTRIES = ("cache",)                                  # <cache dir>/cache/shaders and /shader-warmup


def _tree(path):
    """{relative path: size} of a file or folder, for comparing a copy with its source."""
    if os.path.isfile(path):
        return {"": os.path.getsize(path)}
    out = {}
    for d, dirs, files in os.walk(path):
        rel = os.path.relpath(d, path)
        for n in dirs:
            out[os.path.normpath(os.path.join(rel, n)) + os.sep] = 0
        for n in files:
            out[os.path.normpath(os.path.join(rel, n))] = os.path.getsize(os.path.join(d, n))
    return out


def _hashes(path):
    import hashlib
    files = [path] if os.path.isfile(path) else [os.path.join(d, n) for d, _, fs in os.walk(path) for n in fs]
    out = []
    for f in sorted(files):
        h = hashlib.sha256()
        with open(f, "rb") as fh:
            for c in iter(lambda: fh.read(1 << 20), b""):
                h.update(c)
        out.append(h.hexdigest())
    return out


def move_entries(entries, src, dst, hashed=True, copy=None):
    """Move the named entries of folder src into folder dst without any chance of losing data: copy each to a
    temporary name, verify (same files and sizes; SHA-256 too when hashed), rename into place, and only when every entry
    is in place remove the sources. An entry already in dst, or a failed copy or check, undoes the copies made and
    leaves src untouched. -> (ok, message). `copy` is replaceable for tests."""
    import shutil
    copy = copy or (lambda a, b: shutil.copytree(a, b) if os.path.isdir(a) else shutil.copy2(a, b))
    todo = [n for n in entries if os.path.exists(os.path.join(src, n))]
    clash = [n for n in todo if os.path.exists(os.path.join(dst, n))]
    if clash:
        return False, f"{', '.join(clash)} already exist(s) in {dst}; nothing was moved"
    made, tmps = [], []

    def rm(p):
        if os.path.isdir(p):
            shutil.rmtree(p, ignore_errors=True)
        elif os.path.exists(p):
            os.remove(p)
    try:
        os.makedirs(dst, exist_ok=True)
        for n in todo:
            a, t = os.path.join(src, n), os.path.join(dst, n + ".copying")
            if os.path.lexists(t):   # left by a copy that was killed: not ours to resume (it may be half written)
                rm(t)
                if os.path.lexists(t):
                    raise OSError(f"{n}.copying is left over from an earlier move and cannot be removed")
            tmps.append(t)
            copy(a, t)
            if _tree(a) != _tree(t) or (hashed and _hashes(a) != _hashes(t)):
                raise OSError(f"the copy of {n} does not match the original")
        for n, t in zip(todo, list(tmps)):
            os.rename(t, os.path.join(dst, n))
            tmps.remove(t)
            made.append(os.path.join(dst, n))
    except OSError as e:
        for p in tmps + made:
            rm(p)
        return False, f"could not copy to {dst} ({e}); your files are unchanged"
    left = []
    for n in todo:
        p = os.path.join(src, n)
        try:
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        except OSError:
            left.append(n)
    return True, (f"moved {len(todo)} item(s) to {dst}" + (f"; could not remove the old copy of {', '.join(left)} "
                                                           f"(delete it by hand)" if left else ""))


def migrate_caches(environ, appdata=None, localappdata=None):
    """Once, non-portable: the shader caches earlier versions kept in the roaming %APPDATA%/SAVE_FOLDER/cache move
    to %LOCALAPPDATA%/SAVE_FOLDER/cache. -> a line for launcher.log, or "" when there is nothing to move."""
    appdata = appdata if appdata is not None else user_folder(environ, "AppData")
    local = localappdata if localappdata is not None else user_folder(environ, "LocalAppData")
    if not appdata or not local:
        return ""
    src, dst = os.path.join(appdata, SAVE_FOLDER), os.path.join(local, SAVE_FOLDER)
    if os.path.normcase(src) == os.path.normcase(dst) or not os.path.exists(os.path.join(src, "cache")):
        return ""
    if os.path.exists(os.path.join(dst, "cache")):   # both: the old one is only a cache, drop it
        import shutil
        shutil.rmtree(os.path.join(src, "cache"), ignore_errors=True)
        return "cache: dropped the old roaming cache (a local one exists)"
    ok, msg = move_entries(CACHE_ENTRIES, src, dst, hashed=False)
    return "cache: " + (f"moved the roaming cache to %LOCALAPPDATA% ({msg})" if ok else msg)


def switch_data(root, to_portable, environ, appdata=None, localappdata=None):
    """Move saves, settings and caches between the install folder (portable) and %APPDATA% / %LOCALAPPDATA%, then record
    the mode in kz3-install.ini. Copy, verify, then remove: a failure at any step leaves the old data and the old mode.
    -> (ok, message)."""
    if linux_layout(environ) and appdata is None and localappdata is None:
        return switch_linux_data(root, to_portable, environ)
    cur = read_ini(root, environ=environ)["portable"]
    marker = os.path.join(state_root(root, True, environ), PORTABLE_FILE)
    if cur == to_portable and os.path.isfile(marker) == to_portable:
        return False, "Already " + ("portable." if to_portable else "using %APPDATA%.")
    new = to_portable
    d_src, d_dst = data_dir(root, cur, environ, appdata), data_dir(root, new, environ, appdata)
    c_src = cache_dir(root, cur, environ, localappdata, appdata)
    c_dst = cache_dir(root, new, environ, localappdata, appdata)
    same_data = os.path.normcase(d_src) == os.path.normcase(d_dst)
    if same_data and cur != new:
        return False, "%APPDATA% is not available on this computer."   # both sides resolve to the install folder
    # Same folder and the same mode: the marker file and kz3-install.ini disagree (portable.txt missing), nothing
    # to move; only the record below is repaired.
    m1, m2, cache_moved = "Nothing to move", "unchanged", False
    if not same_data:
        ok, m1 = move_entries(DATA_ENTRIES, d_src, d_dst, hashed=True)
        if not ok:
            return False, m1
        if os.path.normcase(c_src) != os.path.normcase(c_dst):
            ok, m2 = move_entries(CACHE_ENTRIES, c_src, c_dst, hashed=False)
            cache_moved = ok
            if not ok:
                m2 = "left where they were and rebuilt later (" + m2 + ")"   # a cache is never worth failing for
    had = os.path.isfile(marker)
    try:
        if new and not had:
            open(marker, "w").close()
        elif not new and had:
            os.remove(marker)
        write_ini(root, "install", "portable", "1" if new else "0", environ)
    except OSError as e:
        try:
            if had and not os.path.isfile(marker):
                open(marker, "w").close()
            elif not had and os.path.isfile(marker):
                os.remove(marker)
        except OSError:
            pass
        # the mode did not change: put the saves back, and the caches if they moved too
        back_ok = True if same_data else move_entries(DATA_ENTRIES, d_dst, d_src, hashed=True)[0]
        if cache_moved:
            back_ok = move_entries(CACHE_ENTRIES, c_dst, c_src, hashed=False)[0] and back_ok
        if not back_ok:
            return False, (f"could not record the new setting ({e}) and could not put every file back; your saves are in "
                           f"{d_dst} or {d_src}: copy them back by hand if the game does not find them")
        return False, f"could not record the new setting ({e}); your files are unchanged"
    return True, f"{m1}. Caches: {m2}"


def switch_linux_data(root, to_portable, environ):
    """Move Linux's separate data/config/cache homes together; keep the old mode on failure."""
    cur = read_ini(root, environ=environ)["portable"]
    if cur == to_portable:
        return False, "Already " + ("portable." if cur else "using XDG folders.")
    prefs = install_parser(root, environ)
    marker = os.path.join(state_root(root, True, environ), PORTABLE_FILE)
    ini_paths = [install_ini_path(root, mode, environ) for mode in (False, True)]
    saved = {}
    for path in [marker] + ini_paths:
        try:
            with open(path, "rb") as f:
                saved[path] = f.read()
        except FileNotFoundError:
            saved[path] = None
        except OSError as e:
            return False, f"Could not read the existing settings ({e}); your files and mode are unchanged."
    moved = []
    try:
        groups = [(("gamedata",), "data"),
                  (("kz3.ini", INI_WRITTEN, "display.ini", "keybinds.ini", "online.ini"), "config"),
                  (CACHE_ENTRIES, "cache")]
        for entries, kind in groups:
            src = state_root(root, cur, environ, kind)
            dst = state_root(root, to_portable, environ, kind)
            todo = tuple(n for n in entries if os.path.exists(os.path.join(src, n)))
            ok, msg = move_entries(todo, src, dst, hashed=kind != "cache")
            if not ok:
                raise OSError(msg)
            moved.append((todo, src, dst))
        items = [(s, k, v) for s in prefs.sections() for k, v in prefs.items(s) if (s, k) != ("install", "portable")]
        items.append(("install", "portable", "1" if to_portable else "0"))
        write_install_settings(root, items, environ, to_portable)
        if to_portable:
            with open(marker, "w"):
                pass
        else:
            if os.path.isfile(marker):
                os.remove(marker)
            # The old portable install must no longer mask the XDG preferences.
            write_ini(root, "install", "portable", "0", environ, True)
    except OSError as e:
        restored = True
        for entries, src, dst in reversed(moved):
            restored = move_entries(entries, dst, src, hashed=True)[0] and restored
        for path, content in saved.items():
            try:
                if content is None:
                    if os.path.exists(path):
                        os.remove(path)
                else:
                    with open(path + ".tmp", "wb") as f:
                        f.write(content)
                    os.replace(path + ".tmp", path)
            except OSError:
                restored = False
        return False, f"Could not move saves and settings ({e}). " + ("Your files and mode are unchanged." if restored else
                       "Some files could not be put back; check both the install and XDG folders before playing.")
    return True, "Moved saves, settings and caches to " + ("the install folder." if to_portable else "the XDG folders.")


def migrate_data(environ, old, new=None, appdata=None):
    """One-time move of the data folder %APPDATA%/<old> (a name it had before a rename: saves in gamedata,
    keybinds.ini, online.ini, caches) to %APPDATA%/<new> (default SAVE_FOLDER). -> a line for launcher.log, or ""
    when there is nothing to move.
    The new folder missing: the old one is renamed (same volume, one step). Both present: each entry of the old folder
    the new one lacks is moved, an entry present in both is left in the old folder (never overwritten), and the old
    folder is removed when it ends up empty. Portable installs keep their data in the install folder: not called."""
    appdata = appdata if appdata is not None else user_folder(environ, "AppData")
    if not appdata:
        return ""
    new = new or SAVE_FOLDER
    if not old or old.lower() == new.lower():
        return ""
    oname, nname = old, new
    old, new = os.path.join(appdata, old), os.path.join(appdata, new)
    if not os.path.isdir(old):
        return ""
    try:
        if not os.path.exists(new):
            os.rename(old, new)
            return f"data: moved {oname} to {nname} (under %APPDATA%)"
        moved, kept = [], []
        for name in sorted(os.listdir(old)):
            if os.path.exists(os.path.join(new, name)):
                kept.append(name)
            else:
                os.rename(os.path.join(old, name), os.path.join(new, name))
                moved.append(name)
        if not kept:
            os.rmdir(old)
        return (f"data: moved {len(moved)} entries of {oname} into {nname}"
                + (f"; kept in the old folder (already in the new one): {', '.join(kept)}" if kept else ""))
    except OSError as e:
        return f"data: could not move {oname} to {nname} ({e}); the old folder is unchanged or partly moved"


def shader_dir(data):
    """The shader disk cache + pso_keys.bin + pso_library.bin (patch 2031), via the runtime's RSX_SHADER_CACHE_DIR
    (rsx_live_draw.c shader_disk_cache_prepare; default <cwd>/scratch/rsx_shader_cache_v2). The runtime creates only
    the last folder level, so the launcher creates it first."""
    return os.path.join(data, "cache", "shaders")


VFS = "vfs"                 # <root>/vfs: the game's writable VFS root (pass 17)
VFS_LINK = "link.json"      # what <root>/vfs/PS3_GAME was made to point at


def vfs_root(root, portable=None, environ=None):
    return os.path.join(state_root(root, portable, environ), VFS)


def _is_dir_link(p):
    """A symlink or (Windows) a directory junction: removing it never touches its target."""
    if os.path.islink(p):
        return True
    isj = getattr(os.path, "isjunction", None)   # Python 3.12+
    return bool(isj and isj(p))


def _undo_link(link):
    """Remove what a failed link attempt left at `link`: a reparse point (link, junction) or an EMPTY folder, nothing
    else (rmdir refuses a folder with content, which stays). -> True when nothing is left there."""
    if not os.path.lexists(link):
        return True
    try:
        try:
            os.unlink(link)
        except OSError:
            os.rmdir(link)
    except OSError:
        return False
    return True


def _link_error_words(text):
    """Plain words for the Windows errors a link attempt gives."""
    if "1392" in text:
        return (" WinError 1392: the drive's file system may not support folder junctions, "
                "or it may be damaged; the safe step is an install folder on an NTFS drive such as C:")
    return ""


def _make_dir_link(target, link):
    """Directory junction on Windows (no admin rights or developer mode needed), else a symlink. -> error or "".
    A failed attempt removes what it created (CreateJunction makes the folder first and leaves it empty when the
    reparse step fails; the symlink would then fail with WinError 183, exists), so the next try starts clean."""
    errs = []
    existed = os.path.lexists(link)
    if os.name == "nt":
        try:
            import _winapi
            _winapi.CreateJunction(target, link)
            return ""
        except (ImportError, AttributeError, OSError) as e:
            errs.append(f"junction: {e}")
            if not existed:
                _undo_link(link)
    try:
        os.symlink(target, link, target_is_directory=True)
        return ""
    except (OSError, NotImplementedError) as e:
        errs.append(f"symlink: {e}")
        if not existed:
            _undo_link(link)
    return "; ".join(errs) + "." + _link_error_words("; ".join(errs))


def link_free(root, build=None, portable=None, environ=None):
    """True when the installed kz3.exe takes the game folder and the writable folder as two settings (kz3.ini
    vfs_root = the dump, cache_root = <root>/vfs; build-stamp.json "cache_root", set by firstrun.after_stamp when the
    payload's port/kz3/kz3_ini.h has the key). Then nothing is linked: the game reads the dump in place. An exe from an
    older payload needs the junction (ensure_vfs, pass 17) and keeps getting it. Why (round KZ3-03): the first native
    Windows install could not open anything through the junction."""
    stamp = load_json(os.path.join(build or build_dir(root, portable, environ), "build-stamp.json")) or {}
    return bool(stamp.get("cache_root"))


def ensure_vfs(root, dump, no_link=False, portable=None, environ=None):
    """Make <root>/vfs with PS3_GAME -> <dump>/PS3_GAME. -> (vfs folder, error text or "").

    no_link (link_free): only make <root>/vfs (the writable cache root) and drop the link an older start left in it
    (removing a link never touches its target; a real PS3_GAME folder there is left alone).

    The player's dump is read in place and never written: the runtime's writes (psarc-cache, /dev_hdd1 cache) land
    in <root>/vfs. A real folder named PS3_GAME there that our link record does not name is never removed (error
    instead); with our record (a moved install keeps the old link text) only an empty one can go (rmdir; a non-empty
    one gives an error); a link to another dump (the player picked a new folder) is replaced; removing a link leaves
    its target alone."""
    v = vfs_root(root, portable, environ)
    link = os.path.join(v, "PS3_GAME")
    target = os.path.join(dump, "PS3_GAME")
    rec = os.path.join(v, VFS_LINK)
    os.makedirs(v, exist_ok=True)
    if no_link:
        if _is_dir_link(link):
            try:
                try:
                    os.unlink(link)
                except OSError:
                    os.rmdir(link)
            except OSError as e:
                return v, f"Could not remove the old link {link} ({e})"
            try:
                os.remove(rec)
            except OSError:
                pass
        return v, ""
    if _is_dir_link(link) or (os.path.isdir(link) and (load_json(rec) or {}).get("link")):   # any record of ours: a moved install keeps the old link text
        if (load_json(rec) or {}).get("target") == target and os.path.isdir(link):
            return v, ""
        try:
            try:
                os.unlink(link)
            except OSError:
                os.rmdir(link)      # a junction on older Pythons; RemoveDirectory removes the link only
        except OSError as e:
            return v, f"Could not replace the old link {link} ({e})"
    elif os.path.lexists(link) and not (os.path.isdir(link) and _undo_link(link)):   # an empty folder (a failed attempt's leftover) goes
        return v, f"{link} is a real folder, not a link to the game folder; move it away and start again"
    err = _make_dir_link(target, link)
    if err:
        return v, f"Could not link {target} into {v} ({err})"
    with open(rec, "w", encoding="utf-8") as f:
        json.dump({"link": link, "target": target}, f, indent=1)
    return v, ""


def game_env(root, paths, portable, environ, appdata=None, localappdata=None, build=None):
    """-> (argv, cwd, env, added): the game command for the recorded paths.
    Link-free exe: PS3_VFS_ROOT = the dump itself (read in place), KZ3_CACHE_ROOT = <root>/vfs (every write)."""
    cwd = data_dir(root, portable, environ, appdata)
    build = build or build_dir(root, portable, environ)
    runtime_build = build if linux_layout(environ) else build_dir(root, portable, environ)
    added = {"PS3_VFS_ROOT": vfs_root(root, portable, environ), "PS3_EDAT_CACHE": os.path.join(runtime_build, "cache", "edat"),
             "RSX_SHADER_CACHE_DIR": shader_dir(cache_dir(root, portable, environ, localappdata, appdata))}
    if link_free(root, build, portable, environ) and paths.get("dump"):
        added["PS3_VFS_ROOT"] = paths["dump"]
        added["KZ3_CACHE_ROOT"] = vfs_root(root, portable, environ)
    if paths.get("update"):
        added["KZ3_UPDATE_DIR"] = os.path.join(paths["update"], "USRDIR")
        hdd0 = rpcs3_hdd0(paths["update"])
        if hdd0:   # ASSUMPTION (plan 4.3): trophies + update resolve; cellSaveData keeps ./gamedata (cwd), not this
            added["PS3_HDD0_ROOT"] = hdd0
    added["KZ3_INSTALL_DIR"] = root   # the game's log names it %INSTALL% (kz3_log_redact.h)
    ld = launcher_data(environ)
    if ld:   # RecompLauncher: write only under {install} and {data}; the runtime's two %APPDATA% homes move in
        if not environ.get("KZ3_NET_CONFIG"):
            added["KZ3_NET_CONFIG"] = os.path.join(ld, "online.ini")
        if not (environ.get("KZ3_SHARED_DIR") or environ.get("PS3RECOMP_SHARED_DIR")):
            added["KZ3_SHARED_DIR"] = os.path.join(ld, "shared")
    for k, v in hand_paths(root, build, portable, environ).items():   # a path the player edited in kz3.ini is theirs (not rewritten)
        if k == "data_dir":
            cwd = v
        else:
            added[INI_ENV[k]] = v
    # The runtime reads display.ini beside these bindings. Its stored portable flag
    # cannot express a one-run mode or a hand-edited data_dir; pass the final path.
    if not environ.get("KZ3_KEYBINDS"):
        added["KZ3_KEYBINDS"] = os.path.join(config_dir(root, portable, environ) if linux_layout(environ) else cwd, "keybinds.ini")
    if linux_layout(environ):
        added["KZ3_CONFIG_DIR"] = os.path.abspath(config_dir(root, portable, environ))
    env = dict(environ)
    env.update(added)
    return [os.path.join(runtime_build, "kz3.exe"), paths["eboot"]], cwd, env, added


INI_ENV = {"vfs_root": "PS3_VFS_ROOT", "cache_root": "KZ3_CACHE_ROOT", "update_dir": "KZ3_UPDATE_DIR",
           "hdd0_root": "PS3_HDD0_ROOT", "edat_cache": "PS3_EDAT_CACHE", "shader_cache": "RSX_SHADER_CACHE_DIR"}
INI_PATH_KEYS = tuple(INI_ENV) + ("data_dir",)   # the launcher-written path keys a player may set by hand
INI_WRITTEN = "ini-written.json"   # build/: what the launcher last wrote for INI_PATH_KEYS (a different value = a hand edit)


def ini_root_supported(root):
    """True when the payload's kz3_ini.h knows the `root` key (a relative kz3.ini value is relative to the install
    folder; tools/release/ini-root.patch). Older exes resolve relative values from the exe's folder (build\\)."""
    try:
        with open(os.path.join(root, "port", "kz3", "kz3_ini.h"), encoding="utf-8", errors="replace") as f:
            return '"root"' in f.read()
    except OSError:
        return False


def ini_base(root, build=None, portable=None, environ=None):
    """The folder the game takes relative kz3.ini values from: the install folder when the exe knows `root`, else build\\."""
    return root if ini_root_supported(root) else (build or build_dir(root, portable, environ))


def ini_rel(p, root, build=None, portable=None, environ=None):
    """`p` as written to kz3.ini: relative to ini_base when it lies below the install folder, else unchanged."""
    if linux_layout(environ) or not p or not is_abs(p) or fr.path_under(p, root) is None:
        return p
    return os.path.relpath(os.path.abspath(p), os.path.abspath(ini_base(root, build, portable, environ))).replace("\\", "/")


def hand_paths(root, build=None, portable=None, environ=None):
    """{key: absolute path} for the INI_PATH_KEYS the player edited in build/kz3.ini: a value that differs from the one
    the launcher last wrote (INI_WRITTEN); with no such record (an older install) only a relative value counts, since
    older launchers wrote absolute ones. Relative values are taken from the folder the game takes them from (ini_base);
    a value whose folder (for the writable ones, its parent) does not exist is not used (the launcher's value stays)."""
    build = build or build_dir(root, portable, environ)
    p = game_ini_path(root, build, portable, environ)
    old = read_game_ini(p)
    rec = load_json(os.path.join(os.path.dirname(p), INI_WRITTEN))
    out = {}
    for k in INI_PATH_KEYS:
        v = old.get(k)
        if not v or (rec[k] if rec is not None and k in rec else None) == v:
            continue
        if rec is None and is_abs(v):
            continue
        a = os.path.normpath(v if is_abs(v) else os.path.join(ini_base(root, build, portable, environ), v))
        ok = os.path.isdir(a) if k in ("vfs_root", "update_dir", "hdd0_root") else os.path.isdir(os.path.dirname(a) or a)
        if ok:
            out[k] = a
    return out


GAME_INI = "kz3.ini"         # next to build\kz3.exe: the game starts with no launch options (pass 26)
# (section, key) in file order; the runtime's mapping to environment variables is port/kz3/kz3_ini.h.
GAME_INI_KEYS = (("game", "root"), ("game", "eboot"), ("game", "vfs_root"), ("game", "cache_root"), ("game", "update_dir"), ("game", "hdd0_root"),
                 ("game", "edat_cache"), ("game", "shader_cache"), ("game", "data_dir"), ("game", "font_dir"),
                 ("game", "lang"), ("game", "port_version"), ("game", "newer_version"), ("display", "window_size"))
# Written on every start for the game to show (port/kz3 reads them; the launcher only writes): port_version is always
# names.VERSION; newer_version only when the opt-in check finished and found a newer release the player has not
# dismissed (see newer_version_for), and the line is absent otherwise.
GAME_INI_OPTIONAL = ("root", "eboot", "newer_version")   # root: only when the exe knows it (ini_root_supported)
# Player choices: from paths.json when the first run recorded one, else the value already in kz3.ini (hand edits stay).
GAME_INI_CHOICES = ("font_dir", "lang", "window_size")
GAME_INI_HEAD = f"""; {names.PRODUCT}: what kz3.exe reads when it is started with no arguments (written by the first-run
; build and the launcher; the keys below the paths are yours to edit). An environment variable that is set wins:
; vfs_root = PS3_VFS_ROOT (the folder that holds PS3_GAME: your dump, read only), cache_root = KZ3_CACHE_ROOT (the
; writable folder for the unpacked archive and the cache; empty = vfs_root), update_dir = KZ3_UPDATE_DIR, hdd0_root = PS3_HDD0_ROOT, edat_cache = PS3_EDAT_CACHE,
; shader_cache = RSX_SHADER_CACHE_DIR, font_dir = KZ3_FONT_DIR (your PS3 firmware's dev_flash/data/font folder,
; optional), lang = KZ3_LANG (optional; default: the system language), window_size = KZ3_WINDOW_SIZE (WxH or
; 720p/900p/1080p/1440p/2160p/4k; empty = 1280x720). data_dir is the working folder (saves). A path below the install
; folder is written relative to it (a moved install keeps working); one you edit by hand stays as you wrote it (the
; folder must exist), relative or absolute. root = the install folder, relative to this file. port_version and
; newer_version are written by the launcher at every start for the game to show; do not edit them.
"""


# Default settings files (release pass 92, after KZ2 0.1.9): display.ini and online.ini are written into the data
# folder at a start when they are missing, never over an existing file (keybinds.ini is written by the game itself
# with its defaults; kz3.ini by this launcher). display.ini holds every key the game reads at its default value
# (port/kz3/main.cpp: s_dm_saved, s_mb_saved, s_fps_saved, s_bloom_saved, s_fov_saved, s_h169_saved, s_unf_saved,
# s_maxbl_saved; the saved window position is left out: none is saved yet). test_default_ini.py compares the values with
# those initialisers. online.ini has no setting that is on by default (the game is offline until a server is set), so
# its keys (port/net/kz3_net.h) are all comments and the file changes nothing.
DISPLAY_INI = "display.ini"
DISPLAY_INI_TEXT = """; Display settings. Created with the defaults when this file was missing; the launcher never overwrites it.
; The game reads it at start and rewrites it when you change a display option (Options > Display, Alt+Enter).
; KZ3_DISPLAY, KZ3_DISPLAY_SCALING, KZ3_DISPLAY_FILTER, KZ3_FPS_LIMIT, KZ3_FOV, KZ3_BLOOM, KZ3_HUD_169 and KZ3_UNFOCUSED win for one run.

[display]
; mode = windowed | borderless | fullscreen
mode = windowed
; scaling = fit | stretch. stretch: the picture fills the window; fit keeps its shape, with bars.
scaling = stretch
; filter = bilinear | nearest
filter = bilinear
; vsync = on | off. off shows each frame as soon as it is ready, which can tear.
vsync = on
; motion_blur = 0..100 (percent). 100 is the game's own look; the value is kept but does not act.
motion_blur = 100
; fps_limit = 30 | 60 | 120. 30 is the game's own; above 30 can break gameplay timing.
fps_limit = 30
; fov = default | 70..110. First-person horizontal field of view in degrees at 16:9 (campaign only). default: the game's own.
fov = default
; hud_169 = on | off. HUD, menus, subtitles and movies kept 16:9 and centred when the window is wider.
hud_169 = on
; bloom = 0..100 (percent, steps of 10). 100 is the game's own glow around bright areas; 0 is off.
bloom = 100
; unfocused = keep | mute | pause. While the window is in the background: keep running, silence the sound, or pause.
unfocused = keep
; maximize = borderless | window. The maximize button switches to Borderless, or maximizes the window keeping its shape.
maximize = borderless
"""
ONLINE_INI = "online.ini"
ONLINE_INI_TEXT = """; Online settings. Created with every key commented out when this file was missing; the launcher never overwrites
; it. The game stays offline until you name a server. Nothing goes online unless you turn online play on and set host.
; host = the server's host name or IPv4 address (default: none)
; ports = the server's ports (default: the usual Medius ports; only change when your server says so)
; region = the label shown on the region list (default: the game's own)
; online_id = your online id on that server (default: none)
; ticket_file = a ticket file you were given, absolute or relative to this file (default: none)
; server = the name of the [server NAME] section to use (default: the top-level host, else the first section)
"""


def ensure_default_ini(folder, name, text):
    """Write <folder>/<name> with `text` when it is not there (never touches an existing file, even an empty one or a
    folder of that name; exclusive create, so a file made meanwhile survives). -> "" or the reason it could not be
    written; never raises (a missing settings file is never a reason to stop the start)."""
    path = os.path.join(folder, name)
    try:
        if os.path.lexists(path):
            return ""
        os.makedirs(folder, exist_ok=True)
        try:
            f = open(path, "x", encoding="ascii", newline="\r\n")
        except FileExistsError:   # made meanwhile: theirs stays
            return ""
        with f:
            f.write(text)
        return ""
    except (OSError, ValueError) as e:
        return f"could not write {path} ({e})"


def ensure_default_inis(folder):
    """display.ini and online.ini defaults -> a list of problems (empty when all is well)."""
    return [r for r in (ensure_default_ini(folder, DISPLAY_INI, DISPLAY_INI_TEXT),
                        ensure_default_ini(folder, ONLINE_INI, ONLINE_INI_TEXT)) if r]


def read_game_ini(path):
    """kz3.ini as {key: value} (keys lower-case, sections ignored as the runtime does, kz3_ini.h: the first non-empty
    value of a key counts). Read with the rule every ini reader uses (UTF-8, else the ANSI code page), the same one
    write_game_ini's output is read back by."""
    out = {}
    text = _ini_text(path)
    if text is None:
        return out
    for line in text.splitlines():
        s = line.strip()
        if not s or s[0] in ";#[" or "=" not in s:
            continue
        k, v = (x.strip() for x in s.split("=", 1))
        if len(v) >= 2 and v[0] == v[-1] == '"':
            v = v[1:-1]
        if v:
            out.setdefault(k.lower(), v)
    return out


def newer_version_for(check_updates, found, declined=False):
    """The newer_version value for kz3.ini: the version found by a finished check (newer_from_result's (latest, url) or
    None), only when the opt-in check is on, the player has not dismissed that version (newer_from_result) and did not
    just answer No to its prompt; "" otherwise."""
    return found[0] if check_updates and found and not declined else ""


def game_ini(root, paths, portable, environ, appdata=None, build=None, localappdata=None, newer=""):
    """-> {key: value} for kz3.ini: the same game paths game_env gives as variables, plus the EBOOT, the working
    folder, the player's choices (paths.json, else what kz3.ini already holds) and the version block (port_version,
    newer_version; newer = newer_version_for(...))."""
    _, cwd, _, added = game_env(root, paths, portable, environ, appdata, localappdata, build)
    build = build or build_dir(root, portable, environ)
    old = read_game_ini(game_ini_path(root, build, portable, environ))
    hand = hand_paths(root, build, portable, environ)
    # Step 9s: an exe with the EBOOT linked in (build-stamp.json eboot_embedded) gets no eboot line; kz3.exe still
    # reads one from an older kz3.ini, and an exe built before 9s keeps needing it.
    stamp = load_json(os.path.join(build, "build-stamp.json")) or {}
    v = {"eboot": "" if stamp.get("eboot_embedded") else paths.get("eboot", ""), "vfs_root": added["PS3_VFS_ROOT"],
         "cache_root": added.get("KZ3_CACHE_ROOT", ""), "update_dir": added.get("KZ3_UPDATE_DIR", ""), "hdd0_root": added.get("PS3_HDD0_ROOT", ""),
         "edat_cache": added["PS3_EDAT_CACHE"], "shader_cache": added["RSX_SHADER_CACHE_DIR"], "data_dir": cwd,
         "port_version": names.VERSION, "newer_version": newer}
    for k in GAME_INI_CHOICES:
        v[k] = paths.get(k) or old.get(k, "")
    if paths.get("font_dir"):
        v["font_dir"] = ini_rel(v["font_dir"], root, build, portable, environ)
    for k in ("eboot",) + INI_PATH_KEYS:   # in-install paths relative; hand-edited ones as the player wrote them
        v[k] = (hand[k] if linux_layout(environ) else old[k]) if k in hand else ini_rel(v[k], root, build, portable, environ)
    if ini_root_supported(root):
        v["root"] = os.path.abspath(root) if linux_layout(environ) else os.path.relpath(root, build).replace("\\", "/")
    v["_hand"] = sorted(hand)
    return v


def _ini_text(path):
    """The text of an ini file, or None when it cannot be read (see firstrun.ini_text for the encoding rule)."""
    if not os.path.isfile(path):
        return None
    return fr.ini_text(path)[0]


def extra_game_ini(path):
    """The lines of kz3.ini the launcher does not own -> [(section, key, text)] in file order: every key=value line
    whose key is not one of GAME_INI_KEYS (the runtime ignores sections, so an owned key is dropped wherever it
    stands: the launcher's value wins). Lines before any [section] get section "". The comment lines directly above a
    kept key stay with it (text is then several lines); the launcher's own header lines, other comments and blank
    lines are not kept (the header is rewritten on each start)."""
    text = _ini_text(path)
    out, sec, pending = [], "", []
    owned = {k for _, k in GAME_INI_KEYS}
    head = {ln.strip() for ln in GAME_INI_HEAD.splitlines()}
    for line in (text or "").splitlines():
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            sec = s[1:-1].strip()
            pending = []
        elif s and s[0] in ";#":
            if s not in head:
                pending.append(s)
        elif s and "=" in s:
            k = s.split("=", 1)[0].strip()
            if k and k.lower() not in owned:
                out.append((sec, k, "\n".join(pending + [s])))
            pending = []
        else:
            pending = []
    return out


def set_game_ini_key(root, key, value, section="game", build=None, portable=None, environ=None):
    """Set one hand-editable key in kz3.ini (the line is replaced where it stands, else added under [section]); every
    other key stays; -> the path. The launcher-owned values are the ones already in the file."""
    p = game_ini_path(root, build, portable, environ)
    extra = extra_game_ini(p)
    line, hit = f"{key} = {value}", False
    for i, (sec, k, old) in enumerate(extra):
        if k.lower() == key.lower():
            extra[i] = (sec, k, "\n".join(old.split("\n")[:-1] + [line]))   # its comment lines stay
            hit = True
    if not hit:
        extra.append((section, key, line))
    return write_game_ini(root, read_game_ini(p), build=build, extra=extra, record=False, portable=portable, environ=environ)


def write_game_ini(root, values, build=None, extra=None, record=True, portable=None, environ=None):
    """Write <root>/build/kz3.ini; -> its path. Every other key=value line already in the file (a setting the player
    added, e.g. discord_presence = 1) is kept, with its section, after the launcher's keys (extra_game_ini; comments
    are not kept). The runtime opens files with the ANSI code page (fopen), so on Windows
    the file is in that code page ("mbcs"); a path it cannot encode falls back to UTF-8 (such a path would not open
    either way: ASSUMPTION, non-ANSI install paths are untested)."""
    p = game_ini_path(root, build, portable, environ)
    extra = extra_game_ini(p) if extra is None else extra
    lines, sec = [GAME_INI_HEAD.rstrip("\n")], None
    done = set()
    for s, k in GAME_INI_KEYS:
        if k in GAME_INI_OPTIONAL and not values.get(k):
            continue   # eboot (step 9s): inside kz3.exe; newer_version: no newer release to show
        if s != sec:
            if sec is not None:
                lines += [e[2] for e in extra if e[0].lower() == sec]
                done.add(sec)
            lines += ["", f"[{s}]"]
            sec = s
        lines.append(f"{k} = {values.get(k, '')}")
    if sec is not None:
        lines += [e[2] for e in extra if e[0].lower() == sec or e[0] == ""]
        done.add(sec)
    for s in dict.fromkeys(e[0] for e in extra):
        if s and s.lower() not in done:
            lines += ["", f"[{s}]"] + [e[2] for e in extra if e[0] == s]
    text = "\n".join(lines) + "\n"
    try:
        # the same rule the reader uses (firstrun.ini_text): the ANSI code page on Windows; elsewhere the file's own
        # code page (UTF-8 when it is new), so a hand-written ANSI value is not turned into something else
        codec = fr.ini_text(p)[1]
        data = text.encode("mbcs" if os.name == "nt" else ("utf-8" if codec == "utf-8-sig" else codec))
    except UnicodeEncodeError:
        data = text.encode("utf-8")
    os.makedirs(os.path.dirname(p), exist_ok=True)
    tmp = p + ".tmp"   # written whole, then swapped in: a kill in between leaves the old file
    with open(tmp, "wb") as f:
        f.write(data.replace(b"\n", b"\r\n") if os.name == "nt" else data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, p)
    if record:   # what was written, minus the hand-edited keys (those stay "different" so the next start keeps them)
        hand = values.get("_hand") or ()
        rp = os.path.join(os.path.dirname(p), INI_WRITTEN)
        with open(rp, "w", encoding="utf-8") as f:
            json.dump({k: values.get(k, "") for k in INI_PATH_KEYS if k not in hand and values.get(k)}, f, indent=1)
    return p


TEMPLATE_SHIPPED = "pso-template.bin"        # in the install folder when the release carries one (assemble_payload.py)
TEMPLATE_EXPORT = "pso-template-export.bin"   # in <data>, written by "Export pipeline template"
TEMPLATE_TOOL = os.path.join("kz3-setup", "pso_template.py")


def template_env(root, cwd, environ, export=False):
    """The pipeline-template variables for the game (RSX pass 67): LD_PSO_TEMPLATE = the shipped template when the install
    has one, LD_PSO_TEMPLATE_OUT = <data>/pso-template-export.bin for the export run. A variable the player set wins."""
    add = {}
    shipped = os.path.join(root, TEMPLATE_SHIPPED)
    if os.path.isfile(shipped):
        add["LD_PSO_TEMPLATE"] = shipped
    if export:
        add["LD_PSO_TEMPLATE_OUT"] = os.path.join(cwd, TEMPLATE_EXPORT)
    return {k: v for k, v in add.items() if not environ.get(k)}


def game_argv(root, paths, extra=(), portable=None, environ=None):
    """The launcher's game command: kz3.exe alone (it reads kz3.ini); with extra game arguments, the EBOOT first as
    before (kz3.exe's argv[1] is the EBOOT)."""
    exe = os.path.join(build_dir(root, portable, environ), "kz3.exe")
    return [exe, paths["eboot"], *extra] if extra else [exe]


def setup_paths(root, environ=None):
    """The folders the installer wizard resolved (kz3-install.ini [paths]: dump, update, eboot, font_dir), or {}.
    Only a pair of dump and update counts: the wizard writes both whenever it writes any."""
    cp = install_parser(root, environ)
    g = {k: cp.get("paths", k, fallback="").strip() for k in ("dump", "update", "eboot", "font_dir")}
    bad = [k for k, v in g.items() if any(c in v for c in fr.CMAKE_BAD)]
    g = {k: ("" if k in bad else v) for k, v in g.items()}   # a recorded path with [ ] ; is dropped and asked again
    return g if g["dump"] and g["update"] else {}


def firstrun_cmd(root, action, paths, portable, python, game="", update="", environ=None):
    """The build command for an action other than run. A first build with the installer's folders in
    kz3-install.ini [paths] starts from them (checks them first; the console asks only after a FAIL or on c);
    without them, and for missing-inputs (the recorded folders are gone), the console asks.
    game / update (the launcher's --game / --update: RecompLauncher's Easy Setup picks) replace the installer's folders
    for a first build and for missing inputs: with both the check runs first, with one the console offers it as the
    answer to its question. For every other action the recorded folders stand and they are ignored."""
    log_dir = os.path.join(state_root(root, portable, environ), "logs") if linux_layout(environ) else root
    a = [python, os.path.join(HERE, "firstrun.py"), "--root", root, "--log-dir", log_dir, "--log-name", FIRSTRUN_LOG]
    if linux_layout(environ):
        a += ["--build", build_dir(root, portable, environ), "--portable" if portable else "--appdata"]
    given = dict(setup_paths(root, environ)) if (action == "first-build" and not paths) else {}
    if action in ("first-build", "missing-inputs"):
        if game:
            given["dump"] = game
        if update:
            given["update"] = update
    if given.get("dump") and given.get("update"):
        a += ["--interactive", "--check-first", "--rpcs3", "off", "--dump", given["dump"], "--update", given["update"]]
        if given.get("eboot"):
            a += ["--eboot", given["eboot"]]
        if given.get("font_dir"):
            a += ["--font-dir", given["font_dir"]]
        return a + (["--portable"] if portable else [])
    if action in ("first-build", "missing-inputs") or not paths:
        a += ["--interactive", "--rpcs3", "auto"]   # the usual places offer the folders (install_finder.py); the player confirms
        for k in ("dump", "update"):
            if given.get(k):
                a += [f"--{k}", given[k]]
        return a + (["--portable"] if portable else [])
    a += ["--bar", "--dump", paths["dump"]]
    for k in ("update", "eboot"):
        if paths.get(k):
            a += [f"--{k}", paths[k]]
    return a


def shaders_cmd(root, python, portable=None, environ=None):
    """The launcher's "Prepare shaders again": always runs (--force)."""
    argv = [python, os.path.join(HERE, "shaders.py"), "--root", root, "--force"]
    if linux_layout(environ) and portable is not None:
        argv.append("--portable" if portable else "--appdata")
    return argv


def verify_install(root):
    """The payload files against <root>/manifest.json (assemble_payload.py): -> (checked, [problems]).
    No manifest (a source tree, a developer run) -> (0, [])."""
    man = load_json(os.path.join(root, "manifest.json"))
    if not man or not isinstance(man.get("files"), list):
        return 0, []
    import hashlib
    bad, n = [], 0
    for e in man["files"]:
        p = os.path.join(root, *e["path"].split("/"))
        if e.get("portable_only") and not os.path.exists(p):
            continue   # run.cmd: the zip's entry point; the installer leaves it out (the launcher replaces it)
        n += 1
        try:
            if os.path.getsize(p) != e["size"]:
                bad.append(f"{e['path']} (changed)")
                continue
            h = hashlib.sha256()
            with open(p, "rb") as f:
                for chunk in iter(lambda: f.read(1 << 20), b""):
                    h.update(chunk)
            if h.hexdigest() != e["sha256"]:
                bad.append(f"{e['path']} (changed)")
        except OSError:
            bad.append(f"{e['path']} (missing)")
    return n, bad


def repair(root, action, reason, paths, ini, ui, run, environ=None):
    """--repair: verify the install, then re-run the checks and rebuild what changed (docstring)."""
    checked, bad = verify_install(root)
    if bad:
        more = f"\n... and {len(bad) - 5} more" if len(bad) > 5 else ""
        ui.info(f"{len(bad)} of the {checked} files of this install are missing or changed:\n" + "\n".join(bad[:5]) +
                more + "\n\nRun the setup again (or unpack the zip again) over this folder; your saves stay.")
        return 1
    if action in ("first-build", "missing-inputs"):
        q = f"{reason}.\n\n{QUESTION[action]}"
    else:
        q = ("Check your game files again and rebuild what changed? Steps whose inputs did not change are kept, "
             "so this takes from a minute to a full build; a console window shows the progress.")
    if not ui.ask(q):
        return 0
    flags = getattr(subprocess, "CREATE_NEW_CONSOLE", 0)
    rc = run(firstrun_cmd(root, "rebuild" if action not in ("first-build", "missing-inputs") else action, paths,
                          ini["portable"], console_python(), environ=environ), creationflags=flags)
    after, _ = decide(root, ini["portable"], environ)
    if rc != 0 or after != "run":
        ui.info(f"{did_not_finish(rc, 'The check or the build did not finish')}. {log_note(root, ini['portable'], environ)}")
        return rc or 1
    ui.info(f"Verified: {checked} install files intact, your game files pass the checks and the port is up to date.")
    return 0


def check_due(ini, today):
    return ini["check_updates"] and ini["last_check"] != today.isoformat()


def newer_from_result(path, dismissed):
    """(latest, url) when the last background check found a newer release not dismissed yet, else None."""
    try:
        with open(path, encoding="utf-8") as f:
            line = f.readline().strip()
    except OSError:
        return None
    kv = dict(p.split("=", 1) for p in line.split()[1:] if "=" in p)
    if line.startswith("VERSION ") and kv.get("status") == "newer" and kv.get("latest") not in (None, "-", dismissed):
        return kv["latest"], kv.get("url", "-")
    return None


# ------------------------------------------------------------------------------------------------------- the UI
class UI:
    """Message boxes on Windows (pythonw has no console), the terminal elsewhere (developer runs)."""

    def ask(self, text):
        if os.name == "nt":
            import ctypes
            return ctypes.windll.user32.MessageBoxW(None, text, TITLE, 0x4 | 0x20) == 6   # YESNO|QUESTION -> IDYES
        return input(f"{text} [y/N] ").strip().lower().startswith("y")

    def info(self, text):
        if os.name == "nt":
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, text, TITLE, 0x40)
        else:
            print(text)

    def open_folder(self, path):
        os.makedirs(path, exist_ok=True)
        if os.name == "nt":
            os.startfile(path)
        else:
            print(path)

    def open_url(self, url):
        import webbrowser
        webbrowser.open(url)


def console_python():
    """python.exe beside pythonw.exe (the build needs a console window), else this interpreter."""
    exe = sys.executable
    if os.path.basename(exe).lower() == "pythonw.exe":
        alt = os.path.join(os.path.dirname(exe), "python.exe")
        if os.path.isfile(alt):
            return alt
    return exe


def run_wait(argv, **kw):
    return subprocess.call(argv, **kw)


CONSOLE_CLOSED = (0xC000013A, 0x40010004, 3221225786 - 2**32, 0xC000013A - 2**32)   # STATUS_CONTROL_C_EXIT, DBG_TERMINATE_PROCESS (as signed too)


def did_not_finish(rc, what):
    """The dialog line for a first-run/rebuild child that ended with rc != 0 (release pass 51: X on the console window)."""
    if rc in CONSOLE_CLOSED:
        what += " (its window was closed before it finished; finished steps are kept, open the program again to continue)"
    if rc not in CONSOLE_CLOSED:
        dll = fr.child_dll_problem("The build program (Python)", rc)   # the console's own program; its loader failure is named
        if dll:
            return f"{what} (code {rc}). {dll}"
    return f"{what} (code {rc})" if rc not in CONSOLE_CLOSED else what


def log_note(root, portable=None, environ=None):
    """The dialog's log sentence: the first-run log's path and how to report it, or, when the window was closed before
    the first check wrote it (VM test 2026-10-27), that no log exists yet."""
    log = os.path.join(state_root(root, portable, environ), "logs", FIRSTRUN_LOG) if linux_layout(environ) else os.path.join(root, FIRSTRUN_LOG)
    if os.path.isfile(log):
        return f"The log is {log}.{REPORT}"
    return "No log was written yet: it starts with the first check."


def spawn(argv, **kw):
    return subprocess.Popen(argv, **kw)


QUESTION = {
    "first-build": "Build it now? The first build lifts and compiles the port from your own game files and takes "
                   "5 to 30 minutes; a console window shows the progress.",
    "missing-inputs": "Pick the folders again and build? (your saves stay where they are)",
    "resume": "Continue the build now? Finished steps are skipped.",
    "rebuild": "Build again now?",
}


def support_package(root, ini, environ, out, ui, today):
    """--support-package: see support.py. Returns the exit code."""
    import support
    import support_text as st
    if not out:
        home = environ.get("USERPROFILE") or os.path.expanduser("~")
        desk = os.path.join(home, "Desktop")
        out = desk if os.path.isdir(desk) else state_root(root, ini["portable"], environ)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    try:
        locations = {"state": state_root(root, ini["portable"], environ),
                     "config": config_dir(root, ini["portable"], environ)} if linux_layout(environ) else {}
        dest, skipped = support.build(root, data_dir(root, ini["portable"], environ), out, fr.redactor(root), stamp, **locations)
    except OSError as e:
        ui.info(st.FAILED.format(why=e.strerror or "the folder cannot be written"))
        return 1
    note(root, "support package: " + (os.path.basename(dest) if dest else "nothing to collect")
         + (f" ({'; '.join(skipped)})" if skipped else ""), ini["portable"], environ)
    if not dest:
        ui.info(st.NOTHING)
        return 1
    ui.info(st.DONE.format(path=dest, issues=ISSUES_URL))
    ui.open_folder(os.path.dirname(dest))
    return 0


DISCORD_KEY = "discord_presence"


def discord_toggle(root, ui, portable=None, environ=None):
    """--discord-status: say whether the Discord status is on and offer to switch (writes discord_presence = 1|0 into
    kz3.ini, every other key stays)."""
    p = game_ini_path(root, portable=portable, environ=environ)
    on = read_game_ini(p).get(DISCORD_KEY, "0").strip().lower() in ("1", "true", "yes", "on")
    what = ("the port tells the Discord app on this PC what to show on your profile (\"Playing Project Helghast\" with the "
            "current chapter). Nothing is sent when it is off. The Discord app must be running.")
    if ui.ask(f"Discord status is on: {what}\n\nTurn the Discord status off?" if on else
              f"Discord status is off.\n\nTurn it on? If you do, {what}"):
        set_game_ini_key(root, DISCORD_KEY, "0" if on else "1", portable=portable, environ=environ)
        note(root, f"discord status: {'off' if on else 'on'}", portable, environ)
        ui.info(f"Discord status is {'off' if on else 'on'}. It applies the next time the game starts.")
    return 0


def main(argv=None, ui=None, run=run_wait, start=spawn, today=None, environ=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(HERE)))
    ap.add_argument("--print", action="store_true")
    ap.add_argument("--prepare-shaders", action="store_true",
                    help='"Prepare shaders again": the warm-up session (shaders.py --force) in a console window')
    ap.add_argument("--repair", action="store_true",
                    help='"Verify and rebuild": check the install and the game files again, rebuild what changed')
    ap.add_argument("--open-data", action="store_true",
                    help='"Open saves folder": the folder with saves and settings in Explorer')
    ap.add_argument("--switch-data", action="store_true",
                    help='"Move saves and settings": between the install folder (portable) and %%APPDATA%%')
    ap.add_argument("--portable", action="store_true", help="this run only: data in the install folder (changes no file)")
    ap.add_argument("--appdata", action="store_true", help="this run only: data in %%APPDATA%% (changes no file)")
    ap.add_argument("--support-package", action="store_true",
                    help='"Make a support package": one zip of logs and settings (user names removed) for a bug report')
    ap.add_argument("--crash-reports", action="store_true", help=argparse.SUPPRESS)  # removed; old shortcuts still start
    ap.add_argument("--discord-status", action="store_true",
                    help='"Discord status on or off": show whether the Discord status is on and switch it')
    ap.add_argument("--out", default="", help="with --support-package: the folder for the zip (default: the Desktop)")
    ap.add_argument("--export-template", action="store_true",
                    help='"Export pipeline template": run the game with LD_PSO_TEMPLATE_OUT in the data folder, then '
                         'show where the file went')
    ap.add_argument("--game", default="", metavar="PATH",
                    help="the disc dump to use: its folder (the one with PS3_GAME) or a decrypted .iso. For a first build "
                         "or when the recorded one is gone it is offered as the answer; otherwise ignored (RecompLauncher "
                         "passes it at every start)")
    ap.add_argument("--update", default="", metavar="DIR",
                    help="the 1.14 update folder (the one with PARAM.SFO and USRDIR); used like --game")
    ap.add_argument("--print-file", default="", metavar="FILE",
                    help="with --print: also write the report to FILE (a GUI start has no console; Wine tests read it)")
    a, extra = ap.parse_known_args(argv)
    root = os.path.abspath(a.root)
    ui = ui or UI()
    environ = dict(os.environ if environ is None else environ)
    today = today or datetime.date.today()
    under = under_launcher(environ)       # RecompLauncher started us: it updates the game, owns {data}
    rl_data = launcher_data(environ)

    def read_settings(flag=None):
        ini = read_ini(root, None if rl_data else flag, environ)   # one-run data flags have no meaning when the launcher gives {data}
        if rl_data:
            ini["rule"] = RL_RULE
        if under:
            ini["check_updates"] = False    # RecompLauncher brings every release by itself: no check, no notice
        return ini

    flag = "portable" if a.portable else "appdata" if a.appdata else None
    ini = read_settings(flag)

    def log(text):
        note(root, text, ini["portable"], environ)

    action, reason = decide(root, ini["portable"], environ)
    paths = load_paths(root, portable=ini["portable"], environ=environ) or {}

    if a.open_data:
        folder = data_dir(root, ini["portable"], environ)
        log(data_line(ini["portable"], ini["rule"]))
        ui.info(f"{data_line(ini['portable'], ini['rule'])}\n{folder}")
        ui.open_folder(folder)
        return 0

    if a.crash_reports:
        return 0   # the option is gone; an old Start-menu entry just does nothing
    if a.discord_status:
        return discord_toggle(root, ui, ini["portable"], environ)
    if a.support_package:
        return support_package(root, ini, environ, a.out, ui, today)

    if a.switch_data and rl_data:
        ui.info(f"RecompLauncher keeps the saves and settings in its game folder ({rl_data}). Move the game there, "
                "not the data.")
        return 0
    if a.switch_data:
        ini = read_ini(root, environ=environ)   # a one-run flag does not decide what is switched
        to = not ini["portable"]
        src, dst = data_dir(root, ini["portable"], environ), data_dir(root, to, environ)
        if not ui.ask(f"Move your saves and settings to {dst}?\n\nThey are copied, checked, and only then removed from "
                      f"{src}. Close the game first. Caches (shaders) move too, to "
                      f"{cache_dir(root, to, environ)}."):
            return 0
        ok, msg = switch_data(root, to, environ)
        log(f"switch-data to {'portable' if to else '%APPDATA%'}: {msg}")
        ui.info(("Done. " if ok else "Not changed. ") + msg + ("" if ok else REPORT))
        return 0 if ok else 1

    if a.print:
        rep = {"action": action, "reason": reason, "portable": ini["portable"], "data_rule": ini["rule"],
               "version_check_due": check_due(ini, today)}
        if action == "run":
            _, cwd, _, added = game_env(root, paths, ini["portable"], environ)
            rep["template_env"] = template_env(root, cwd, environ, a.export_template)
            rep.update(argv=game_argv(root, paths, extra, ini["portable"], environ), cwd=cwd, env=added,
                       ini=game_ini(root, paths, ini["portable"], environ))
        else:
            rep["build"] = firstrun_cmd(root, action, paths, ini["portable"], console_python(), a.game, a.update, environ)
        if a.repair:
            checked, bad = verify_install(root)
            rep["repair"] = {"checked": checked, "problems": bad,
                             "build": firstrun_cmd(root, action if action in ("first-build", "missing-inputs")
                                                   else "rebuild", paths, ini["portable"], console_python(), environ=environ)}
        text = json.dumps(rep, indent=1)
        print(text)
        if a.print_file:
            with open(a.print_file, "w", encoding="utf-8", newline="\n") as f:
                f.write(text + "\n")
        return 0

    logs = os.path.join(state_root(root, ini["portable"], environ), "logs")
    log(f"start: {action}" + (f" ({reason})" if reason else ""))
    log(version_line(root, ini["portable"], environ))
    log(data_line(ini["portable"], ini["rule"]))
    if under:
        log("started by RecompLauncher: no version check, nothing written outside the install folder and its data folder")
    if a.game or a.update:
        log("game/update from the command line: " + ("used" if action in ("first-build", "missing-inputs")
                                                              else "ignored (the recorded folders stand)"))
    if not ini["portable"] and not rl_data:
        for old in names.OLD_DATA_FOLDERS:
            moved = migrate_data(environ, old)
            if moved:
                log(moved)
        moved = migrate_caches(environ)
        if moved:
            log(moved)
    nv = None if under else newer_from_result(os.path.join(logs, "version-check.txt"), ini["dismissed"])
    declined = False
    if nv:
        if ui.ask(f"{TITLE} {nv[0]} is out. Open its release page?"):
            if nv[1].startswith("https://"):
                ui.open_url(nv[1])
        else:
            write_ini(root, "online", "dismissed", nv[0], environ, ini["portable"])
            declined = True
    newer = newer_version_for(ini["check_updates"], nv, declined)
    if check_due(ini, today):
        os.makedirs(logs, exist_ok=True)
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        start([sys.executable, os.path.join(HERE, "version_check.py"), "--current", fr.port_version(root),
               "--timeout", "8", "--result-file", os.path.join(logs, "version-check.txt"),
               "--log", os.path.join(logs, "version-check.log")], creationflags=flags)
        write_ini(root, "online", "last_check", today.isoformat(), environ, ini["portable"])

    if a.repair:
        return repair(root, action, reason, paths, ini, ui, run, environ)

    if a.prepare_shaders:
        if action != "run":
            ui.info(f"{reason}. Start {TITLE} once to build it, then prepare the shaders.")
            return 1
        if not ui.ask("Prepare shaders again? The game runs minimised and plays the start of the first level by "
                      "itself for about 7 minutes (17 the first time), so shaders compile now instead of while you play."):
            return 0
        flags = getattr(subprocess, "CREATE_NEW_CONSOLE", 0)
        rc = run(shaders_cmd(root, console_python(), ini["portable"], environ), creationflags=flags)
        if rc != 0:
            ui.info(f"Preparing shaders did not finish (code {rc}). The game's output is in "
                    f"{os.path.join(cache_dir(root, ini['portable'], environ), 'cache', 'shader-warmup')}.{REPORT}")
        return rc

    if action != "run":
        if not ui.ask(f"{reason}.\n\n{QUESTION[action]}"):
            return 0
        flags = getattr(subprocess, "CREATE_NEW_CONSOLE", 0)
        t_run = time.monotonic()
        try:
            size_before = os.path.getsize(_launcher_log(root, ini["portable"], environ))
        except OSError:
            size_before = 0
        rc = run(firstrun_cmd(root, action, paths, ini["portable"], console_python(), a.game, a.update, environ), creationflags=flags)
        if rc != 0:
            note_missing_result(root, size_before, rc, time.monotonic() - t_run, ini["portable"], environ)
            ui.info(f"{did_not_finish(rc, 'The build did not finish')}. {log_note(root, ini['portable'], environ)}")
            return rc
        ini = read_settings(flag)   # --interactive may have written portable/check_updates
        log(data_line(ini["portable"], ini["rule"]))   # the mode the game will use, after the first run decided
        action, reason = decide(root, ini["portable"], environ)
        paths = load_paths(root, portable=ini["portable"], environ=environ) or {}
        if action != "run":
            ui.info(f"{reason}. {log_note(root, ini['portable'], environ)}")
            return 1

    _, cwd, _, added = game_env(root, paths, ini["portable"], environ)
    _, err = ensure_vfs(root, paths["dump"], link_free(root, portable=ini["portable"], environ=environ), ini["portable"], environ)
    log(f"vfs: {err or 'ok'}")
    if err:
        ui.info(f"{err}.{REPORT}")
        return 1
    gargv = game_argv(root, paths, extra, ini["portable"], environ)
    log(f"kz3.ini: {write_game_ini(root, game_ini(root, paths, ini['portable'], environ, newer=newer), portable=ini['portable'], environ=environ)}")
    log("default settings files: " + ("; ".join(ensure_default_inis(config_dir(root, ini["portable"], environ) if linux_layout(environ) else cwd)) or "ok"))
    log("game: " + " ".join(gargv) + f" (cwd {cwd}; the game's log is in build\\logs)")
    fr.place_lang(root, os.path.dirname(gargv[0]))
    fr.place_fonts(root, os.path.dirname(gargv[0]))     # the notice fonts next to kz3.exe (RSX pass 38)
    fr.place_sdl3(root, os.path.dirname(gargv[0]))      # SDL3.dll next to kz3.exe: native pads (patch 4010)
    os.makedirs(cwd, exist_ok=True)
    os.makedirs(added["PS3_EDAT_CACHE"], exist_ok=True)
    os.makedirs(added["RSX_SHADER_CACHE_DIR"], exist_ok=True)
    tenv = template_env(root, cwd, environ, a.export_template)
    if tenv:
        log("pipeline template: " + " ".join(f"{k}={v}" for k, v in tenv.items()))
    # Paths supported by kz3.ini stay there, so the player's environment wins.
    # Bindings/display have no INI mapping: forward just this computed override.
    child_env = {**environ, **tenv}
    if "KZ3_KEYBINDS" in added:
        child_env["KZ3_KEYBINDS"] = added["KZ3_KEYBINDS"]
    for k in ("KZ3_NET_CONFIG", "KZ3_SHARED_DIR", "KZ3_CONFIG_DIR"):   # RecompLauncher's {data}: the runtime's other homes (game_env)
        if k in added:
            child_env[k] = added[k]
    out = tenv.get("LD_PSO_TEMPLATE_OUT") or environ.get("LD_PSO_TEMPLATE_OUT", "")
    if a.export_template and out and os.path.isfile(out):
        os.remove(out)   # an export left by an earlier run must not pass as this run's result
    started = time.time()
    rc = run(gargv, cwd=cwd, env=child_env)
    log_path = newest_game_log(os.path.dirname(gargv[0]), started)
    msg = game_exit_message(rc, log_path, log_causes(read_log(log_path)) if log_path else [])
    log(f"game ended with code {rc}; log {log_path or 'none'}; " + (msg.split("\n")[0] if msg else "no message"))
    if msg and not a.export_template:
        ui.info(msg)
    if a.export_template:
        tool = os.path.join(root, TEMPLATE_TOOL)
        if rc == 0 and out and os.path.isfile(out) and run([console_python(), tool, "check", out]) == 0:
            log(f"template exported: {out}")
            ui.info(f"Your pipeline template is saved as\n{out}\n\nIt holds only hashes and render-state numbers, no game "
                    f"data. To share it, attach it to an issue: {ISSUES_URL}")
            ui.open_folder(os.path.dirname(out))
        else:
            ui.info(f"No pipeline template was written (the game ended with code {rc}). Play for a few minutes, "
                    f"then quit from the menu so the file is saved.{REPORT}")
            return rc or 1
    return rc


if __name__ == "__main__":
    sys.exit(main())
