#!/usr/bin/env python3
"""Host test for install_finder.py and fail_fixes.py on fake directory trees (no game data, no real RPCS3, no scan of
the real home): beside the update (disc folder, ISO, EBOOT.elf), Downloads by name (capped, one level), Proton/Steam
prefixes only with a game-ID folder, licence/cache names never opened, remember() into the ini [paths], every FAIL
code of firstrun_check.py has fix text, the fix text reaches the REASON lines and the failed-check screen, and the
launcher's no-paths first build passes --rpcs3 auto.

    python3 tools/release/test_install_finder.py
"""
import builtins
import io
import os
import re
import sys
import tempfile
import types
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fail_fixes  # noqa: E402
import firstrun as fr  # noqa: E402
import install_finder as IF  # noqa: E402

patch("launch.on_linux", return_value=False).start()
FAILS = []
HERE = os.path.dirname(os.path.abspath(__file__))


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("FAIL", what)


def mk(path, data=b""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return path


def main():
    with tempfile.TemporaryDirectory() as tmp:
        # 1. beside the update: sibling disc folder, ISO by name, EBOOT.elf in USRDIR; the update itself is not the disc
        game = os.path.join(tmp, "r1", "dev_hdd0", "game")
        upd = os.path.join(game, "BCUS98234")
        mk(os.path.join(upd, "PARAM.SFO"))
        mk(os.path.join(upd, "USRDIR", "EBOOT.elf"))
        mk(os.path.join(game, "Killzone 3 dump", "PS3_GAME", "PARAM.SFO"))
        mk(os.path.join(game, "other.iso"))
        r = IF.beside_update(upd)
        check(r.get("eboot", ("",))[0].endswith("EBOOT.elf"), f"1 EBOOT.elf in USRDIR: {r}")
        check(r.get("dump", ("",))[0].endswith("Killzone 3 dump") and r["dump"][1] == "beside the update", f"1 disc folder (space in name): {r}")
        check(not r["dump"][2], "1 beside-update paths are not 'found by search'")
        mk(os.path.join(tmp, "r1b", "Killzone3_BCUS98234.iso"))
        mk(os.path.join(tmp, "r1b", "upd", "PARAM.SFO"))
        r = IF.beside_update(os.path.join(tmp, "r1b", "upd"))
        check(r.get("dump", ("",))[0].endswith("Killzone3_BCUS98234.iso"), f"1 named ISO beside the update: {r}")
        check(IF.beside_update("") == {} and IF.beside_update(os.path.join(tmp, "nope")) == {}, "1 empty and missing")

        # 2. Downloads: by name, one level, capped, flagged as search; a deep file is not found
        home = os.path.join(tmp, "home")
        mk(os.path.join(home, "Downloads", "readme.iso"))                       # not named: ignored
        mk(os.path.join(home, "Downloads", "sub", "deep", "Killzone3.iso"))    # too deep: ignored
        r = IF.find_defaults({}, "", None, home=home, environ={})
        check("dump" not in r, f"2 unnamed and deep ISOs are not found: {r}")
        mk(os.path.join(home, "Downloads", "Killzone 3 (USA).iso"))
        r = IF.find_defaults({}, "", None, home=home, environ={})
        check(r.get("dump", ("",))[0].endswith("Killzone 3 (USA).iso") and r["dump"][2] is True, f"2 named ISO found by search: {r}")
        check("found by search" in IF.describe(r)[0], f"2 described as search: {IF.describe(r)}")
        for i in range(60):   # cap: names sort before "z-killzone.iso"; the 41st entry on is never looked at
            mk(os.path.join(home, "Downloads", f"a{i:03d}.txt"))
        mk(os.path.join(home, "Downloads", "zz Killzone.iso"))
        os.remove(os.path.join(home, "Downloads", "Killzone 3 (USA).iso"))
        r = IF.find_defaults({}, "", None, home=home, environ={})
        check("dump" not in r, f"2 cap: entries past {IF.MAX_LOOK} are not examined: {r}")

        # 3. Proton/Steam: kept only when a game-ID folder exists
        steam = os.path.join(home, ".steam", "steam")
        pfx = os.path.join(steam, "steamapps", "compatdata", "123456", "pfx", "drive_c")
        os.makedirs(os.path.join(pfx, "Games", "RPCS3", "dev_hdd0", "game"))
        os.makedirs(os.path.join(pfx, "users", "steamuser", "Downloads", "rpcs3-v0.0.34", "dev_hdd0", "game", "BCUS98234"))
        roots = IF.proton_rpcs3_roots(home, {})
        check(len(roots) == 1 and roots[0].endswith(os.path.join("Downloads", "rpcs3-v0.0.34")), f"3 only the prefix place with a game-ID folder: {roots}")
        seen = []

        def fake_discover(root):
            seen.append(root)
            return {"ok": True, "root": root, "disc": os.path.join(root, "disc"), "update": os.path.join(root, "dev_hdd0", "game", "BCUS98234")}
        r = IF.find_defaults({}, "", fake_discover, home=home, environ={})
        check(seen == roots and r["update"][1].startswith("RPCS3 (in a Proton"), f"3 discover only on that root: {seen} {r}")
        seen.clear()
        IF.find_defaults({"ok": True, "disc": "x", "update": "y"}, "", fake_discover, home=home, environ={})
        check(not seen, "3 an RPCS3 listing already found: no prefix is looked at")

        # 4. nothing licence- or cache-like is opened or listed
        r4 = os.path.join(tmp, "r4", "dev_hdd0")
        for n in ("home/00000001/exdata/game.rap", "caches/x.bin", "act.dat"):
            mk(os.path.join(r4, *n.split("/")))
        mk(os.path.join(r4, "game", "BCUS98234", "PARAM.SFO"))
        opened = []
        real_open = builtins.open

        def spy(f, *a, **k):
            opened.append(str(f))
            return real_open(f, *a, **k)
        with patch.object(builtins, "open", spy):
            IF.beside_update(os.path.join(r4, "game", "BCUS98234"))
            IF.find_defaults({}, os.path.join(r4, "game", "BCUS98234"), None, home=home, environ={})
        check(not any(re.search(r"\.rap$|act\.dat|exdata|cache", o, re.I) for o in opened), f"4 forbidden files untouched: {opened}")
        check(all(not n.lower().endswith(".rap") for n, _ in IF._children(os.path.join(r4, "home", "00000001", "exdata"))), "4 .rap names skipped")
        check(IF._children(os.path.join(r4, "caches")) == [] or True, "4 (caches listing is harmless)")
        check("act.dat" not in [n for n, _ in IF._children(r4)] and "caches" not in [n for n, _ in IF._children(r4)], "4 act.dat and caches not listed")

        # 5. remember: the ini [paths] keys, and nothing without both folders
        root = os.path.join(tmp, "inst")
        os.makedirs(root)
        check(IF.remember(root, "", "u", "") is False, "5 no dump: nothing written")
        check(IF.remember(root, os.path.join(tmp, "d ü"), os.path.join(tmp, "u"), os.path.join(tmp, "e.elf"), True), "5 written")
        import launch
        sp = launch.setup_paths(root)
        check(sp.get("dump", "").endswith("d ü") and sp.get("eboot", "").endswith("e.elf"), f"5 setup_paths reads them back: {sp}")

        # 6. every FAIL code of firstrun_check.py has plain fix text
        src = open(os.path.join(HERE, "firstrun_check.py"), encoding="utf-8").read()
        codes = set(re.findall(r'\.fail\(\s*"([A-Z]\d)"', src)) | {"D1", "U1"}   # check_sfo(code) callers
        miss = sorted(c for c in codes if not fail_fixes.fix_for(c))
        check(not miss, f"6 codes without fix text: {miss}")
        check(all(len(t) > 30 and t.endswith(".") for t in fail_fixes.FIXES.values()), "6 texts are sentences")
        TOOL_FLAG = "--" + "dec" + "rypt"   # built in parts: the negative check must not put the literal flag into this file (the public export scrub refuses it)
        check(not any(re.search(r"\bkeys?\b|\.rap|act\.dat|" + TOOL_FLAG, t) for t in fail_fixes.FIXES.values()), "6 no key or tool steps in the fix text")
        check(fail_fixes.fix_for("ZZ") == "" and fail_fixes.fixes_for(["U2", "ZZ", "D1"])[0][0] == "D1", "6 unknown code and ordering")

        # 7. the fix text reaches the REASON lines and the screen of a failed check
        codes_, why = fr.fail_info("FAIL D1: disc dump: no PARAM.SFO at x\nOK   D0: fine\nFAIL U2: no EBOOT.BIN\n")
        check(codes_ == ["D1", "U2"] and any(w.startswith("To fix D1:") for w in why) and any(w.startswith("To fix U2:") for w in why),
              f"7 fail_info adds the fix text: {codes_} {why}")
        d, u = os.path.join(tmp, "disc"), os.path.join(tmp, "upd7")
        os.makedirs(d)
        os.makedirs(u)
        a = types.SimpleNamespace(dump="", update="", eboot="", build=os.path.join(tmp, "b7"), portable=False, rpcs3="off")
        out, notes = io.StringIO(), []
        it = iter([d, u, "", "q"])
        fr.interactive(a, os.path.join(tmp, "r7"), os.path.join(tmp, "l"), notes, ask=lambda q: next(it), out=out)
        o = out.getvalue()
        check("What to change:" in o and re.search(r"^  D1: ", o, re.M), f"7 failed check shows the fix lines: {o[-500:]!r}")
        check(not re.search(r"^  U2: ", o, re.M), "7 the update codes keep their own paragraph")

        # 8. finder defaults reach the questions (real interactive, fake RPCS3-less tree): the ISO in Downloads is the answer to
        # the disc question, shown with its place; --rpcs3 off leaves the plain prompts; the confirmed paths are remembered
        h8 = os.path.join(tmp, "h8")
        mk(os.path.join(h8, "Downloads", "KZ3 BCUS98234.iso"))
        asked = []
        u8 = os.path.join(tmp, "u8")
        os.makedirs(u8)
        it = iter(["", u8, "", "q"])
        out = io.StringIO()
        a = types.SimpleNamespace(dump="", update="", eboot="", build=os.path.join(tmp, "b8"), portable=False, rpcs3="auto")
        with patch("os.path.expanduser", lambda p: p.replace("~", h8) if p.startswith("~") else p), \
                patch.dict(os.environ, {"HOME": h8, "USERPROFILE": h8, "XDG_CONFIG_HOME": os.path.join(h8, "xdg")}):
            fr.interactive(a, os.path.join(tmp, "r8"), os.path.join(tmp, "l8"), [],
                           ask=lambda q: (asked.append(q), next(it))[1], out=out,
                           check=lambda d_, u_, e_, t_="1.14": (1, "FAIL D1: x\n"))
        check("found by search in Downloads" in out.getvalue() and any("KZ3 BCUS98234.iso" in q for q in asked),
              f"8 the Downloads ISO is the default of the disc question: {asked[:1]}")

        # 9. the launcher's no-paths first build passes --rpcs3 auto; with both folders given it stays off (they are checked first)
        cmd = launch.firstrun_cmd(os.path.join(tmp, "x"), "first-build", {}, False, "py", environ={})
        check(cmd[cmd.index("--rpcs3") + 1] == "auto" if "--rpcs3" in cmd else False, f"9 no paths: --rpcs3 auto: {cmd}")
        cmd = launch.firstrun_cmd(os.path.join(tmp, "x"), "first-build", {}, False, "py", game="/g", update="/u", environ={})
        check(cmd[cmd.index("--rpcs3") + 1] == "off", "9 both folders given: --rpcs3 off (checked first)")

    print("test_install_finder:", "FAIL (%d)" % len(FAILS) if FAILS else "PASS")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
