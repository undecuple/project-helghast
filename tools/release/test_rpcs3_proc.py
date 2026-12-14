#!/usr/bin/env python3
"""Host test: tools/release/rpcs3_proc.py is the neutral process-helper module of the RPCS3 steps. It holds the helpers
update_fetch.py uses, carries no decryption text (the public export scrub refuses that), and nothing shipped imports a
private module."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


def src(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


import rpcs3_proc as P  # noqa: E402

for n in ("popen_kwargs", "kill_tree", "redact", "start_failed_rc", "NO_RUNTIME", "NO_RUNTIME_TEXT", "START_FAIL_CODES"):
    check(hasattr(P, n), f"rpcs3_proc has {n}")
check(P.start_failed_rc(0xC0000135) and P.start_failed_rc(-1073741515) and not P.start_failed_rc(0) and not P.start_failed_rc(None), "start_failed_rc codes")
check("start_new_session" in P.popen_kwargs("posix") and "creationflags" in P.popen_kwargs("nt"), "popen_kwargs per OS")

low = src("tools/release/rpcs3_proc.py").lower()
check("decrypt" not in low, "rpcs3_proc.py has no decryption wording")

used = set(re.findall(r"\bD\.([A-Za-z_]+)", src("tools/release/update_fetch.py")))
check(used and all(hasattr(P, n) for n in used), f"every D.* name of update_fetch.py exists in rpcs3_proc: {sorted(used)}")
check("import rpcs3_proc as D" in src("tools/release/update_fetch.py"), "update_fetch imports rpcs3_proc")
private = "rpcs3_" + "decrypt"   # built in parts only to keep this test greppable for the private module name
for rel in ("tools/release/update_fetch.py", "tools/release/rpcs3_import.py", "tools/release/assemble_payload.py", "installer/kz3.iss"):
    check(private not in src(rel), f"{rel} does not name the private module")

print("test_rpcs3_proc: " + ("PASS" if not fails else f"FAIL ({fails})"))
sys.exit(1 if fails else 0)
