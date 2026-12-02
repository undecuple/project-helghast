#!/usr/bin/env bash
# Host test for KZ3 patch 2218 (W0 probes, RSX_W0_PROBES): the pure core in libs/video/rsx_w0.h over a synthetic walker stream, the
# off-equality of the core and of the dispatcher (the toolkit's real rsx_dispatch.c with the W0 dirty bitmap armed vs disarmed),
# the [w0] line against the summary regex, eight negative controls (seven fault builds of the core, 1..7, + control 8, a mutated
# rsx_dispatch.c that also bumps const_gen) and static checks of the hooks (gate form, counts, the two macro redirections; a mutated-source control
# must fail them). LIMIT: nothing here runs the hooks inside rsx_live_draw.c (Windows/D3D12 only): their arithmetic is verified
# only by the K4 run. No game data, no GPU; SKIP without patch 2218. CC picks the compiler (default cc); run it for gcc AND clang:
#   nix develop .#ci --command bash -c 'CC=gcc tools/smoke/test_w0_probe.sh'; ... 'CC=clang tools/smoke/test_w0_probe.sh'
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if ! grep -qs rsx_w0_fmt "$V/rsx_w0.h"; then echo "[test_w0_probe] SKIP: no patched toolkit with patch 2218 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/w0-probe"; mkdir -p "$O/mut"
CC="${CC:-cc}"
SRC="$ROOT/tools/smoke/test_w0_probe.c"
W="-std=c11 -Wall -Wextra -Werror -Wno-cpp"   # -Wno-cpp: the nix toolchain's _FORTIFY_SOURCE #warning at -O0
build() { local out="$1"; shift; $CC $W "$@" -I"$V" -I"$PT/include" "$SRC" "$V/rsx_dispatch.c" -o "$out" -lm; }
run() { "$1" 2>&1 | grep -v 'COLOR_MASK .* has reserved bits'; return "${PIPESTATUS[0]}"; }

# the build matrix: -O0, -O1, -O2, and -O1 with the sanitizers
clean() { run "$O/t" > "$O/t.out" || { cat "$O/t.out"; echo "[test_w0_probe] FAIL ($*)"; exit 1; }; echo "$(tail -1 "$O/t.out") ($*)"; }
for opt in -O0 -O1 -O2; do build "$O/t" $opt; clean "$CC $opt"; done
build "$O/t" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
clean "$CC -O1 ASan+UBSan"

# the [w0] line parses with the summary regex (the fields a summary script reads)
python3 -I - "$O/t.out" <<'PY'
import re, sys
line = next(l[6:] for l in open(sys.argv[1]) if l.startswith("LINE: "))
F = r"(-?[0-9.]+)"
RX = re.compile(r"^\[w0\] t=" + F + r" fl=" + F + r" grp=" + F + r" us<10/20/40/80/\+=" + F + "/" + F + "/" + F + "/" + F + "/" + F +
                r" grp_us " + F + r" \| seal drain " + F + r" \(in-grp " + F + r"\) " + F + r"ms chunk " + F + r" \(in-grp " + F +
                r" nosub " + F + r"\) " + F + r"ms sealed% d" + F + r" c" + F + r" serial% " + F + r" \(pso " + F + r" tex " + F +
                r" wbd " + F + r"\) \| smp take " + F + r" hit " + F + r" scan " + F + r"/draw distinct " + F + r" retake " + F +
                r" \(vring " + F + r" present " + F + r" smpwrap " + F + r" srvwrap " + F + r" movie " + F + r" newframe " + F +
                r" none " + F + r"\) segdup " + F + r" wraps " + F + r" srv " + F + r" seg@wrap " + F + r" single " + F + r" ord@wrap " + F +
                r" units " + F + r" nfscan " + F + r" \| pso lk " + F + r" probes/lk " + F + r" miss " + F + r" await " + F + r" n " + F +
                r" drain " + F + r"ms \| gp " + F + r" touch " + F + r" drain " + F + r" ent " + F + r" " + F + r"ms skip " + F +
                r" \| vc up " + F + r"MB chg " + F + r"MB span " + F + r"MB n " + F + r" \| pc up " + F + r"MB chg " + F + r"MB n " + F +
                r" \| key n " + F + r" full " + F + r"% shape " + F + r"% ovf " + F + r" \(mode 2\) \| pkt " + F + r"us " + F + r"KB n " + F +
                r" \(mode 2\)(?: \[top (?:[A-Za-z0-9_?]+:-?[0-9]+ [dcnDCN] [0-9.]+)(?:\|[A-Za-z0-9_?]+:-?[0-9]+ [dcnDCN] [0-9.]+)*\])?$")
