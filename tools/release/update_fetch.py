#!/usr/bin/env python3
"""Opt-in update fetch for the shared KZ2+KZ3 installer: the setup wizard (kz3.iss) and the portable
first run (firstrun.py) offer it when the 1.14 update is missing. Shared code: a game's copy changes only the GAMES table.

What it does, in order, and only after the player's yes (every network call and every process start refuses without
consent=True; offer_text() is shown first and the default answer is no):
  1. take the serial of the player's OWN disc (disc_title_id(): the PS3_GAME/PARAM.SFO reader of firstrun_check.py, for a
     folder or, via iso9660.py, a decrypted ISO), never a fixed id; an id the game table does not accept, or no disc yet, makes
     no request at all; an accepted but untested region goes ahead with firstrun_check's WARN wording;
  2. read Sony's title patch list for that id (the XML the console itself reads), pick the package(s) the table names, in order;
  3. download into <work>/update-fetch/ (resumable, size cap, timeout, no redirects, TLS verification on and never disabled,
     package hosts must be Sony's own), check the listed size and SHA-1, the package's own SHA-1 trailer, and that the PKG
     header's content id names the disc's title id (a package for another region is refused);
  4. install() hands the packages, one run each and in order, to the player's RPCS3 (`rpcs3 --headless --installpkg PKG`),
     with the process rules of rpcs3_proc.py (stdin=/dev/null, no console, argv list, timeout, kill only our own tree),
     then verify_update() applies the game's own update check (KZ3: U4's patch_data_ps3_sp and _mp non-empty).

Facts and where they come from (work/ref/psdevwiki, [src:psdevwiki "Online Connections"] "Title Patch XML" and
[src:psdevwiki "PKG files"] "File Footer"):
  - list URL https://a0.ww.np.dl.playstation.net/tpl/np/<ID>/<ID>-ver.xml; package URLs on b0.ww.np.dl.playstation.net
    (/tppkg/np/...), base packages on zeus.dl.playstation.net. These are the only hosts accepted (SONY_HOSTS).
  - XML: <titlepatch titleid=..><tag name=..><package version="01.01" size=".." sha1sum=".." url=".." ps3_system_ver="..">
    An empty list means no update; an unknown id is "File not found" (HTTP 404).
  - sha1sum = SHA-1 of the package minus its last 0x20 bytes; the last 0x20 bytes hold that SHA-1 (0x14 raw bytes, then
    0x0C bytes of zeros). The header (offset 0x00 "\\x7fPKG", total_size u64 big endian at 0x18, content id 0x24 bytes at
    0x30, e.g. UP9000-BCUS98116_00-PATCH...) gives the file size and the title id (characters 7..16 of the content id).
  - RPCS3: `--installpkg path` takes ONE path (QCommandLineOption "path"), so one run per package; with `--headless` the
    install runs without a window and the process returns 0 afterwards (rpcs3/rpcs3.cpp, headless branch; read from
    GitHub raw, not copied). Without --headless a GUI window opens, asks the player to confirm and stays open. The exit
    code does not say whether it worked: verify_update() decides.

TLS: a0.ww.np.dl.playstation.net presents a 2-cert chain ending in Sony's self-signed "SCEI DNAS Root 05" (weak digest, non-critical
Basic Constraints), which no system store trusts. pinned_context() reads the chain once without trust, compares the last cert's
SHA-256 with ROOT_PIN, and only then builds a context that trusts that root alone (hostname and CERT_REQUIRED on). Needs Python
3.13+ (get_unverified_chain); older: plain error, no fallback. Only hosts under PIN_SUFFIXES take this path.
Real list (read 2026-12-09): BCUS98234 gives one package version "01.14", size 129533792, KZ3DISCPATVER188 (UP9000-...-A0114-V0100-PE.pkg,
tag BCUS98234_T47); BCES01007 the same shape (tag _T49, size 129533872). Package URLs are plain http on b0.ww.np.dl.playstation.net, so
their integrity rests on the size and SHA-1 of the https list plus the trailer. The list holds a <paramsfo> block (ignored).
ASSUMPTION: KZ2's versions "01.28"/"01.29". ASSUMPTION: the trailer's last 12 bytes are zeros (not checked).
UNTESTED: real Windows process creation, real RPCS3 and real Sony servers.
"""
import hashlib
import os
import re
import socket
import ssl
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import firstrun_check as FC  # noqa: E402  (the one PARAM.SFO reader; no second parser)
import rpcs3_proc as D  # noqa: E402  (process rules: popen_kwargs, kill_tree, redact)

