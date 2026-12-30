#include "csr_rv32.h"
#include "op_exec.h"
#include "pmp.h"

#if !CPU_CONFIG_ESP32C3
#define COUNTER_MASK 5U

static RiscvReg legal_mstatus(RiscvReg value)
{
	const uint32 mpp = 3U << 11U;

	/* MPRV and all other unimplemented fields read as zero. */
	value &= RISCV_MSTATUS_TW | mpp | (1U << 7U) | (1U << 3U);
	if ((value & mpp) != mpp) {
		value &= ~mpp;
	}
	return value;
}
#endif

static void write_pmpcfg(TargetCoreType *core, unsigned index, RiscvReg value)
{
	RiscvReg old = core->reg.csr.pmpcfg[index];
	RiscvReg result = 0U;
	unsigned shift;

	for (shift = 0U; shift < 32U; shift += 8U) {
		uint32 cfg = (value >> shift) & (PMP_L | PMP_A_MASK | PMP_R | PMP_W | PMP_X);
		if (((old >> shift) & PMP_L) != 0U) {
			cfg = (old >> shift) & 0xffU;
		}
		else if ((cfg & (PMP_R | PMP_W)) == PMP_W) {
			cfg &= ~(PMP_R | PMP_W | PMP_X);
		}
		result |= cfg << shift;
	}
	if (old != result) {
		core->reg.csr.pmpcfg[index] = result;
		core->pmp_epoch++;
	}
}

static void write_pmpaddr(TargetCoreType *core, unsigned index, RiscvReg value)
{
	RiscvCsrType *csr = &core->reg.csr;

	if ((pmp_cfg(core, index) & PMP_L) != 0U) {
		return;
	}
	/* A locked TOR entry also fixes its lower bound. */
	if (index < 15U && (pmp_cfg(core, index + 1U) & (PMP_L | PMP_A_MASK)) == (PMP_L | PMP_A_TOR)) {
		return;
	}
	if (csr->pmpaddr[index] != value) {
		csr->pmpaddr[index] = value;
		core->pmp_epoch++;
	}
}

#if !CPU_CONFIG_ESP32C3
static std_bool counter_access(TargetCoreType *core, uint32 number, RiscvReg *value, std_bool write)
{
	uint32 index = number & 0x7fU;
	uint32 bit = 1U << index;
	uint32 shift = (number & 0x80U) ? 32U : 0U;
	uint64 *counter = index == 0U ? &core->internal_cycle : &core->internal_instret;

	if (core->reg.privilege == RISCV_PRIV_U && (core->reg.csr.mcounteren & bit) == 0U) {
		return FALSE;
	}
	if (write) {
		uint64 mask = 0xffffffffULL << shift;
		*counter = (*counter & ~mask) | ((uint64)*value << shift);
		/* Writing either half suppresses this instruction's increment. */
		core->counter_inhibit |= bit;
	}
	else {
		*value = (RiscvReg)(*counter >> shift);
	}
	return TRUE;
}

static std_bool standard_access(TargetCoreType *core, uint32 number, RiscvReg *value, std_bool write)
{
	RiscvCsrType *csr = &core->reg.csr;
	RiscvReg *reg;

	switch (number) {
	case 0xb00U:
	case 0xb02U:
	case 0xb80U:
	case 0xb82U:
	case 0xc00U:
	case 0xc02U:
	case 0xc80U:
	case 0xc82U:
		return counter_access(core, number, value, write);
	default:
		break;
	}
	if ((number >= 0xb03U && number <= 0xb1fU) || (number >= 0xb83U && number <= 0xb9fU) ||
		(number >= 0x323U && number <= 0x33fU) || (number >= 0x723U && number <= 0x73fU)) {
		*value = 0U;
		return TRUE;
	}
	switch (number) {
	case 0x300U:
		reg = &csr->mstatus;
		if (write) {
			*value = legal_mstatus(*value);
		}
		break;
	case 0x301U:
		*value = RISCV_MISA32;
		return TRUE;
	case 0x304U:
		reg = &csr->mie;
		if (write) {
			*value &= RISCV_MACHINE_INTERRUPTS;
		}
		break;
	case 0x305U:
		reg = &csr->mtvec;
		if (write && (*value & 3U) > 1U) {
			return TRUE;
		}
		break;
	case 0x306U:
	case 0x320U:
		reg = number == 0x306U ? &csr->mcounteren : &csr->mcountinhibit;
		if (write) {
			*value &= COUNTER_MASK;
		}
		break;
	case 0x340U:
		reg = &csr->mscratch;
		break;
	case 0x341U:
		reg = &csr->mepc;
		if (write) {
			*value &= ~1U;
		}
		break;
	case 0x342U:
		reg = &csr->mcause;
		break;
	case 0x343U:
		reg = &csr->mtval;
		break;
	case 0x344U:
		*value = csr->mip & RISCV_MACHINE_INTERRUPTS;
		return TRUE;
	case 0x310U:
	case 0xf11U:
	case 0xf12U:
	case 0xf13U:
	case 0xf15U:
		*value = 0U;
		return TRUE;
	case 0xf14U:
		*value = csr->mhartid;
		return TRUE;
	default:
		return FALSE;
	}
	if (write) {
		*reg = *value;
	}
	else {
		*value = *reg;
	}
	return TRUE;
}
#endif

static std_bool csr_access(TargetCoreType *core, uint32 number, RiscvReg *value, std_bool write)
{
	if (number >= 0x3a0U && number <= 0x3a3U) {
		if (write) {
			write_pmpcfg(core, number - 0x3a0U, *value);
		}
		else {
			*value = core->reg.csr.pmpcfg[number - 0x3a0U];
		}
		return TRUE;
	}
	if (number >= 0x3b0U && number <= 0x3bfU) {
		if (write) {
			write_pmpaddr(core, number - 0x3b0U, *value);
		}
		else {
			*value = core->reg.csr.pmpaddr[number - 0x3b0U];
		}
		return TRUE;
	}
#if CPU_CONFIG_ESP32C3
	return riscv_esp32c3_csr_access(core, number, value, write);
#else
	return standard_access(core, number, value, write);
#endif
}

void riscv_write_csr32(TargetCoreType *core, uint32 number, RiscvReg value)
{
	(void)csr_access(core, number, &value, TRUE);
}

int riscv_execute_csr32(TargetCoreType *core, const RiscvDecodedInsn *decoded,
	uint32 operation, std_bool immediate)
{
	uint32 number = decoded->instruction >> 20U;
	RiscvReg source = immediate ? decoded->rs1 : core->reg.x[decoded->rs1];
	RiscvReg old;
	RiscvReg value;

	if (core->reg.privilege != RISCV_PRIV_M && (number & 0x300U) != 0U) {
		goto illegal;
	}
	if (!csr_access(core, number, &old, FALSE)) {
		goto illegal;
	}
	/* CSRRS and CSRRC use the register number, even when its value is zero. */
	if (operation == 1U || decoded->rs1 != 0U) {
		value = source;
		if (operation == 2U) {
			value = old | source;
		}
		else if (operation == 3U) {
			value = old & ~source;
		}
		if (number >= 0xc00U || !csr_access(core, number, &value, TRUE)) {
			goto illegal;
		}
	}
	if (decoded->rd != 0U) {
		core->reg.x[decoded->rd] = old;
	}
	return op_exec_advance(core, decoded);

illegal:
	riscv_raise_exception(core, 2U, decoded->instruction);
	return RISCV_EXEC_TRAP;
}
