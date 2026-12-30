#ifndef ATHRILL_RISCV_CSR_RV32_H
#define ATHRILL_RISCV_CSR_RV32_H

#include "target_cpu.h"

int riscv_execute_csr32(TargetCoreType *core, const RiscvDecodedInsn *decoded,
	uint32 operation, std_bool immediate);

#if CPU_CONFIG_XLEN == 32
#define RISCV_MISA32 (0x40000000U | (1U << ('I' - 'A')) | (1U << ('M' - 'A')) | \
	(1U << ('C' - 'A')) | (1U << ('U' - 'A')))
#define RISCV_MACHINE_INTERRUPTS ((1U << 3U) | (1U << 7U) | (1U << 11U))
#define RISCV_MSTATUS_TW (1U << 21U)

void riscv_write_csr32(TargetCoreType *core, uint32 number, RiscvReg value);

#if CPU_CONFIG_ESP32C3
void riscv_esp32c3_reset(TargetCoreType *core);
std_bool riscv_esp32c3_csr_access(TargetCoreType *core, uint32 number, RiscvReg *value, std_bool write);
void riscv_begin_count_rv32(TargetCoreType *core);
void riscv_count_rv32(TargetCoreType *core, uint64 clocks, uint64 retired);
#else
/* A change to mcountinhibit takes effect after the instruction that writes it. */
static inline void riscv_begin_count_rv32(TargetCoreType *core)
{
	core->counter_inhibit = core->reg.csr.mcountinhibit;
}

static inline void riscv_count_rv32(TargetCoreType *core, uint64 clocks, uint64 retired)
{
	if ((core->counter_inhibit & 1U) == 0U) {
		core->internal_cycle += clocks;
	}
	if ((core->counter_inhibit & 4U) == 0U) {
		core->internal_instret += retired;
	}
}
#endif
#endif

#endif
