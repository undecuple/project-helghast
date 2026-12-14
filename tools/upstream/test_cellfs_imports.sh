#!/usr/bin/env bash
# Focused test, first for patch 3002 (the cellFs imports KZ3 needs). ps3recomp v0.15.0 absorbed 3002 (PR #257/#258),
# so it now runs test_cellfs_imports.cpp against upstream (third_party/ps3recomp) and the full patched tree.
#   nix develop .#re --command tools/sandbox.sh -- tools/upstream/test_cellfs_imports.sh
# Expected: both PASS (v0.13.0 without 3002 FAILed: handlers missing). ppu_fs.cpp needs the generated ppu_recomp.h
# (ppu_context), so it uses work/recomp from the PPU lift, or tools/upstream/stub (the lifter's generic preamble)
# where there is no lift (public CI). Exit 1 unless both PASS.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
O="$ROOT/work/upstream-tests"; mkdir -p "$O"
RH="$ROOT/work/recomp"
if [[ ! -f "$RH/ppu_recomp.h" ]]; then   # KZ3_REQUIRE_DATA=1 (the remote precheck): the stub header is a different, weaker check than the local one
  [[ "${KZ3_REQUIRE_DATA:-0}" == 1 ]] && { echo "SKIP: KZ3_REQUIRE_DATA=1 and no work/recomp/ppu_recomp.h"; exit 77; }
  RH="$ROOT/tools/upstream/stub"
fi
verdict=0
# The compile below filters its output to "error" lines: a missing compiler ("command not found") printed nothing and the run ended in
# "No such file or directory" at the missing binary (stack_merge trial 2026-12-08, run from a shell without the dev environment).
command -v g++ >/dev/null 2>&1 || { echo "FAIL: g++ is not on PATH (run this in nix develop .#re, or the stack merge from it)"; exit 1; }
# Control (once, from the real run): the same script with no compiler on PATH must fail at once and say so, not at the missing binary.
if [[ "${KZ3_CELLFS_NOCC:-0}" != 1 ]]; then
  empty="$(mktemp -d)"; trap 'rm -rf "$empty"' EXIT
  for b in bash dirname mkdir rm; do p="$(command -v "$b")" && [[ "$p" == /* ]] && ln -s "$p" "$empty/$b"; done
  cout="$(KZ3_CELLFS_NOCC=1 PATH="$empty" "$(command -v bash)" "$0" 2>&1)"; crc=$?
  [[ $crc -ne 0 && "$cout" == *"g++ is not on PATH"* ]] || { echo "FAIL: no-compiler control (rc=$crc): $cout"; exit 1; }
fi
for t in "upstream:$ROOT/third_party/ps3recomp" "full-series:$ROOT/work/ps3recomp-patched"; do
  name="${t%%:*}" tree="${t#*:}"
  rm -f "$O/t_fs_$name"
  (cd "$tree" && g++ -std=gnu++17 -w -I . -I include -I runtime -I runtime/ppu -I runtime/memory -I "$RH" \
     -I libs -o "$O/t_fs_$name" "$ROOT/tools/upstream/test_cellfs_imports.cpp" 2>&1 | grep -m5 "error" )
  [[ -x "$O/t_fs_$name" ]] || { echo "FAIL: $name did not compile (no $O/t_fs_$name; first errors above)"; verdict=1; continue; }
  echo "== $name"; out="$("$O/t_fs_$name" 2>&1)"; tail -7 <<<"$out"
  last="$(tail -n1 <<<"$out")"
  [[ "$last" == *PASS* ]] || { echo "want PASS on $name"; verdict=1; }
done
exit $verdict
