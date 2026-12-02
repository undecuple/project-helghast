#!/usr/bin/env bash
# Host test for KZ3 patch 2231 (KZ3_VTX_NATIVE / KZ3_VTX_CENSUS): builds tools/smoke/test_vtx_native.c with rsx_vtx_native.h,
# rsx_vtx_census.h and rsx_vertex_compact.c of the patched toolkit, runs it (-O2, then ASan/UBSan), then thirteen negative controls:
# each mutates the header or the fetch code and must make the test FAIL. A source check confirms the renderer calls the verify
# and census hooks. No game data, no GPU; SKIP without patch 2231.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_vtx_native.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_vtx_native.h" || ! -d "$PT/include" ]]; then
  echo "[test_vtx_native] SKIP: toolkit without patch 2231 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/vtx_native"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W=(-std=c11 -Wall -Wextra -Werror -Wno-unused-function)
$CC "${W[@]}" -O2 -I"$V" -I"$PT/include" "$ROOT/tools/smoke/test_vtx_native.c" "$V/rsx_vertex_compact.c" -o "$O/t" -lm
"$O/t"
if echo "int main(void){return 0;}" | $CC -fsanitize=address,undefined -x c - -o "$O/probe" 2>/dev/null && "$O/probe"; then
  $CC "${W[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$V" -I"$PT/include" \
    "$ROOT/tools/smoke/test_vtx_native.c" "$V/rsx_vertex_compact.c" -o "$O/t_asan" -lm
  VN_NO_TIME=1 "$O/t_asan" >/dev/null && echo "[PASS] ASan/UBSan pass" || { echo "[FAIL] ASan/UBSan pass"; exit 1; }
fi

# Negative controls: $1 name, $2 file (native|fetch), $3.. sed expressions. The mutated copy must differ and the test must fail.
# rsx_vertex_compact.c is copied next to the mutated header so its quoted include finds the mutant first.
neg() {
  local name="$1" which="$2"; shift 2
  local src="$V/rsx_vtx_native.h"; [[ "$which" == fetch ]] && src="$V/rsx_vertex_compact.c"
  local dst
  dst="$O/mut/$(basename "$src")"
  cp "$V/rsx_vtx_native.h" "$O/mut/rsx_vtx_native.h"; cp "$V/rsx_vertex_compact.c" "$O/mut/rsx_vertex_compact.c"
  local args=(); for e in "$@"; do args+=(-e "$e"); done
  sed "${args[@]}" "$src" > "$dst"
  if cmp -s "$src" "$dst"; then echo "[test_vtx_native] FAIL: mutation '$name' did not change $(basename "$src")"; exit 1; fi
  $CC "${W[@]}" -O1 -I"$O/mut" -I"$V" -I"$PT/include" "$ROOT/tools/smoke/test_vtx_native.c" "$O/mut/rsx_vertex_compact.c" -o "$O/t_$name" -lm
  if VN_NO_TIME=1 "$O/t_$name" >/dev/null 2>&1; then echo "[test_vtx_native] FAIL: negative control '$name' not detected"; exit 1; fi
  echo "[test_vtx_native] negative control '$name': detected (PASS)"
}
neg 1-no-swap16 native 's#static inline u32 rsx_vn_be16(const u8\* p) { return ((u32)p\[0\] << 8) | p\[1\]; }#static inline u32 rsx_vn_be16(const u8* p) { return ((u32)p[1] << 8) | p[0]; }#'
neg 2-no-swap-float native 's#for (u32 c = 0; c < code; c++) rsx_vn_st32(dst + c \* 4u, rsx_vn_be32(src + c \* 4u));#memcpy(dst, src, (size_t)code * 4u);#'
# patch 2235: the half denormal flush moved from the repack into the prologue's integer decode (HALF is a UINT input)
neg 3-no-half-flush native 's#(x != 0u ? mag : 0u)#(mag)#'
neg 4-snorm-ia-model native 's#if (code == 6u || code == 7u) return VN_LUT(256u + rc);#if (code == 6u || code == 7u) { float sn = (float)((int)(rc << 16u) >> 16) / 32767.0f; return sn < -1.0f ? -1.0f : sn; }#'
neg 5-pad-w-zero native 's#(c == 3u ? 0x7FFFu : 0u)#0u#' 's#(c == 3u ? 0x3C00u : 0u)#0u#'
neg 6-cmp-shift native 's#((r0 >> 11u) \& 0x7FFu)#((r0 >> 10u) \& 0x7FFu)#'
neg 7-cmp-xy-swap native 's#if (c == 0u) return VN_LUT(65792u + (r0 \& 0x7FFu));#if (c == 1u) return VN_LUT(65792u + (r0 \& 0x7FFu));#' 's#if (c == 1u) return VN_LUT(65792u + ((r0 >> 11u)#if (c == 0u) return VN_LUT(65792u + ((r0 >> 11u)#'
neg 8-unorm8-no-table native 's#if (code == 8u) return VN_LUT(rc);#if (code == 8u) return (float)rc;#'
neg 9-snorm-lut-offset native 's#VN_LUT(256u + rc)#VN_LUT(rc)#'
neg 10-census-ungated fetch 's#const int census = rsx_vtx_census_on;#const int census = 1;#'
neg 11-verify-bad-blind native 's#r->bad_sv = rsx_vn_compare(#r->bad_sv = 0ull \& rsx_vn_compare(#'
neg 12-verify-no-pause native 's#rsx_vtx_census_on = 0; rsx_vtx_prof_clock = NULL;#(void)0;#'
neg 13-census-failed-commit fetch 's#rsx_vn_span_bad++;#rsx_vn_span_bad++; if (census) rsx_vc_commit(vc_pend, vc_at, vc_np, NULL);#'

