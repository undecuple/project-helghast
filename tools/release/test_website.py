#!/usr/bin/env python3
"""Host test for tools/release/website.py on a small fixture (no game data, no work/): the page is generated, --check
passes on a fresh page and fails on a stale page, a missing style.css, a README status line that disagrees with the
headline and a chosen screenshot that is missing; the Godot port's status rows, the source line and the one block on the
earlier Windows build (frozen) are there, and the frozen build's platform marks and Proton button are not; each chosen
screenshot becomes one viewer tile, a missing one is refused and an empty list leaves the Screens note; Markdown in a note is escaped and links become GitHub URLs; the Discussions feed is
filtered and escaped; the lint refuses scripts, event handlers and outside resources other than Google Fonts.
Exit 0 = PASS.

    python3 tools/release/test_website.py
"""
import contextlib
import io
import json
import os
import pathlib
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import discussions_feed  # noqa: E402
import website  # noqa: E402

README = "# Project Helghast\n\n**Status: {}.** Version <!-- version -->0.0.1<!-- /version -->.\n"


def fixture(root, status=None, shot_file=None, shots=True):
    (root / "public/site").mkdir(parents=True)
    for f in ("style.css", "site.js", "plain.css"):
        (root / "public/site" / f).write_text("body{}\n")
    (root / "public/README.md").write_text(README.format(status or website.HEADLINE.lower()))
    (root / website.SHOTS_DIR).mkdir(parents=True)
    for i, (name, *_rest) in enumerate(website.SHOTS if shots else ()):   # the public copies of the chosen shots
        (root / website.SHOTS_DIR / f"2026122{i}-000000Z_{name}.webp").write_bytes(b"webp")
    if shot_file:
        (root / website.SHOTS_DIR / shot_file).write_bytes(b"png")


def run(*args):
    err = io.StringIO()
    with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
        rc = website.main(list(args))
    return rc, err.getvalue()


