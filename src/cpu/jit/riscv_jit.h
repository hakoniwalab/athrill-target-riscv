#ifndef ATHRILL_RISCV_JIT_H
#define ATHRILL_RISCV_JIT_H

#include "cpu.h"
#include <stdio.h>

void riscv_jit_init(void);
void riscv_jit_report(FILE *stream);
void riscv_jit_destroy(void);
void riscv_jit_code_changed(void);
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
void riscv_jit_memory_clear(TargetCoreType *core);
void riscv_jit_page_decoded(TargetCoreType *core, uint64 base);
#endif
uint64 jit_execute_block(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 budget, uint64 *clock);

#endif
