#!/usr/bin/env bash
# Patch 1167 host test: every reference to an SPU gate resolves to the gate's own symbol address.
#   MinGW GNU ld 2.46 gives a weak symbol that is not first in its section twice its offset, so the former weak header
#   gates (one copy per including TU, grouped in .data$kz3rm) were read at the wrong words. The gates are now strong,
#   defined once. This test
#     1. checks the patched sources: no SPU_GATE/weak gate left in spu_context.h, each gate extern there and defined
#        exactly once (spu_channels.c; g_spu_irqwait_diag in spu_drain.c) and once in tests/spu_gate_stubs.c;
#     2. builds a tiny PE with x86_64-w64-mingw32-gcc where several TUs read 8 gates sharing .data$kz3rm (strong
#        definitions as patch 1167 has them), disassembles it with objdump and requires every accessor's rip-relative
#        operand to resolve to exactly its gate symbol (tools/spu/check_gate_refs.py does the same check on a finished
#        exe, from the byte scan; here it is run on the tiny PE too, and must agree);
#     3. a host ELF control (same sources, native gcc): the same objdump check;
#     4. negative control: the same TUs with weak, non-first definitions in the PE must reproduce the double offset,
#        and both checkers must flag it (SKIP of this step only, with a note, if this ld no longer has the bug).
#   nix develop .#win --command tools/sandbox.sh -- tools/spu/test_spu_gate_link.sh   (KZ3_PATCHED_DIR = another tree)
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; O="$ROOT/work/spu/t_gate_link"; mkdir -p "$O"
P="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
H="$P/runtime/spu/spu_context.h"; C="$P/runtime/spu/spu_channels.c"; D="$P/runtime/spu/spu_drain.c"
S="$P/runtime/spu/tests/spu_gate_stubs.c"
[[ -f "$H" && -f "$C" ]] || { echo "SKIP: no patched toolkit at $P"; exit 77; }
fail=0
GATES="g_spu_ls_probe g_spu_smc_watch g_wws_code_probe g_wws_read_probe g_spu_ls_rdiag g_spu_ls_wdiag g_spu_wws_probe"
# --- 1. the patched sources
grep -q 'SPU_GATE' "$H" && grep -vE '^\s*(/?\*|//)' "$H" | grep -q 'SPU_GATE' && { echo "FAIL: SPU_GATE still used in spu_context.h"; fail=1; }
for g in $GATES g_spu_irqwait_diag; do
  grep -qE "^extern int $g;" "$H" || { echo "FAIL: $g is not declared extern in spu_context.h"; fail=1; }
  if [[ $g = g_spu_irqwait_diag ]]; then def="$D"; else def="$C"; fi
  n=$(grep -cE "^int $g\b[^;(]*=" "$def"); [[ $n = 1 ]] || { echo "FAIL: $g defined $n times in $(basename "$def") (want 1)"; fail=1; }
  [[ $g = g_spu_irqwait_diag ]] || grep -qE "^int $g +SPU_READ_MOSTLY =" "$C" || { echo "FAIL: $g lacks SPU_READ_MOSTLY in spu_channels.c"; fail=1; }
  [[ -f "$S" ]] && { n=$(grep -cE "^int $g\b[^;(]*=" "$S"); [[ $n = 1 ]] || { echo "FAIL: $g defined $n times in spu_gate_stubs.c"; fail=1; }; }
  grep -hE "^(int|extern int) $g\b" "$H" "$C" "$D" | grep -q weak && { echo "FAIL: $g still weak"; fail=1; }
done
[[ -f "$S" ]] || { echo "FAIL: tests/spu_gate_stubs.c missing"; fail=1; }
echo "sources: $(echo $GATES g_spu_irqwait_diag | wc -w) gates declared extern, defined once"

