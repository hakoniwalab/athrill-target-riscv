#include "csr_rv32.h"
#include <stdio.h>

#define TDATA1_FIXED 0x23e00000U
#define USTATUS 0x11U	/* UIE and UPIE */
#define COUNT_CYCLE 1U
#define COUNT_INST 2U
#define COUNT_ENABLE 1U
#define COUNT_SATURATE 2U

void riscv_esp32c3_reset(TargetCoreType *core)
{
	RiscvCsrType *csr = &core->reg.csr;
	unsigned i;

	/* TRM 1.4.2 and 1.7.5: the other fields start at zero. */
	csr->mtvec = 1U;
	csr->utvec = 1U;
	/* TRM 1.5.2: there is no mie. The interrupt controller masks; mip is what it offers. */
	csr->mie = 0xffffffffU;
	csr->mpcmr = COUNT_ENABLE | COUNT_SATURATE;
	for (i = 0U; i < 8U; i++) {
		csr->tdata1[i] = TDATA1_FIXED;
	}
}

static uint32 trigger_control(TargetCoreType *core, uint32 value)
{
	uint32 match = (value >> 7U) & 15U;

	/* TRM 1.7.5: only exact and masked matches are available in M-mode. */
	value &= 0x0010004fU;
	if (match != 0U) {
		value |= 1U << 7U;
	}
	if (!core->warned_trigger && (value & 7U) != 0U && (value & 0x48U) != 0U) {
		fprintf(stderr, "WARNING: ESP32-C3 triggers are stored but never fire\n");
		core->warned_trigger = TRUE;
	}
	return TDATA1_FIXED | value;
}

/*
 * TRM 1.4.1, 1.4.2 and 1.7.5. PMP and privilege checks are shared with RV32.
 * The mask ROM also uses registers that the TRM does not list: the user trap
 * registers of the withdrawn N extension, kept here without user traps, and
 * the performance counters at user addresses.
 */
std_bool riscv_esp32c3_csr_access(TargetCoreType *core, uint32 number, RiscvReg *value, std_bool write)
{
	RiscvCsrType *csr = &core->reg.csr;
	RiscvReg *reg;
	uint32 mask = 0xffffffffU;

	switch (number) {
	case 0xf11U:
		*value = 0x612U;
		return !write;
	case 0xf12U:
		*value = 0x80000001U;
		return !write;
	case 0xf13U:
		*value = 1U;
		return !write;
	case 0xf14U:
	case 0x804U:
		*value = 0U;
		return !write;
	case 0x300U:
		reg = &csr->mstatus;
		mask = RISCV_MSTATUS_TW | 0x1888U | USTATUS;
		if (write) {
			/* MPP follows bit 11 alone. */
			*value = (*value & ~0x1000U) | ((*value & 0x800U) << 1U);
		}
		break;
	case 0x301U:
		*value = RISCV_MISA32;
		return TRUE;
	case 0x000U:
		if (write) {
			csr->mstatus = (csr->mstatus & ~USTATUS) | (*value & USTATUS);
		}
		else {
			*value = csr->mstatus & USTATUS;
		}
		return TRUE;
	case 0x005U:
	case 0x305U:
		reg = number == 0x005U ? &csr->utvec : &csr->mtvec;
		if (write) {
			*value = (*value & ~0xffU) | 1U;
		}
		break;
	case 0x340U:
		reg = &csr->mscratch;
		break;
	case 0x041U:
	case 0x341U:
		reg = number == 0x041U ? &csr->uepc : &csr->mepc;
		mask = ~1U;
		break;
	case 0x042U:
	case 0x342U:
		reg = number == 0x042U ? &csr->ucause : &csr->mcause;
		mask = 0x8000001fU;
		break;
	case 0x343U:
		reg = &csr->mtval;
		break;
	case 0x7a0U:
		reg = &csr->tselect;
		if (write && *value > 7U) {
			*value = 7U;
		}
		break;
	case 0x7a1U:
		reg = &csr->tdata1[csr->tselect];
		if (write) {
			*value = trigger_control(core, *value);
		}
		break;
	case 0x7a2U:
		reg = &csr->tdata2[csr->tselect];
		break;
	case 0x7a5U:
		reg = &csr->tcontrol;
		mask = 0x88U;
		break;
	case 0x7e0U:
	case 0x800U:
		reg = &csr->mpcer;
		mask = 0x7ffU;
		break;
	case 0x7e1U:
	case 0x801U:
		reg = &csr->mpcmr;
		mask = 3U;
		break;
	case 0x7e2U:
	case 0x802U:
		reg = &csr->mpccr;
		if (write) {
			core->counter_events = 0U;
		}
		break;
	case 0x803U:
		reg = &csr->cpu_gpio_oen;
		mask = 0xffU;
		break;
	case 0x805U:
		reg = &csr->cpu_gpio_out;
		mask = 0xffU;
		break;
	default:
		return FALSE;
	}
	if (write) {
		*reg = *value & mask;
	}
	else {
		*value = *reg;
	}
	return TRUE;
}

void riscv_begin_count_rv32(TargetCoreType *core)
{
	/* TRM 1.4.2: a CSR write changes counting from the next instruction. */
	core->counter_mode = core->reg.csr.mpcmr;
	core->counter_events = core->is_halt ? 0U : core->reg.csr.mpcer;
}

void riscv_count_rv32(TargetCoreType *core, uint64 clocks, uint64 retired)
{
	uint64 count = core->reg.csr.mpccr;

	core->internal_instret += retired;
	if ((core->counter_mode & COUNT_ENABLE) == 0U || core->counter_events == 0U) {
		return;
	}
	/* Simultaneous events count once, so CYCLE includes INST. */
	if ((core->counter_events & COUNT_CYCLE) != 0U) {
		count += clocks;
	}
	else if ((core->counter_events & COUNT_INST) != 0U) {
		count += retired;
	}
	else if (!core->warned_counter) {
		fprintf(stderr, "WARNING: ESP32-C3 performance counter models only CYCLE and INST\n");
		core->warned_counter = TRUE;
	}
	if ((core->counter_mode & COUNT_SATURATE) != 0U && count > 0xffffffffU) {
		count = 0xffffffffU;
	}
	core->reg.csr.mpccr = (uint32)count;
}
