#!/usr/bin/env python3
"""Verify an assembled Linux payload and pack a reproducible tar.xz.

    pack_tar.py --payload DIR --out FILE.tar.xz [--top project-helghast] [--replace]

Standard library only. Sorted POSIX entries, epoch mtimes, uid/gid zero,
empty owner names, directories/executables 0755 and other files 0644.
Compression is reproducible with the same Python/liblzma. Symlinks, special
files, unsafe member names and payload/manifest mismatches are refused.
"""
import argparse
import json
import os
from pathlib import Path
import stat
import sys
import tarfile

import assemble_payload as ap

FIXED_MTIME = 0
REQUIRED = {"project-helghast", "manifest.json", "VERSION.txt",
            "runtime/libSDL3.so.0", "licenses/SDL3-LICENSE.txt",
            "fonts/Rajdhani-Medium.ttf", "fonts/Rajdhani-Bold.ttf", "licenses/Rajdhani-OFL.txt",
            "fonts/NotoSans-Regular.ttf", "licenses/NotoSans-OFL.txt", "lang/port_ui.tsv"}


def safe_name(name):
    return (isinstance(name, str) and bool(name) and not name.startswith("/")
            and "\\" not in name and ":" not in name and "\0" not in name
            and all(p not in ("", ".", "..") for p in name.split("/")))


def verify(payload):
    root = Path(payload)
    if root.is_symlink() or not root.is_dir():
        raise ValueError("payload must be a real directory")
    entries = {}
    for d, dirs, files in os.walk(root, followlinks=False):
        for name in dirs + files:
            p = Path(d) / name
            rel = p.relative_to(root).as_posix()
            mode = p.lstat().st_mode
            if not safe_name(rel) or not (stat.S_ISDIR(mode) or stat.S_ISREG(mode)):
                raise ValueError(f"{rel}: unsafe path, symlink or special file")
            if stat.S_ISREG(mode):
                entries[rel] = p
    if not REQUIRED <= entries.keys():
        raise ValueError(f"missing required files: {sorted(REQUIRED - entries.keys())}")
    man = json.loads(entries["manifest.json"].read_text(encoding="utf-8"))
    listed = {}
    for e in man["files"]:
        rel = e["path"]
        if not safe_name(rel) or rel in listed or rel in ("manifest.json", "VERSION.txt"):
            raise ValueError("unsafe or duplicate manifest path")
        listed[rel] = e
    if set(entries) != set(listed) | {"manifest.json", "VERSION.txt"}:
        raise ValueError("file set differs from manifest")
    if man["count"] != len(listed) or man["total_bytes"] != sum(e["size"] for e in listed.values()):
        raise ValueError("manifest count or total differs")
    if entries["VERSION.txt"].read_text(encoding="utf-8") != man["version"] + "\n":
        raise ValueError("VERSION.txt differs from manifest")
    for rel, p in entries.items():
        if rel in listed:
            e = listed[rel]
            if p.stat().st_size != e["size"] or ap.sha256(p) != e["sha256"]:
                raise ValueError(f"{rel}: size or SHA-256 differs")
        if rel.startswith("toolchain/"):
            bad = ap.scrub_toolchain_file(p, rel, target="linux")
        else:
            bad = ap.scrub_ship(p, rel)
        if bad:
            raise ValueError(f"{rel}: {', '.join(bad)}")
    return entries, listed


def write_tar(out, top, entries, listed):
    if not safe_name(top) or "/" in top:
        raise ValueError("top must be one safe folder name")
    members = {top: None}
    for rel, p in entries.items():
        if not safe_name(rel):
            raise ValueError("unsafe archive path")
        name = f"{top}/{rel}"
        members[name] = p
        parent = name.rsplit("/", 1)[0]
        while parent != top:
            members[parent] = None
            parent = parent.rsplit("/", 1)[0]
    part = str(out) + ".partial"
    with tarfile.open(part, "w:xz", format=tarfile.USTAR_FORMAT, preset=9) as archive:
        for name in sorted(members):
            p = members[name]
            info = tarfile.TarInfo(name)
            info.mtime = FIXED_MTIME
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            rel = name[len(top) + 1:]
            executable = listed.get(rel, {}).get("executable", False)
            info.mode = 0o755 if p is None or executable else 0o644
            if p is None:
                info.type = tarfile.DIRTYPE
                archive.addfile(info)
            else:
                info.size = p.stat().st_size
                with p.open("rb") as f:
                    archive.addfile(info, f)
    os.replace(part, out)
    digest = ap.sha256(out)
    Path(str(out) + ".sha256").write_text(f"{digest}  {Path(out).name}\n", encoding="utf-8")
    return digest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--payload", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--top", default="project-helghast")
    parser.add_argument("--replace", action="store_true")
    a = parser.parse_args(argv)
    if not a.out.endswith(".tar.xz") or not safe_name(a.top) or "/" in a.top:
        parser.error("--out must end in .tar.xz; --top must be one safe folder name")
    try:
        dest = Path(a.out).absolute()
        root = Path(a.payload).absolute()
        if dest.resolve().is_relative_to(root.resolve()):
            raise ValueError("archive must be outside payload")
        if any(p.is_symlink() for p in (dest, Path(str(dest) + ".partial"), Path(str(dest) + ".sha256"))):
            raise ValueError("output symlink")
        if not a.replace and any(p.exists() for p in (dest, Path(str(dest) + ".partial"), Path(str(dest) + ".sha256"))):
            raise ValueError("output exists (use --replace)")
        entries, listed = verify(root)
        dest.parent.mkdir(parents=True, exist_ok=True)
        digest = write_tar(dest, a.top, entries, listed)
    except (OSError, ValueError, KeyError, TypeError, tarfile.TarError) as e:
        print(f"tar refused: {e}")
        return 1
    print(f"wrote {dest.name}: {len(entries)} files, sha256 {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
