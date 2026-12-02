/* Killzone 3 port: inflate the blocks of one PSARC entry on a small worker pool (resource-easing RE-08).
 *
 * The serial readers (port/kz3/psarc_vfs.cpp read_entry, port/vfs/kz3_overlay.c psarc_read) walk an entry block by block:
 * read the stored span, inflate it, append. Blocks are independent (a PSARC block is its own zlib stream), so this reads
 * the compressed bytes in order on the calling thread (the archive handle is not thread safe) and inflates the blocks of
 * each read batch on `workers` threads, every block straight into its own slot of the output (block i -> out + i * block_size).
 * The caller still returns only when the whole entry is in memory, so what the game waits on and the bytes it gets are
 * unchanged; only the time inside the call shrinks.
 *
 * Switch KZ3_PSARC_PAR (default on): unset, empty or 1 = auto (min(4, cores - 2), at least 2); 0 = serial; N >= 2 = N workers
 * (capped at 16). Not output-changing: any block that does not come out as exactly the bytes the serial walk would
 * place (inflate failure, short output, a stored size above block_size) makes the call return KZ3_PSARC_PAR_FALLBACK
 * and the caller reruns its serial walk, so the result and the failure modes are the serial ones.
 * Host test and microbench: port/vfs/test_psarc_par.sh. */
#ifndef KZ3_PSARC_PAR_H
#define KZ3_PSARC_PAR_H
#include <stddef.h>
#include <stdint.h>
#include "kz3_overlay.h"       /* kz3_inflate_fn */
#include "kz3_splitfile.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KZ3_PSARC_PAR_OK 0
#define KZ3_PSARC_PAR_ERROR (-1)      /* archive read failed or the block table is too short: the serial walk fails the same way */
#define KZ3_PSARC_PAR_FALLBACK 1      /* anomaly: rerun the serial walk (it re-seeks, nothing was kept) */

/* Worker count from KZ3_PSARC_PAR (read once); 0 = off. */
int kz3_psarc_par_workers(void);
/* Pure helper for tests: the count for a switch value and a core count. */
int kz3_psarc_par_workers_for(const char* env, int cores);

/* Inflate the entry that starts at archive byte `offset`, first block index `first_block`, `size` bytes, into out[size].
 * blocks[]: the stored-size table (0 = block_size), nblocks entries. Reads `f` only from the calling thread.
 * workers < 2 or fewer than 2 blocks: returns KZ3_PSARC_PAR_FALLBACK without touching `f`. */
int kz3_psarc_par_read(void* f /* kz3_sf* */, uint64_t offset, const uint32_t* blocks, size_t nblocks, uint32_t first_block,
                       uint32_t block_size, uint64_t size, kz3_inflate_fn inflate, int workers, uint8_t* out);

#ifdef __cplusplus
}
#endif
#endif
