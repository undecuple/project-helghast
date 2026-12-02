#!/usr/bin/env bash
# Host test for KZ3 patch 2219 (KZ3_TEX_GEN_SKIP: the texture cache trusts its tracked writers at both locations, no
# periodic net). Extracts the patch's code from the patched tree and compiles it into tools/smoke/test_tex_gen_skip.c:
#   rsx_tex_gen.h (decision core), tgs_gate.inc (ppu_lifter.py vm_mm_st_ok), ppu.inc (ppu_loader.cpp: the 2082
#   VM_STORE_NOTE gate, ppu_cas_note, ppu_store_note_pages), gcm.inc (cellGcmSys.c: gcm_tgs_note_io,
#   populate_offset_table, clear_offset_table, cellGcm_ppu_note_io_span).
# The C test drives every tracked writer against random texture spans with a byte oracle, with the walker racing a
# PUT between its 2033 note and its copy and an IO map at its note: (a) no skip keeps changed bytes, verify finds no
# miss; (b) a write noted after the bind is hashed at the next bind; (r) a store tested before a page's arming and
# landed after its hash is hashed at the next bind; (e) the switch off leaves stores inline and store-conditionals
# un-noted; (c) an un-noted memcpy is caught by verify; (d) ns/store of the gate.
# Negative controls (mutated copies that must FAIL): TGS_BROKEN_MM (gate without the NOTE_ST test), nolive, nocarry,
# noioarm (decision core), noarmmark (no 2219 arm mark), st2note
# (arming mode 2 without NOTE_ST), casbit (CAS note on NOTE instead of NOTE_ST), noputafter (PUT without the
# after-copy note). Source checks: the runtime calls the new code, in the right order (the IO map/unmap note after the
# table change is checked by source order only: in the model the 2083 arming of the new, always unarmed EA pages
# re-hashes a remapped texture anyway, so a note-first variant is not observable).
# No game data, no GPU; SKIP without patch 2219.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_tex_gen_skip.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
P="$PT/runtime/ppu/ppu_loader.cpp"
C="$V/cellGcmSys.c"
if [[ ! -f "$V/rsx_tex_gen.h" ]]; then echo "[test_tex_gen_skip] SKIP: toolkit without patch 2219 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/tex_gen_skip"; mkdir -p "$O/ok" "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -Wno-address -O2 -g"   # -Wno-address: the weak-symbol tests of the extracted code
fail() { echo "[test_tex_gen_skip] FAIL: $*"; exit 1; }

sed -n '/KZ3 patch 2219 begin/,/KZ3 patch 2219 end/p' "$PT/tools/ppu_lifter.py" > "$O/ok/tgs_gate.inc"
grep -q 'g_ppu_vm_page\[ea >> 16\], __ATOMIC_RELAXED) & 0x20u' "$O/ok/tgs_gate.inc" || fail "no patch-2219 NOTE_ST test in ppu_lifter.py's vm_mm_st_ok"
cp "$V/rsx_tex_gen.h" "$O/ok/"
{
  sed -n '/KZ3 patch 2082 begin: store note gate/,/KZ3 patch 2082 end/p' "$P" | sed 's/extern "C" //'
  sed -n '/KZ3 patch 2219 begin: CAS note/,/KZ3 patch 2219 end: CAS note/p' "$P"
  sed -n '/^#define PPU_VM_PAGE_NOTE_ST/,/^}/p' "$P" | sed 's/^extern "C" //'
} > "$O/ok/ppu.inc"
for k in 'define PPU_VM_PAGE_NOTE 0x10u' 'static inline void ppu_cas_note' 'int ppu_store_note_pages(uint32_t ea, uint32_t size, int on)'; do
  grep -qF "$k" "$O/ok/ppu.inc" || fail "ppu_loader.cpp extraction lacks '$k'"; done
{
  sed -n '/KZ3 patch 2219 (KZ3_TEX_GEN_SKIP != 0, set at/,/^static void gcm_tgs_note_io/p' "$C" | sed '$d'
  sed -n '/^static void gcm_tgs_note_io(u32 io, u32 size)/,/^}/p' "$C"
  sed -n '/^static void populate_offset_table(u32 ea, u32 io, u32 size)/,/^}/p' "$C"
  echo 'static int s_ppu_note_on;'
  sed -n '/^static void clear_offset_table(u32 ea, u32 io, u32 size)/,/^}/p' "$C"
  sed -n '/^int cellGcm_ppu_note_io_span(u32 io, u32 size)/,/^}/p' "$C"
} > "$O/ok/gcm.inc"
for k in 'static void (*s_tgs_io_note)' 'static void gcm_tgs_note_io' 'static void populate_offset_table' 'static void clear_offset_table' 'int cellGcm_ppu_note_io_span'; do
  grep -qF "$k" "$O/ok/gcm.inc" || fail "cellGcmSys.c extraction lacks '$k'"; done
