#!/usr/bin/env bash
# Host test for KZ3 patch 2281 (recording memo, rsx_rec_memo.h): model command list, reference vs KZ3_REC_MEMO=1 vs =2 over a random
# draw/event sequence; negative control (a helper that changes list state without bumping the generation must FAIL); ASan/UBSan.
# Also checks that rsx_live_draw.c wires every memoized call and every forget site (static grep).
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_rec_memo.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_rec_memo.h" ]]; then echo "[test_rec_memo] SKIP: toolkit without patch 2281 (run tools/ps3recomp-patched.sh)"; exit 77; fi
O="$ROOT/build/smoke-host/rec_memo"; mkdir -p "$O"
CC="${CC:-cc}"
W=(-std=gnu11 -Wall -Wextra -Werror -I"$V")
$CC "${W[@]}" -O2 "$ROOT/tools/smoke/test_rec_memo.c" -o "$O/t"
"$O/t"
$CC "${W[@]}" -O2 -DRCM_TEST_FLAW "$ROOT/tools/smoke/test_rec_memo.c" -o "$O/t_flaw"
if "$O/t_flaw" >/dev/null; then echo "[test_rec_memo] FAIL: negative control (missing generation bump) not detected"; exit 1; fi
echo "[test_rec_memo] negative control: a helper without a generation bump is detected (PASS)"
if echo "int main(void){return 0;}" | $CC -fsanitize=address,undefined -x c - -o "$O/probe" 2>/dev/null && "$O/probe"; then
  $CC "${W[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all "$ROOT/tools/smoke/test_rec_memo.c" -o "$O/t_asan"
  "$O/t_asan" | tail -1 && echo "[PASS] ASan/UBSan pass"
fi
# wiring: the memoized calls in the live walker and the forgets
S="$V/rsx_live_draw.c"; fail=0
need() { if ! grep -q -- "$1" "$S"; then echo "[FAIL] wiring: $2"; fail=1; fi; }
need 'rsx_rcm_begin(&g_ld_rcm, ld_rec_memo_mode(), sm_on && !split, g_ld_sm_gen)' "begin with the generation, state memo and split"
need 'rsx_rcm_forget(&g_ld_rcm, RSX_RCM_FG_RT)' "forget at OMSetRenderTargets"
need 'rsx_rcm_root_forget(&g_ld_rcm, RSX_RCM_FG_HEAPS)' "root forget at SetDescriptorHeaps"
need 'rsx_rcm_root_forget(&g_ld_rcm, RSX_RCM_FG_ROOTSIG)' "root forget at SetGraphicsRootSignature"
for s in VIEWPORT SCISSOR STENCIL BLEND DEPTHB VB TOPO ROOT0 ROOT1 ROOT2 ROOT3 ROOT4; do need "RSX_RCM_$s" "slot $s used"; done
[[ $fail == 0 ]] && echo "[PASS] wiring" || exit 1