WORK_SUB = "update-fetch"
LIST_URL = "https://a0.ww.np.dl.playstation.net/tpl/np/{tid}/{tid}-ver.xml"
SONY_HOSTS = ("a0.ww.np.dl.playstation.net", "b0.ww.np.dl.playstation.net", "zeus.dl.playstation.net")
# Sony's list host presents a chain that ends in Sony's own old self-signed root ("SCEI DNAS Root 05"). No system store trusts
# it, so the root is pinned by fingerprint (a project decision); no certificate file is shipped. Read 2026-12-09.
ROOT_PIN = "51d5a7833f67f1d1c6212f75997e4b83dada0f7910ba4b5a3fa4e9b7b9bc827c"
PIN_SUFFIXES = (".ww.np.dl.playstation.net",)     # the pinned path is for the list host only; every other https use is default
UA = "Mozilla/5.0"
LIST_DEADLINE = 60       # seconds in all for the list (a server that dribbles bytes never trips the per-read timeout)
PKG_MIN_RATE = 50_000    # bytes/s the package download must average: its deadline is size / rate + PKG_GRACE seconds
PKG_GRACE = 120
HOST_MAX = 80            # characters of a server name that may reach a message
TRAILER = 0x20
TIMEOUT = 30             # seconds per network read
INSTALL_TIMEOUT = 600    # seconds RPCS3 gets per package (a 130 MB package unpacks in well under a minute)
CHUNK = 1 << 16

GAMES = {
    "kz3": {
        "name": "Killzone 3",
        "ids": dict(FC.TITLE_IDS),                 # accepted serials -> region (firstrun_check.TITLE_IDS)
        "tested": FC.TITLE_ID,                     # the serial tested end to end; the others only warn
        "region_names": FC.REGION_NAMES, "region_notes": FC.REGION_NOTES,
        "versions": ["01.14"],                     # cumulative: one package (KZ3DISCPATVER188, 129.5 MB, kz3-1.14-changes.md)
        "approx_mb": 130, "max_bytes": 300 << 20,
        "update_ok": {"nonempty_dirs": ["USRDIR/patch_data_ps3_sp", "USRDIR/patch_data_ps3_mp"], "files": []},  # firstrun_check U4
    },
    "kz2": {
        "name": "Killzone 2",
        "ids": {"BCUS98116": "US", "BCES00081": "EU", "BCAS20066": "Asia", "BCJS30032": "JP"},
        "tested": "BCUS98116",                     # ASSUMPTION: which region KZ2 tested first; KZ2's copy sets it
        "region_names": {"EU": "EU disc", "Asia": "Asian disc", "JP": "Japanese disc"},
        "region_notes": {"EU": "not tested", "Asia": "not tested", "JP": "not tested"},
        "versions": ["01.28", "01.29"],            # 1.29 is not cumulative: both, in this order (APP_VER 01.29 at the end)
        "approx_mb": 0, "max_bytes": 1 << 30,      # ASSUMPTION: sizes unknown here; KZ2 fills approx_mb and the cap
        "update_ok": {"nonempty_dirs": ["USRDIR/patch_data_ps3"], "files": ["USRDIR/added_data_ps3.psarc"]},   # KZ2 U1-U3
    },
}

TEXT = {
    "no_consent": "Nothing was contacted: it needs your yes first.",
    "no_disc": "The disc comes first: choose your game disc, then the port can look for its update.",
    "unknown_title": "The disc's serial ({tid}) is not one of {game}'s known regions, so no update was looked for.",
    "bad_host": "The update list names a server that is not Sony's ({host}). Nothing was downloaded.",
    "bad_url": "The update list holds an address the port will not use. Nothing was downloaded.",
    "list_unreachable": "Sony's update list could not be reached ({why}). Check your internet connection and try again, or install the update by hand.",
    "pin_failed": "The connection to Sony's update server could not be checked on this computer. Nothing was downloaded. "
                  "Download the update with RPCS3 instead.",
    "pin_mismatch": "Sony's server presented a certificate this version of the port does not know, so nothing was downloaded. "
                    "Download the update with RPCS3 instead (or look for a newer version of the port).",
    "list_bad": "Sony's update list could not be read ({why}). Try again later, or install the update by hand.",
    "no_update": "Sony's list has no update for {tid}. Install the update by hand.",
    "missing_version": "Sony's list does not offer version {ver} for {tid}. Install the update by hand.",
    "too_big": "The update ({size} bytes) is bigger than the port allows ({cap} bytes). Nothing was downloaded.",
    "download_failed": "The download stopped ({why}). Try again: it continues where it stopped.",
    "wrong_size": "The downloaded file has {got} bytes, the list says {want}. It was removed. Try again.",
    "wrong_sha1": "The downloaded file does not match the checksum in Sony's list. It was removed. Try again.",
    "wrong_trailer": "The downloaded package is damaged (its own checksum does not match). It was removed. Try again.",
    "wrong_title": "The downloaded package is for {pkg}, not for your disc ({tid}). It was removed.",
    "work_failed": "The port's own download folder could not be used ({why}). Check free space and that the folder is writable.",
    "start_failed": "RPCS3 could not be started ({why}). Install the downloaded package(s) by hand in RPCS3 (File, Install Packages).",
    "timeout": "RPCS3 did not finish within {secs} seconds and was stopped. Close any RPCS3 window, then try again, or install "
               "the downloaded package(s) by hand in RPCS3 (File, Install Packages).",
    "rpcs3_no_runtime": D.NO_RUNTIME_TEXT,
    "not_installed": "RPCS3 ran but the update is not in place ({why}). Try again with RPCS3 closed, or install the downloaded "
                     "package(s) by hand in RPCS3 (File, Install Packages).",
}