$CC $W -I"$O/ok" "$ROOT/tools/smoke/test_tex_gen_skip.c" -o "$O/t"
"$O/t"

neg() {   # name, file in ok/ to mutate (or "arg"), sed expression (or the argument): the mutated build must FAIL
  local f
  for f in tgs_gate.inc rsx_tex_gen.h ppu.inc gcm.inc; do cp "$O/ok/$f" "$O/mut/$f"; done
  if [[ "$2" == arg ]]; then
    if "$O/t" "$3" >/dev/null 2>&1; then fail "negative control '$1' not detected"; fi
  else
    sed "$3" "$O/ok/$2" > "$O/mut/$2"
    if cmp -s "$O/ok/$2" "$O/mut/$2"; then fail "mutation '$1' did not change the source"; fi
    $CC $W -I"$O/mut" "$ROOT/tools/smoke/test_tex_gen_skip.c" -o "$O/t_$1"
    if "$O/t_$1" >/dev/null 2>&1; then fail "negative control '$1' not detected"; fi
  fi
  echo "[test_tex_gen_skip] negative control '$1': detected (PASS)"
}
neg TGS_BROKEN_MM tgs_gate.inc '/g_ppu_vm_page\[ea >> 16\], __ATOMIC_RELAXED) & 0x20u, 0)) return 0;/d'   # inline stores into NOTE_ST pages un-noted again
neg nolive rsx_tex_gen.h 's#if (rsx_tgs_td_test(live, offset, span)) { \*written = 1; return RSX_TGS_D_LIVE; }#(void)live;#'   # bind ignores this frame's writes
neg nocarry rsx_tex_gen.h 's#if (\*written || !rsx_tgs_td_test(prev, offset, span)) return 0;#(void)prev; (void)offset; (void)span; (void)written; return 0;#'   # flip drops writes after the bind
neg noioarm rsx_tex_gen.h 's#if (location == 1u \&\& io_fresh \&\& io_fresh(offset, span)) return RSX_TGS_D_IOFRESH;#(void)io_fresh; (void)location;#'   # location 1 never arms the PPU NOTE bits
neg noarmmark gcm.inc '/if (f \&\& s_tgs_mode) rsx_live_draw_note_guest_write_pages(1u, (u32)a, n);/d'   # the 2083 arming alone
neg st2note ppu.inc 's/const unsigned char want = on == 2 ? (unsigned char)(PPU_VM_PAGE_NOTE | PPU_VM_PAGE_NOTE_ST)/const unsigned char want = on == 2 ? (unsigned char)PPU_VM_PAGE_NOTE/'   # arming mode 2 without NOTE_ST
neg casbit ppu.inc 's#__ATOMIC_RELAXED) \& 0x20u /\* PPU_VM_PAGE_NOTE_ST \*/#__ATOMIC_RELAXED) \& 0x10u /* NOTE */#'   # CAS notes with the switch off
neg noputafter arg noputafter   # the PUT path without the after-copy note

