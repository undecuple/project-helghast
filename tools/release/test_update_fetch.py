#!/usr/bin/env python3
"""Host test for update_fetch.py: a local fake HTTP server on 127.0.0.1 (synthetic list XML, synthetic small PKGs with good
and bad trailers) and a FAKE rpcs3 script. Never the real network, never the real RPCS3, no game data. Cases: no consent =
no request; no disc / unknown serial = no request; good single package (KZ3 shape); two packages in order (KZ2 shape);
EU disc asks for the EU id (and warns); a package of another region is refused; wrong list SHA-1; wrong trailer;
truncated download that resumes with a Range request; oversized file refused (cap and more-than-listed); server down;
timeout; 404; empty list; a package host that is not Sony's; fake rpcs3 (success, no output, non-zero exit with good
output, hang killed with its child), install order, no consent = no process; paths with spaces and non-ASCII; the disc
serial read from a folder through firstrun_check. Mutants of update_fetch.py (skipped trailer check, wrong install order,
skipped region check) must make the cases fail. UNTESTED: real Windows, real RPCS3, Sony's servers.

    python3 tools/release/test_update_fetch.py
"""
import hashlib
import http.server
import json
import os
import socket
import sys
import tempfile
import threading
import time
import importlib.util
import shutil
import ssl
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import update_fetch as U  # noqa: E402

FAILS = []


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("FAIL", what)


def make_pkg(tid, body_len=3000, seed=1, bad_trailer=False, cid_tid=None):
    """Synthetic PKG: header with magic, total_size and content id, body, 0x20 trailer = SHA-1 + 12 zero bytes."""
    cid = f"UP9000-{cid_tid or tid}_00-PATCH00000000001".encode()
    n = 0x80 + body_len + 0x20
    h = bytearray(0x80)
    h[:4] = b"\x7fPKG"
    h[0x18:0x20] = n.to_bytes(8, "big")
    h[0x30:0x30 + len(cid)] = cid
    body = bytes((i * seed) & 255 for i in range(body_len))
    data = bytes(h) + body
    d = hashlib.sha1(data).digest()
    tr = (hashlib.sha1(b"x").digest() if bad_trailer else d) + bytes(12)
    return data + tr, d.hex()


