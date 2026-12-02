#!/usr/bin/env bash
# Host test for KZ3 patch 2235 (KZ3_VTX_NATIVE=1 draws native): builds tools/smoke/test_vtx_native2.c with rsx_vtx_native.h,
# rsx_vp_decompiler.c, rsx_vertex_compact.c, rsx_pso_keymemo.h and rsx_pso_template.h of the patched toolkit, runs it (-O2,
# then ASan/UBSan), then eight negative controls (each mutates one file and must make the test FAIL) and a source check
# of the renderer's wiring with its own negative control. No game data, no GPU, no HLSL compiler. SKIP without patch 2235.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_vtx_native2.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_vtx_native.h" || ! -d "$PT/include" ]] || ! grep -q rsx_vp_decompile_native_ex "$V/rsx_vp_decompiler.h"; then
  echo "[test_vtx_native2] SKIP: toolkit without patch 2235 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/vtx_native2"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W=(-std=c11 -Wall -Wextra -Werror -Wno-unused-function -Wno-format-truncation)
SRC=(rsx_vertex_compact.c rsx_vp_decompiler.c)
build() {   # $1 out, $2 dir holding the sources (first include dir), rest: extra flags
  local out="$1" d="$2"; shift 2
  $CC "${W[@]}" "$@" -I"$d" -I"$V" -I"$PT/include" "$ROOT/tools/smoke/test_vtx_native2.c" "$d/rsx_vertex_compact.c" "$d/rsx_vp_decompiler.c" -o "$out" -lm
}
build "$O/t" "$V" -O2
"$O/t" "$O"
if echo "int main(void){return 0;}" | $CC -fsanitize=address,undefined -x c - -o "$O/probe" 2>/dev/null && "$O/probe"; then
  build "$O/t_asan" "$V" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
  "$O/t_asan" "$O" >/dev/null && echo "[PASS] ASan/UBSan pass" || { echo "[FAIL] ASan/UBSan pass"; exit 1; }
fi

# Negative controls: $1 name, $2 file (basename under libs/video), $3.. sed expressions. Every file the test compiles from
# the toolkit is copied into mut/ so the quoted includes of the copied .c files find the mutant first.
neg() {
  local name="$1" file="$2"; shift 2
  for f in rsx_vtx_native.h rsx_pso_keymemo.h rsx_pso_template.h "${SRC[@]}"; do cp "$V/$f" "$O/mut/$f"; done
  local args=(); for e in "$@"; do args+=(-e "$e"); done
  sed "${args[@]}" "$V/$file" > "$O/mut/$file"
  if cmp -s "$V/$file" "$O/mut/$file"; then echo "[test_vtx_native2] FAIL: mutation '$name' did not change $file"; exit 1; fi
  build "$O/t_$name" "$O/mut" -O1 -Wno-error 2>"$O/mut/$name.log"   # a mutant may leave a variable unused; it must still build
  if "$O/t_$name" "$O" >/dev/null 2>&1; then echo "[test_vtx_native2] FAIL: negative control '$name' not detected"; exit 1; fi
  echo "[test_vtx_native2] negative control '$name': detected (PASS)"
}
neg 1-int-declared-float4 rsx_vp_decompiler.c 's#u ? "    uint4 a%u:ATTR%u;#u ? "    float4 a%u:ATTR%u;#'
neg 2-prologue-dropped rsx_vp_decompiler.c 's#if (any_uint) emit(&o, RSX_VN_HLSL);#(void)any_uint;#'
neg 3-il-off-slot16 rsx_vtx_native.h 's#masked ? off : s \* 16u#s * 16u#'
neg 4-key-ignores-fmt rsx_vtx_native.h 's#for (u32 i = 0; i < count; i++) { h ^= fmt\[i\]; h \*= 0x100000001b3ull; }#(void)0;#'
neg 5-sig-8-slots rsx_vtx_native.h 's#i < l->count \&\& i < 16u; i++) s |=#i < l->count \&\& i < 8u; i++) s |=#'
neg 6-half-no-flush rsx_vtx_native.h 's#(x != 0u ? mag : 0u)#(mag)#'
neg 7-reader-refuses-v2 rsx_pso_template.h 's#(h.version == RSX_PT_VERSION_V2 \&\& h.rec_size == RSX_PT_REC_V2_SIZE)#0#'
neg 8-memo-ignores-fmt rsx_pso_keymemo.h 's#m->lay_fmt != c->lay_fmt)#0)#'

