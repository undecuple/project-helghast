#!/usr/bin/env python3
"""Syntax-check the patched runtime library with the Windows x64 first-run compiler and CMake flags."""
import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from firstrun import RELEASE_FLAGS

ROOT = Path(__file__).resolve().parents[2]
RUNTIME_OBJECTS = "ps3recomp_sdk/CMakeFiles/ps3recomp_runtime.dir/"


def check(args, scratch):
    ninja = shutil.which(args.ninja)
    if ninja is None:
        raise ValueError(f"Ninja executable not found: {args.ninja}")
    # Configure the normal project so runtime definitions, header paths, and source selection stay in sync.
    # CMake requires a lift to configure the executable, but neither placeholder is used by the runtime library.
    lift = scratch / "recomp"
    lift.mkdir()
    (lift / "ppu_recomp.h").touch()
    (lift / "fixture.c").touch()
    obj = scratch / "obj"
    configure = [
        args.cmake, "-S", str(ROOT / "port" / "kz3"), "-B", str(obj), "-G", "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={Path(ninja).resolve().as_posix()}",
        f"-DCMAKE_TOOLCHAIN_FILE={(ROOT / 'cmake' / 'llvm-mingw.cmake').as_posix()}",
        f"-DLLVM_MINGW_ROOT={args.llvm_mingw.resolve().as_posix()}",
        f"-DPS3RECOMP_DIR={args.patched.resolve().as_posix()}", f"-DRECOMP_DIR={lift.as_posix()}",
        f"-DPython3_EXECUTABLE={Path(sys.executable).as_posix()}",
        "-DKZ3_WITH_SPU=OFF", "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_C_FLAGS_RELEASE={RELEASE_FLAGS}", f"-DCMAKE_CXX_FLAGS_RELEASE={RELEASE_FLAGS}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    subprocess.run(configure, check=True)
    commands = json.loads((obj / "compile_commands.json").read_text(encoding="utf-8"))
    runtime = [entry for entry in commands if RUNTIME_OBJECTS in entry.get("output", "").replace("\\", "/")]
    if not runtime:
        raise ValueError("CMake produced no compile commands for ps3recomp_runtime")
    for entry in runtime:
        # Keep CMake's native quoting on Windows. On POSIX, split into argv without using a shell.
        command = entry["command"] + " -fsyntax-only"
        result = subprocess.run(command if os.name == "nt" else shlex.split(command), cwd=entry["directory"],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        if result.returncode:
            print(f"Clang syntax check failed for {entry['file']}", file=sys.stderr)
            print(result.stdout, end="", file=sys.stderr)
            return 1
    print(f"Clang syntax check passed for {len(runtime)} ps3recomp_runtime translation units")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llvm-mingw", required=True, type=Path)
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--ninja", default="ninja")
    parser.add_argument("--patched", type=Path, default=ROOT / "work" / "ps3recomp-patched")
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="helghast-syntax-") as tmp:
            return check(args, Path(tmp))
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print(f"Runtime syntax check: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