# The renderer calls the verify and census hooks (a patch that drops them would leave the switch inert).
F="$V/rsx_live_draw.c"
if [[ -f "$F" ]]; then
  srcchk() { local n; n=$(grep -c -F -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_vtx_native] FAIL: $(basename "$1") lacks '$2' (found $n, need $3)"; return 1; }; }
  srcchk "$F" 'const int vn_mode = ld_vn_mode();' 1   # read on every fetch path, before the vg and batch branches
  srcchk "$F" 'vn_check = vn_mode == RSX_VN_MODE_VERIFY;' 1
  srcchk "$F" 'if (vn_check) ld_vn_verify(' 1        # after the [perf-vtx] fetch timer
  srcchk "$F" 'if (g_vn.mode < 0) ld_vn_mode();' 1   # the flip logs the mode on runs that never fetch
  # the verify call follows the last [perf-vtx] byte count (outside the fetch ms)
  awk '/RSX_PERF_W_VTX_BYTES, \(long long\)dc.n_refs \* \(packed_payload/ {b=NR} /if \(vn_check\) ld_vn_verify\(/ {v=NR} END {exit !(b && v > b && v - b < 4)}' "$F" ||
    { echo "[test_vtx_native] FAIL: ld_vn_verify is not right after the [perf-vtx] fetch timer"; exit 1; }
  srcchk "$F" 'ld_vn_flip();' 2
  srcchk "$F" 'if (__builtin_expect(g_vn.census, 0)) ld_vn_pso_pair(' 1
  srcchk "$F" 'rsx_vtx_prof_clock = rsx_perf_now;' 1   # only the census arms the type timers
  if grep -q 'if (g_gm_on) rsx_vtx_prof_clock' "$F"; then echo "[test_vtx_native] FAIL: RSX_PERF_GPU still arms the vertex type timers"; exit 1; fi
  grep -v -F 'ld_vn_flip();' "$F" > "$O/mut/rsx_live_draw.c"
  if srcchk "$O/mut/rsx_live_draw.c" 'ld_vn_flip();' 2 >/dev/null 2>&1; then echo "[test_vtx_native] FAIL: source-check control not detected"; exit 1; fi
  echo "[test_vtx_native] source check + negative control: PASS"
fi
echo "[test_vtx_native] PASS"
