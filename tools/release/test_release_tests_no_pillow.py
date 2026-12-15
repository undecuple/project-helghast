#!/usr/bin/env python3
"""The Windows release job runs every tools/release/test_*.py on a runner with a bare Python (no Pillow, no fetched
fonts; the fonts step comes later). A test that needs them must print SKIP and exit 0, not crash on import. This runs
each Pillow-using release test with PIL blocked and expects exit 0 plus a SKIP line (the 2026-12-14 run 49419041239
failed on test_hub_art.py's top-level `from PIL import ...`). Exit 0 = PASS.

    python3 tools/release/test_release_tests_no_pillow.py
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
fails = []
BLOCK = "import sys, runpy; sys.modules['PIL'] = None; sys.argv = [sys.argv[1]]; runpy.run_path(sys.argv[0], run_name='__main__')"

tests = sorted(f for f in os.listdir(HERE) if re.fullmatch(r"test_.*\.py", f) and f != os.path.basename(__file__))
# a real import line only: a bare "PIL" also matches CMAKE_C_COMPILER in test_cmake_path_chars.py
IMPORT_PIL = re.compile(r"^\s*(from|import)\s+PIL\b", re.M)
users = [f for f in tests if IMPORT_PIL.search(open(os.path.join(HERE, f), encoding="utf-8").read())]
print(f"Pillow-using release tests: {users}")
if "test_hub_art.py" not in users:
    fails.append("test_hub_art.py not found as a Pillow user (the scan is stale)")
for f in users:
    r = subprocess.run([sys.executable, "-c", BLOCK, os.path.join(HERE, f)], capture_output=True, text=True,
                       cwd=HERE, env={**os.environ, "PYTHONPATH": HERE})
    ok = r.returncode == 0 and "SKIP" in (r.stdout + r.stderr)
    print(("ok   " if ok else "FAIL ") + f"{f}: exit {r.returncode}, SKIP without Pillow")
    if not ok:
        fails.append(f)
        print((r.stdout + r.stderr)[-600:])
sys.exit(1 if fails else 0)
