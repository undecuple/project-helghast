#!/usr/bin/env python3
"""Where the first run looks for the player's own game files, besides RPCS3's config (rpcs3_locate.py does that).

Known places only, never a recursive scan of a drive or the home folder: every place below is listed, opened one level
deep and capped (MAX_LOOK entries):
  - the folders beside the update the player gave or RPCS3 listed (its parent folders, one level): a disc folder (holds
    PS3_GAME/PARAM.SFO), a .iso with the game's name, an EBOOT.elf;
  - Downloads (the registry's folder where Windows has it, else ~/Downloads): .iso files and disc folders by name, one level;
  - Proton / Steam prefixes (compatdata/<n>/pfx/drive_c/...): a fixed list of RPCS3 places inside each prefix, kept only
    when a game-ID folder (dev_hdd0/game/<ID>) exists there.
Nothing found here is used without the player: each path becomes the default answer of its question (Enter = yes), with
the place it came from shown beside it. A path found by name search (Downloads) is marked "found by search".
Never opened: .rap, act.dat, exdata, caches (names are skipped here; rpcs3_locate refuses them as well).
Found and confirmed paths are remembered in the install ini [paths] (remember).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

TITLE_IDS = ("BCUS98234", "BCES01007", "BCAS25008", "BCJS30066")
MAX_LOOK = 40       # entries examined per place
NAME_HINTS = ("killzone", "kz3", "bcus98234", "bces01007", "bcas25008", "bcjs30066")
SKIP_NAMES = {"exdata", "act.dat", "cache", "caches", "shadercache"}
# the RPCS3 places inside a Proton/Wine prefix (relative to its pfx/drive_c); fixed, no walking
PREFIX_PARENTS = (("users", "steamuser", "Downloads"), ("users", "steamuser", "Desktop"))   # one level: children named *rpcs3*
PREFIX_PLACES = (("users", "steamuser", "AppData", "Local", "Programs", "rpcs3"),
                 ("users", "steamuser", "AppData", "Roaming", "rpcs3"),
                 ("Program Files", "RPCS3"),
                 ("Games", "RPCS3"),
                 ("RPCS3",))


def _skip(name):
    n = name.lower()
    return n in SKIP_NAMES or n.endswith(".rap")


def _children(folder, cap=MAX_LOOK):
    """Direct children (name, full path) of a folder, sorted, capped; [] when unreadable. Licence and cache names are left out."""
    try:
        names = sorted(os.listdir(folder))
    except OSError:
        return []
    return [(n, os.path.join(folder, n)) for n in names if not _skip(n)][:cap]


def _named(name):
    n = name.lower()
    return any(h in n for h in NAME_HINTS)


def _is_disc_dir(path):
    return os.path.isfile(os.path.join(path, "PS3_GAME", "PARAM.SFO"))


def _look(folder, how, searched=False):
    """The disc folder / ISO / EBOOT.elf one level inside `folder` -> {"dump": (path, how, searched), "eboot": ...}."""
    out = {}
    for name, p in _children(folder):
        try:
            if os.path.isfile(p) and name.lower().endswith(".iso") and _named(name) and "dump" not in out:
                out["dump"] = (p, how, searched)
            elif os.path.isdir(p) and (_named(name) or not searched) and _is_disc_dir(p) and "dump" not in out:
                out["dump"] = (p, how, searched)
            elif os.path.isfile(p) and name == "EBOOT.elf" and "eboot" not in out:
                out["eboot"] = (p, how, searched)
        except OSError:
            continue
    return out


def beside_update(update_dir):
    """The disc, ISO and EBOOT.elf beside the update: its own USRDIR/EBOOT.elf, and one level in the update's parent
    folders (two levels up at most). -> {"dump"/"eboot": (path, how, searched)}."""
    out = {}
    if not update_dir:
        return out
    upd = os.path.abspath(update_dir)
    for e in (os.path.join(upd, "USRDIR", "EBOOT.elf"), os.path.join(upd, "EBOOT.elf")):
        if os.path.isfile(e):
            out["eboot"] = (e, "beside the update", False)
            break
    base = upd
    for _ in range(2):
        parent = os.path.dirname(base)
        if parent == base:
            break
        for k, v in _look(parent, "beside the update").items():
            if k == "dump" and os.path.abspath(v[0]) == upd:
                continue
            out.setdefault(k, v)
        base = parent
    return out


def downloads_folders(environ=None, home=None, winreg=None):
    """The Downloads folder(s): the registry's (moved or OneDrive-redirected) on Windows, and ~/Downloads."""
    home = home or os.path.expanduser("~")
    out = []
    try:
        import rpcs3_locate
        for p, src in ([(f, "") for f in rpcs3_locate._shell_folders(winreg)] if winreg or os.name == "nt" else []):
            if os.path.basename(str(p)).lower() == "downloads":
                out.append(str(p))
    except Exception:
        pass
    out.append(os.path.join(home, "Downloads"))
    seen, res = set(), []
    for d in out:
        k = os.path.normcase(os.path.normpath(d))
        if k not in seen and os.path.isdir(d):
            seen.add(k)
            res.append(d)
    return res


