#!/usr/bin/env python3
"""Copy identity of tools/release/firstrun_result.py, shared with the Killzone 2 port: its sha256 (line endings
normalised to LF) is pinned here, and the KZ2 repo pins the same value, so an edit on one side only fails a test.
Change the module on both sides, then update PINNED in both tests together.

    python3 tools/release/test_firstrun_result_copy.py
"""
import hashlib
import os
import sys

PINNED = "15e09c67d22633ed1a6673f672cd9f5acd0135313ce6c18674c1ab7489113709"


def main():
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), "firstrun_result.py")
    got = hashlib.sha256(open(p, "rb").read().replace(b"\r\n", b"\n")).hexdigest()
    if got != PINNED:
        print(f"FAIL firstrun_result.py sha256 {got} != pinned {PINNED}: the copy shared with KZ2 was edited on one side")
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
