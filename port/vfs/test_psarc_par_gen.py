#!/usr/bin/env python3
"""Synthetic PSARC-like data for test_psarc_par.sh (no game data): writes <dir>/arc.bin (concatenated entry spans),
<dir>/blocks.u32 (little-endian stored-size table), <dir>/cases.tsv (name first_block size offset expect) and
<dir>/<name>.raw (the expected output). Deterministic (seeded). Usage: gen.py DIR [--bench MB]"""
import os, random, struct, sys, zlib

BS = 65536
d = sys.argv[1]
bench_mb = int(sys.argv[sys.argv.index('--bench') + 1]) if '--bench' in sys.argv else 0
rnd = random.Random(1234)
os.makedirs(d, exist_ok=True)
arc = bytearray(); table = []; cases = []

def text(n):   # compressible, game-data-like: repeated structured records with some noise
    out = bytearray()
    while len(out) < n:
        out += struct.pack('<IIff', rnd.randrange(1 << 12), rnd.randrange(1 << 20), rnd.random(), rnd.random()) * rnd.randrange(1, 6)
        if rnd.random() < 0.3: out += bytes(rnd.randrange(256) for _ in range(rnd.randrange(8, 64)))
    return bytes(out[:n])

def add(name, raw, mode='normal', expect='ok'):
    first = len(table); off = len(arc)
    nb = (len(raw) + BS - 1) // BS
    for i in range(nb):
        blk = raw[i * BS:(i + 1) * BS]
        want = len(blk)
        c = zlib.compress(blk, 6)
        if mode == 'mixed' and i % 3 == 1: c = blk              # stored raw (stored size == bytes wanted)
        elif len(c) >= want: c = blk                             # PSARC stores incompressible blocks raw
        if mode == 'corrupt' and i == nb // 2:
            c = bytearray(c); c[len(c) // 2] ^= 0xFF; c[2:6] = b'\xde\xad\xbe\xef'; c = bytes(c)
        if mode == 'short' and i == 0 and nb > 2:                # zlib of fewer bytes than the block holds (non-last block)
            c = zlib.compress(blk[:want - 100], 6)
        arc.extend(c)
        table.append(0 if len(c) == BS else len(c))
    open(f'{d}/{name}.raw', 'wb').write(raw)
    cases.append((name, first, len(raw), off, expect))

add('one_block', text(30000))
add('two_blocks_exact', text(2 * BS))
add('ragged', text(7 * BS + 12345))
add('big_mixed', text(40 * BS + 777), 'mixed')
add('random_stored', bytes(rnd.randrange(256) for _ in range(5 * BS + 9)))
add('zeros', bytes(33 * BS))
add('corrupt_block', text(9 * BS + 5), 'corrupt')
add('short_inflate', text(6 * BS), 'short')
add('many_batches', text(300 * BS + 1), 'mixed')               # compressed span crosses the 8 MiB batch size only with --bench data
if bench_mb:
    add('bench', text(bench_mb << 20))
open(f'{d}/arc.bin', 'wb').write(arc)
open(f'{d}/blocks.u32', 'wb').write(b''.join(struct.pack('<I', t) for t in table))
open(f'{d}/cases.tsv', 'w').write(''.join('\t'.join(map(str, c)) + '\n' for c in cases))
