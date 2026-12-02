#!/usr/bin/env python3
"""Post-build check (patch 1167): the SPU gates of spu_context.h are single strong symbols and the code reads them at
their own addresses. MinGW GNU ld 2.46 gave a weak symbol that is not first in its section twice its offset, so code
read the wrong word of the first TU's copy group; this finds that on a finished PE exe.

  tools/spu/check_gate_refs.py --exe build/kz3-win/kz3.exe [--nm x86_64-w64-mingw32-nm] [--strict] [--no-fences]

Checks, exit 1 on any failure:
  1. every gate is defined exactly once and strong (no `.weak.<gate>*` symbol, no duplicate);
  2. rip-relative operands in the executable sections (byte scan over the common memory-operand opcodes: mov, cmp, add,
     test, movzx, lea, ... with a REX/66 prefix, immediate length taken from the opcode) are resolved against the symbol
     table. In the read-mostly group (between g_spu_rm_fence_lo/hi, or between the gate symbols with --no-fences) a
     reference that lands in padding, inside a gate (not at its start) or in a `.weak.*` copy is a mismatch;
  3. with --strict every gate must be referenced at its own address at least once (the tiny test PE; the real exe
     is not required to read every gate, only not to read a wrong word).
The scan is a heuristic over raw bytes (no disassembler: the exe's .text is hundreds of MB); tools/spu/test_spu_gate_link.sh
checks the same property exactly, with objdump, on a tiny PE, and runs this script on it as well. No game data needed
(it reads an exe you built). Prints a one-line summary per gate."""
import argparse, bisect, struct, subprocess, sys

GATES = "g_spu_ls_probe g_spu_smc_watch g_wws_code_probe g_wws_read_probe g_spu_ls_rdiag g_spu_ls_wdiag g_spu_wws_probe g_spu_irqwait_diag".split()
GROUP = GATES[:7]   # g_spu_irqwait_diag stays in plain .data