# --- 2..4. link tests
HAVE_PE=0; command -v x86_64-w64-mingw32-gcc >/dev/null && HAVE_PE=1
HAVE_ELF=0; command -v gcc >/dev/null && command -v objdump >/dev/null && HAVE_ELF=1
[[ $HAVE_PE = 0 ]] && echo "SKIP the PE tests: no x86_64-w64-mingw32-gcc (nix develop .#win)"
[[ $HAVE_ELF = 0 ]] && echo "SKIP the ELF controls: no host gcc/objdump (nix develop .#ci or the default shell)"
[[ $HAVE_PE = 0 && $HAVE_ELF = 0 && $fail = 0 ]] && exit 77
mkdir -p "$O"
# gate header: mode STRONG (extern + one definition TU) or WEAK (each TU defines weak copies, the old layout)
cat > "$O/gh.h" <<'EOF'
#define RM __attribute__((section(".data$kz3rm")))
#ifdef WEAKDEF
#  define GATE(n, v) __attribute__((weak)) RM int n = v;
#else
#  define GATE(n, v) extern int n;
#endif
#define ALL_GATES \
  GATE(g_spu_ls_probe, -1) GATE(g_spu_smc_watch, -1) GATE(g_wws_code_probe, 0) GATE(g_wws_read_probe, 0) \
  GATE(g_spu_ls_rdiag, -1) GATE(g_spu_ls_wdiag, -1) GATE(g_spu_wws_probe, -1)
ALL_GATES
#ifdef WEAKDEF
__attribute__((weak)) int g_spu_irqwait_diag = -1;   /* plain .data, as before */
#else
extern int g_spu_irqwait_diag;
#endif
EOF
cat > "$O/gen.py" <<'EOF'
import sys
o = sys.argv[1]
names = "g_spu_ls_probe g_spu_smc_watch g_wws_code_probe g_wws_read_probe g_spu_ls_rdiag g_spu_ls_wdiag g_spu_wws_probe g_spu_irqwait_diag".split()
for i in range(3):   # three user TUs, each with one accessor per gate (rd<i>_<gate>), in a different order
    L = names[i:] + names[:i]
    with open(f"{o}/u{i}.c", "w") as f:
        f.write('#include "gh.h"\n')
        for n in L:
            f.write(f"int rd{i}_{n}(void) {{ return {n}; }}\n")
            f.write(f"void wr{i}_{n}(int v) {{ {n} = v; }}\n")
with open(f"{o}/main.c", "w") as f:
    for i in range(3):
        for n in names:
            f.write(f"int rd{i}_{n}(void); void wr{i}_{n}(int);\n")
    f.write("int main(void) { int s = 0;\n")
    for i in range(3):
        for n in names:
            f.write(f"  s += rd{i}_{n}(); wr{i}_{n}(s);\n")
    f.write("  return s == 12345; }\n")