def redact(s):
    return D.redact(s)


def _clean(text, n=HOST_MAX):
    """Printable ASCII only and at most n characters: a server's own words never reach a message unchecked."""
    return "".join(ch for ch in str(text) if " " <= ch <= "~")[:n]


def _clear_link(path):
    """If path is a symlink, remove the link itself (never write through it); the caller's own folder rules stay."""
    if os.path.islink(path):
        os.remove(path)


def _read_all(r, limit, deadline, chunk=CHUNK):
    """Read at most limit+1 bytes from response r in pieces; TimeoutError once time.monotonic() passes deadline."""
    out, n = [], 0
    read = getattr(r, "read1", None) or r.read
    while n <= limit:
        if time.monotonic() > deadline:
            raise TimeoutError("too slow")
        b = read(min(chunk, limit + 1 - n))
        if not b:
            break
        out.append(b)
        n += len(b)
    return b"".join(out)


def _err(code, **fmt):
    return {"ok": False, "code": code, "text": TEXT[code].format(**fmt), "pkgs": [], "log": []}


# ---------------------------------------------------------------- the disc's serial, the game table

def disc_title_id(path):
    """TITLE_ID of the player's disc: a folder with PS3_GAME/PARAM.SFO, or a decrypted ISO (iso9660.py); "" when unreadable."""
    try:
        if os.path.isdir(path):
            return FC.disc_title_id(path)
        import iso9660
        with iso9660.Iso(path) as im:
            se = im.lookup("PS3_GAME/PARAM.SFO")
            if se is None or se.is_dir or not im.in_image(se):
                return ""
            return FC.parse_sfo(im.read("PS3_GAME/PARAM.SFO")).get("TITLE_ID") or ""
    except Exception:       # any unreadable image is "no disc yet" here; firstrun_check reports the reason
        return ""


def plan(game, title_id, lists=LIST_URL):
    """No network. -> {"ok", "code", "text", "tid", "region", "warn", "list_url", "versions"}; an unknown or missing id fails
    here, so nothing is ever requested for it."""
    g = GAMES[game]
    if not title_id:
        return dict(_err("no_disc"), tid="")
    if title_id not in g["ids"]:
        return dict(_err("unknown_title", tid=title_id, game=g["name"]), tid=title_id)
    region = g["ids"][title_id]
    warn = ""
    if title_id != g["tested"]:          # the wording of firstrun_check.sfo_report
        warn = (f"update fetch: {g['region_names'].get(region, region)} ({title_id}): untested region; "
                f"{g['region_notes'].get(region, 'not tested')}")
    return {"ok": True, "code": "ok", "text": "", "tid": title_id, "region": region, "warn": warn,
            "list_url": lists.format(tid=title_id), "versions": list(g["versions"]), "game": game, "pkgs": [], "log": []}


def offer_text(pl, game):
    """The question shown before anything is contacted. Exact file names and sizes come with Sony's list, after the yes."""
    g = GAMES[game]
    host = urllib.parse.urlsplit(pl["list_url"]).hostname
    lines = [f"The update for {g['name']} ({pl['tid']}) can be downloaded from Sony's own update server.",
             f"  Server asked: {host} (the list: {pl['list_url'].rsplit('/', 1)[-1]}), then the package server it names (Sony's only)",
             "  Wanted: " + ", ".join(f"version {v}" for v in pl["versions"]) +
             (f", about {g['approx_mb']} MB in all" if g["approx_mb"] else "") + "; the exact file names and sizes follow with the list",
             "  Nothing of yours is sent except the game's serial inside the address. Nothing is contacted unless you say yes."]
    if pl["warn"]:
        lines.append("  " + pl["warn"])
    return lines


# ---------------------------------------------------------------- network

class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def _opener(ctx=None):
    # default TLS context unless a pinned one is passed: certificate and host name are always verified
    return urllib.request.build_opener(_NoRedirect, urllib.request.HTTPSHandler(context=ctx))


def _open(url, headers=None, timeout=TIMEOUT, ctx=None):
    req = urllib.request.Request(url, headers={"User-Agent": UA, **dict(headers or {})})
    return _opener(ctx).open(req, timeout=timeout)