class Srv:
    def __init__(self, tls=None):
        self.files, self.xml, self.reqs, self.mode = {}, {}, [], {}
        me = self

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                me.reqs.append((self.path, self.headers.get("Range")))
                if self.path in me.xml:
                    b = me.xml[self.path] if isinstance(me.xml[self.path], bytes) else me.xml[self.path].encode()
                    if me.mode.get("dribble_xml"):       # one byte at a time: no single read ever times out
                        self.send_response(200)
                        self.send_header("Content-Length", str(len(b)))
                        self.end_headers()
                        for i in range(len(b)):
                            self.wfile.write(b[i:i + 1])
                            self.wfile.flush()
                            time.sleep(me.mode["dribble_xml"])
                        return
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(b)))
                    self.end_headers()
                    self.wfile.write(b)
                    return
                data = me.files.get(self.path)
                if data is None:
                    self.send_error(404)
                    return
                if me.mode.get("sleep"):
                    time.sleep(me.mode["sleep"])
                rng, start = self.headers.get("Range"), 0
                if rng and rng.startswith("bytes="):
                    start = int(rng[6:].split("-")[0])
                body = data[start:] + b"x" * me.mode.get("extra", 0)
                if me.mode.get("dribble_pkg"):
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    for i in range(len(body)):
                        self.wfile.write(body[i:i + 1])
                        self.wfile.flush()
                        time.sleep(me.mode["dribble_pkg"])
                    return
                self.send_response(206 if start else 200)
                self.send_header("Content-Length", str(len(body) if not me.mode.get("cut_once") or start else len(data) - start))
                self.end_headers()
                if me.mode.get("cut_once") and not start:
                    me.mode["cut_once"] = False
                    self.wfile.write(body[:len(body) // 2])
                    self.wfile.flush()
                    self.close_connection = True
                    return
                self.wfile.write(body)

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        if tls:
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.minimum_version = ssl.TLSVersion.TLSv1_2
            ctx.load_cert_chain(*tls)
            self.httpd.socket = ctx.wrap_socket(self.httpd.socket, server_side=True)
        self.httpd.handle_error = lambda *a: None     # a cut connection is the test, not noise
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()
        self.base = f"http{'s' if tls else ''}://127.0.0.1:{self.port}"
        self.lists = self.base + "/tpl/np/{tid}/{tid}-ver.xml"

    def add_list(self, tid, items, status="alive"):
        """items: [(version, name, data, sha1 (None = real), size (None = real))]"""
        pk = ""
        for ver, name, data, sha, size in items:
            self.files["/tppkg/" + name] = data
            s = sha or (data[:-0x20] and hashlib.sha1(data[:-0x20]).hexdigest())
            pk += (f'<tag name="{tid}_T47" popup="true" signoff="true"><package version="{ver}" size="{size if size is not None else len(data)}" '
                   f'sha1sum="{s}" url="{self.base.replace("https", "http")}/tppkg/{name}" ps3_system_ver="03.7200">'
                   f'<paramsfo><TITLE>Killzone 3</TITLE></paramsfo></package></tag>')
        self.xml[f"/tpl/np/{tid}/{tid}-ver.xml"] = f'<titlepatch status="{status}" titleid="{tid}">{pk}</titlepatch>'

    def stop(self):
        self.httpd.shutdown()


FAKE = r'''
import json, os, subprocess, sys, time
here = os.path.dirname(os.path.abspath(__file__))
mode = open(os.path.join(here, "mode.txt"), encoding="utf-8").read().strip()
pkg = sys.argv[-1]
with open(os.path.join(here, "calls.jsonl"), "a", encoding="utf-8") as f:
    f.write(json.dumps({"argv": sys.argv, "cwd": os.getcwd(), "pkg": os.path.basename(pkg)}) + "\n")
upd = open(os.path.join(here, "update_dir.txt"), encoding="utf-8").read()
if mode in ("good", "nonzero_good"):
    d = os.path.join(upd, "USRDIR", "patch_data_ps3_sp"); os.makedirs(d, exist_ok=True); open(os.path.join(d, "a.pspatch"), "w").write("x")
    d = os.path.join(upd, "USRDIR", "patch_data_ps3_mp"); os.makedirs(d, exist_ok=True); open(os.path.join(d, "b.pspatch"), "w").write("x")
    if mode == "nonzero_good":
        sys.exit(3)
elif mode == "dllfail":
    sys.exit(57)            # the test maps this to 0xC0000135 (rc_of): a Linux exit code holds 8 bits
elif mode == "hang":
    child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
    open(os.path.join(here, "child.pid"), "w").write(str(child.pid))
    while True:
        sys.stdin.readline(); time.sleep(0.05)
sys.exit(0)
'''


def alive(pid):
    """True while process pid runs. Windows has no /proc, and os.kill(pid, 0) there is CTRL_C_EVENT (GenerateConsoleCtrlEvent),
    a signal, not a probe: ask the process handle instead (WAIT_TIMEOUT = still running)."""
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.OpenProcess.restype = wintypes.HANDLE
        k32.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        k32.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
        k32.CloseHandle.argtypes = (wintypes.HANDLE,)
        h = k32.OpenProcess(0x00100000 | 0x1000, False, pid)      # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return False                                          # no such process (any more)
        try:
            return k32.WaitForSingleObject(h, 0) == 0x102          # WAIT_TIMEOUT: not signalled, still running
        finally:
            k32.CloseHandle(h)
    try:
        os.kill(pid, 0)
        with open(f"/proc/{pid}/stat") as f:
            return f.read().split()[2] != "Z"
    except (OSError, ProcessLookupError):
        return False


def sfo_bytes(tid):
    import struct
    keys = [("TITLE_ID", tid), ("CATEGORY", "DG")]
    kt = b"".join(k.encode() + b"\0" for k, _ in keys)
    vt = b"".join(v.encode() + b"\0" for _, v in keys)
    key_off = 0x14 + len(keys) * 16
    ent, koff, voff = b"", 0, 0
    for k, v in keys:
        ent += struct.pack("<HHIII", koff, 0x0204, len(v) + 1, len(v) + 1, voff)
        koff += len(k) + 1
        voff += len(v) + 1
    return b"\0PSF" + struct.pack("<IIII", 0x101, key_off, key_off + len(kt), len(keys)) + ent + kt + vt


def cases(U, quick=False):
    """All cases against module U (the real one, or a mutant). Failures go through check()."""
    with tempfile.TemporaryDirectory() as tmp:
        srv = Srv()
        open(os.path.join(tmp, "sfo.bin"), "wb").write(sfo_bytes("BCUS98234"))
        try:
            kw = dict(lists=srv.lists, allow_http=True, hosts=("127.0.0.1",), timeout=3)
            US, EU = "BCUS98234", "BCES01007"
            pkus, _ = make_pkg(US)
            pkeu, _ = make_pkg(EU, seed=3)
            work = os.path.join(tmp, "work dir ü")

            # 1. no consent / no disc / unknown id: no request
            srv.add_list(US, [("01.14", "KZ3DISCPATVER188.pkg", pkus, None, None)])
            r = U.fetch("kz3", US, work, consent=False, **kw)
            check(not r["ok"] and r["code"] == "no_consent" and not srv.reqs, "1a no consent, no request")
            r = U.fetch("kz3", US, work, consent="yes", **kw)
            check(not r["ok"] and not srv.reqs, "1b only True counts as consent")
            r = U.fetch("kz3", "", work, consent=True, **kw)
            check(r["code"] == "no_disc" and "disc comes first" in r["text"] and not srv.reqs, "1c no disc: no request")
            r = U.fetch("kz3", "BLUS30145", work, consent=True, **kw)
            check(r["code"] == "unknown_title" and not srv.reqs, "1d unknown id: no request")
            r = U.run_offer("kz3", US, work, ask=lambda q: "", say=lambda s: None, **kw)
            check(r["code"] == "declined" and not srv.reqs, "1e default answer is no, no request")
            lines = U.offer_text(U.plan("kz3", US, srv.lists), "kz3")
            check("127.0.0.1" in " ".join(lines) and "130 MB" in " ".join(lines) and "BCUS98234-ver.xml" in " ".join(lines), "1f offer shows host, size, file")

            # 2. good single package (KZ3 shape), spaces and non-ASCII in the work path
            r = U.fetch("kz3", US, work, consent=True, **kw)
            check(r["ok"] and len(r["pkgs"]) == 1 and open(r["pkgs"][0], "rb").read() == pkus, f"2a good single {r.get('text')}")
            check(r["ok"] and os.path.isabs(r["pkgs"][0]) and "ü" in r["pkgs"][0], "2b path with spaces and non-ASCII")
            n = len(srv.reqs)
            r = U.fetch("kz3", US, work, consent=True, **kw)
            check(r["ok"] and len(srv.reqs) == n + 1, "2d a verified file is not downloaded again (only the list is read)")
            if quick:
                return srv.reqs

            # 3. two packages in order (KZ2 shape, non-cumulative)
            k1, _ = make_pkg("BCUS98116", seed=5)
            k2, _ = make_pkg("BCUS98116", seed=7)
            srv.add_list("BCUS98116", [("01.29", "k129.pkg", k2, None, None), ("01.28", "k128.pkg", k1, None, None)])
            r = U.fetch("kz2", "BCUS98116", work, consent=True, **kw)
            check(r["ok"] and [os.path.basename(p) for p in r["pkgs"]] == ["BCUS98116_01.28.pkg", "BCUS98116_01.29.pkg"], f"3a two in table order {r.get('text')}")

            # 4. EU disc asks for the EU id and warns; US id's list never read
            srv.reqs.clear()
            srv.add_list(EU, [("01.14", "KZ3EU.pkg", pkeu, None, None)])
            r = U.fetch("kz3", EU, work, consent=True, **kw)
            check(r["ok"] and srv.reqs[0][0] == f"/tpl/np/{EU}/{EU}-ver.xml" and all(EU in p or "KZ3EU" in p for p, _ in srv.reqs), "4a EU id asked for")
            check("EU disc (BCES01007): untested region; a player's report" in r["warn"], f"4b WARN wording of firstrun_check {r.get('warn')}")
            check(U.plan("kz3", US)["warn"] == "", "4c US has no warning")

            # 5. a package for another region is refused (EU disc, list serves a US package)
            srv.add_list(EU, [("01.14", "KZ3EU.pkg", pkus, None, None)])
            r = U.fetch("kz3", EU, os.path.join(tmp, "w5"), consent=True, **kw)
            check(not r["ok"] and r["code"] == "wrong_title" and not os.path.exists(os.path.join(tmp, "w5", U.WORK_SUB, EU, "BCES01007_01.14.pkg")), f"5 other region refused {r.get('code')}")
            srv.add_list(EU, [("01.14", "KZ3EU.pkg", pkeu, None, None)])

            # 6. wrong SHA-1 in the list; 7. wrong trailer; 8. wrong size in the list
            w6 = os.path.join(tmp, "w6")
            srv.add_list(US, [("01.14", "p.pkg", pkus, "0" * 40, None)])
            r = U.fetch("kz3", US, w6, consent=True, **kw)
            check(r["code"] == "wrong_sha1" and not r["pkgs"] and not os.path.exists(os.path.join(w6, U.WORK_SUB, US, "BCUS98234_01.14.pkg")), f"6 wrong list sha1 {r['code']}")
            bad, _ = make_pkg(US, bad_trailer=True)
            srv.add_list(US, [("01.14", "p.pkg", bad, hashlib.sha1(bad[:-0x20]).hexdigest(), None)])
            r = U.fetch("kz3", US, w6, consent=True, **kw)
            check(r["code"] == "wrong_trailer" and not r["ok"], f"7 wrong trailer {r['code']}")
            srv.add_list(US, [("01.14", "p.pkg", pkus, None, len(pkus) + 5)])
            r = U.fetch("kz3", US, w6, consent=True, **kw)
            check(not r["ok"] and r["code"] in ("download_failed", "wrong_size"), f"8 wrong listed size {r['code']}")

            # 9. truncated download resumes
            w9 = os.path.join(tmp, "w9")
            srv.add_list(US, [("01.14", "r.pkg", pkus, None, None)])
            srv.mode["cut_once"] = True
            srv.reqs.clear()
            r = U.fetch("kz3", US, w9, consent=True, **kw)
            part = os.path.join(w9, U.WORK_SUB, US, "BCUS98234_01.14.pkg.part")
            check(not r["ok"] and r["code"] == "download_failed" and os.path.isfile(part) and 0 < os.path.getsize(part) < len(pkus), f"9a cut leaves a .part {r['code']}")
            r = U.fetch("kz3", US, w9, consent=True, **kw)
            check(r["ok"] and any(rg and rg.startswith("bytes=") for _, rg in srv.reqs) and open(r["pkgs"][0], "rb").read() == pkus, f"9b resumed with Range {r.get('text')}")

            # 10. oversized: cap, and more bytes than listed
            old = U.GAMES["kz3"]["max_bytes"]
            U.GAMES["kz3"]["max_bytes"] = 1000
            r = U.fetch("kz3", US, os.path.join(tmp, "w10"), consent=True, **kw)
            U.GAMES["kz3"]["max_bytes"] = old
            check(r["code"] == "too_big" and not any(p.startswith("/tppkg") for p, _ in srv.reqs[-1:]), f"10a over the cap refused before download {r['code']}")
            srv.mode["extra"] = 50
            r = U.fetch("kz3", US, os.path.join(tmp, "w10b"), consent=True, **kw)
            srv.mode["extra"] = 0
            check(not r["ok"] and r["code"] == "wrong_size" and not [f for _, _, fs in os.walk(os.path.join(tmp, "w10b")) for f in fs], f"10b more than listed stops and is removed {r['code']}")

            # 11. server down, timeout, 404, empty list, foreign host
            s = socket.socket(); s.bind(("127.0.0.1", 0)); dead = s.getsockname()[1]; s.close()
            r = U.fetch("kz3", US, os.path.join(tmp, "w11"), consent=True, **dict(kw, lists=f"http://127.0.0.1:{dead}/{{tid}}.xml"))
            check(r["code"] == "list_unreachable" and "internet connection" in r["text"], f"11a server down {r['code']}")
            srv.mode["sleep"] = 2
            r = U.fetch("kz3", US, os.path.join(tmp, "w11b"), consent=True, **dict(kw, timeout=0.5))
            srv.mode["sleep"] = 0
            check(r["code"] == "download_failed", f"11b timeout is a plain error {r['code']}")
            r = U.fetch("kz3", "BCAS25008", os.path.join(tmp, "w11c"), consent=True, **kw)
            check(r["code"] == "list_bad", f"11c 404 {r['code']}")
            srv.xml["/tpl/np/BCJS30066/BCJS30066-ver.xml"] = '<titlepatch status="alive" titleid="BCJS30066"/>'
            r = U.fetch("kz3", "BCJS30066", os.path.join(tmp, "w11d"), consent=True, **kw)
            check(r["code"] == "no_update", f"11d empty list {r['code']}")
            r = U.fetch("kz3", US, os.path.join(tmp, "w11e"), consent=True, **dict(kw, hosts=("example.invalid",)))
            check(r["code"] == "bad_host", f"11e package host not Sony's {r['code']}")
            r = U.fetch("kz3", US, os.path.join(tmp, "w11f"), consent=True, lists=srv.lists, timeout=2)
            check(r["code"] == "bad_url" and not srv.reqs[-1:] == [], "11f the real default refuses a plain http list")
            srv.xml["/tpl/np/BCJS30066/BCJS30066-ver.xml"] = '<!DOCTYPE x [<!ENTITY a "b">]><titlepatch/>'
            r = U.fetch("kz3", "BCJS30066", os.path.join(tmp, "w11g"), consent=True, **kw)
            check(r["code"] == "list_bad", f"11g DTD refused {r['code']}")


            # 14. review fixes: deadlines, encodings, complete .part, names, host text
            srv.add_list(US, [("01.14", "d.pkg", pkus, None, None)])
            srv.mode["dribble_xml"] = 0.02
            t0 = time.time()
            r = U.fetch("kz3", US, os.path.join(tmp, "w14a"), consent=True, **dict(kw, timeout=5, list_deadline=1))
            srv.mode["dribble_xml"] = 0
            check(r["code"] == "list_unreachable" and "too slow" in r["text"] and time.time() - t0 < 8, f"14a slow list stops at its overall deadline {r['code']} {r['text'][:60]}")
            srv.mode["dribble_pkg"] = 0.01
            old_grace = U.PKG_GRACE
            U.PKG_GRACE = 0.5
            t0 = time.time()
            r = U.fetch("kz3", US, os.path.join(tmp, "w14b"), consent=True, **dict(kw, timeout=5, min_rate=1_000_000))
            U.PKG_GRACE = old_grace
            srv.mode["dribble_pkg"] = 0
            check(r["code"] == "download_failed" and "too slow" in r["text"] and time.time() - t0 < 20, f"14b slow package stops at its size-based deadline {r['code']} {r['text'][:70]}")
            check(os.path.isfile(os.path.join(tmp, "w14b", U.WORK_SUB, US, "BCUS98234_01.14.pkg.part")), "14b the partial file stays for a resume")
            xml = ('<titlepatch titleid="BCUS98234"><tag name="t"><package version="01.14" size="%d" sha1sum="%s" url="%s/tppkg/d.pkg"/></tag></titlepatch>'
                   % (len(pkus), hashlib.sha1(pkus[:-0x20]).hexdigest(), srv.base))
            lp = f"/tpl/np/{US}/{US}-ver.xml"
            for name, raw, want in (("UTF-16 with BOM", b"\xff\xfe" + xml.encode("utf-16-le"), "list_bad"),
                                    ("UTF-16 LE no BOM", xml.encode("utf-16-le"), "list_bad"),
                                    ("UTF-16 BE", xml.encode("utf-16-be"), "list_bad"),
                                    ("declared latin-1", b'<?xml version="1.0" encoding="ISO-8859-1"?>' + xml.encode(), "list_bad"),
                                    ("DOCTYPE after a BOM", b"\xef\xbb\xbf<!DOCTYPE x [<!ENTITY a 'b'>]>" + xml.encode(), "list_bad"),
                                    ("text before the root", b"junk" + xml.encode(), "list_bad"),
                                    ("UTF-8 with BOM", b"\xef\xbb\xbf" + xml.encode(), None),
                                    ("declared utf-8", b'<?xml version="1.0" encoding="utf-8"?>' + xml.encode(), None),
                                    ("plain ASCII", xml.encode(), None)):
                srv.xml[lp] = raw
                r = U.read_list(srv.lists.format(tid=US), timeout=3, allow_http=True, hosts=("127.0.0.1",))
                check((r["code"] == want) if want else r["ok"], f"14c {name}: {r.get('code')}")
            srv.add_list(US, [("01.14", "d.pkg", pkus, None, None)])
            # complete .part: no range request (it would get 416), straight to the checks
            w14d = os.path.join(tmp, "w14d")
            fol = os.path.join(w14d, U.WORK_SUB, US)
            os.makedirs(fol)
            open(os.path.join(fol, "BCUS98234_01.14.pkg.part"), "wb").write(pkus)
            srv.reqs.clear()
            r = U.fetch("kz3", US, w14d, consent=True, **kw)
            check(r["ok"] and not any(p.startswith("/tppkg") for p, _ in srv.reqs) and open(r["pkgs"][0], "rb").read() == pkus, f"14d a .part equal to the listed size goes to the checks {r['code']}")
            open(os.path.join(fol, "BCUS98234_01.14.pkg"), "wb").write(b"old")
            open(os.path.join(fol, "BCUS98234_01.14.pkg.part"), "wb").write(bad)     # complete but wrong: removed, not looped on
            r = U.fetch("kz3", US, w14d, consent=True, **kw)
            check(r["code"] == "wrong_trailer" and not os.path.exists(os.path.join(fol, "BCUS98234_01.14.pkg.part")), f"14d2 a complete but wrong .part is checked and removed {r['code']}")
            r = U.fetch("kz3", US, w14d, consent=True, **kw)
            check(r["ok"], f"14d3 the next fetch starts clean {r['code']}")
            # symlinked destination or .part: the link itself is replaced, the target is never written
            w14e = os.path.join(tmp, "w14e")
            fol = os.path.join(w14e, U.WORK_SUB, US)
            os.makedirs(fol)
            victim = os.path.join(tmp, "victim.txt")
            open(victim, "w").write("precious")
            os.symlink(victim, os.path.join(fol, "BCUS98234_01.14.pkg.part"))
            os.symlink(victim, os.path.join(fol, "BCUS98234_01.14.pkg"))
            r = U.fetch("kz3", US, w14e, consent=True, **kw)
            check(r["ok"] and open(victim).read() == "precious" and not os.path.islink(r["pkgs"][0]), f"14e symlinked targets are replaced, never written through {r['code']}")
            # names: two packages whose URLs end in the same file name still get two files
            k1, _ = make_pkg("BCUS98116", seed=11)
            k2, _ = make_pkg("BCUS98116", seed=13)
            srv.files["/tppkg/same.pkg?v=1"], srv.files["/tppkg/same.pkg?v=2"] = k1, k2
            srv.xml["/tpl/np/BCUS98116/BCUS98116-ver.xml"] = ('<titlepatch titleid="BCUS98116"><tag name="t">'
                + "".join(f'<package version="{v}" size="{len(d)}" sha1sum="{hashlib.sha1(d[:-0x20]).hexdigest()}" url="{srv.base}/tppkg/same.pkg?v={i}"/>'
                          for i, (v, d) in enumerate((("01.28", k1), ("01.29", k2)), 1)).replace("&", "&amp;") + "</tag></titlepatch>")
            r = U.fetch("kz2", "BCUS98116", os.path.join(tmp, "w14f"), consent=True, **kw)
            check(r["ok"] and len(set(r["pkgs"])) == 2 and all(os.path.basename(x).startswith("BCUS98116_01.") for x in r["pkgs"]), f"14f two packages never share a file {r['code']} {r['pkgs']}")
            # host text: capped and printable
            c = U._clean("ev\x1b[31mil\n" + "h" * 300 + ".example")
            check(len(c) <= U.HOST_MAX and all(" " <= ch <= "~" for ch in c) and "\x1b" not in c, "14g a server name is capped and printable")
            srv.xml[lp] = ('<titlepatch><package version="01.14" size="99999" sha1sum="%s" url="http://%s.example/x.pkg"/></titlepatch>' % ("a" * 40, "h" * 300))
            r = U.read_list(srv.lists.format(tid=US), timeout=3, allow_http=True, hosts=("127.0.0.1",))
            check(r["code"] == "bad_host" and len(r["text"]) < 400 and "h" * 81 not in r["text"], f"14h bad_host text is bounded {len(r['text'])}")
            check("Download the update with RPCS3 instead" in U.TEXT["pin_mismatch"] and "does not know" in U.TEXT["pin_mismatch"]
                  and "Download the update with RPCS3 instead" in U.TEXT["pin_failed"], "14i the pin failure message says plainly what to do")

            # 12. fake rpcs3
            rd = os.path.join(tmp, "rpcs3 ü dir")
            os.makedirs(rd)
            fake = os.path.join(rd, "fake.py")
            open(fake, "w", encoding="utf-8").write(FAKE)
            upd = os.path.join(tmp, "hdd ü", "game", US)
            open(os.path.join(rd, "update_dir.txt"), "w", encoding="utf-8").write(upd)
            pk = [os.path.join(tmp, "p ü", n) for n in ("one.pkg", "two.pkg")]
            os.makedirs(os.path.dirname(pk[0]))
            for p in pk:
                open(p, "wb").write(b"x")

            def run(mode, **k):
                open(os.path.join(rd, "mode.txt"), "w").write(mode)
                for f in ("calls.jsonl",):
                    try:
                        os.remove(os.path.join(rd, f))
                    except OSError:
                        pass
                import shutil
                shutil.rmtree(upd, ignore_errors=True)
                r = U.install("kz3", os.path.join(rd, "rpcs3.exe"), pk, upd, consent=k.pop("consent", True), argv_prefix=[sys.executable, fake], **k)
                try:
                    c = [json.loads(ln) for ln in open(os.path.join(rd, "calls.jsonl"), encoding="utf-8")]
                except OSError:
                    c = []
                return r, c

            r, c = run("good")
            check(r["ok"] and [x["pkg"] for x in c] == ["one.pkg", "two.pkg"], f"12a installed in order {r['text']} {c}")
            check(c and c[0]["argv"][-3:-1] == ["--headless", "--installpkg"] and c[0]["argv"][-1] == pk[0], "12b argv exact, spaces and non-ASCII")
            check(c and c[0]["cwd"] == rd, "12c cwd is the RPCS3 folder")
            r, c = run("nothing")
            check(not r["ok"] and r["code"] == "not_installed" and "patch_data_ps3_sp" in r["text"], f"12d no output = not installed {r['code']}")
            r, c = run("nonzero_good")
            check(r["ok"], "12e non-zero exit with good output accepted")
            for rc, why in ((0xC0000135, "unsigned"), (-1073741515, "signed")):
                r, c = run("dllfail", rc_of=lambda p, rc=rc: rc if p.returncode == 57 else p.returncode)
                check(not r["ok"] and r["code"] == "rpcs3_no_runtime" and "Visual C++ Redistributable" in r["text"] and "vulkan-1.dll" in r["text"]
                      and "aka.ms/vs/17/release/vc_redist.x64.exe" in r["text"] and "patch_data" not in r["text"] and len(c) == 1,
                      f"12g dll-not-found exit ({why}) gives the runtime message {r['code']}")
            for rc in (0xC0000139, 0xC000007B):
                r, c = run("dllfail", rc_of=lambda p, rc=rc: rc if p.returncode == 57 else p.returncode)
                check(r["code"] == "rpcs3_no_runtime", f"12h start-failure exit {rc:#x}")
            r, c = run("dllfail", rc_of=lambda p: 1)
            check(r["code"] == "not_installed", f"12i exit 1 still goes to verify_update {r['code']}")
            r, c = run("nothing")
            check(r["code"] == "not_installed", f"12j exit 0 still goes to verify_update {r['code']}")
            r, c = run("good", consent=False)
            check(r["code"] == "no_consent" and not c, "12f no consent, no process")
            t0 = time.time()
            r, c = run("hang", timeout=2)
            check(r["code"] == "timeout" and time.time() - t0 < 30, f"12g hang stopped {r['code']}")
            try:
                cpid = int(open(os.path.join(rd, "child.pid")).read())
                time.sleep(0.3)
                check(not alive(cpid), "12h the hung process's child was killed")
            except OSError:
                check(False, "12h child pid missing")
            by = __import__("subprocess").Popen([sys.executable, "-c", "import time; time.sleep(30)"])
            r, c = run("hang", timeout=1)
            check(alive(by.pid), "12i a bystander process survives")
            by.kill(); by.wait()
            ok, why = U.verify_update("kz2", upd)
            check(not ok and "added_data_ps3.psarc" in why, "12j KZ2's own check wants its psarc and folder")

            # 13. the chain (disc folder -> offer -> fetch -> install -> verify), RESULT/REASON lines, console offer
            dd = os.path.join(tmp, "disc ü")
            os.makedirs(os.path.join(dd, "PS3_GAME"))
            shutil.copy(os.path.join(tmp, "sfo.bin"), os.path.join(dd, "PS3_GAME", "PARAM.SFO"))
            root = os.path.join(tmp, "rpcs3 root")
            os.makedirs(root)
            shutil.copy(fake, os.path.join(root, "fake.py"))
            open(os.path.join(root, "rpcs3.exe"), "w").write("")
            shutil.copy(os.path.join(rd, "mode.txt"), os.path.join(root, "mode.txt"))
            open(os.path.join(root, "update_dir.txt"), "w").write(U.update_dir_of(root, US))
            srv.add_list(US, [("01.14", "KZ3DISCPATVER188.pkg", pkus, None, None)])
            srv.reqs.clear()
            r = U.run_all("kz3", dd, os.path.join(tmp, "w13"), root, False, False, **kw)
            check(not r["ok"] and r["code"] == "no_consent" and not srv.reqs, "13a chain without yes: no request")
            r = U.run_all("kz3", dd, os.path.join(tmp, "w13"), "", True, False, **kw)
            check(not r["ok"] and r["code"] == "manual" and "Install Packages" in r["reasons"][0] and r["pkgs"], f"13b no RPCS3: downloaded, manual note {r['code']}")
            lines = U.result_lines(r)
            check(__import__("re").fullmatch(r"RESULT ok=0 step=update-fetch elapsed=\d+", lines[-1]) and sum(x.startswith("RESULT ") for x in lines) == 1 and lines[0].startswith("REASON "), f"13c RESULT/REASON lines {lines[-1]}")
            open(os.path.join(root, "mode.txt"), "w").write("good")
            r = U.run_all("kz3", dd, os.path.join(tmp, "w13"), root, True, True, argv_prefix=[sys.executable, os.path.join(root, "fake.py")], **kw)
            check(r["ok"] and r["code"] == "ok" and U.result_lines(r)[-1].startswith("RESULT ok=1 step=- elapsed="), f"13g full chain ok {r['code']} {r['reasons']}")
            r = U.run_all("kz3", "", os.path.join(tmp, "w13"), root, True, True, **kw)
            check(r["code"] == "no_disc" and U.result_lines(r)[-1].startswith("RESULT ok=0 step=update-fetch elapsed="), "13d no disc: no request, plain reason")
            for code in U.TEXT:
                check(code != "" and "{" not in U.TEXT[code].replace("{why}", "").replace("{tid}", "").replace("{game}", "").replace("{ver}", "").replace("{size}", "").replace("{cap}", "").replace("{got}", "").replace("{want}", "").replace("{host}", "").replace("{pkg}", "").replace("{secs}", ""), f"13e text for {code} has only known fields")
            import firstrun as FR
            say = []
            srv.reqs.clear()
            got = FR.update_fetch_offer(os.path.join(tmp, "inst"), dd, {"root": root}, lambda q: "", say.append, [])
            check(got == "" and not srv.reqs and any("127" in x or "playstation" in x for x in say), "13f console offer: default no, nothing contacted")
            return srv.reqs
        finally:
            srv.stop()


def make_cert(d, name, san):
    """Self-signed cert+key with openssl (never committed). -> (cert, key, sha256 of the DER) or None when openssl is missing."""
    exe = shutil.which("openssl")
    if not exe:
        return None
    c, k = os.path.join(d, name + ".pem"), os.path.join(d, name + ".key")
    r = subprocess.run([exe, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "2", "-subj",
                        "/CN=test root", "-addext", san], capture_output=True)
    if r.returncode:
        return None
    return c, k, hashlib.sha256(ssl.PEM_cert_to_DER_cert(open(c).read())).hexdigest()


def tls_cases(U):
    """The pinned list fetch against a fake TLS server with a self-generated root (UNKNOWN to every trust store)."""
    with tempfile.TemporaryDirectory() as tmp:
        good = make_cert(tmp, "good", "subjectAltName=IP:127.0.0.1")
        bad = make_cert(tmp, "badname", "subjectAltName=DNS:other.invalid")
        if not good or not bad:
            return False
        srv = Srv(tls=good[:2])
        srv2 = Srv(tls=bad[:2])
        real_reader = U._chain_reader
        try:
            US = "BCUS98234"
            pk, _ = make_pkg(US)
            srv.add_list(US, [("01.14", "KZ3.pkg", pk, None, None)])
            srv2.add_list(US, [("01.14", "KZ3.pkg", pk, None, None)])
            kw = dict(allow_http=True, hosts=("127.0.0.1",), timeout=5, pin_suffixes=("127.0.0.1",))
            url = srv.lists.format(tid=US)
            # T0: a Python that cannot read the presented chain (before 3.13) gets the plain pin_failed, no request, no fallback
            U._chain_reader = lambda: None
            r = U.read_list(url, pin=good[2], **kw)
            check(r["code"] == "pin_failed" and not srv.reqs, f"T0 no chain reader: pin_failed, no request {r.get('code')}")
            U._chain_reader = real_reader
            if real_reader() is None:
                # This Python lacks the public SSLSocket.get_unverified_chain (3.13+; the bundled Python is 3.13). The rest of the
                # pinned path (pin compare, the root-only context, host name) still runs, through _ssl's own chain call.
                print(f"note: Python {sys.version.split()[0]} has no SSLSocket.get_unverified_chain; T1-T5 read the chain via _ssl")
                if not hasattr(getattr(ssl, "_ssl")._SSLSocket, "get_unverified_chain"):
                    check(False, f"T* this Python ({sys.version.split()[0]}) cannot read a TLS chain at all: run with Python 3.13+")
                    return True
                U._chain_reader = lambda: (lambda t: t._sslobj.get_unverified_chain())
            r = U.read_list(url, pin=good[2], **kw)
            check(r["ok"] and r["pkgs"] and r["pkgs"][0]["version"] == "01.14" and len(srv.reqs) == 1,
                  f"T1 pin matches, list (with paramsfo) read over pinned TLS {r.get('code')}")
            r = U.read_list(url, pin="0" * 64, **kw)
            check(r["code"] == "pin_mismatch" and len(srv.reqs) == 1, f"T2 pin mismatch refused, no HTTP request sent {r['code']}")
            r = U.read_list(srv2.lists.format(tid=US), pin=bad[2], **kw)
            check(not r["ok"] and r["code"] == "list_unreachable" and not srv2.reqs, f"T3 wrong host name refused, no request {r['code']}")
            r = U.read_list(url, **dict(kw, pin_suffixes=("other.invalid",)))
            check(not r["ok"] and r["code"] == "list_unreachable" and len(srv.reqs) == 1, f"T4 not a pinned host: default verification fails {r['code']}")
            r = U.fetch("kz3", US, os.path.join(tmp, "w"), consent=True, lists=srv.lists, pin="0" * 64, **kw)
            check(r["code"] == "pin_mismatch", "T5 fetch stops at the pin, no fallback")
        finally:
            U._chain_reader = real_reader
            srv.stop()
            srv2.stop()
    return True


def mutant(src_marker, old, new):
    """update_fetch.py with one line changed -> module. The line must exist (a typo here fails the test, not hides it)."""
    s = open(os.path.join(HERE, "update_fetch.py"), encoding="utf-8").read()
    lines = [ln for ln in s.split("\n") if src_marker in ln]
    assert len(lines) == 1 and old in lines[0], f"mutation marker {src_marker!r} not found once"
    s = s.replace(lines[0], lines[0].replace(old, new))
    d = tempfile.mkdtemp()
    p = os.path.join(d, "update_fetch_mut.py")
    open(p, "w", encoding="utf-8").write(s)
    spec = importlib.util.spec_from_file_location("update_fetch_mut", p)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def main():
    # disc serial from a folder dump through firstrun_check's reader (and nothing for an empty folder)
    with tempfile.TemporaryDirectory() as t:
        check(U.disc_title_id(t) == "", "0a empty folder has no serial")
        sfo = os.path.join(t, "PS3_GAME")
        os.makedirs(sfo)
        keys = [("TITLE_ID", "BCES01007"), ("CATEGORY", "DG")]
        kt = b"".join(k.encode() + b"\0" for k, _ in keys)
        vt = b"".join(v.encode() + b"\0" for _, v in keys)
        import struct
        ke, ent = len(keys) * 16, b""
        key_off = 0x14 + ke
        data_off = key_off + len(kt)
        voff = 0
        koff = 0
        for k, v in keys:
            ent += struct.pack("<HHIII", koff, 0x0204, len(v) + 1, len(v) + 1, voff)
            koff += len(k) + 1
            voff += len(v) + 1
        hdr = b"\0PSF" + struct.pack("<IIII", 0x101, key_off, data_off, len(keys))
        open(os.path.join(sfo, "PARAM.SFO"), "wb").write(hdr + ent + kt + vt)
        check(U.disc_title_id(t) == "BCES01007", f"0b serial read through firstrun_check {U.disc_title_id(t)!r}")
    iss = os.path.join(os.path.dirname(os.path.dirname(HERE)), "installer", "kz3.iss")
    if os.path.isfile(iss):      # static wiring checks of the wizard (no ISCC here: the Pascal is not compiled by this test)
        t = open(iss, encoding="utf-8").read()
        fn = t[t.index("function OfferUpdateFetch"):t.index("function NextButtonClick")]
        check(fn.count("MB_DEFBUTTON2") >= 2 and "ewNoWait" in fn and "--yes-install" in fn, "W1 both questions default to No; run is not blocking")
        check("(not UpdateOK(UpdatePage.Values[0])) and not OfferUpdateFetch" in t, "W2 offered only when no usable update is found")
        check(all(f'kz3-setup\\release\\{n}"; DestDir: "{{tmp}}\\vcheck"' in t for n in ("update_fetch.py", "rpcs3_proc.py", "pathrules.py", "firstrun_result.py")), "W3 the helper files are unpacked for the page")
    wt = os.path.join(HERE, "wizard_test.sh")
    if os.path.isfile(wt):      # the Proton walk modes that reach the offer boxes (run by the maintainer, never here)
        w = open(wt, encoding="utf-8").read()
        check("noupdate|noupdate-yes" in w and '"$FAIL" == noupdate-yes' in w and "07b-offer-box" in w and "07e-update-missing" in w,
              "W4 wizard_test.sh has the noupdate and noupdate-yes walks with a shot per box")
        check(w.count("write_dump_sfo \"") >= 1 and "dump/PS3_GAME/PARAM.SFO dump/PS3_GAME/USRDIR" in w and
              w.index("write_dump_sfo \"$C/kz3test/dump") > w.index("dump/PS3_GAME/PARAM.SFO dump/PS3_GAME/USRDIR") and "TITLE_ID\", \"BCUS98234" in w
              and "<<'PYSFO'" in w and w.count("PARAM.SFO\"") >= 1,
              "W6 one shared fixture function writes the dump's PARAM.SFO with a TITLE_ID, after the marker loop, for every marker walk")
        # W8: the marker update fixture meets firstrun_check's U4 (and the .iss PatchDirOK: *.pspatch in each folder)
        m = __import__("re").search(r"for f in (.*?); do", w[w.index("NOUPD=0"):], __import__("re").S)
        names = __import__("re").findall(r"update/[\w./]+", m.group(1)) if m else []
        with tempfile.TemporaryDirectory() as t8:
            for n in names:
                fp = os.path.join(t8, *n.split("/")[1:])
                os.makedirs(os.path.dirname(fp), exist_ok=True)
                open(fp, "w").close()
            import firstrun_check as FC8
            r8 = FC8.Report()
            FC8.check_update_patches(r8, t8)
            lv = [c["level"] for c in r8.checks if c["code"] == "U4"]
            check(names and "FAIL" not in lv and lv, f"W8 the marker update fixture passes firstrun_check U4 ({names}, {lv})")
        check("PatchDirOK" in open(iss, encoding="utf-8").read() and ".pspatch" in w, "W9 the fixture names *.pspatch like PatchDirOK")
        check(not any(ln.strip().startswith(": >") and "PARAM.SFO" in ln and "dump" in ln for ln in w.splitlines()),
              "W7 no mode writes an empty PARAM.SFO for the dump after the fixture")
        lines8 = w.splitlines()
        typs = [i for i, ln in enumerate(lines8) if 'typ "' in ln and not ln.lstrip().startswith(("#", "typ()"))]
        check(typs and all("wait_page" in " ".join(lines8[max(0, i - 3):i + 1]) for i in typs), "P1 wizard_test.sh calls wait_page before each typ")
        check('Uninstall\\{08141EE8-C3FD-416B-9F09-5977CFF2F6A3}_is1' in w and "KZ3_WT_KEEP:-0}\" == 1 ]] || proton run reg delete" in w
              and "want_c" in w and w.index("have_c=\"$(lastc)\"") < w.index("key Down space"), "P5 the walk clears the remembered setup state and reads 'customise:' before pressing Space")
        check("customise: on" in open(iss, encoding="utf-8").read() and "OnClickCheck := @CustomiseClick" in open(iss, encoding="utf-8").read()
              and "if CurPageID = SourcePage.ID then LogCustomise" in open(iss, encoding="utf-8").read(), "P6 the wizard logs the Customise state on the page and after every click")
        check('wait_page welcome "${KZ3_WT_STARTWAIT:-120}"' in w and "setup did not start (no setup log" in w and w.count('cp "$WIZLOG" "$SHOTS/setup-inno.log"') >= 3,
              "P7 the first wait has its own longer timeout and a plain no-log message; every walk keeps its setup log copy")
        check(w.count("end_pages;") + w.count("end_pages 60;") == 3 and 'wait_page result "${1:-120}"' in w and "wait_page finish" not in w,
              "P8 every walk that reaches the end waits for the result screen (page result) before its last shot; finish only follows Close")
        check("wait_page()" in w and 'walk_fail "page: wanted $want, got' in w and "wait_page dump; shot 06-dump" in w, "P2 the page helper fails with 'page: wanted X, got Y'")
        check('wait_page dir; shot 04-dir; key Return' in w and "wait_page tasks; shot 05-tasks" in w, "P3 the Customise tick is checked by the next page (tasks when ticked, dump when not)")
        check('offers == 1 && declined == 1 && started == 0' in w and 'cp "$WIZLOG" "$SHOTS/setup-inno.log"' in w
              and 'KZ3_WT_TYPE:-recommended' in w, "W10 the noupdate walks assert one offer from the setup log, keep a log copy and use the Recommended flow")
        check('keyw . Return; wait_log "update fetch: declined"; shot 07c-offer-declined' in w and "BCUS98234" in w and "rm -rf \"$C/kz3test/update\"" in w,
              "W5 the first box is answered with Enter (default No); no update markers; the dump names the disc")

    # main() never leaves the wizard without a result: an exception (or bad arguments) still gives RESULT ok=0
    with tempfile.TemporaryDirectory() as t15:
        out = os.path.join(t15, "res ü.txt")
        orig = U._main
        U._main = lambda argv=None: (_ for _ in ()).throw(RuntimeError("boom"))
        try:
            import io
            import contextlib
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(io.StringIO()):
                rc = U.main(["run", "--work", t15, "--out", out])
        finally:
            U._main = orig
        txt = open(out, encoding="utf-8").read() if os.path.isfile(out) else ""
        check(rc == 1 and txt.count("RESULT ") == 1 and "RESULT ok=0 step=update-fetch elapsed=" in txt and "REASON " in txt and "RESULT ok=0" in buf.getvalue(), f"15a main() raising still writes one RESULT ok=0 {txt!r}")
        check(open(out + ".pid").read().strip() == str(os.getpid()), "15b the helper writes its PID next to the result (the wizard stops waiting when it has exited)")
        out2 = os.path.join(t15, "res2.txt")
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            rc = U.main(["run", "--bogus", "--out", out2])
        check(rc == 1 and "RESULT ok=0 step=update-fetch" in open(out2).read(), "15c bad arguments (argparse exit) still write RESULT ok=0")
        import rpcs3_import as RI
        o3 = os.path.join(t15, "r3.txt")
        orig_ri = RI._main
        RI._main = lambda argv=None: (_ for _ in ()).throw(ValueError("x"))
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                rc = RI.main(["--detect", "--out", o3])
        finally:
            RI._main = orig_ri
        check(rc == 3 and "status=error" in open(o3).read() and os.path.isfile(o3 + ".pid"), "15d rpcs3_import: an exception still writes status=error and a PID file")
        import version_check as VC
        o4 = os.path.join(t15, "v.txt")
        orig_vc = VC._main
        VC._main = lambda argv=None, out=None: (_ for _ in ()).throw(OSError("x"))
        try:
            rc = VC.main(["--current", "0.1.0", "--result-file", o4])
        finally:
            VC._main = orig_vc
        check(rc == 3 and "VERSION status=error" in open(o4).read(), "15e version_check: an exception still writes VERSION status=error")
        # the support bundle never lists the RPCS3 output files (work/rpcs3-decrypt, update-fetch/<tid>/rpcs3-output)
        import support as SP
        root, state = os.path.join(t15, "inst"), os.path.join(t15, "state")
        for rel in ("work/rpcs3-decrypt/rpcs3-output.txt", "work/update-fetch/BCUS98234/rpcs3-output/rpcs3-install-1.txt",
                    "logs/launcher.log"):
            for base in (root, state):
                fp = os.path.join(base, *rel.split("/"))
                os.makedirs(os.path.dirname(fp), exist_ok=True)
                open(fp, "w").write("x")
        cand = SP.candidates(root, root, state)
        check(cand and not any("rpcs3-output" in n or "rpcs3-decrypt" in n or "update-fetch" in n or "rpcs3-output" in pth or "update-fetch" in pth
                               or "rpcs3-decrypt" in pth for n, pth in cand), "16 the support bundle's file list holds no RPCS3 output file")
    # Windows command line: a quoted path ending in a backslash (a drive root) must not swallow the next argument
    def qarg(sv):
        n = len(sv) - len(sv.rstrip("\\"))
        return '"' + sv + sv[len(sv) - n:] + '"'

    def argv_of(cmd):      # CommandLineToArgvW rules for backslashes before a quote
        out, cur, i, inq, has = [], "", 0, False, False
        while i < len(cmd):
            c = cmd[i]
            if c == "\\":
                j = i
                while j < len(cmd) and cmd[j] == "\\":
                    j += 1
                n = j - i
                if j < len(cmd) and cmd[j] == '"':
                    cur += "\\" * (n // 2)
                    if n % 2:
                        cur += '"'
                        j += 1
                else:
                    cur += "\\" * n
                i, has = j, True
                continue
            if c == '"':
                inq, has = not inq, True
            elif c == " " and not inq:
                if has:
                    out.append(cur)
                cur, has = "", False
            else:
                cur, has = cur + c, True
            i += 1
        if has:
            out.append(cur)
        return out
    cmd = "-I " + qarg("C:\\tmp\\s.py") + " run --disc " + qarg("D:\\") + " --rpcs3 " + qarg("E:\\RPCS3\\") + " --out " + qarg("C:\\o ü.txt")
    check(argv_of(cmd) == ["-I", "C:\\tmp\\s.py", "run", "--disc", "D:\\", "--rpcs3", "E:\\RPCS3\\", "--out", "C:\\o ü.txt"], f"Q1 the QArg rule keeps drive roots and trailing backslashes whole: {argv_of(cmd)}")
    check(argv_of('--disc "D:\\" --rpcs3 "E:\\x"') != ["--disc", "D:\\", "--rpcs3", "E:\\x"], "Q2 negative control: the unquoted-rule line really swallows the next argument")
    if os.path.isfile(iss):
        t = open(iss, encoding="utf-8").read()
        code = t[t.index("[Code]"):]
        check("function QArg(S: String): String;" in code and "Copy(S, Length(S) - N + 1, N)" in code, "Q3 the .iss has the one quoting helper (doubles every trailing backslash)")
        import re as _re
        raw = _re.findall(r"""(?:--(?:disc|work|rpcs3|out|dump|update|eboot|root|status-file|stop-file|log-dir|toolchain|font-dir|result-file)|-I) "'""", code)
        check(not raw, f"Q4 no quoted path argument is built by hand any more: {raw}")
        fn2 = code[code.index("function OfferUpdateFetch"):code.index("function NextButtonClick")]
        pn = code[code.index("function PageName"):code.index("procedure CurPageChanged")]
        pages = ["wpWelcome", "wpLicense", "SourcePage.ID", "RpcsPage.ID", "wpSelectDir", "wpSelectTasks", "DumpPage.ID", "UpdatePage.ID",
                 "EbootPage.ID", "FontPage.ID", "AdvPage.ID", "wpReady", "wpInstalling", "wpFinished"]
        check(all(f"PageID = {x} then" in pn for x in pages) and "Log('page: ' + PageName(CurPageID))" in code and "Log('page: build')" in code
              and "Log('page: welcome')" in code and "Log('page: result')" in code and "ProgPageID := Page.ID" in code
              and "Result := ProgPageName" in pn, "P4 every page logs 'page: <stable name>' (wizard pages in CurPageChanged, the build page explicitly)")
        check("FetchDeclined := True" in fn2 and fn2.index("if FetchDeclined then begin") < fn2.index("MsgBox('No usable") and "+ FetchHint, mbError" in code,
              "Q6 a No is remembered for the setup run: no second offer, the plain help says how to get it back")
        bl = code[code.index("DeleteFile(Status + '.pid')"):code.index("StopBtn.Visible := False;")]
        check(bl.find("DeleteFile(Status + '.pid')") != -1 and bl.find("DeleteFile(Status + '.pid')") < bl.find("Exec(Py, Params")
              and bl.count("DeleteFile(Status + '.pid')") == 1 and "HelperGone(Status + '.pid')" in bl and "GoneTicks >= 3" in bl and "BuildFailStep := 'internal'" in bl, "Q7 the build page also stops when the build program exited without a RESULT")
        check('"--status-file"' in open(os.path.join(HERE, "firstrun.py"), encoding="utf-8").read() and '+ ".pid"' in open(os.path.join(HERE, "firstrun.py"), encoding="utf-8").read(), "Q8 firstrun.py writes <status file>.pid at start")
        check(code.count("HelperGone(ResFile + '.pid')") == 2 and "function HelperGone" in code, "Q5 both helper wait loops stop when the helper process has exited")
    cases(U)
    have_tls = tls_cases(U)
    if not have_tls:
        print("SKIP tls cases: openssl missing")
    # mutants: each must make a case fail
    muts = [("skipped trailer check", "MUT:trailer", "if last[:20].hex() != item[\"sha1\"]:", "if False:"),
            ("wrong install order", "MUT:order", "enumerate(pkgs)", "enumerate(reversed(pkgs))"),
            ("skipped pin compare", "MUT:pin", "if hashlib.sha256(root).hexdigest() != pin:", "if False:"),
            ("skipped region check", "MUT:region", "if pid != tid:", "if False:"),
            ("ignored start-failure exit code", "MUT:rc", "if D.start_failed_rc(rc):", "if False:")]
    for name, marker, old, new in muts:
        before = len(FAILS)
        m = mutant(marker, old, new)
        try:
            cases(m)
            if have_tls:
                tls_cases(m)
        except Exception as e:      # a crash also counts as the mutant being noticed
            FAILS.append(f"(mutant crashed: {type(e).__name__})")
        killed = len(FAILS) > before
        del FAILS[before:]
        check(killed, f"mutant not caught: {name}")
        print("mutant", "caught:" if killed else "ALIVE:", name)
    print("test_update_fetch:", "FAIL (%d)" % len(FAILS) if FAILS else "PASS")
    if not have_tls and not FAILS:
        return 77
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