# The renderer's wiring (a patch that drops one of these leaves mode 1 drawing wrong or inert).
F="$V/rsx_live_draw.c"
srcchk() { local n; n=$(grep -c -F -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_vtx_native2] FAIL: $(basename "$1") lacks '$2' (found $n, need $3)"; return 1; }; }
srccheck() {
  local f="$1"
  srcchk "$f" 'else if (e && !strcmp(e, "1")) m = RSX_VN_MODE_ON;' 1 &&
  srcchk "$f" 'ld_vn_native_layout(&used_layout);' 1 &&
  awk '/ld_vn_native_layout\(&used_layout\);/ {a=NR} /vc_hit = ld_vc_lookup\(prim, &used_layout, &vc_fill\);/ {b=NR} END {exit !(a && b > a)}' "$f" &&
  srcchk "$f" 'if (dc.vn_demoted) vc_fill = NULL;' 1 &&
  srcchk "$f" 'if (vn_mode == RSX_VN_MODE_ON && packed_payload == 1) ld_vn_prepare(layout);' 1 &&
  srcchk "$f" 'p->Descriptor.ShaderRegister = 21;' 1 &&
  srcchk "$f" 'input_count = rsx_vn_il(input_count, attrs, fmt, masked, packed_offsets != 0, ie);' 1 &&
  srcchk "$f" 'r->fmt);' 1 && srcchk "$f" ', lay.fmt);' 1 && srcchk "$f" 'masked_layout ? masked_layout->fmt : NULL);' 1 &&
  srcchk "$f" 'j->masked ? j->layout.fmt : NULL);' 1 &&
  srcchk "$f" '"%s\\pso_keys%s.bin"' 1 && srcchk "$f" '"%s\\pso_library%s.bin"' 1 &&
  srcchk "$f" 'SetGraphicsRootShaderResourceView(g.list, g_vn.root, g_vn.lut_va);' 1 &&
  srcchk "$f" 'SetGraphicsRootShaderResourceView(g.list, p->vn_root, p->vn_va);' 1 &&
  srcchk "$f" 'if (masked_layout && packed_payload) key = rsx_vn_key(key, masked_layout->fmt, masked_layout->count);' 1 &&
  srcchk "$f" 'ld_pt_note(f4key, &xi,' 1 &&
  srcchk "$f" 'pkm_in.lay_fmt = rsx_vn_sig(masked_layout);' 1 &&
  srcchk "$f" '_Static_assert(RSX_VN_DXGI_R32_UINT == DXGI_FORMAT_R32_UINT' 1 &&
  # review fixes: the prewarm keeps every float4 record in mode on (only mode 0 drops NATIVE ones), and the
  # vertex-cache key bound grows by the 3 signature words in mode on only (mode 0 bound unchanged)
  srcchk "$f" 'if ((g_pt.in[j].flags & RSX_PT_FLAG_NATIVE) && !on) { InterlockedIncrement(&g_vn.pt_nat_skip); continue; }' 1 &&
  ! grep -q -F 'rsx_pt_set twins' "$f" &&
  srcchk "$f" '16u * 10u + (g_vn.mode == RSX_VN_MODE_ON ? 35u : 32u) > LD_VC_KEY_MAX' 1
}
if [[ -f "$F" ]]; then
  srccheck "$F" || exit 1
  grep -v -F 'ld_vn_native_layout(&used_layout);' "$F" > "$O/mut/rsx_live_draw.c"
  if srccheck "$O/mut/rsx_live_draw.c" >/dev/null 2>&1; then echo "[test_vtx_native2] FAIL: source-check control not detected"; exit 1; fi
  # the two review regressions must each fail the source check: the twin-drop prewarm, the unconditional +35 bound
  sed 's/if ((g_pt.in\[j\].flags \& RSX_PT_FLAG_NATIVE) \&\& !on)/if (((g_pt.in[j].flags \& RSX_PT_FLAG_NATIVE) != 0) != on)/' "$F" > "$O/mut/rsx_live_draw.c"
  if srccheck "$O/mut/rsx_live_draw.c" >/dev/null 2>&1; then echo "[test_vtx_native2] FAIL: source-check control 'prewarm-drops-f4' not detected"; exit 1; fi
  sed 's/(g_vn.mode == RSX_VN_MODE_ON ? 35u : 32u)/35u/' "$F" > "$O/mut/rsx_live_draw.c"
  if srccheck "$O/mut/rsx_live_draw.c" >/dev/null 2>&1; then echo "[test_vtx_native2] FAIL: source-check control 'vc-bound-mode0' not detected"; exit 1; fi
  echo "[test_vtx_native2] source check + negative control: PASS"
fi
echo "[test_vtx_native2] PASS"