m = RX.match(line.strip())
if not m: print("[FAIL] the [w0] line does not match the summary regex:\n" + line); sys.exit(1)
v = [float(x) if x and re.match(r"^-?[0-9.]+$", x) else x for x in m.groups()]
# flip 5 of the stream: 10 groups of 30 us, drains 3 (2 in a group), sealed d20 c10, serial 30
want = {1: 1.0, 2: 10.0, 5: 10.0, 8: 30.0, 9: 3.0, 10: 2.0, 16: 20.0, 17: 10.0, 18: 30.0}   # index into the groups (0 = t)
bad = [(i, v[i], w) for i, w in want.items() if abs(v[i] - w) > 1e-9]
if bad: print("[FAIL] parsed [w0] fields differ (group index, got, want): %r" % bad); sys.exit(1)
print("[test_w0_probe] [w0] line parses with the summary regex: PASS")
PY

# negative controls: every fault build must FAIL (nonzero exit)
for n in 1 2 3 4 5 6 7 8; do
  if [[ $n == 8 ]]; then
    # control 8: the RD hook also bumps const_gen (a guest-visible change of the dispatcher): the dispatcher equality must catch it
    sed 's#if (g_rsx_w0_cdirty_on) g_rsx_w0_cdirty\[slot >> 6\] |= 1ull << (slot \& 63u);#if (g_rsx_w0_cdirty_on) { g_rsx_w0_cdirty[slot >> 6] |= 1ull << (slot \& 63u); rsx->const_gen++; }#' "$V/rsx_dispatch.c" > "$O/mut/rsx_dispatch.c"
    if cmp -s "$V/rsx_dispatch.c" "$O/mut/rsx_dispatch.c"; then echo "[FAIL] control 8: the mutation did not change rsx_dispatch.c"; exit 1; fi
    $CC $W -O1 -I"$V" -I"$PT/include" "$SRC" "$O/mut/rsx_dispatch.c" -o "$O/tf$n" -lm
  else
    build "$O/tf$n" -O1 -DRSX_W0_TEST_FAULT=$n
  fi
  if run "$O/tf$n" >"$O/tf$n.out"; then echo "[FAIL] negative control $n did not fail"; exit 1; fi
  echo "[test_w0_probe] control $n fails as required: $(grep -m1 FAIL "$O/tf$n.out" | sed "s|.*test_w0_probe.c:|line |" | cut -c1-90)"
done

# static checks
CG="$V/cellGcmSys.c"; LD="$V/rsx_live_draw.c"; RD="$V/rsx_dispatch.c"; H="$V/rsx_w0.h"
if grep -nE 'windows\.h|d3d12|vulkan|_mm_|__asm' "$H"; then echo "[FAIL] rsx_w0.h is not pure"; exit 1; fi
bf=$(grep -rnE -e '-DRSX_W0_TEST_FAULT|define +RSX_W0_TEST_FAULT +[1-9]' "$ROOT/port/kz3" "$ROOT/cmake" "$ROOT/tools/build-kz3.sh" "$ROOT/tools/ci" "$ROOT/third_party/ps3recomp/CMakeLists.txt" 2>/dev/null || true)
if [ -n "$bf" ]; then echo "$bf"; echo "[FAIL] a build file defines RSX_W0_TEST_FAULT"; exit 1; fi
cat > "$O/static.py" <<'PY'
import re, sys
ld_p, rd_p, cg_p = sys.argv[1:4]
ld, rd, cg = (open(p, encoding="utf-8", errors="replace").read() for p in (ld_p, rd_p, cg_p))
bad = []
def code(line):   # the line without a trailing comment, and None for a comment line
    s = line.strip()
    if s.startswith(("*", "/*", "//")): return None
    return line.split("/*")[0]
# the switch is read once, in cellGcmSys.c only
if cg.count('getenv("RSX_W0_PROBES")') != 1: bad.append('getenv("RSX_W0_PROBES") appears %d times in cellGcmSys.c, want 1' % cg.count('getenv("RSX_W0_PROBES")'))
for n, s in (("rsx_live_draw.c", ld), ("rsx_dispatch.c", rd)):
    if "RSX_W0_PROBES\")" in s and "getenv(\"RSX_W0_PROBES\")" in s: bad.append("%s reads RSX_W0_PROBES" % n)
