#!/usr/bin/env bash
# Host test for KZ3 patch 2236 part A (KZ3_PPU_ISA): ppu_vmx.h's four-lane vmaddfp / vnmsubfp under -msse4.1 -mfma
# against the unchanged scalar path under -msse4.1 -mno-fma, bit for bit, both -ffp-contract=off
# (tools/smoke/test_ppu_vmx_fma.c), under gcc and, when it is on PATH, clang. Negative controls: three broken
# variants of the SIMD path (sed on a copy of the header) must FAIL. No game data, no GPU. SKIP (exit 77) without
# host FMA3/AVX; SKIP (exit 0) without patch 2236 in the patched toolkit.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_ppu_vmx_fma.sh [N random vectors, default 5000000]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
H="$PT/runtime/ppu/ppu_vmx.h"
N="${1:-5000000}"
T=test_ppu_vmx_fma
if ! grep -q 'KZ3 patch 2236 begin' "$H" 2>/dev/null; then echo "[$T] SKIP: toolkit without patch 2236 ($H; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/ppu_vmx_fma"; mkdir -p "$O/mut"
SRC="$ROOT/tools/smoke/$T.c"
F="-std=gnu11 -O2 -Wall -Wextra -Werror -ffp-contract=off"

build() {   # cc, out, header dir for the isa role
  local cc="$1" out="$2" hd="$3"
  $cc $F -msse4.1 -mno-fma -isystem "$(dirname "$H")" -DROLE=ref -c "$SRC" -o "$out.ref.o"
  $cc $F -msse4.1 -mfma -isystem "$hd" -DROLE=isa -c "$SRC" -o "$out.isa.o"
  $cc $F -msse4.1 -mno-fma -c "$SRC" -o "$out.main.o"
  $cc "$out.main.o" "$out.ref.o" "$out.isa.o" -lm -o "$out"
}
run() {   # exe, label -> 0 pass, 1 fail; exits 77 on SKIP
  local rc=0; "$1" "$N" || rc=$?
  [[ $rc == 77 ]] && exit 77
  return $rc
}
neg() {   # cc, name, sed expression: the mutated header must FAIL
  local cc="$1" name="$2"
  sed "$3" "$H" > "$O/mut/ppu_vmx.h"
  if cmp -s "$H" "$O/mut/ppu_vmx.h"; then echo "[$T] FAIL: mutation '$name' did not change the header"; exit 1; fi
  build "$cc" "$O/t_${cc}_$name" "$O/mut"
  if "$O/t_${cc}_$name" 200000 > "$O/neg_${cc}_$name.log" 2>&1; then echo "[$T] FAIL: negative control '$name' ($cc) not detected"; exit 1; fi
  echo "[$T] negative control '$name' ($cc): detected (PASS) -- $(grep -m1 'vectors=' "$O/neg_${cc}_$name.log")"
}

ccs=(gcc); command -v clang >/dev/null 2>&1 && ccs+=(clang) || echo "[$T] note: no clang on PATH, gcc only"
for cc in "${ccs[@]}"; do
  build "$cc" "$O/t_$cc" "$(dirname "$H")"
  echo "[$T] $cc:"
  run "$O/t_$cc" || { echo "[$T] FAIL ($cc)"; exit 1; }
  # VMX_NEG_UNFUSED: multiply then add (two roundings) must differ on the nearly cancelling set
  neg "$cc" unfused 's#_mm_fmadd_ps(a, c, b)#_mm_add_ps(_mm_mul_ps(a, c), b)#; s#_mm_fmsub_ps(a, c, b)#_mm_sub_ps(_mm_mul_ps(a, c), b)#'
  # VMX_NEG_FNMADD: -(a*c) + b gives +0 where vnmsubfp gives -0 (exact zero results)
  neg "$cc" fnmadd 's#_mm_xor_ps(_mm_fmsub_ps(a, c, b), _mm_set1_ps(-0.0f))#_mm_fnmadd_ps(a, c, b)#'
  # VMX_NEG_NOFLUSH: VSCR[NJ] ignored (denormal inputs and results kept)
  neg "$cc" noflush 's#    if (!(vscr \& VMX_NJ)) return x;#    (void)vscr; return x;#'
done

# The [ppu-isa] boot self-test (port/kz3/ppu_isa_probe.cpp with the lifted flags + ppu_isa_ref.cpp without FMA):
# 64/64 on every column with -mfma and without; a broken -mfma path (fnmadd) must print MISMATCH.
CXXC="${CXX:-g++}"
probe() {   # lifted flags, header dir for the probe, tag (own object names) -> prints the line
  printf '#include <stdio.h>\nextern "C" const char* kz3_ppu_isa_line(void);\nint main(void) { puts(kz3_ppu_isa_line()); return 0; }\n' > "$O/isa_main.cpp"
  # chained, objects named per call: errexit does not reach into $(...), and a failed compile must never fall
  # through to an object of an earlier call
  $CXXC -std=gnu++17 -O2 -Wall -Wextra -Werror -msse4.1 -ffp-contract=off $1 -isystem "$2" -c "$ROOT/port/kz3/ppu_isa_probe.cpp" -o "$O/isa_probe_$3.o" &&
  $CXXC -std=gnu++17 -O2 -Wall -Wextra -Werror -msse4.1 -mno-fma -mno-avx -ffp-contract=off -isystem "$(dirname "$H")" -c "$ROOT/port/kz3/ppu_isa_ref.cpp" -o "$O/isa_ref_$3.o" &&
  $CXXC "$O/isa_main.cpp" "$O/isa_probe_$3.o" "$O/isa_ref_$3.o" -o "$O/isa_t_$3" &&
  "$O/isa_t_$3"
}
want='selftest vmaddfp=64/64 vnmsubfp=64/64 fma=64/64$'
l="$(probe -mfma "$(dirname "$H")" fma)"; echo "[$T] probe -mfma: $l"
[[ "$l" == "[ppu-isa] fma=1 simd=1 "* && "$l" =~ $want ]] || { echo "[$T] FAIL: boot self-test with -mfma"; exit 1; }
l="$(probe "" "$(dirname "$H")" plain)"; echo "[$T] probe default: $l"
[[ "$l" == "[ppu-isa] fma=0 simd=0 "* && "$l" =~ $want ]] || { echo "[$T] FAIL: boot self-test without -mfma"; exit 1; }
sed 's#_mm_xor_ps(_mm_fmsub_ps(a, c, b), _mm_set1_ps(-0.0f))#_mm_fnmadd_ps(a, c, b)#' "$H" > "$O/mut/ppu_vmx.h"
l="$(probe -mfma "$O/mut" neg_fnmadd)" || true
[[ "$l" == *MISMATCH* ]] || { echo "[$T] FAIL: boot self-test negative control (fnmadd) not detected: $l"; exit 1; }
echo "[$T] probe negative control 'fnmadd': detected (PASS) -- $l"
echo "[$T] PASS"