def pe_sections(path):
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec, = struct.unpack_from("<H", d, pe + 6)
    optsz, = struct.unpack_from("<H", d, pe + 20)
    opt = pe + 24
    base, = struct.unpack_from("<Q", d, opt + 24)
    secs = []
    for i in range(nsec):
        o = opt + optsz + 40 * i
        vsz, va, rsz, raw, = struct.unpack_from("<IIII", d, o + 8)
        chars, = struct.unpack_from("<I", d, o + 36)
        secs.append((base + va, vsz, raw, rsz, chars))
    return d, secs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--nm", default="x86_64-w64-mingw32-nm")
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--no-fences", action="store_true", help="group = span of the gate symbols (tiny test PE)")
    a = ap.parse_args()
    out = subprocess.run([a.nm, "-n", "-S", a.exe], capture_output=True, text=True).stdout
    syms = []   # (addr, size, type, name)
    for l in out.splitlines():
        p = l.split()
        if len(p) == 4:
            syms.append((int(p[0], 16), int(p[1], 16), p[2], p[3]))
        elif len(p) == 3:
            syms.append((int(p[0], 16), 0, p[1], p[2]))
    syms.sort()
    bad = 0
    gate_addr = {}
    for g in GATES:
        defs = [s for s in syms if s[3] == g]
        weak = [s for s in syms if s[3].startswith(".weak." + g)]
        if len(defs) != 1 or weak:
            print(f"FAIL {g}: {len(defs)} definitions, {len(weak)} weak copies (want 1 and 0)")
            bad += 1
        if defs:
            gate_addr[g] = defs[0][0]
    if a.no_fences:
        grp = [s for s in syms if s[3] in GROUP or any(s[3].startswith(".weak." + g) for g in GROUP)]
        lo = min(s[0] for s in grp); hi = max(s[0] + max(s[1], 4) for s in grp)
    else:
        f = {s[3]: s[0] for s in syms if s[3] in ("g_spu_rm_fence_lo", "g_spu_rm_fence_hi")}
        if len(f) != 2:
            print("FAIL: fence symbols g_spu_rm_fence_lo/hi not found (use --no-fences for a test PE)"); return 1
        lo, hi = f["g_spu_rm_fence_lo"] + 64, f["g_spu_rm_fence_hi"]
    starts = [s[0] for s in syms]
    def at(t):
        i = bisect.bisect_right(starts, t) - 1
        return syms[i] if i >= 0 else None
    d, secs = pe_sections(a.exe)
    exact = {g: 0 for g in GATES}; wrong = []
    imm1, imm4 = {0x83, 0x80, 0xC6}, {0x81, 0xC7, 0xF7}
    mem_ops = {0x8B, 0x89, 0x3B, 0x39, 0x03, 0x01, 0x2B, 0x29, 0x0B, 0x09, 0x23, 0x21, 0x33, 0x31, 0x85, 0x84, 0x8D,
               0x88, 0x8A, 0x38, 0x3A, 0x80, 0x83, 0x81, 0xC6, 0xC7, 0xF7, 0xFF, 0xD3, 0xC1}
    import re
    modrm = bytes(r | (0 << 6) | 5 for r in range(0, 64, 8))   # mod=00, rm=101, any reg
    ops = bytes(sorted(mem_ops | {0xB6, 0xB7, 0xBE, 0xBF, 0x10, 0x11, 0x28, 0x29, 0x2E, 0x2F, 0x6F, 0x7F, 0x12, 0x13, 0x16, 0x17, 0x58, 0x59, 0x5C, 0xAF}))
    cand_re = re.compile(b"(?=[" + re.escape(ops) + b"][" + re.escape(modrm) + b"])", re.S)
    for va, vsz, raw, rsz, chars in secs:
        if not chars & 0x20000000:   # IMAGE_SCN_MEM_EXECUTE
            continue
        buf = d[raw:raw + min(vsz, rsz)]
        n = len(buf)
        # candidates: a mem-operand opcode followed by a modrm with mod=00 rm=101 (rip-relative)
        for i in (mo.start() + 1 for mo in cand_re.finditer(buf)):
            if i < 2 or i > n - 6:
                continue
            op = buf[i - 1]
            two = buf[i - 2] == 0x0F and op in (0xB6, 0xB7, 0xBE, 0xBF, 0x10, 0x11, 0x28, 0x29, 0x2E, 0x2F, 0x6F, 0x7F, 0x12, 0x13, 0x16, 0x17, 0x58, 0x59, 0x5C, 0xAF)
            if not (two or op in mem_ops):
                continue
            disp, = struct.unpack_from("<i", buf, i + 1)
            if two:
                imm = 0
            elif op in imm1:
                imm = 1
            elif op in imm4:
                imm = 2 if buf[i - 2] == 0x66 else 4
            else:
                imm = 0
            end = va + i + 5 + imm
            t = end + disp
            if t in gate_addr.values() or lo <= t < hi:
                pass
            else:
                continue
            hit = False
            for g, ga in gate_addr.items():
                if t == ga:
                    exact[g] += 1; hit = True
            if hit or not (lo <= t < hi):
                continue
            s = at(t)
            if s is None or s[3].startswith(".weak.") or s[3] in GROUP:
                bad_ref = True                       # a weak copy, the middle of a gate word, or before any symbol
            else:
                # another strong variable of the group: its own use, unless padding. PE nm prints no sizes, so an unsized
                # symbol extends to the next symbol's start (otherwise indexed reads of the 128-byte
                # g_spu_task_entry_bits array before the gates were all flagged with a 1-byte extent).
                j = bisect.bisect_right(starts, s[0])
                ext = s[1] if s[1] else ((starts[j] - s[0]) if j < len(starts) else 1)
                bad_ref = t >= s[0] + ext or s[3].startswith("g_spu_rm_fence")
            if bad_ref:
                wrong.append((va + i - 1, t, s[3] if s else "(none)"))
    for g in GATES:
        print(f"{g:20s} {gate_addr.get(g, 0):#x}  refs at its own address: {exact[g]}")
        if a.strict and exact[g] == 0:
            print(f"FAIL {g}: no reference at its own address (--strict)"); bad += 1
    for pc, t, nm in wrong[:20]:
        print(f"MISMATCH code {pc:#x} reads {t:#x} = {nm}, not the start of a gate")
    bad += len(wrong)
    print(f"group {lo:#x}..{hi:#x}; {len(wrong)} mismatched reference(s); {'FAIL' if bad else 'OK'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