def _chain_reader():
    """-> function(TLS socket) -> the chain the server presented (unverified), or None when this Python cannot read it: the
    public SSLSocket.get_unverified_chain is Python 3.13+ (the bundled Python is 3.13). A test hook may replace this."""
    if hasattr(ssl.SSLSocket, "get_unverified_chain"):
        return lambda t: t.get_unverified_chain()
    return None


def pinned_context(host, port=443, pin=ROOT_PIN, timeout=TIMEOUT):
    """-> (SSLContext, "") or (None, code). Step 1: a handshake that only reads the presented chain (no trust, NO HTTP request is
    sent on it, it is closed at once). The last certificate must have SHA-256 == pin, else stop (no fallback). Step 2: a
    context that trusts only that root, CERT_REQUIRED and check_hostname on. Only this context ever carries a request."""
    probe = ssl.create_default_context()
    probe.minimum_version = ssl.TLSVersion.TLSv1_2
    probe.check_hostname = False
    probe.verify_mode = ssl.CERT_NONE         # reads the chain only; never used for an HTTP request
    read_chain = _chain_reader()
    if read_chain is None:
        return None, "pin_failed"
    try:
        with socket.create_connection((host, port), timeout=timeout) as s, probe.wrap_socket(s, server_hostname=host) as t:
            chain = read_chain(t)
    except (OSError, ssl.SSLError):
        return None, "list_unreachable"
    if not chain:
        return None, "pin_failed"
    root = chain[-1]
    if not isinstance(root, bytes):
        root = root.public_bytes(ssl._ssl.ENCODING_DER)
    if hashlib.sha256(root).hexdigest() != pin:      # MUT:pin
        return None, "pin_mismatch"
    ctx = ssl.create_default_context(cadata=ssl.DER_cert_to_PEM_cert(root))
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    # Sony's old root: weak signature digest and a non-critical Basic Constraints. Relaxed on THIS context only, which trusts
    # nothing but the pinned root; hostname checking and CERT_REQUIRED stay on.
    try:
        ctx.set_ciphers("DEFAULT:@SECLEVEL=0")
    except ssl.SSLError:
        return None, "pin_failed"
    ctx.verify_flags &= ~ssl.VERIFY_X509_STRICT
    assert ctx.check_hostname and ctx.verify_mode == ssl.CERT_REQUIRED
    assert ctx.minimum_version >= ssl.TLSVersion.TLSv1_2
    return ctx, ""


def _why(e):
    if isinstance(e, TimeoutError) and str(e) == "too slow":
        return "too slow"
    if isinstance(e, urllib.error.HTTPError):
        return f"HTTP {e.code}"
    if isinstance(e, urllib.error.URLError):
        return type(e.reason).__name__ if not isinstance(e.reason, str) else e.reason
    return type(e).__name__


def read_list(url, timeout=TIMEOUT, allow_http=False, hosts=SONY_HOSTS, max_xml=1 << 20, pin=ROOT_PIN, pin_suffixes=PIN_SUFFIXES,
              deadline=LIST_DEADLINE):
    """Sony's patch list -> [ {version, size, sha1, url} ] in document order, or an error dict."""
    if not (url.startswith("https://") or (allow_http and url.startswith("http://"))):
        return _err("bad_url")
    ctx = None
    sp0 = urllib.parse.urlsplit(url)
    if sp0.scheme == "https" and (sp0.hostname or "").lower().endswith(tuple(pin_suffixes)):
        ctx, code = pinned_context(sp0.hostname, sp0.port or 443, pin, timeout)
        if ctx is None:
            return _err(code, why="connection") if code == "list_unreachable" else _err(code)
    try:
        t_end = time.monotonic() + deadline
        with _open(url, timeout=timeout, ctx=ctx) as r:
            data = _read_all(r, max_xml, t_end, 4096)
    except urllib.error.HTTPError as e:
        return _err("list_bad" if e.code == 404 else "list_unreachable", why=_why(e))
    except (OSError, ValueError) as e:      # URLError, timeouts, resets
        return _err("list_unreachable", why=_why(e))
    if len(data) > max_xml:
        return _err("list_bad", why="too large")
    # ASCII/UTF-8 only: after an optional UTF-8 BOM the text starts with "<", holds no NUL byte (UTF-16/32) and declares no
    # other encoding; only then is a byte test for a DTD reliable. The list has no DTD: entity tricks are refused outright.
    body = data[3:] if data.startswith(b"\xef\xbb\xbf") else data
    m = re.match(rb"<\?xml[^>]*?encoding\s*=\s*[\"']([^\"']+)", body)
    if not body.startswith(b"<") or b"\x00" in body or (m and m.group(1).lower() not in (b"utf-8", b"us-ascii", b"ascii")):
        return _err("list_bad", why="not a plain UTF-8 list")
    if b"<!DOCTYPE" in body.upper() or b"<!ENTITY" in body.upper():
        return _err("list_bad", why="not a plain list")
    try:
        root = ET.fromstring(data)
    except ET.ParseError:
        return _err("list_bad", why="not XML")
    out = []
    for p in root.iter("package"):
        try:
            item = {"version": p.get("version", ""), "size": int(p.get("size", "")), "sha1": p.get("sha1sum", "").lower(),
                    "url": (p.get("url") or "").strip()}
        except ValueError:
            return _err("list_bad", why="a size is not a number")
        if not re.fullmatch(r"[0-9a-f]{40}", item["sha1"]) or not item["url"]:
            return _err("list_bad", why="a package entry is incomplete")
        sp = urllib.parse.urlsplit(item["url"])
        if sp.scheme not in ("http", "https") or not sp.hostname:
            return _err("bad_url")
        if sp.hostname.lower() not in hosts:
            return _err("bad_host", host=_clean(sp.hostname))
        out.append(item)
    return {"ok": True, "pkgs": out, "log": []}


