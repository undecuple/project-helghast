#!/usr/bin/env python3
"""Synthetic Linux tarball checks, including sort and mtime mutation controls."""
import contextlib
import io
import json
import os
from pathlib import Path
import tarfile
import tempfile
from unittest.mock import patch

import assemble_payload as ap
import pack_tar as pt
from test_assemble_payload import fake_repo, fake_so, put


def assert_archive(path, files):
    with tarfile.open(path) as archive:
        members = archive.getmembers()
        names = [m.name for m in members]
        assert names == sorted(names), "entry order"
        assert all(m.mtime == 0 for m in members), "mtime"
        assert all(m.uid == m.gid == 0 and m.uname == m.gname == "" for m in members), "owner"
        assert all(m.mode == (0o755 if m.isdir() or m.name.endswith("/project-helghast")
                             or m.name.endswith("/toolchain/test/bin/compiler") else 0o644)
                   for m in members), "mode"
        assert all(pt.safe_name(m.name) and (m.isfile() or m.isdir()) for m in members), "path/type"
        assert {m.name.removeprefix("project-helghast/") for m in members if m.isfile()} == set(files)
        assert all(archive.extractfile("project-helghast/" + rel).read() == p.read_bytes()
                   for rel, p in files.items()), "content"
        assert all(not m.pax_headers for m in members), "host metadata"


def run(args):
    with contextlib.redirect_stdout(io.StringIO()):
        return pt.main(args)


def main():
    with tempfile.TemporaryDirectory(prefix="kz3-tar-") as tmp:
        root = Path(tmp)
        repo, payload = root / "repo", root / "payload"
        fake_repo(repo)
        put(repo, "work/release/sdl3/libSDL3.so.0", fake_so())
        with contextlib.redirect_stdout(io.StringIO()):
            assert ap.main(["--repo", str(repo), "--out", str(payload), "--target", "linux"]) == 0
        # A synthetic compiler exercises canonical executable modes and the Linux toolchain ELF gate.
        compiler = bytearray(fake_so())
        compiler[16:18] = (2).to_bytes(2, "little")  # ET_EXEC, not a PIE/shared object
        put(payload, "toolchain/test/bin/compiler", bytes(compiler))
        manifest = json.loads((payload / "manifest.json").read_text())
        binary = payload / "toolchain/test/bin/compiler"
        manifest["files"].append({"path": "toolchain/test/bin/compiler", "size": binary.stat().st_size,
                                  "sha256": ap.sha256(binary), "executable": True})
        manifest["count"] += 1
        manifest["total_bytes"] += binary.stat().st_size
        (payload / "manifest.json").write_text(json.dumps(manifest))
        entries, listed = pt.verify(payload)
        one, two = root / "one.tar.xz", root / "two.tar.xz"
        assert run(["--payload", str(payload), "--out", str(one)]) == 0
        # Neither source mtimes nor source permissions may leak into the archive.
        for p in entries.values():
            os.utime(p, (1700000000, 1700000000))
            p.chmod(0o600)
        assert run(["--payload", str(payload), "--out", str(two)]) == 0
        assert one.read_bytes() == two.read_bytes(), "reproducible bytes"
        assert_archive(one, entries)
        assert one.with_suffix(".xz.sha256").read_text() == f"{ap.sha256(one)}  one.tar.xz\n"
        # Mutation controls exercise the same oracle used for the real archive.
        for mutation, replacement in (("sorted", lambda x: sorted(x, reverse=True)), ("FIXED_MTIME", 1)):
            bad = root / (mutation + ".tar.xz")
            with patch.object(pt, mutation, replacement, create=True):
                pt.write_tar(bad, "project-helghast", entries, listed)
            try:
                assert_archive(bad, entries)
            except AssertionError as e:
                assert str(e) == ("entry order" if mutation == "sorted" else "mtime")
            else:
                raise AssertionError(f"{mutation} control did not fail")
        print("ok reproducibility, sorted order, metadata, contents, sort/mtime negative controls")
        refused = root / "refused.tar.xz"
        args = ["--payload", str(payload), "--out", str(refused)]
        for directory in (False, True):
            link = payload / "link"
            link.symlink_to(repo if directory else binary, target_is_directory=directory)
            assert run(args) == 1 and not refused.exists(), "symlink refused"
            link.unlink()
        if hasattr(os, "mkfifo"):
            os.mkfifo(payload / "fifo")
            assert run(args) == 1 and not refused.exists(), "special file refused"
            (payload / "fifo").unlink()
            print("ok FIFO refused")
        else:
            print("skip FIFO refusal: os.mkfifo unavailable")
        raw = (payload / "manifest.json").read_bytes()
        for name in ("/absolute", "../escape", "a/../../escape", "C:/absolute", "a\\b", "a//b"):
            man = json.loads(raw)
            man["files"][0]["path"] = name
            (payload / "manifest.json").write_text(json.dumps(man))
            assert run(args) == 1 and not refused.exists(), f"unsafe path {name} refused"
        (payload / "manifest.json").write_bytes(raw)
        for top in ("/absolute", "..", "a/b"):
            try:
                pt.write_tar(refused, top, entries, listed)
            except ValueError:
                pass
            else:
                raise AssertionError("unsafe top accepted")
        victim = payload / "README.md"
        old = victim.read_bytes()
        victim.write_bytes(old + b"tampered")
        assert run(args) == 1 and not refused.exists(), "tamper refused"
        victim.write_bytes(old)
        put(payload, "extra", "extra")
        assert run(args) == 1 and not refused.exists(), "unlisted refused"
        (payload / "extra").unlink()
        assert run(["--payload", str(payload), "--out", str(one)]) == 1, "overwrite refused"
        assert run(["--payload", str(payload), "--out", str(one), "--replace"]) == 0
        print("ok symlinks, absolute/traversal paths, tamper, file set, overwrite")
    print("pack_tar: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