EOF
python3 "$O/gen.py" "$O" || { echo "FAIL: generator"; exit 1; }
cat > "$O/gdef.c" <<'EOF'
#include "gh.h"
/* strong definitions, as spu_channels.c / spu_drain.c: fences around the group, written counters elsewhere */
__attribute__((section(".data$kz3rl"), aligned(64), used)) volatile unsigned char g_spu_rm_fence_lo[64] = {1};
__attribute__((section(".data$kz3rn"), aligned(64), used)) volatile unsigned char g_spu_rm_fence_hi[64] = {1};
volatile unsigned hot_counter = 5;
int g_spu_ls_probe RM = -1; int g_spu_smc_watch RM = -1; int g_wws_code_probe RM = 0; int g_wws_read_probe RM = 0;
int g_spu_ls_rdiag RM = -1; int g_spu_ls_wdiag RM = -1; int g_spu_wws_probe RM = -1;
int g_spu_irqwait_diag = -1;
EOF
# weak mode needs the same fences once, and a first TU that is not itself the gate TU
cat > "$O/gfence.c" <<'EOF'
__attribute__((section(".data$kz3rl"), aligned(64), used)) volatile unsigned char g_spu_rm_fence_lo[64] = {1};
__attribute__((section(".data$kz3rn"), aligned(64), used)) volatile unsigned char g_spu_rm_fence_hi[64] = {1};
volatile unsigned hot_counter = 5;
EOF
PYCHK="$ROOT/tools/spu/check_gate_refs.py"
# objdump check: inside rdI_<gate>/wrI_<gate>, the "# addr <sym>" comment must be exactly <gate> (no +off)
objchk() {   # objdump-binary nm-binary exe
python3 - "$1" "$2" "$3" <<'PY'
import re, subprocess, sys
od, nm, exe = sys.argv[1:]
addr = {}
for l in subprocess.run([nm, exe], capture_output=True, text=True).stdout.splitlines():
    p = l.split()
    if len(p) == 3: addr.setdefault(p[2], int(p[0], 16))
txt = subprocess.run([od, "-d", "-M", "intel", "--no-show-raw-insn", exe], capture_output=True, text=True).stdout
cur = None; ok = bad = 0
for l in txt.splitlines():
    m = re.match(r"^[0-9a-f]+ <((?:rd|wr)\d_(\w+))>:", l)
    if m: cur = m.group(2); continue
    if cur and "rip" in l or (cur and re.search(r"#\s*[0-9a-f]+ <", l)):
        m = re.search(r"#\s*([0-9a-f]+) <([^>]+)>", l)
        if m:
            tgt = m.group(2)
            if int(m.group(1), 16) == addr.get(cur) or tgt == cur or tgt.startswith('.weak.' + cur + '.'): ok += 1
            else: bad += 1; print(f"  MISMATCH: accessor for {cur} reads {tgt}")
            cur = None
print(f"  {ok} accessors resolve to their gate, {bad} do not")
sys.exit(1 if bad or ok == 0 else 0)
PY
}
CC=x86_64-w64-mingw32-gcc; OD=x86_64-w64-mingw32-objdump; NM=x86_64-w64-mingw32-nm
SRC=("$O/u0.c" "$O/u1.c" "$O/u2.c")
neg=skipped
if [[ $HAVE_PE = 1 ]]; then
echo "linker: $($CC -Wl,--version 2>/dev/null | head -1)"
echo "== PE, strong definitions (patch 1167 layout; -mcmodel=small as the kz3_spu target, direct rip-relative loads)"
$CC -O2 -mcmodel=small -I"$O" -o "$O/strong.exe" "${SRC[@]}" "$O/gdef.c" "$O/main.c" || { echo "FAIL: build strong"; exit 1; }
objchk $OD $NM "$O/strong.exe" || { echo "FAIL: strong PE has mismatched gate references"; fail=1; }
python3 "$PYCHK" --exe "$O/strong.exe" --nm $NM --no-fences --strict || { echo "FAIL: check_gate_refs.py on the strong PE"; fail=1; }
echo "== negative control: PE, weak non-first definitions (old layout)"
$CC -O2 -mcmodel=small -DWEAKDEF -I"$O" -o "$O/weak.exe" "$O/gfence.c" "${SRC[@]}" "$O/main.c" || { echo "FAIL: build weak"; exit 1; }
if objchk $OD $NM "$O/weak.exe" > "$O/weak.chk" 2>&1; then
  tail -2 "$O/weak.chk"
  echo "NOTE: the double offset did not reproduce with this ld: negative control not exercised"
  neg=not-reproduced
else
  head -3 "$O/weak.chk"; tail -1 "$O/weak.chk"
  if python3 "$PYCHK" --exe "$O/weak.exe" --nm $NM --no-fences --strict > "$O/weak.py.out" 2>&1; then
    echo "FAIL: check_gate_refs.py did not flag the weak PE"; head -5 "$O/weak.py.out"; fail=1
  else echo "  check_gate_refs.py flagged it too: $(tail -1 "$O/weak.py.out")"; neg=reproduced-and-flagged; fi
fi
fi
if [[ $HAVE_ELF = 1 ]]; then
echo "== host ELF control, strong definitions"
gcc -O2 -fno-pic -no-pie -I"$O" -o "$O/strong.elf" "${SRC[@]}" "$O/gdef.c" "$O/main.c" 2>&1 | head -3
objchk objdump nm "$O/strong.elf" || { echo "FAIL: strong ELF has mismatched gate references"; fail=1; }
echo "== host ELF control, weak definitions (no bug expected on ELF)"
gcc -O2 -fno-pic -no-pie -DWEAKDEF -I"$O" -o "$O/weak.elf" "${SRC[@]}" "$O/main.c" "$O/gfence.c" 2>&1 | head -3
objchk objdump nm "$O/weak.elf" || echo "  (weak ELF mismatched: informational)"
fi
[[ $fail = 0 ]] && { echo "PASS test_spu_gate_link (PE=$HAVE_PE ELF=$HAVE_ELF, negative control: $neg)"; exit 0; } || { echo "FAIL test_spu_gate_link"; exit 1; }