def steam_roots(home=None, environ=None):
    environ = os.environ if environ is None else environ
    home = home or os.path.expanduser("~")
    c = [os.path.join(home, ".steam", "steam"), os.path.join(home, ".local", "share", "Steam"),
         os.path.join(home, ".var", "app", "com.valvesoftware.Steam", ".local", "share", "Steam")]
    if environ.get("STEAM_COMPAT_CLIENT_INSTALL_PATH"):
        c.append(environ["STEAM_COMPAT_CLIENT_INSTALL_PATH"])
    seen, out = set(), []
    for p in c:
        k = os.path.normcase(os.path.realpath(p))
        if k not in seen and os.path.isdir(p):
            seen.add(k)
            out.append(p)
    return out


def has_game_id(rpcs3_root):
    """A game-ID folder under RPCS3's dev_hdd0/game: the only reason a Proton prefix place counts."""
    g = os.path.join(rpcs3_root, "dev_hdd0", "game")
    return any(os.path.isdir(os.path.join(g, t)) for t in TITLE_IDS)


def proton_rpcs3_roots(home=None, environ=None):
    """RPCS3 folders inside Steam/Proton prefixes (compatdata/<n>/pfx/drive_c/<fixed places>) that hold a game-ID folder."""
    out = []
    for steam in steam_roots(home, environ):
        compat = os.path.join(steam, "steamapps", "compatdata")
        for name, p in _children(compat):
            drive = os.path.join(p, "pfx", "drive_c")
            cands = [os.path.join(drive, *rel) for rel in PREFIX_PLACES]
            for rel in PREFIX_PARENTS:
                cands += [c for n, c in _children(os.path.join(drive, *rel)) if "rpcs3" in n.lower()]
            out += [c for c in cands if os.path.isdir(c) and has_game_id(c)]
    return out


def find_defaults(rp=None, update="", discover=None, home=None, environ=None, winreg=None):
    """The default answers the first run can offer beyond RPCS3's own listing.
    rp = discover()'s result (may be {}); discover = rpcs3_import.discover, used on a Proton prefix's RPCS3 folder.
    -> {"dump", "update", "eboot": (path, how, searched), "rp": the discover result used}. Nothing is executed or opened
    beyond names, PARAM.SFO existence and (through discover) rpcs3_locate's own reads."""
    rp = rp or {}
    out = {}
    if not rp.get("ok") and discover is not None:
        for root in proton_rpcs3_roots(home, environ):
            try:
                found = discover(root)
            except Exception:
                continue
            if found.get("ok") and (found.get("disc") or found.get("update")):
                rp = found
                out["rp"] = found
                break
    for k in ("disc", "update"):
        if rp.get(k):
            out["dump" if k == "disc" else "update"] = (rp[k], "RPCS3 " + ("(in a Proton/Steam prefix)" if "rp" in out else "listing"), False)
    upd = update or rp.get("update", "")
    for k, v in beside_update(upd).items():
        out.setdefault(k, v)
    if "dump" not in out:
        for d in downloads_folders(environ, home, winreg):
            hit = _look(d, "Downloads", searched=True).get("dump")
            if hit:
                out["dump"] = hit
                break
    return out


def describe(found):
    """Plain lines for what find_defaults() offers (the place is shown beside each path)."""
    names = {"dump": "disc dump or .iso", "update": "1.14 update folder", "eboot": "decrypted EBOOT.elf"}
    ls = []
    for k in ("dump", "update", "eboot"):
        v = found.get(k)
        if v:
            ls.append(f"  {names[k]}: {v[0]} ({'found by search in ' if v[2] else 'from '}{v[1]})")
    return ls


def remember(root, dump, update, eboot, portable=None, write=None):
    """The confirmed answers into the install ini [paths] (dump, update, eboot): the next start checks them first.
    Never fails; -> True when written."""
    if not (dump and update):
        return False
    try:
        if write is None:
            import launch
            write = launch.write_install_settings
        items = [("paths", "dump", dump), ("paths", "update", update)] + ([("paths", "eboot", eboot)] if eboot else [])
        write(root, items, portable=portable)
        return True
    except Exception:
        return False
