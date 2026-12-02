#!/usr/bin/env bash
# Host test for KZ3 patch 2232 (KZ3_TEX_BLOCK_POOL, rsx_tex_block.h): a model of the texture cache driven by a K4-like random bind
# stream (general textures bound every frame, random ones, a moving ring of 8x8 blocks) against today's serial path:
# mode 1 keeps the serial victim order and every slot's effective descriptor equal to serial's; mode 2 (block partition) keeps the
# victim order unchanged without block binds, matches a brute-force victim scan, and never lets a block evict a general entry once
# the block slice is at its quota. Negative controls: TBP_BROKEN_REMAP (the SRV predicate ignores the remap) and TBP_BROKEN_PART
# (blocks evict general entries) must FAIL, and so must six header mutations, each dropping one term of the view predicate (tex,
# format, remap, cubemap, dimension, raw_argb). Then a source check that rsx_live_draw.c calls the new functions at the right sites,
# with its own negative control. No game data, no GPU; SKIP without patch 2232.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_tex_block_pool.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
T="[test_tex_block_pool]"
if [[ ! -f "$V/rsx_tex_block.h" ]]; then echo "$T SKIP: toolkit without patch 2232 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/tex_block_pool"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -O1 -g"
$CC $W -I"$V" "$ROOT/tools/smoke/test_tex_block_pool.c" -o "$O/t"
"$O/t"
neg() {   # name, define: the variant must FAIL
  $CC $W "-D$2" -I"$V" "$ROOT/tools/smoke/test_tex_block_pool.c" -o "$O/t_$1"
  if "$O/t_$1" > "$O/t_$1.log" 2>&1; then echo "$T FAIL: negative control '$1' ($2) not detected"; exit 1; fi
  echo "$T negative control '$1' ($2): detected (PASS): $(grep -m1 '^FAIL' "$O/t_$1.log" || true)"
}
neg remap TBP_BROKEN_REMAP
neg part TBP_BROKEN_PART
# one mutation per term of rsx_tbp_view_same: the term becomes 1 in a copy of the header; the model must catch each one
for term in tex format remap cubemap dimension raw_argb; do
  md="$O/mut/hdr_$term"; mkdir -p "$md"
  sed "s/v->$term == $term/1/" "$V/rsx_tex_block.h" > "$md/rsx_tex_block.h"
  if cmp -s "$V/rsx_tex_block.h" "$md/rsx_tex_block.h"; then echo "$T FAIL: mutation '$term' changed nothing (predicate text moved?)"; exit 1; fi
  $CC $W -Wno-unused-parameter -I"$md" -I"$V" "$ROOT/tools/smoke/test_tex_block_pool.c" -o "$O/t_m_$term"
  if "$O/t_m_$term" > "$O/t_m_$term.log" 2>&1; then echo "$T FAIL: predicate mutation '$term' not detected"; exit 1; fi
  grep -q 'descriptor differs from serial\|descriptor is not its key' "$O/t_m_$term.log" || { echo "$T FAIL: predicate mutation '$term' failed, but not on a descriptor check"; exit 1; }
  echo "$T predicate mutation '$term': detected (PASS): $(grep -m1 '^FAIL' "$O/t_m_$term.log" || true)"