def _ver_key(v):
    try:
        return tuple(int(x) for x in v.strip().split("."))
    except ValueError:
        return None


def pick(listed, versions, tid):
    """The listed packages matching the wanted versions, in the table's order, or an error dict."""
    out = []
    for want in versions:
        hit = next((p for p in listed if _ver_key(p["version"]) is not None and _ver_key(p["version"]) == _ver_key(want)), None)
        if hit is None:
            return _err("no_update", tid=tid) if not listed else _err("missing_version", ver=want, tid=tid)
        out.append(hit)
    return {"ok": True, "pkgs": out}


def _safe_name(url, tid, version):
    """<tid>_<version>.pkg: two packages never share a file (the list's own file name is never used)."""
    return f"{tid}_{re.sub(r'[^0-9A-Za-z.]', '_', str(version))[:12]}.pkg"


def _download(item, dest, cap, timeout, allow_http_pkg, log, min_rate=PKG_MIN_RATE):
    """Download item to dest (+ '.part' while running; resumes a partial one). Error dict or None."""
    part = dest + ".part"
    for pth in (dest, part):
        _clear_link(pth)
    have = os.path.getsize(part) if os.path.isfile(part) else 0
    if have > item["size"]:
        os.remove(part)
        have = 0
    if have == item["size"]:          # complete already (a range request for it would get 416): straight to the checks
        os.replace(part, dest)
        return None
    hdr = {"Range": f"bytes={have}-"} if have else {}
    try:
        r = _open(item["url"], hdr, timeout)
    except (OSError, ValueError) as e:
        return _err("download_failed", why=_why(e))
    with r:
        if have and getattr(r, "status", 200) != 206:       # server ignored the range: start again
            have = 0
        mode = "ab" if have else "wb"
        log.append(f"update fetch: {'resuming at ' + str(have) if have else 'downloading'} {item['size']} bytes")
        try:
            with open(part, mode) as f:
                total = have
                t_end = time.monotonic() + (item["size"] - have) / max(min_rate, 1) + PKG_GRACE
                read = getattr(r, "read1", None) or r.read
                while True:
                    if time.monotonic() > t_end:
                        return _err("download_failed", why="too slow")
                    chunk = read(CHUNK)
                    if not chunk:
                        break
                    total += len(chunk)
                    if total > min(item["size"], cap):          # more than listed: stop, never fill the disk
                        f.close()
                        os.remove(part)
                        return _err("wrong_size", got=f">{item['size']}", want=item["size"])
                    f.write(chunk)
        except OSError as e:
            return _err("download_failed", why=_why(e))
    if os.path.getsize(part) != item["size"]:
        return _err("download_failed", why="connection closed early")
    os.replace(part, dest)
    return None


def pkg_title_id(path):
    """(title id, content id) from the PKG header, or ("", "") when it is not a PKG ([src:psdevwiki "PKG files"])."""
    with open(path, "rb") as f:
        h = f.read(0x54)
    if len(h) < 0x54 or h[:4] != b"\x7fPKG":
        return "", ""
    cid = h[0x30:0x54].split(b"\0")[0].decode("ascii", "replace")
    m = re.fullmatch(r"[A-Z]{2}\d{4}-([A-Z]{4}\d{5})_\d\d-.*", cid)
    return (m.group(1) if m else ""), cid


def verify_pkg(path, item, tid):
    """Size and SHA-1 of the list, the package's own trailer, the header's size and title id. Error dict or None."""
    size = os.path.getsize(path)
    if size != item["size"]:
        return _err("wrong_size", got=size, want=item["size"])
    if size <= TRAILER:
        return _err("wrong_trailer")
    h, last = hashlib.sha1(), b""
    with open(path, "rb") as f:
        left = size - TRAILER
        while left:
            b = f.read(min(CHUNK, left))
            if not b:
                break
            h.update(b)
            left -= len(b)
        last = f.read(TRAILER)
    if h.hexdigest() != item["sha1"]:
        return _err("wrong_sha1")
    if last[:20].hex() != item["sha1"]:     # MUT:trailer
        return _err("wrong_trailer")
    with open(path, "rb") as f:
        head = f.read(0x20)
    tot = int.from_bytes(head[0x18:0x20], "big") if len(head) == 0x20 else -1
    if tot != size:
        return _err("wrong_trailer")
    pid, cid = pkg_title_id(path)
    if pid != tid:                           # MUT:region
        return _err("wrong_title", pkg=pid or "an unknown title", tid=tid)
    return None