# the runtime must call the new code, in order
srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || fail "$1 lacks '$2' (found $n, need $3)"; }
lineof() { grep -nF -- "$2" "$1" | head -n "${3:-1}" | tail -n 1 | cut -d: -f1; }
srcchk "$V/rsx_live_draw.c" 'const int d = rsx_tgs_decide(g_ld_tgs_mode, location, (const u32*)g_ld_td[location]' 1
srcchk "$V/rsx_live_draw.c" 'if (g_ld_tgs_mode) return ld_tgs_due(location, offset, span, last_hash_frame, quiet, written, skip_frame, dyn);' 1
srcchk "$V/rsx_live_draw.c" 'g_ld_tgs_mode = rsx_live_draw_tgs_mode();' 1
srcchk "$V/rsx_live_draw.c" 'if (g_ld_tc_pending == 3u && location < 2u)' 1
srcchk "$V/rsx_live_draw.c" 'void rsx_live_draw_tgs_force_off(void)' 2
srcchk "$C" 'gcm_tgs_note_io(io, size);   /* patch 2219: after the table change' 2
srcchk "$C" 'spu_set_line_write_hook(gcm_spu_line_note_ea);' 1
srcchk "$C" 'spu_set_put_after_hook(gcm_spu_put_after_note_ea);' 1
srcchk "$C" 's_tgs_io_note = rsx_live_draw_note_guest_write_pages;' 1
srcchk "$C" 's_tgs_mode ? 2 : 1' 2
srcchk "$C" 'if (f && s_tgs_mode) rsx_live_draw_note_guest_write_pages(1u, (u32)a, n);' 1
a=$(lineof "$C" 'cellGcm_ppu_store_note_install();   /* patch 2082 */'); b=$(lineof "$C" 'gcm_tgs_check_ppu();   /* patch 2219 */')
[[ -n "$a" && -n "$b" && "$b" -gt "$a" ]] || fail "cellGcmInit: gcm_tgs_check_ppu not after cellGcm_ppu_store_note_install"
for fn in populate_offset_table clear_offset_table; do
  body="$(sed -n "/^static void $fn(u32 ea, u32 io, u32 size)/,/^}/p" "$C")"
  last="$(grep -v '^ *}$\|^}$' <<<"$body" | tail -n 1)"
  [[ "$last" == *'gcm_tgs_note_io(io, size);   /* patch 2219: after the table change'* ]] || fail "$fn: gcm_tgs_note_io is not its last statement"
  [[ "$(grep -c 'gcm_tgs_note_io' <<<"$body")" == 1 ]] || fail "$fn: gcm_tgs_note_io called more than once"
done
srcchk "$PT/runtime/spu/spu_channels.c" 'if (g_spu_line_write_hook) g_spu_line_write_hook((uint32_t)ea & ~127u, MFC_ATOMIC_LINE); }' 2
srcchk "$P" 'if (ok) ppu_cas_note((uint32_t)ea, ' 2
D="$PT/runtime/spu/spu_dma.h"
a=$(lineof "$D" 'memset(vm_base + (uint32_t)ea, 0, size);'); b=$(lineof "$D" 'if (g_spu_line_write_hook) g_spu_line_write_hook((uint32_t)ea, size); }')
[[ -n "$a" && -n "$b" && "$b" -gt "$a" && "$b" -lt "$((a + 10))" ]] || fail "spu_dma.h: SDCRZ line hook not right after the memset"
e=$(lineof "$D" 'Tell whoever is listening where this PUT landed.'); b=$(lineof "$D" 'if (g_spu_put_after_hook) g_spu_put_after_hook((uint32_t)ea, size); }')
m=$(sed -n "1,${e}p" "$D" | grep -nF 'memcpy(ea_ptr' | tail -n 1 | cut -d: -f1)
[[ -n "$b" && -n "$m" && "$b" -gt "$m" && "$b" -lt "$e" ]] || fail "spu_dma.h: PUT after-copy hook not after the last copy of the PUT path"
echo "[test_tex_gen_skip] source checks: PASS"
echo "[test_tex_gen_skip] ALL PASS"
