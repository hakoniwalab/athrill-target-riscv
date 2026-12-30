#include "intc.h"
#include "csr_rv32.h"

void intc_set_local_interrupt(CoreIdType core_id, uint32 cause, std_bool level)
{
	TargetCoreType *core;
	RiscvReg mask;

	if ((core_id >= CPU_CONFIG_CORE_NUM) || (cause >= CPU_CONFIG_XLEN)) {
		return;
	}
	core = &virtual_cpu.cores[core_id].core;
	mask = (RiscvReg)1U << cause;
#if CPU_CONFIG_XLEN == 32 && !CPU_CONFIG_ESP32C3
	if ((mask & RISCV_MACHINE_INTERRUPTS) == 0U) {
		return;
	}
#endif
	if (level) {
		core->reg.csr.mip |= mask;
	} else {
		core->reg.csr.mip &= ~mask;
	}
	if ((core->reg.csr.mip & core->reg.csr.mie) != 0U) {
		core->is_halt = FALSE;
	}
}

void intc_cpu_trigger_interrupt(CoreIdType core_id, int intno)
{
	if (intno >= 0) {
		intc_set_local_interrupt(core_id, (uint32)intno, TRUE);
	}
}

std_bool intc_take_interrupt(TargetCoreType *core, uint32 *cause)
{
	RiscvReg pending = core->reg.csr.mip & core->reg.csr.mie;

	if (!intc_interrupt_takeable(core)) {
		return FALSE;
	}
#if CPU_CONFIG_ESP32C3
	/* The interrupt controller offers one at a time. */
	*cause = (uint32)__builtin_ctz(pending);
#else
	if ((pending & (1ULL << 11U)) != 0U) {
		*cause = 11U;
#if CPU_CONFIG_XLEN == 32
	} else if ((pending & (1U << 3U)) != 0U) {
		*cause = 3U;
#endif
	} else if ((pending & (1ULL << 7U)) != 0U) {
		*cause = 7U;
	} else {
		*cause = 3U;
	}
#endif
	return TRUE;
}