def main():
    fails = []

    def expect(cond, what):
        if not cond:
            fails.append(what)

    with tempfile.TemporaryDirectory() as t:
        root = pathlib.Path(t) / "ok"
        fixture(root)
        expect(run("--root", str(root), "--check")[0] == 1, "check passes with no page")
        expect(run("--root", str(root))[0] == 0, "generate fails")
        rc, err = run("--root", str(root), "--check")
        expect(rc == 0, f"check fails on a fresh page: {err}")
        page = (root / website.PAGE).read_text()
        plain = (root / "public/site" / website.PLAIN).read_text()
        top = page.split('id="shots"', 1)[0]
        expect(website.esc(website.WHAT) in top and f"<strong>{website.HEADLINE}</strong>" in top
               and "your own copy of the game" in top and website.esc(website.SOURCE_NOTE) in top
               and top.count('<a class="btn') == 2 and 'href="#status"' in top,
               "home section (what, status, own copy, source line, two buttons)")
        expect("static recompilation" not in website.WHAT and "static recompilation" not in website.DESC
               and "Godot" in website.DESC, "the description lines name the frozen build's method")
        for state, feature, _note in website.STATUS_ROWS:
            expect(website.esc(feature) in page, f"status row '{feature}' missing")
        expect(page.count('<li class="row">') == len(website.STATUS_ROWS)
               and page.count('class="thumb tb-ok"') == sum(r[0] == "works" for r in website.STATUS_ROWS)
               and page.count('class="thumb tb-no"') == sum(r[0] == "not yet" for r in website.STATUS_ROWS)
               and f"as of {website.AS_OF}" in page, "status rows by state, with the as-of date")
        expect(page.count("Earlier Windows build (frozen)") == 1 and f"releases/tag/v{website.names.VERSION}" in page
               and "no more releases, fixes or features" in page and f"{website.REPO}/issues/91" in page
               and "Issues stay open" in page
               and all(f'{website.REPO}/blob/main/{p}"' in page for _t, p in website.FROZEN_DOCS),
               "one frozen-build block with the release and its docs")
        expect(not any(x in page for x in ("<b>Proton</b>", "<b>D3D12</b>", "<b>Windows</b>", "<b>NVIDIA</b>", "b-proton"))
               and "<b>Godot</b>" in page, "frozen-build marks or the Proton button on the page")
        expect(page.count('<figure class="tile" id="shot-') == len(website.SHOTS) > 0
               and page.count('class="shot" href="../docs/screenshots/') == len(website.SHOTS)
               and page.count('data-group="screens"') == 1 and page.count('class="sticker new">New<') == 1
               and "render-path probe, not the running game" in page and "No screenshots" not in page,
               "one gallery group, one viewer link per chosen screenshot, one New sticker, the probe line")
        expect('<header id="head">' in page and page.count('<span class="emblem"') == 1
               and page.count('<li><a href="#') == 9 and 'href="plain.html"' in page and 'src="site.js"' in page
               and 'id="legal" class="sec"' in page and 'class="legend"' in page and 'class="sticker wip">WIP<' in page,
               "logo block with one emblem, nine menu entries, plain-page link, script, legal section, controls legend")
        expect(page.count('class="b88 ') == len(website.BUTTONS) == 7 and "<span>made with</span> <b>ps3recomp</b>" in page
               and all(f'href="{b[3]}"' in page for b in website.BUTTONS), "seven buttons with their links")
        expect('href="#discussions"' in page and 'id="community"' in page and page.count('id="discussions"') == 1
               and f'href="{website.DISC_GENERAL}">Start a discussion' in page and 'class="feed"' not in page
               and 'class="news ann"' not in page and "Join the discussion" in page,
               "Discussions tab and community box with static links only")
        expect(f'href="{website.LOOM}"' in page and "Rajdhani" in page and "Rajdhani" not in plain
               and plain.count('class="sec"') == 9, "Loom link, fonts note on the index page only, plain page sections")
        expect(not website.lint(page) and not website.lint(plain), f"lint on the generated pages: {website.lint(page)}")
        (root / website.PAGE).write_text(page + "x")
        expect(run("--root", str(root), "--check")[0] == 1, "stale page passes")

        root = pathlib.Path(t) / "nocopy"
        fixture(root, shots=False)
        rc, err = run("--root", str(root))
        expect(rc == 1 and website.SHOTS[0][0] in err, "a chosen screenshot missing from the public collection passes")

        root = pathlib.Path(t) / "readme"
        fixture(root, status="partly playable")
        rc, err = run("--root", str(root))
        expect(rc == 1 and "status line" in err, "a README status line that disagrees passes")
        root = pathlib.Path(t) / "nocss"
        fixture(root)
        run("--root", str(root))
        (root / "public/site/style.css").unlink()
        expect(run("--root", str(root), "--check")[0] == 1, "missing style.css passes")

        # a chosen screenshot: one tile linked to the public collection, with its date and the New sticker
        saved = website.SHOTS
        try:
            website.SHOTS = (("kz3-test-shot", "Test", "A test <caption>"),)
            root = pathlib.Path(t) / "shot"
            fixture(root, shot_file="20261221-120000Z_kz3-test-shot.png")
            expect(run("--root", str(root))[0] == 0, "generate with a screenshot fails")
            pg = (root / website.PAGE).read_text()
            expect(pg.count('<figure class="tile" id="shot-1">') == 1
                   and pg.count('class="shot" href="../docs/screenshots/20261221-120000Z_kz3-test-shot.png"') == 1
                   and "21.12.2026" in pg and pg.count('class="sticker new">New<') == 1 and "A test &lt;caption&gt;" in pg
                   and "No screenshots" not in pg, "screenshot tile, date, sticker or escaping wrong")
            root = pathlib.Path(t) / "noshot"
            fixture(root, shots=False)
            rc, err = run("--root", str(root))
            expect(rc == 1 and "kz3-test-shot" in err, "a missing screenshot passes")
            website.SHOTS = ()   # no chosen screenshot: the Screens section stays, empty, with its note
            root = pathlib.Path(t) / "empty"
            fixture(root)
            expect(run("--root", str(root))[0] == 0, "generate with no screenshot fails")
            pg = (root / website.PAGE).read_text()
            expect('id="shots"' in pg and '<figure class="tile"' not in pg and "No screenshots of the Godot port" in pg,
                   "empty Screens section")
        finally:
            website.SHOTS = saved

    # inline Markdown in a note: escaped, links to the repository, decision references dropped
    got = website.inline("see [notes](docs/x.md) `c` **b** (D4) <script>x</script>")
    expect(f'<a href="{website.REPO}/blob/main/docs/x.md">notes</a>' in got and "<code>c</code>" in got
           and "<strong>b</strong>" in got and "(D4)" not in got and "&lt;script&gt;" in got, f"inline wrong: {got}")

    # Discussions feed: fixture snapshot with a <script> title, a non-allowlisted category, a foreign URL, a bad login
    # and a long title; the page escapes, filters and caps; no token / unreadable snapshot = static page, rc 0.
    U = website.REPO + "/discussions/"
    snap = {"items": [
        {"title": "Release <script>alert(1)</script> notes", "category": "Announcements", "author": website.names.OWNER,
         "created": "2026-10-16T10:00:00Z", "replies": 3, "url": U + "1"},
        {"title": "Secret chat", "category": "Off topic", "author": "bob", "created": "2026-10-15", "replies": 1, "url": U + "2"},
        {"title": "My run", "category": "Show and tell", "author": "al<b>", "created": "2026-10-15", "replies": 0, "url": U + "3"},
        {"title": "Evil link", "category": "Show and tell", "author": "eve", "created": "2026-10-15", "replies": 0,
         "url": "https://example.com/discussions/4"},
        {"title": "Nice " + "x" * 300, "category": "General", "author": "carol", "created": "2026-10-14", "replies": 1,
         "url": U + "5", "body": "SECRETBODY", "avatar": "https://example.com/a.png"},
        {"title": "Community post", "category": "Announcements", "author": "dave", "created": "2026-10-13", "replies": 2, "url": U + "6"},
        {"title": "Please port Game X", "category": "Game Requests", "author": "erin", "created": "2026-10-12", "replies": 0, "url": U + "7"},
        {"title": "Hostile <img src=x> \"q\"", "category": "General", "author": "fay", "created": "2026-10-11", "replies": 1, "url": U + "8"},
    ]}
    with tempfile.TemporaryDirectory() as t:
        root = pathlib.Path(t) / "feed"
        fixture(root)
        sp = pathlib.Path(t) / "snap.json"
        sp.write_text(json.dumps(snap))
        out = pathlib.Path(t) / "out" / "index.html"
        expect(run("--root", str(root), "--feed", str(sp))[0] == 1, "--feed without --out passes")
        rc, err = run("--root", str(root), "--feed", str(sp), "--out", str(out))
        expect(rc == 0, f"feed render fails: {err}")
        pg = out.read_text()
        expect("<script>" not in pg and "Release &lt;script&gt;alert(1)&lt;/script&gt; notes" in pg, "feed title not escaped")
        expect("Secret chat" not in pg and "al&lt;b&gt;" not in pg and "example.com" not in pg
               and "SECRETBODY" not in pg and "Evil link" not in pg and "My run" not in pg and "<img src=x" not in pg
               and "Hostile &lt;img src=x&gt; &quot;q&quot;" in pg, "category/login/URL filter or body/avatar leak")
        expect(pg.count('class="news ann"') == 1 and f'href="{U}1"' in pg and "3 comments" in pg,
               "only the owner's Announcements become news entries (with count and Discuss link)")
        expect(f'href="{U}5"' in pg and ("x" * 100) not in pg and "…" in pg and "carol · 2026-10-14 · 1 reply" in pg,
               "box row missing, title not capped, or reply wording wrong")
        expect("dave · 2026-10-13 · 2 replies" in pg and "Join the discussion" in pg, "community announcement row / join link")
        board = pg.split('id="discussions"', 1)[1].split("</article>", 1)[0]
        expect("Latest in General" in board and "<h4>Game requests</h4>" in board and f'href="{U}7"' in board
               and f'href="{U}8"' in board and "erin · 2026-10-12 · 0 replies" in board and "carol · 2026-10-14 · 1 reply" in board
               and "Start a discussion" in board and "All discussions" in board and f'href="{U}1"' not in board
               and "avatar" not in board and "<img" not in board and "<script" not in board,
               "board: General and Game Requests rows with author/date/count, links, no Announcements rows, no image or script")
        expect(not website.lint(pg), f"lint on the feed page: {website.lint(pg)}")
        expect(run("--root", str(root), "--feed", str(pathlib.Path(t) / "missing.json"), "--out", str(out))[0] == 0
               and 'class="feed"' not in out.read_text() and "Join the discussion" in out.read_text(), "missing snapshot not static")
        sp.write_text("not json")
        expect(run("--root", str(root), "--feed", str(sp), "--out", str(out))[0] == 0
               and 'class="feed"' not in out.read_text(), "broken snapshot not static")
        # the fetcher: no token -> nothing written, rc 0; network failure -> same; GraphQL answer -> filtered snapshot
        wr = pathlib.Path(t) / "w.json"
        errb = io.StringIO()
        with contextlib.redirect_stderr(errb), contextlib.redirect_stdout(io.StringIO()):
            rc1 = discussions_feed.main([str(wr)], environ={})

            def boom(*a, **k):
                raise OSError("offline")
            rc2 = discussions_feed.main([str(wr)], environ={"GITHUB_TOKEN": "tok-SECRET"}, opener=boom)
        expect(rc1 == 0 and rc2 == 0 and not wr.exists(), "fetcher writes without token / network")
        expect("tok-SECRET" not in errb.getvalue(), "token printed")

        class Resp:
            def __enter__(self): return self
            def __exit__(self, *a): return False
            def read(self):
                nodes = [{"title": i["title"], "url": i["url"], "createdAt": i["created"], "category": {"name": i["category"]},
                          "author": {"login": i["author"]}, "comments": {"totalCount": i["replies"]}} for i in snap["items"]]
                return json.dumps({"data": {"repository": {"discussions": {"nodes": nodes}}}}).encode()
        sent = {}

        def ok(req, timeout=0):
            sent["auth"] = req.get_header("Authorization")
            return Resp()
        with contextlib.redirect_stdout(io.StringIO()):
            rc3 = discussions_feed.main([str(wr)], environ={"GITHUB_TOKEN": "tok-SECRET"}, opener=ok)
        saved = wr.read_text()
        expect(rc3 == 0 and sent.get("auth") == "Bearer tok-SECRET" and "tok-SECRET" not in saved and "SECRETBODY" not in saved
               and len(json.loads(saved)["items"]) == 5 and "Secret chat" not in saved, "fetcher snapshot wrong or leaks the token")

    # per-category caps: a flood of Announcements does not crowd out General; categories outside the four are dropped
    flood = [{"title": f"A{k}", "category": "Announcements", "author": "x", "created": f"2026-10-{20 + k % 9:02d}",
              "replies": 0, "url": U + str(100 + k)} for k in range(40)]
    flood.append({"title": "G", "category": "General", "author": "x", "created": "2020-01-01", "replies": 0, "url": U + "999"})
    flood.append({"title": "Ideas", "category": "Ideas", "author": "x", "created": "2026-10-30", "replies": 0, "url": U + "998"})
    kept = discussions_feed.clean_items(flood)
    expect(sum(i["category"] == "Announcements" for i in kept) == 5 and any(i["category"] == "General" for i in kept)
           and not any(i["category"] == "Ideas" for i in kept) and discussions_feed.CATEGORIES == ("Announcements", "Game Requests", "General", "Q&A"),
           "per-category caps keep General, allowlist is the four categories")

    for bad in ('<script src="a.js">x()</script>', '<script>x()</script>', '<script src="https://cdn.example/a.js"></script>', '<img src="x.png" onerror="x()">', '<a href="javascript:x()">a</a>',
                '<img src="https://example.com/a.png">', '<link rel="stylesheet" href="https://cdn.example/x.css">',
                '<link href="https://fonts.googleapis.com.evil.example/x">', '<img src="file:///C:/a.png">'):
        expect(website.lint(bad), f"lint misses {bad}")
    for good in ('<script src="site.js"></script>', '<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=X">',
                 '<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>', '<img src="../docs/a.png">',
                 f'<a href="{website.REPO}/issues">issues</a>'):
        expect(not website.lint(good), f"lint refuses {good}")

    if fails:
        print("FAIL test_website:\n  - " + "\n  - ".join(fails))
        return 1
    print("PASS test_website (generate, check, negative controls, status rows, frozen-build block, screenshot tile, "
          "lint refusals and allowances, Discussions feed + fallback)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