def fetch(game, title_id, work, consent=False, lists=LIST_URL, timeout=TIMEOUT, allow_http=False, hosts=SONY_HOSTS, pin=ROOT_PIN,
          pin_suffixes=PIN_SUFFIXES, list_deadline=LIST_DEADLINE, min_rate=PKG_MIN_RATE):
    """The download step. -> {"ok", "code", "text", "pkgs" [local paths in install order], "log", "warn"}. Without consent=True
    nothing is contacted. allow_http, hosts, lists are test hooks (real use leaves them)."""
    pl = plan(game, title_id, lists)
    if not pl["ok"]:
        return pl                             # no disc / unknown id: no request
    if consent is not True:
        return _err("no_consent")
    g = GAMES[game]
    res = {"ok": False, "code": "", "text": "", "pkgs": [], "log": [], "warn": pl["warn"]}
    log = res["log"]
    if pl["warn"]:
        log.append(pl["warn"])
    folder = os.path.join(os.path.abspath(work), WORK_SUB, title_id)
    try:
        os.makedirs(folder, exist_ok=True)
    except OSError as e:
        return dict(res, **_err("work_failed", why=type(e).__name__))
    log.append("update fetch: asking " + redact(pl["list_url"]))
    lst = read_list(pl["list_url"], timeout, allow_http, hosts, pin=pin, pin_suffixes=pin_suffixes, deadline=list_deadline)
    if not lst["ok"]:
        return dict(res, **{k: lst[k] for k in ("code", "text")})
    sel = pick(lst["pkgs"], pl["versions"], title_id)
    if not sel["ok"]:
        return dict(res, **{k: sel[k] for k in ("code", "text")})
    for item in sel["pkgs"]:
        if item["size"] > g["max_bytes"] or item["size"] <= TRAILER:
            return dict(res, **_err("too_big", size=item["size"], cap=g["max_bytes"]))
    paths = []
    for item in sel["pkgs"]:
        dest = os.path.join(folder, _safe_name(item["url"], title_id, item["version"]))
        log.append(f"update fetch: version {item['version']}, {item['size']} bytes, {os.path.basename(dest)}")
        if os.path.isfile(dest) and verify_pkg(dest, item, title_id) is None:
            log.append("update fetch: already downloaded and verified")
        else:
            if os.path.isfile(dest):
                os.remove(dest)
            e = _download(item, dest, g["max_bytes"], timeout, allow_http, log, min_rate)
            if e is None:
                e = verify_pkg(dest, item, title_id)
                if e is not None and os.path.isfile(dest):
                    os.remove(dest)
            if e is not None:
                log.append("update fetch: " + e["code"])
                return dict(res, **{k: e[k] for k in ("code", "text")})
        paths.append(dest)
    res.update(ok=True, code="ok", pkgs=paths)
    log.append(f"update fetch: {len(paths)} package(s) verified")
    return res


# ---------------------------------------------------------------- RPCS3 install and the game's own check

def verify_update(game, update_dir):
    """The game's own update check on the installed update folder. -> (ok, why). KZ3: firstrun_check U4's folders non-empty."""
    spec = GAMES[game]["update_ok"]
    bad = []
    for rel in spec["nonempty_dirs"]:
        p = os.path.join(update_dir, *rel.split("/"))
        try:
            n = len(os.listdir(p))
        except OSError:
            n = 0
        if not n:
            bad.append(f"{rel} is missing or empty")
    for rel in spec["files"]:
        if not os.path.isfile(os.path.join(update_dir, *rel.split("/"))):
            bad.append(f"{rel} is missing")
    return (not bad), "; ".join(bad)


def install_offer_text(exe, pkgs, chosen_by_player):
    return ["Your RPCS3 can install the downloaded update(s), using your own install.",
            f"  Program to start: {os.path.abspath(exe)}" + ("" if chosen_by_player else "   (found by search, not chosen by you)"),
            "  It is given, one after the other: " + ", ".join(os.path.basename(p) for p in pkgs),
            "  RPCS3 must be closed. If you are not sure the program is your RPCS3, answer no."]