for pin, k in (("rsx_w0 g_rsx_w0;", 1), ("gcm_w0_init(on); }", 1), ("rsx_w0_fmt(ln, sizeof ln, tnow, tk, &g_rsx_w0, &wcur, &wprev);", 1), ("rsx_w0_snap(&g_rsx_w0, &wcur);", 1)):
    if cg.count(pin) != k: bad.append("cellGcmSys.c: %r appears %d times, want %d" % (pin, cg.count(pin), k))
if "if (g_rsx_w0.on) {   /* patch 2218: the [w0] line" not in cg: bad.append("cellGcmSys.c: the printer is not behind `if (g_rsx_w0.on) {`")
L = ld.splitlines()
# the two macro redirections: defined once, no call before them, the body called only by the probe wrapper
for d in ("#define ld_flush(r) ld_flush_w0((r), __func__, __LINE__)", "#define ld_submit_nowait() ld_submit_nowait_at(__func__, __LINE__)"):
    if ld.count(d) != 1: bad.append("rsx_live_draw.c: %r appears %d times, want 1" % (d, ld.count(d)))
if len(re.findall(r"^#define ld_flush\(", ld, re.M)) != 1 or len(re.findall(r"^#define ld_submit_nowait\(\)", ld, re.M)) != 1: bad.append("a redirect macro is defined more than once")
def first(pat):
    for i, l in enumerate(L):
        if pat in l: return i
    return -1
dfl, dsub = first("#define ld_flush(r)"), first("#define ld_submit_nowait()")
wdef = first("static void ld_flush_w0_body(ld_flush_reason reason, const char* fn, int line)")   # patch 2241 split the wrapper: the body (the only ld_flush(reason) caller) comes first
if wdef < 0: wdef = first("static void ld_flush_w0(ld_flush_reason reason, const char* fn, int line)")
for i, l in enumerate(L):
    c = code(l)
    if c is None: continue
    if "ld_flush(LD_FLUSH" in c and i < dfl: bad.append("rsx_live_draw.c:%d ld_flush call before the probe redirect: %s" % (i + 1, l.strip()[:100]))
    if re.search(r"\bld_flush\(reason\)", c) and not (wdef < i < dfl): bad.append("rsx_live_draw.c:%d ld_flush(reason) outside ld_flush_w0" % (i + 1))
    if re.search(r"\bld_submit_nowait\(\)", c) and i < dsub: bad.append("rsx_live_draw.c:%d ld_submit_nowait() before the probe redirect" % (i + 1))
n_calls = sum(1 for l in L if code(l) and "ld_flush(LD_FLUSH" in code(l))
if n_calls < 20: bad.append("only %d ld_flush(LD_FLUSH...) call sites found (the reviewed tree has 23)" % n_calls)
if len(re.findall(r"^static void ld_submit_nowait_body\(void\)\s*(?:/\*.*)?$", ld, re.M)) != 1: bad.append("ld_submit_nowait_body: want exactly 1 definition")
if re.search(r"^static void ld_submit_nowait\(void\)", ld, re.M): bad.append("the old ld_submit_nowait definition is still there")
at = next((i for i, l in enumerate(L) if l.strip() == "static void ld_submit_nowait_at(const char* fn, int line)"), -1)   # the definition, not the declaration
at_end = next((j for j in range(at + 1, len(L)) if L[j].startswith("}")), -1) if at >= 0 else -1
calls = [i for i, l in enumerate(L) if code(l) and "ld_submit_nowait_body();" in code(l)]
if at < 0 or len(calls) != 2 or not all(at < i < at_end for i in calls): bad.append("ld_submit_nowait_body() must be called exactly twice, only inside ld_submit_nowait_at (calls at %s)" % [i + 1 for i in calls])
# every rsx_w0_* hook in rsx_live_draw.c behind the exact on-gate on its own line
HOOK = re.compile(r"\brsx_w0_(?!mix\b|fnv\b)[a-z_]+\(")
GATE = re.compile(r"\bif \(__builtin_expect\(g_rsx_w0\.on, 0\)(?: && [A-Za-z0-9_.!=<>& ]+)?\) [^;]*?\brsx_w0_[a-z_]+\(")
counts = {}
for i, l in enumerate(L):
    c = code(l)
    if c is None or not HOOK.search(c): continue
    if re.match(r"\s*(static|#define)\b", c): continue
    if not GATE.search(c): bad.append("rsx_live_draw.c:%d hook not behind `if (__builtin_expect(g_rsx_w0.on, 0))`: %s" % (i + 1, l.strip()[:110]))
    for h in HOOK.findall(c): counts[h] = counts.get(h, 0) + 1
