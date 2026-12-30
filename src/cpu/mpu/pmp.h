#ifndef ATHRILL_RISCV_PMP_H
#define ATHRILL_RISCV_PMP_H
#include "target_cpu.h"
#define PMP_R 0x01U
#define PMP_W 0x02U
#define PMP_X 0x04U
#define PMP_A_MASK 0x18U
#define PMP_A_TOR 0x08U
#define PMP_A_NA4 0x10U
#define PMP_A_NAPOT 0x18U
#define PMP_L 0x80U

static inline uint8 pmp_cfg(const TargetCoreType *core, unsigned index)
{
#if CPU_CONFIG_XLEN == 32
    return (uint8)(core->reg.csr.pmpcfg[index / 4U] >> ((index % 4U) * 8U));
#else
    return (uint8)((uint64)core->reg.csr.pmpcfg[index / 8U] >> ((index % 8U) * 8U));
#endif
}

std_bool riscv_pmp_check(const TargetCoreType *core, uint64 addr, uint32 size, CpuMemoryAccessType access);
#if CPU_CONFIG_XLEN == 32
std_bool riscv_pmp_check_uncached(const TargetCoreType *core, uint64 addr, uint32 size, CpuMemoryAccessType access);
#endif
void riscv_raise_exception(TargetCoreType *core, RiscvReg cause, RiscvReg tval);
void riscv_raise_interrupt(TargetCoreType *core, RiscvReg cause);
#endif