def install(game, exe, pkgs, update_dir, consent=False, timeout=INSTALL_TIMEOUT, argv_prefix=(), os_name=None, rc_of=None):
    """Run `exe --headless --installpkg PKG` once per package, in order, then verify_update(). {"ok","code","text","log"}.
    argv_prefix is a test hook (a fake RPCS3 script). Exit codes are ignored (RPCS3 returns 0 on failure)."""
    import subprocess
    import time
    log = []
    res = {"ok": False, "code": "", "text": "", "log": log}

    def fail(code, **fmt):
        e = _err(code, **fmt)
        log.append("rpcs3 install: " + code)
        return dict(res, code=code, text=e["text"])

    if consent is not True:
        return fail("no_consent")
    env = dict(os.environ)
    if (os_name or os.name) == "nt":
        sysroot = env.get("SystemRoot", r"C:\Windows")
        env["PATH"] = os.pathsep.join([os.path.dirname(os.path.abspath(exe)), os.path.join(sysroot, "System32"), sysroot])
    out_dir = os.path.join(os.path.dirname(os.path.abspath(pkgs[0])), "rpcs3-output") if pkgs else ""
    for i, pkg in enumerate(pkgs):     # MUT:order
        argv = [*argv_prefix, os.path.abspath(exe), "--headless", "--installpkg", os.path.abspath(pkg)]
        log.append("rpcs3 install: start " + redact(" ".join(f'"{a}"' for a in argv)))
        t0 = time.monotonic()
        try:
            os.makedirs(out_dir, exist_ok=True)
            with open(os.path.join(out_dir, f"rpcs3-install-{i + 1}.txt"), "wb") as out:
                proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT, shell=False,
                                        cwd=os.path.dirname(os.path.abspath(exe)), env=env, **D.popen_kwargs(os_name))
                try:
                    proc.wait(timeout=timeout)
                except subprocess.TimeoutExpired:
                    D.kill_tree(proc, os_name)
                    log.append(f"rpcs3 install: stopped after {timeout} s")
                    return fail("timeout", secs=timeout)
                finally:
                    if proc.poll() is None:
                        D.kill_tree(proc, os_name)
        except OSError as e:
            return fail("start_failed", why=type(e).__name__)
        log.append(f"rpcs3 install: exited with {proc.returncode} after {time.monotonic() - t0:.1f} s (ignored)")
        rc = rc_of(proc) if rc_of else proc.returncode      # rc_of: test hook (a Linux exit code holds only 8 bits)
        if D.start_failed_rc(rc):     # MUT:rc  the one exit-code family that is trusted: Windows could not load RPCS3
            log.append(f"rpcs3 install: RPCS3 did not start (exit {rc & 0xFFFFFFFF:#x})")
            return fail("rpcs3_no_runtime")
    if callable(update_dir):
        update_dir = update_dir()
    ok, why = verify_update(game, update_dir)
    if not ok:
        return fail("not_installed", why=why)
    log.append("rpcs3 install: update folder passes the game's own check")
    return dict(res, ok=True, code="ok")


def run_offer(game, title_id, work, ask=input, say=print, **kw):
    """Offer, the answer (default no), then fetch. -> fetch()'s dict, or the plan's error, or {"code": "declined"}."""
    pl = plan(game, title_id, kw.get("lists", LIST_URL))
    if not pl["ok"]:
        return pl
    for line in offer_text(pl, game):
        say(line)
    try:
        r = ask("Download it now? [y/N] ").strip().lower()
    except EOFError:
        r = ""
    if not r.startswith("y"):
        return {"ok": False, "code": "declined", "text": "", "pkgs": [], "log": ["update fetch: declined"]}
    return fetch(game, title_id, work, consent=True, **kw)


def rpcs3_exe(root):
    """rpcs3.exe (or the Linux binary) inside an RPCS3 folder the player named or the finder found, else ""."""
    for n in ("rpcs3.exe", "rpcs3", "RPCS3.AppImage"):
        p = os.path.join(root or "", n)
        if root and os.path.isfile(p):
            return p
    return ""


def update_dir_of(root, tid):
    """The installed update folder inside an RPCS3 folder (rpcs3_locate.update_dir, which follows vfs.yml), or the default place."""
    try:
        import rpcs3_locate
        r = rpcs3_locate.update_dir(root, tid)
        if r.get("ok") or r.get("path"):
            return r["path"]
    except Exception:       # a lookup problem falls back to the default place; verify_update then says what is missing
        pass
    return os.path.join(root, "dev_hdd0", "game", tid)


NEED_RPCS3_NOTE = ("The package(s) are downloaded and checked. Install them in your RPCS3 (File, Install Packages, in the order "
                   "listed), then check again.")