want = {"rsx_w0_gp(": 1, "rsx_w0_smp_hit(": 1, "rsx_w0_smp_take(": 1, "rsx_w0_smp_reset(": 4, "rsx_w0_smp_wrap(": 1, "rsx_w0_smp_nf(": 1,
        "rsx_w0_seal(": 2, "rsx_w0_tex_up(": 1, "rsx_w0_pso_drain(": 2, "rsx_w0_pso(": 3, "rsx_w0_pso_latch(": 1, "rsx_w0_pc(": 1, "rsx_w0_vc(": 1,
        "rsx_w0_wbd_skip(": 1, "rsx_w0_wbd(": 1, "rsx_w0_pkt(": 1, "rsx_w0_grp_begin(": 1, "rsx_w0_grp_end(": 1, "rsx_w0_key(": 1}
for h, k in want.items():
    if counts.get(h, 0) != k: bad.append("rsx_live_draw.c: hook %s appears %d times, reviewed %d" % (h, counts.get(h, 0), k))
for h in counts:
    if h not in want: bad.append("rsx_live_draw.c: unreviewed hook %s" % h)
for pin, k in (("    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_begin(r);   /* patch 2218: opens here", 1),
               ("    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_end();   /* patch 2218: closes", 1),
               ("ld_w0_group_begin(", 3), ("ld_w0_group_end(", 2),
               ("if (g_rsx_w0_cdirty_on) g_rsx_w0_cdirty[108u >> 6] |= 0xFull << (108u & 63u);", 1),
               ("if (__builtin_expect(!g_rsx_w0.on, 1)) { ld_flush(reason); return; }", 1),
               ("if (__builtin_expect(!g_rsx_w0.on, 1)) { ld_submit_nowait_body(); return; }", 1)):
    if ld.count(pin) != k: bad.append("rsx_live_draw.c: pinned text (%d times expected, %d found): %s" % (k, ld.count(pin), pin))
def before(a, b, what):
    i, j = ld.find(a), ld.find(b)
    if i < 0 or j < 0 or i >= j: bad.append("order: " + what)
# the group opens inside sink_end_impl after the empty / movie early returns and the pre-record chunk submit, before the draw records
impl = ld.find("static void sink_end_impl(void* user, const rsx_dispatch* r)\n{")
open_ = ld.find("    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_begin(r);")
seen = ld.find("    g_ld_stats.groups_seen++;\n", impl)
sub = ld.find("        ld_submit_nowait();   /* patch 2029: before this draw records anything */", impl)
rec = ld.find("    LDW_T0(pre_t0);", impl)
if not (0 <= impl < seen < sub < open_ < rec): bad.append("order: the group probe must open in sink_end_impl after groups_seen++ and the 2029 chunk submit, before LDW_T0(pre_t0)")
before("else sink_end_impl(user, r);", "    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_end();", "the group probe closes after sink_end_impl")
before("rsx_w0_smp_wrap(&g_rsx_w0, srv_ring_full, g.smp_ring_used);", "        ld_ring_reset(RR_SITE_DESC, rsx_rr_desc_mask(smp_only));", "the wrap probe reads the cursor before it resets")
# patch 2217 moved the cursor stores into ld_ring_reset: each per-cause reset probe sits right before its site's ld_ring_reset call
for rc, site in (("PRESENT", "PRESENT"), ("MOVIE", "MOVIE"), ("VRING", "VTX"), ("NEWFRAME", "FRAME")):
    pin = "if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_smp_reset(&g_rsx_w0, RSX_W0_RC_%s);   /* patch 2218 */\n" % rc
    i = ld.find(pin)
    if i < 0 or not ld[i + len(pin):].lstrip(" ").startswith("ld_ring_reset(RR_SITE_%s," % site): bad.append("order: the %s reset probe is not right before ld_ring_reset(RR_SITE_%s)" % (rc, site))
