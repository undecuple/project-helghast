/* KZ3 patch 2236 (KZ3_PPU_ISA): the half of the [ppu-isa] boot self-test that is built with the lifted PPU sources'
 * own compile options (port/kz3/CMakeLists.txt gives this file KZ3_PPU_LIFTED_OPTS: -mfma when KZ3_PPU_ISA=ON). It
 * runs runtime/ppu/ppu_vmx.h's vmaddfp / vnmsubfp and fmaf the way the lifted code does; ppu_isa_ref.cpp runs the
 * same inputs through the scalar path built without FMA and compares. A toolchain that miscompiles the -mfma code on
 * the player's machine then says so in the log at boot instead of as wrong game maths. */
#include <stdint.h>
#include <math.h>
#include "ppu_vmx.h"

extern "C" unsigned kz3_ppu_isa_probe(const uint8_t (*in)[48], const uint32_t* vscr, uint8_t (*madd)[16],
                                      uint8_t (*nmsub)[16], const float (*fin)[3], float* fout, int n)
{
    for (int i = 0; i < n; i++) {
        vmx_vmaddfp(madd[i], in[i], in[i] + 16, in[i] + 32, vscr[i]);
        vmx_vnmsubfp(nmsub[i], in[i], in[i] + 16, in[i] + 32, vscr[i]);
        fout[i] = fmaf(fin[i][0], fin[i][1], fin[i][2]);
    }
    unsigned flags = 0;
#if defined(__FMA__)
    flags |= 1u;
#endif
#if defined(VMX_SIMD_FMA)
    flags |= 2u;
#endif
#if defined(KZ3_PPU_PROBE_CMODEL_SMALL)
    flags |= 4u;
#endif
#if defined(KZ3_PPU_PROBE_TRAMP_TEB)
    flags |= 8u;
#endif
#if defined(KZ3_PPU_ACC_FAST) && KZ3_PPU_ACC_FAST   /* the lifted sources' own define (KZ3_PPU_ACC_FAST=ON) */
    flags |= 16u;
#endif
#if defined(KZ3_PPU_PROBE_TLS_FOLD)
    flags |= 32u;
#endif
    return flags;
}
