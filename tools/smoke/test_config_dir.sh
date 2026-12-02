#!/usr/bin/env bash
# Host test for KZ3_CONFIG_DIR (port/kz3/kz3_config_dir.h): the four scenarios of tools/smoke/test_config_dir.c, then a
# source check that no settings path is built outside the header any more (negative control: the check fails on a
# sample that still has the old pattern). No game data, no GPU.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_config_dir.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
O="$ROOT/build/smoke-host/config_dir/$$"; mkdir -p "$O"   # fresh folder per run
cc -std=gnu11 -O1 -Wall -Wextra -o "$O/t" "$ROOT/tools/smoke/test_config_dir.c"
fail=0
run() { # NAME ROOTDIR ENV...
  local name="$1" d="$2"; shift 2
  mkdir -p "$d"
  echo "== $name"
  ( cd "$d" && env -u KZ3_CONFIG_DIR "$@" "$O/t" "$name" "$d" ) || { echo "FAIL: $name"; fail=1; }
}
run unset "$O/u"
run empty "$O/e" KZ3_CONFIG_DIR=
run abs "$O/a" "KZ3_CONFIG_DIR=$O/a/xdg/cfg"
run rel "$O/r" "KZ3_CONFIG_DIR=xdg/cfg"   # relative: resolved against the start folder

echo "== routing check: no settings path built outside kz3_config_dir.h"
pat='"%s/kz3\.ini"|"%s/display\.ini"|"%s/online\.ini"|L"display\.ini"'
files=("$ROOT/port/kz3/main.cpp" "$ROOT/port/net/kz3_discord.c" "$ROOT/port/net/kz3_net.c")
if grep -nE "$pat" "${files[@]}" | grep -v 'pad_kb_sibling_path(L"display.ini", out, n)'; then echo "FAIL: unrouted path"; fail=1; else echo "ok"; fi
sample="$O/sample.c"; echo 'snprintf(path, sizeof path, "%s/kz3.ini", s_exe_dir);' > "$sample"
if grep -qE "$pat" "$sample"; then echo "control: old pattern is detected: ok"; else echo "FAIL: control did not detect"; fail=1; fi
grep -q 'kz3_config_tmp_path' "$ROOT/port/kz3/main.cpp" || { echo "FAIL: mouse save temp not routed"; fail=1; }
grep -q 'kz3_config_tmp_path' "$ROOT/port/net/kz3_discord.c" || { echo "FAIL: discord save temp not routed"; fail=1; }
exit $fail