done
# the sources must use the new functions at the right sites
F="$V/rsx_live_draw.c"
srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "$T FAIL: $(basename "$1") lacks '$2' (found $n, need $3)"; return 1; }; }
checks() {
  local f="$1"
  srcchk "$f" '#include "rsx_tex_block.h"' 1 &&
  # patch 2238 moved write_texture_srv's decision into rsx_tex_block.h (rsx_tbp_write_skip: view_same, else view_set)
  srcchk "$f" 'if (index < MAX_TEXTURES && rsx_tbp_write_skip(ld_tbp_mode(), &g_ld_tbp_view[index], entry->tex, entry->format, entry->remap,' 1 &&
  srcchk "$V/rsx_tex_block.h" '    if (rsx_tbp_view_same(v, tex, format, remap, cubemap, dimension, raw_argb)) return 1;' 1 &&
  srcchk "$V/rsx_tex_block.h" '    rsx_tbp_view_set(v, tex, format, remap, cubemap, dimension, raw_argb);' 1 &&
  srcchk "$f" 'index = tbp == 2 ? rsx_tbp_victim(&g_ld_tbp, tbp_kind) : rsx_tex_lru_victim(&g_ld_tex_lru);' 1 &&
  srcchk "$f" 'if (cache_was_full) rsx_tbp_commit(&g_ld_tbp, g_ld_tex_lru_link, g_ld_tbp_kind, index, tbp_kind);' 1 &&
  srcchk "$f" 'if (tbp == 2) rsx_tbp_add(&g_ld_tbp, g_ld_tex_lru_link, g_ld_tbp_kind, index, tbp_kind);' 1 &&
  srcchk "$f" 'if (g_ld_tbp_mode == 2) rsx_tbp_touch(&g_ld_tbp, g_ld_tex_lru_link, g_ld_tbp_kind, i);' 1 &&
  srcchk "$f" 'memset(g_ld_tbp_view, 0, sizeof g_ld_tbp_view);' 2 &&
  srcchk "$f" 'ld_tbp_print();   /* patch 2232 */' 1
}
# order inside texture_srv_slot_new: victim peek, then the decode, then (success branch) the list commit and the kind counters,
# then write_texture_srv, all before the decode-failure branch (a commit before the decode would move a victim a failed decode keeps)
order() {
  awk '
    /^static u32 texture_srv_slot_new\(const rsx_dsp_texture\* t\)/ { w = 1 }
    w && index($0, "rsx_tbp_victim(&g_ld_tbp, tbp_kind)") && !v { v = NR }
    w && index($0, "replacement.tex = decode_guest_texture_profiled(t, remap);") && !d { d = NR }
    w && index($0, "if (replacement.tex) {") && !s { s = NR }
    w && index($0, "if (cache_was_full) rsx_tbp_commit(") && !c { c = NR }
    w && index($0, "g_ld_tbp.n[old]--; g_ld_tbp.n[tbp_kind]++;") && !k { k = NR }
    w && index($0, "write_texture_srv(index, entry);") && !ws { ws = NR }
    w && index($0, "g_ld_texture_decode_fail++;") && !fl { fl = NR }
    w && /^}/ { w = 0 }
    END { ok = v && d && s && c && k && ws && fl && v < d && d < s && s < c && s < k && c < ws && k < ws && ws < fl
          if (!ok) printf "victim %d decode %d success %d commit %d kinds %d write %d fail %d\n", v, d, s, c, k, ws, fl
          exit ok ? 0 : 1 }' "$1"
}
checks "$F" || exit 1
o=$(order "$F") || { echo "$T FAIL: texture_srv_slot_new order: $o"; exit 1; }
# every write of a texture-cache slot's SRV goes through write_texture_srv (the record would be stale otherwise)
n=$(grep -c 'srv_cpu(SRV_TEXTURE_BASE + ' "$F" || true)
inside=$(awk '/^static void write_texture_srv\(u32 index, const texcache_t\* entry\)/{w=1} w && /srv_cpu\(SRV_TEXTURE_BASE \+ /{c++} w && /^}/{w=0} END{print c+0}' "$F")
srv_other=$(awk '/^static void write_texture_srv\(u32 index, const texcache_t\* entry\)/{w=1} !w && /srv_write\(SRV_TEXTURE_BASE \+ /{c++} w && /^}/{w=0} END{print c+0}' "$F")
[[ "$n" -eq "$inside" && "$srv_other" -eq 0 ]] || { echo "$T FAIL: texture-slot SRV written outside write_texture_srv ($n sites, $inside inside, $srv_other srv_write outside)"; exit 1; }
# source-check negative control: drop the victim call
grep -vF 'index = tbp == 2 ? rsx_tbp_victim(&g_ld_tbp, tbp_kind)' "$F" > "$O/mut/rsx_live_draw.c"
if checks "$O/mut/rsx_live_draw.c" >/dev/null 2>&1; then echo "$T FAIL: source-check control not detected"; exit 1; fi
# order control: the list commit moved up to right after the victim peek (before the decode) must fail the order check
awk '{ if (index($0, "if (cache_was_full) rsx_tbp_commit(")) next; print
       if (index($0, "index = tbp == 2 ? rsx_tbp_victim(&g_ld_tbp, tbp_kind)")) print "        if (cache_was_full) rsx_tbp_commit(&g_ld_tbp, g_ld_tex_lru_link, g_ld_tbp_kind, index, tbp_kind);" }' \
  "$F" > "$O/mut/rsx_live_draw_order.c"
if order "$O/mut/rsx_live_draw_order.c" >/dev/null; then echo "$T FAIL: order control (commit before the decode) not detected"; exit 1; fi
echo "$T source check + negative control: PASS"
echo "$T PASS"