def run_all(game, disc, work, rpcs3_root="", yes_fetch=False, yes_install=False, install_timeout=INSTALL_TIMEOUT, argv_prefix=(), **kw):
    """The whole chain for the wizard and the console: disc_title_id, plan, fetch, install, verify_update. Returns
    {"ok", "code", "reasons" [plain texts], "pkgs", "log"}. yes_fetch / yes_install are the player's answers (default no: nothing
    is contacted or started). With no RPCS3 folder the chain ends after the fetch with NEED_RPCS3_NOTE (ok False, code "manual")."""
    tid = disc_title_id(disc) if disc else ""
    f = fetch(game, tid, work, consent=yes_fetch is True, **kw)
    out = {"ok": False, "code": f["code"], "reasons": [f["text"]] if f.get("text") else [], "pkgs": f.get("pkgs", []),
           "log": f.get("log", [])}
    if not f["ok"]:
        return out
    exe = rpcs3_exe(rpcs3_root)
    if not exe:
        return dict(out, code="manual", reasons=[NEED_RPCS3_NOTE] + [os.path.basename(p) for p in f["pkgs"]])
    r = install(game, exe, f["pkgs"], lambda: update_dir_of(rpcs3_root, tid), consent=yes_install is True, timeout=install_timeout,
                argv_prefix=argv_prefix)
    return dict(out, ok=r["ok"], code=r["code"], reasons=[r["text"]] if r["text"] else [], log=out["log"] + r["log"])


def result_lines(r, step="update-fetch", t0=None):
    """The status protocol of the first run, made by the shared firstrun_result.Finisher (one format for every end):
    `REASON <text>` lines, then `RESULT ok=1|0 step=<step or -> elapsed=S`. The failure code (r["code"]) is a launcher.log id
    in the Finisher, not part of the RESULT line."""
    import firstrun_result
    lines = []
    firstrun_result.Finisher(emit=lambda ln, to_log=True: lines.append(ln), t0=t0).finish(
        bool(r["ok"]), "-" if r["ok"] else step, r["reasons"], [r["code"]] if not r["ok"] and r.get("code") else ())
    return lines


def _arg(argv, name):
    argv = sys.argv[1:] if argv is None else list(argv)
    return next((argv[i + 1] for i, x in enumerate(argv) if x == name and i + 1 < len(argv)), "")


def _write_out(path, lines):
    """The wizard's result file, replaced at once (a reader never sees half)."""
    with open(path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(path + ".tmp", path)


def main(argv=None):
    """_main, but whatever goes wrong (an exception, bad arguments) still ends with `RESULT ok=0 step=update-fetch` in --out and
    on stdout, one REASON before it: the wizard waits for that file. Also writes <out>.pid at the start (the wizard stops
    waiting once that process has exited)."""
    out = _arg(argv, "--out")
    if out:
        try:
            with open(out + ".pid", "w") as f:
                f.write(str(os.getpid()))
        except OSError:
            pass
    try:
        return _main(argv)
    except (Exception, SystemExit) as e:    # noqa: BLE001
        if isinstance(e, SystemExit) and e.code in (0, None):
            return 0
        reason = "The update download stopped on an unexpected error. Download the update with RPCS3 instead."
        lines = result_lines({"ok": False, "code": "internal", "reasons": [reason]})
        if out:
            try:
                _write_out(out, lines)
            except OSError:
                pass
        print("\n".join(lines))
        if not isinstance(e, SystemExit):
            import traceback
            traceback.print_exc()
        return 1


def _main(argv=None):
    """offer: print the offer text (no network). run: the chain, only with --yes (fetch) and --yes-install; prints REASON/RESULT."""
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cmd", choices=("offer", "run"))
    ap.add_argument("--game", choices=sorted(GAMES), default="kz3")
    ap.add_argument("--disc", default="", help="the player's disc dump (folder or decrypted ISO); its serial decides what is asked for")
    ap.add_argument("--work", default="")
    ap.add_argument("--rpcs3", default="", help="the player's RPCS3 folder (optional; without it the packages are only downloaded)")
    ap.add_argument("--yes", action="store_true", help="the player said yes to the download")
    ap.add_argument("--yes-install", action="store_true", help="the player said yes to starting RPCS3 for the install")
    ap.add_argument("--out", default="", help="also write the lines to this file")
    a = ap.parse_args(argv)
    import time
    t0 = time.monotonic()
    tid = disc_title_id(a.disc) if a.disc else ""
    pl = plan(a.game, tid)
    if a.cmd == "offer":
        lines = offer_text(pl, a.game) if pl["ok"] else [pl["text"]]
        rc = 0 if pl["ok"] else 1
    else:
        if not a.work:
            ap.error("run needs --work")
        r = run_all(a.game, a.disc, a.work, a.rpcs3, a.yes, a.yes_install)
        lines = [redact(x) for x in r["log"]] + result_lines(r, t0=t0)
        if r["ok"] and a.rpcs3:
            lines.append("UPDATE " + update_dir_of(a.rpcs3, tid))     # the folder the wizard's update page then checks
        rc = 0 if r["ok"] else 1
    if a.out:
        _write_out(a.out, lines)
    print("\n".join(lines))
    return rc


if __name__ == "__main__":
    sys.exit(main())
