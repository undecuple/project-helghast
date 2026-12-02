#!/usr/bin/env bash
# Host test for KZ3 patch 2076 (GPU-side vertex fetch, LD_VTX_GPU): builds tools/smoke/test_vtx_gpu.c with
# rsx_vtx_gpu.h and rsx_vertex_compact.c of the patched toolkit and runs it (-O2, then an ASan/UBSan pass). The
# shader's decode text is compiled as C and compared with the CPU fetch bit for bit. No game data, no GPU.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_vtx_gpu.sh
# KZ3_VTX_GPU_DIR=<dir> takes rsx_vtx_gpu.h from that directory instead of the toolkit's (scratch edits).
# Negative control (patch 2240): a sed copy of rsx_vtx_gpu.h with the old "frequency > 1" DIVIDED check, run through
# KZ3_VTX_GPU_DIR, must FAIL on the frequency 1 + modulo draw.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
G="${KZ3_VTX_GPU_DIR:-$V}"
if [[ ! -f "$V/rsx_vertex_compact.c" || ! -d "$PT/include" ]]; then
  echo "[test_vtx_gpu] SKIP: no patched toolkit ($V; run tools/ps3recomp-patched.sh)"; exit 77; fi
if [[ ! -f "$G/rsx_vtx_gpu.h" ]]; then
  echo "[test_vtx_gpu] SKIP: toolkit without patch 2076 (no rsx_vtx_gpu.h)"; exit 77; fi
O="$ROOT/build/smoke-host/vtx_gpu"; mkdir -p "$O"
CC="${CC:-cc}"
W=(-std=c11 -Wall -Wextra -Werror -Wno-unused-function -I"$G" -I"$V" -I"$PT/include")
$CC "${W[@]}" -O2 "$ROOT/tools/smoke/test_vtx_gpu.c" "$V/rsx_vertex_compact.c" -o "$O/test_vtx_gpu" -lm
"$O/test_vtx_gpu" | grep -v "^\[PASS\] part"
# Negative control (patch 2240): rsx_vg_plan with the old "frequency > 1" check takes frequency 1 + modulo onto the GPU path.
if [[ -z "${KZ3_VTX_GPU_NEG:-}" ]]; then
  mkdir -p "$O/neg"
  sed 's#if (!rsx_vg_plain(f->desc.frequency, (p->divider_mask >> a) \& 1u)) return RSX_VG_DIVIDED;#if (f->desc.frequency > 1) return RSX_VG_DIVIDED;#' \
    "$G/rsx_vtx_gpu.h" > "$O/neg/rsx_vtx_gpu.h"
  if cmp -s "$G/rsx_vtx_gpu.h" "$O/neg/rsx_vtx_gpu.h"; then echo "[FAIL] negative control: the rsx_vg_plan check text was not found"; exit 1; fi
  if KZ3_VTX_GPU_NEG=1 KZ3_VTX_GPU_DIR="$O/neg" "$0" > "$O/neg.out" 2>&1; then echo "[FAIL] negative control (old frequency > 1 check) not detected"; exit 1; fi
  grep -q "FAIL\] part 3: frequency 1 + modulo" "$O/neg.out" || { echo "[FAIL] negative control failed for another reason: $(grep -m1 FAIL "$O/neg.out")"; exit 1; }
  echo "[PASS] negative control: the old frequency > 1 check is detected"
fi
if echo "int main(void){return 0;}" | $CC -fsanitize=address,undefined -x c - -o "$O/probe" 2>/dev/null && "$O/probe"; then
  $CC "${W[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all "$ROOT/tools/smoke/test_vtx_gpu.c" \
    "$V/rsx_vertex_compact.c" -o "$O/test_asan" -lm
  "$O/test_asan" >/dev/null && echo "[PASS] ASan/UBSan pass" || { echo "[FAIL] ASan/UBSan pass"; exit 1; }
fi
