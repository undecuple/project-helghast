#!/usr/bin/env bash
# Host test for KZ3 patch 2236 part B (tools/smoke/test_ppu_icall_to.cpp): ppu_loader.cpp's per-thread dispatch state
# (t_thr under KZ3_PPU_TLS_FOLD=1, the separate thread-locals without) and ps3_indirect_call_to's target as an
# argument. Copies the four patch-2236 blocks of the indirect-call path out of the patched loader (state, icall
# lookup, entries, dispatch core) and runs them with stubs, in both arms of the switch.
# Negative controls must FAIL, in both arms: NEG_USE_CTR (ps3_indirect_call_to ignores its argument and dispatches
# CTR) and NEG_SHARED_STATE (the dispatch state not thread-local). No game data, no GPU; SKIP without patch 2236.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_ppu_icall_to.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
S="$PT/runtime/ppu/ppu_loader.cpp"
T=test_ppu_icall_to
if ! grep -q 'KZ3 patch 2236 begin: per-thread dispatch state' "$S" 2>/dev/null; then echo "[$T] SKIP: toolkit without patch 2236 ($S; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/ppu_icall_to"; mkdir -p "$O/ok" "$O/mut"
python3 -I - "$S" "$O/ok" <<'PY'
import sys
s = open(sys.argv[1]).read()
names = {"per-thread dispatch state": "state", "icall lookup": "lookup", "indirect-call entries": "entries", "dispatch core": "core"}
end = "/* ---- KZ3 patch 2236 end ---- */"
found = {}
pos = 0
while (b := s.find("/* ---- KZ3 patch 2236 begin: ", pos)) >= 0:
    e = s.index(end, b)
    title = s[b:s.index("\n", b)]
    for k, v in names.items():
        if k in title:
            found[v] = s[b:e + len(end)] + "\n"
    pos = e
missing = sorted(set(names.values()) - set(found))
if missing:
    sys.exit(f"missing patch-2236 blocks in ppu_loader.cpp: {missing}")
for v, text in found.items():
    open(f"{sys.argv[2]}/{v}.inc", "w").write(text)
PY
CXXC="${CXX:-g++}"
F0="-std=gnu++17 -O2 -pthread -Wall -Wno-unused-function -Wno-unused-variable"
neg() {   # name, file, sed expression: the mutated block must FAIL
  cp "$O"/ok/*.inc "$O/mut/"
  sed "$3" "$O/ok/$2" > "$O/mut/$2"
  if cmp -s "$O/ok/$2" "$O/mut/$2"; then echo "[$T] FAIL: mutation '$1' did not change $2"; exit 1; fi
  $CXXC $F -I"$O/mut" "$ROOT/tools/smoke/$T.cpp" -o "$O/t_$1"
  if timeout 60 "$O/t_$1" > "$O/neg_$1.log" 2>&1; then echo "[$T] FAIL: negative control '$1' not detected ($ARM)"; exit 1; fi
  echo "[$T] negative control '$1' ($ARM): detected (PASS) -- $(tail -1 "$O/neg_$1.log")"
}
for ARM in fold default; do
  if [[ $ARM == fold ]]; then F="$F0 -DKZ3_PPU_TLS_FOLD=1"; else F="$F0"; fi
  $CXXC $F -I"$O/ok" "$ROOT/tools/smoke/$T.cpp" -o "$O/t_$ARM"
  "$O/t_$ARM"
  neg NEG_USE_CTR entries.inc 's#{ ps3_indirect_call_entry(ctx, target); }#{ (void)target; ps3_indirect_call_entry(ctx, (uint32_t)ctx->ctr); }#'
  if [[ $ARM == fold ]]; then
    neg NEG_SHARED_STATE state.inc 's#^static PPU_THREAD_LOCAL ppu_thr_state t_thr;#static ppu_thr_state t_thr;#'
  else
    neg NEG_SHARED_STATE state.inc 's#^static PPU_THREAD_LOCAL \(int  *g_dispatch_depth\|int  *g_vcall_sp\|uint32_t  *g_vcall_stk\|ppu_icall_slot t_ic\)#static \1#'
  fi
done
echo "[$T] PASS"
