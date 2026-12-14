#!/usr/bin/env bash
# Host test for the saturate-before-abs order in patch 2124: a source with precision modifier 4 (saturate, [0, 1]) is
# clamped BEFORE abs (abs is then a no-op and is not emitted), other precisions keep abs then clamp, negate is last.
# Order as RPCS3's FragmentProgramDecompiler::GetSRC applies it and as soyjxck/ps3recomp 6b371aee (MIT) reports it.
# Two source mutants (old order restored; negate dropped for saturate) must fail. Exit 77 = skipped (no patched toolkit).
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_fp_sat_abs.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_fp_decompiler.c" || ! -d "$PT/include" ]]; then echo "[test_fp_sat_abs] SKIP: no patched toolkit"; exit 77; fi
if ! grep -q 'prec != 4' "$V/rsx_fp_decompiler.c"; then echo "[test_fp_sat_abs] FAIL: toolkit without the saturate-before-abs fix"; exit 1; fi
O="$ROOT/build/smoke-host/fp_sat_abs"; mkdir -p "$O"
cat > "$O/t.c" <<'EOC'
#include "rsx_fp_decompiler.h"
#include "rsx_test_programs.h"
#include <stdio.h>
#include <string.h>
static int fails;
static void check(const char* what, int ok) { printf("%s: %s\n", what, ok ? "ok" : "FAIL"); if (!ok) fails++; }
static char h[65536];
/* MUL r0, TC0, TC0 (END): SRC0 modifier p0 with abs a0; SRC1 modifier p1 with negate n1 and abs a1 is not used. */
static int fp_mul(u32 p0, u32 p1, int a0, int n0)
{
    u8 a[16];
    rsx_test_fp_instr(a, RSX_TEST_FP_OPC(0x02u) | RSX_TEST_FP_MASK_XYZW | RSX_TEST_FP_INSRC_TC0 | RSX_TEST_FP_END,
                      RSX_TEST_FP_SRC_INPUT | RSX_TEST_FP_SWZ_IDENT | (n0 ? (1u << 17) : 0u) | (a0 ? (1u << 29) : 0u));
    rsx_test_fp_put_word(a + 8, RSX_TEST_FP_SRC_INPUT | RSX_TEST_FP_SWZ_IDENT | (p0 << 19) | (p1 << 22));
    return rsx_fp_decompile_buffered_ex(a, 16, 0x40, 0, h, sizeof h, NULL) > 0;
}
int main(void)
{
    if (!fp_mul(4, 0, 1, 0)) { puts("FAIL decompile"); return 1; }
    check("prec 4 + abs: clamp, no abs", strstr(h, "clamp(") != NULL && strstr(h, "abs(") == NULL && strstr(h, ", 0.0, 1.0)") != NULL);
    if (!fp_mul(4, 0, 1, 1)) { puts("FAIL decompile"); return 1; }
    check("prec 4 + abs + negate: -(clamp(..)), no abs", strstr(h, "-(clamp(") != NULL && strstr(h, "abs(") == NULL && strstr(h, ", 0.0, 1.0))") != NULL);
    if (!fp_mul(3, 0, 1, 0)) { puts("FAIL decompile"); return 1; }
    check("prec 3 + abs: clamp(abs(..), -1, 1)", strstr(h, "clamp(abs(") != NULL && strstr(h, "), -1.0, 1.0)") != NULL);
    if (!fp_mul(3, 0, 1, 1)) { puts("FAIL decompile"); return 1; }
    check("prec 3 + abs + negate: -(clamp(abs(..)))", strstr(h, "-(clamp(abs(") != NULL);
    if (!fp_mul(4, 0, 0, 0)) { puts("FAIL decompile"); return 1; }
    check("prec 4 without abs: clamp, no abs", strstr(h, "clamp(") != NULL && strstr(h, "abs(") == NULL && strstr(h, ", 0.0, 1.0)") != NULL);
    return fails ? 1 : 0;
}
EOC
build_run() { # $1 = decompiler source, $2 = label
  ${CC:-cc} -std=c11 -Wall -O1 -I"$V" -I"$PT/include" "$O/t.c" "$1" -o "$O/$2" -lm 2>&1 | grep -i "error" || true
  "$O/$2"
}
build_run "$V/rsx_fp_decompiler.c" t
# Mutants: copies of the decompiler with the fix broken; the test must fail on each.
sed 's/if (s->abs && s->prec != 4)/if (s->abs)/' "$V/rsx_fp_decompiler.c" > "$O/mut_old_order.c"
sed 's/snprintf(buf, bufsz, s->negate ? "-(clamp(%s%s%s, %s))" : "clamp(%s%s%s, %s)"/snprintf(buf, bufsz, s->prec == 4 ? "clamp(%s%s%s, %s)" : s->negate ? "-(clamp(%s%s%s, %s))" : "clamp(%s%s%s, %s)"/' "$V/rsx_fp_decompiler.c" > "$O/mut_no_negate.c"
for m in old_order no_negate; do
  if cmp -s "$O/mut_$m.c" "$V/rsx_fp_decompiler.c"; then echo "[test_fp_sat_abs] FAIL: mutant $m did not change the source"; exit 1; fi
  if (cd "$V" && build_run "$O/mut_$m.c" "t_$m" >"$O/mut_$m.log" 2>&1); then echo "[test_fp_sat_abs] FAIL: mutant $m passed"; exit 1; fi
  echo "mutant $m: fails as required"
done
echo "[test_fp_sat_abs] PASS"
