#!/usr/bin/env bash
# Host test for KZ3 patch 2236 part C (tools/smoke/test_ppu_acc_fast.cpp): the lifted code's guest accessors from the
# patched lifter's HEADER_PREAMBLE (written out as ppu_recomp.h) -- always_inline fast paths, cold counted slow paths,
# the raw stores' inline SPU reservation bitmap test -- against trackers and a bitmap with a reserved line.
# Built in both arms of the KZ3_PPU_ACC_FAST switch: -DKZ3_PPU_ACC_FAST=1 (patch 2236's code) and without (default:
# the accessors of before the patch, same results through spu_coh_is_reserved, no counter moves).
# Negative controls (sed on the generated header, fast arm) must FAIL: a raw-store test and a vm_mm_st_ok that ignore
# the bitmap, and slow-path counters that count with KZ3_PPU_COST_LOG off (ppu_cost_on ignored). Structural check: a TU with many accessor uses at -O2 keeps no out-of-line accessor copy (nm). No game
# data, no GPU; SKIP without patch 2236.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_ppu_acc_fast.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
L="$PT/tools/ppu_lifter.py"
T=test_ppu_acc_fast
if ! grep -q 'ppu_raw_reserved' "$L" 2>/dev/null; then echo "[$T] SKIP: toolkit without patch 2236 ($L; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/ppu_acc_fast"; mkdir -p "$O/ok" "$O/mut"
CXXC="${CXX:-g++}"
python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import ppu_lifter; open(sys.argv[2], "w").write(ppu_lifter.HEADER_PREAMBLE)' \
  "$PT/tools" "$O/ok/ppu_recomp.h"
H="$O/ok/ppu_recomp.h"
grep -q '^#define PPU_ACC_INL  *static inline __attribute__((always_inline))$' "$H" && grep -q '^PPU_ACC_INL uint32_t vm_read32_mm' "$H" \
  || { echo "[$T] FAIL: vm_read32_mm is not always_inline under KZ3_PPU_ACC_FAST"; exit 1; }
F="-std=gnu++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DKZ3_PPU_ACC_FAST=1"
F0="-std=gnu++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function"
$CXXC $F0 -I"$O/ok" "$ROOT/tools/smoke/$T.cpp" -o "$O/t0"
"$O/t0"
$CXXC $F -I"$O/ok" "$ROOT/tools/smoke/$T.cpp" -o "$O/t"
"$O/t"
neg() {   # name, sed expression: the mutated header must FAIL
  sed "$2" "$H" > "$O/mut/ppu_recomp.h"
  if cmp -s "$H" "$O/mut/ppu_recomp.h"; then echo "[$T] FAIL: mutation '$1' did not change the header"; exit 1; fi
  $CXXC $F -I"$O/mut" "$ROOT/tools/smoke/$T.cpp" -o "$O/t_$1"
  if "$O/t_$1" > "$O/neg_$1.log" 2>&1; then echo "[$T] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[$T] negative control '$1': detected (PASS) -- $(tail -1 "$O/neg_$1.log")"
}
# NEG_SKIP_COH: the raw stores' bitmap test answers "free" for every line
neg skip_coh_raw 's#    return (__atomic_load_n(&bits\[line >> 3\], __ATOMIC_RELAXED) >> (line \& 7)) \& 1u; }#    (void)line; return 0; }#'
# NEG_SKIP_COH: vm_mm_st_ok's fast path ignores the bitmap
neg skip_coh_mm 's#    if (bits) { const uint32_t line = ea >> 7; if ((bits\[line >> 3\] >> (line \& 7)) \& 1u) return 0; }#    (void)bits;#'
# NEG_COUNT_UNGATED: the slow paths count whether or not KZ3_PPU_COST_LOG is on (the reviewed defect)
neg count_ungated 's#if (__builtin_expect(__atomic_load_n(&ppu_cost_on, __ATOMIC_RELAXED), 0))#if (1)#'
# structural: 64 functions using every accessor; no out-of-line accessor copy may remain
{
  echo '#include "ppu_recomp.h"'
  for i in $(seq 0 63); do
    echo "uint64_t f$i(uint64_t a, uint64_t b) { const ppu_mm m = ppu_mm_take(); vm_write32_mm(&m, a, (uint32_t)b); vm_write16_mm(&m, a + 4, (uint16_t)b);"
    echo "  vm_write8_mm(&m, a + 6, (uint8_t)b); vm_write64_mm(&m, a + 8, b); VM_RAW_ST(uint32_t, a + 16, (uint32_t)b); vm_raw_st16(a + 32, &b);"
    echo "  return vm_read32_mm(&m, b) + vm_read16_mm(&m, b + 4) + vm_read8_mm(&m, b + 6) + vm_read64_mm(&m, b + 8) + $i; }"
  done
} > "$O/many.cpp"
$CXXC -std=gnu++17 -O2 -w -DKZ3_PPU_ACC_FAST=1 -I"$O/ok" -c "$O/many.cpp" -o "$O/many.o"
n="$(nm -C "$O/many.o" | grep -cE 'vm_(read|write)(8|16|32|64)_mm|ppu_mm_take|vm_mm_(in|ok|st_ok)|ppu_raw_reserved' || true)"
[[ "$n" == 0 ]] || { echo "[$T] FAIL: $n out-of-line accessor copies in a 64-function TU:"; nm -C "$O/many.o" | grep -E '_mm|ppu_raw_reserved'; exit 1; }
$CXXC -std=gnu++17 -O2 -w -I"$O/ok" -c "$O/many.cpp" -o "$O/many_noai.o"
nb="$(nm -C "$O/many_noai.o" | grep -cE 'vm_(read|write)(8|16|32|64)_mm|ppu_mm_take|vm_mm_(in|ok|st_ok)|ppu_raw_reserved' || true)"
echo "[$T] structural: 0 out-of-line accessor copies in a 64-function TU (default arm, no always_inline: $nb; info only)"
echo "[$T] PASS"