# patch 2215's key-memo hit is counted as a lookup with 0 probes, its drains timed like the scan path's
if ld.count("rsx_w0_pso(&g_rsx_w0, 0u, 0, g.psos[i].pending != 0);   /* patch 2218; 2215: a key-memo hit skips the scan (0 probes) */") != 1: bad.append("rsx_live_draw.c: the 2215 key-memo hit is not counted as a PSO lookup")
# the off-owner path of ld_wbd_touch only counts and returns
if "if (g_wbd_owner != GetCurrentThreadId()) { if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_wbd_skip(&g_rsx_w0); return; }" not in ld: bad.append("ld_wbd_touch: the off-owner path changed")
# rsx_dispatch.c: every write of the bitmap behind `if (g_rsx_w0_cdirty_on)`, never a read, and const_gen untouched by those lines
for i, l in enumerate(rd.splitlines()):
    c = code(l)
    if c is None or "g_rsx_w0_cdirty" not in c: continue
    if re.match(r"\s*(uint64_t g_rsx_w0_cdirty\[8\];|int g_rsx_w0_cdirty_on;)\s*$", c): continue
    if not re.match(r"\s*if \(g_rsx_w0_cdirty_on\) ", c): bad.append("rsx_dispatch.c:%d bitmap access not behind `if (g_rsx_w0_cdirty_on)`: %s" % (i + 1, l.strip()[:100]))
    if "const_gen" in c or "rsx->" in c: bad.append("rsx_dispatch.c:%d the W0 line touches dispatcher state" % (i + 1))
if len(re.findall(r"if \(g_rsx_w0_cdirty_on\) ", rd)) != 2: bad.append("rsx_dispatch.c: want exactly 2 gated bitmap writes (upload, seed)")
if bad:
    print("\n".join("[FAIL] " + b for b in bad)); sys.exit(1)
PY
python3 -I "$O/static.py" "$LD" "$RD" "$CG"
echo "[test_w0_probe] static checks ok"
# mutated-source controls: one gate removed in rsx_live_draw.c, a redirect macro removed, an ld_flush call moved before the
# redirect, a bitmap write ungated in rsx_dispatch.c, the 2215 key-memo lookup probe removed, a reset probe moved after its
# 2217 ld_ring_reset: the static check must fail each
smut() {   # name, file (LD|RD), python replace (old, new)
  cp "$LD" "$O/mut/ld.c"; cp "$RD" "$O/mut/rd.c"
  local f="$O/mut/ld.c"; [[ $2 == RD ]] && f="$O/mut/rd.c"
  python3 -I - "$f" "$3" "$4" <<'PY'
import sys
p, a, b = sys.argv[1:4]
s = open(p, encoding="utf-8", errors="replace").read()
if s.count(a) < 1: sys.exit("mutation anchor not found: " + a)
open(p, "w", encoding="utf-8").write(s.replace(a, b, 1))
PY
  if python3 -I "$O/static.py" "$O/mut/ld.c" "$O/mut/rd.c" "$CG" >/dev/null 2>&1; then echo "[FAIL] static-check control '$1' not detected"; exit 1; fi
  echo "[test_w0_probe] static-check control '$1': detected (PASS)"
}
smut ungated LD 'if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_smp_hit(&g_rsx_w0, i);' 'rsx_w0_smp_hit(&g_rsx_w0, i);'
smut nomacro LD '#define ld_submit_nowait() ld_submit_nowait_at(__func__, __LINE__)' '/* removed */'
smut early-flush LD '#include "rsx_w0.h"   /* patch 2218: W0 probes (RSX_W0_PROBES) */' '#include "rsx_w0.h"
static void early_(void) { ld_flush(LD_FLUSH_READBACK); }'
smut early-open LD '        ld_submit_nowait();   /* patch 2029: before this draw records anything */
    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_begin(r);' '    if (__builtin_expect(g_rsx_w0.on, 0)) ld_w0_group_begin(r);
        ld_submit_nowait();   /* patch 2029: before this draw records anything */'
smut rd-ungated RD 'if (g_rsx_w0_cdirty_on) g_rsx_w0_cdirty[slot >> 6]' 'g_rsx_w0_cdirty[slot >> 6]'
# rebase onto 2215/2217: the key-memo hit loses its lookup probe; a reset probe moves after its site's ld_ring_reset
smut no-memo-probe LD '                if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_pso(&g_rsx_w0, 0u, 0, g.psos[i].pending != 0);' '                /* removed */'
smut late-reset LD '        if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_smp_reset(&g_rsx_w0, RSX_W0_RC_VRING);   /* patch 2218 */
        ld_ring_reset(RR_SITE_VTX, rsx_rr_site_mask(RR_SITE_VTX));' '        ld_ring_reset(RR_SITE_VTX, rsx_rr_site_mask(RR_SITE_VTX));
        if (__builtin_expect(g_rsx_w0.on, 0)) rsx_w0_smp_reset(&g_rsx_w0, RSX_W0_RC_VRING);   /* patch 2218 */'
echo "[test_w0_probe] PASS"
