#include "riscv_state.h"
#include "cpu_config.h"
#include "csr_rv32.h"
#include "op_exec.h"
#include "riscv_decode.h"
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
#include "riscv_jit.h"
#endif
#include <string.h>

#if CPU_CONFIG_XLEN == 32
#define REG(io, object, member) ATHRILL_STATE_U32(io, object, member, UINT32_MAX)
#else
#define REG(io, object, member) ATHRILL_STATE_U64(io, object, member)
#endif

static void registers(CpuRegisterType *reg, const AthrillStateIo *io)
{
	for (uint32 i = 1U; i < 32U; i++) {
		REG(io, reg, x[i]);
	}
	if (REG(io, reg, pc) & 1U) {
		io->refuse(io->context, "misaligned pc");
	}
#if CPU_CONFIG_XLEN == 64
	for (uint32 i = 0U; i < 32U; i++) {
		ATHRILL_STATE_U64(io, reg, f[i]);
	}
	if (ATHRILL_STATE_U32(io, reg, fcsr, UINT32_MAX) & ~RISCV_FCSR_MASK) {
		io->refuse(io->context, "invalid fcsr");
	}
#endif
	uint32 privilege = ATHRILL_STATE_U32(io, reg, privilege, RISCV_PRIV_M);
	if (privilege != RISCV_PRIV_M && privilege != RISCV_PRIV_U &&
	    (CPU_CONFIG_XLEN == 32 || privilege != RISCV_PRIV_S)) {
		io->refuse(io->context, "invalid privilege");
	}
}

#if CPU_CONFIG_XLEN == 32
/* Replay masked writes on a private, unlocked hart. This also checks WARL
 * fields such as MPP and the trigger match mode without changing the machine. */
static void check_csr32(const RiscvCsrType *csr, const AthrillStateIo *io)
{
	TargetCoreType scratch = {0};
#if CPU_CONFIG_ESP32C3
	scratch.warned_trigger = TRUE;
#endif
#define CHECK_CSR(number, member) \
	do { \
		riscv_write_csr32(&scratch, number, csr->member); \
		if (scratch.reg.csr.member != csr->member) { \
			io->refuse(io->context, "invalid " #member); \
		} \
	} while (0)
	CHECK_CSR(0x300U, mstatus);
	CHECK_CSR(0x305U, mtvec);
	CHECK_CSR(0x341U, mepc);
	for (uint32 i = 0U; i < 4U; i++) {
		CHECK_CSR(0x3a0U + i, pmpcfg[i]);
	}
#if CPU_CONFIG_ESP32C3
	CHECK_CSR(0x005U, utvec);
	CHECK_CSR(0x041U, uepc);
	CHECK_CSR(0x042U, ucause);
	CHECK_CSR(0x342U, mcause);
	CHECK_CSR(0x7a0U, tselect);
	CHECK_CSR(0x7a5U, tcontrol);
	CHECK_CSR(0x7e0U, mpcer);
	CHECK_CSR(0x7e1U, mpcmr);
	CHECK_CSR(0x803U, cpu_gpio_oen);
	CHECK_CSR(0x805U, cpu_gpio_out);
	for (uint32 i = 0U; i < 8U; i++) {
		scratch.reg.csr.tselect = i;
		CHECK_CSR(0x7a1U, tdata1[i]);
	}
	if (csr->mie != UINT32_MAX) {
		io->refuse(io->context, "invalid mie");
	}
#else
	CHECK_CSR(0x304U, mie);
	CHECK_CSR(0x306U, mcounteren);
	CHECK_CSR(0x320U, mcountinhibit);
	if (csr->mip & ~RISCV_MACHINE_INTERRUPTS) {
		io->refuse(io->context, "invalid mip");
	}
#endif
#undef CHECK_CSR
	if (csr->misa != RISCV_MISA32) {
		io->refuse(io->context, "invalid misa");
	}
}
#endif

static void csrs(RiscvCsrType *csr, const AthrillStateIo *io)
{
	RiscvCsrType values;
	values.mstatus = REG(io, csr, mstatus);
	values.misa = REG(io, csr, misa);
	if (REG(io, csr, mhartid) != 0U) {
		io->refuse(io->context, "invalid mhartid");
	}
	values.mtvec = REG(io, csr, mtvec);
	values.mepc = REG(io, csr, mepc);
	values.mcause = REG(io, csr, mcause);
	REG(io, csr, mtval);
	values.mie = REG(io, csr, mie);
	values.mip = REG(io, csr, mip);
	REG(io, csr, mscratch);
	REG(io, csr, medeleg);
	REG(io, csr, mideleg);
	values.mcounteren = REG(io, csr, mcounteren);
	REG(io, csr, menvcfg);
#if CPU_CONFIG_XLEN == 32
	values.mcountinhibit = REG(io, csr, mcountinhibit);
#endif
	ATHRILL_STATE_U64(io, csr, mcycle);
	ATHRILL_STATE_U64(io, csr, minstret);
	REG(io, csr, sstatus);
	REG(io, csr, sie);
	REG(io, csr, stvec);
	REG(io, csr, scounteren);
	REG(io, csr, sscratch);
	REG(io, csr, sepc);
	REG(io, csr, scause);
	REG(io, csr, stval);
	REG(io, csr, sip);
	REG(io, csr, satp);
	for (uint32 i = 0U; i < 4U; i++) {
		values.pmpcfg[i] = REG(io, csr, pmpcfg[i]);
	}
	for (uint32 i = 0U; i < 16U; i++) {
		REG(io, csr, pmpaddr[i]);
	}
#if CPU_CONFIG_ESP32C3
	values.tselect = REG(io, csr, tselect);
	for (uint32 i = 0U; i < 8U; i++) {
		values.tdata1[i] = REG(io, csr, tdata1[i]);
		REG(io, csr, tdata2[i]);
	}
	values.tcontrol = REG(io, csr, tcontrol);
	values.mpcer = REG(io, csr, mpcer);
	values.mpcmr = REG(io, csr, mpcmr);
	REG(io, csr, mpccr);
	values.utvec = REG(io, csr, utvec);
	values.uepc = REG(io, csr, uepc);
	values.ucause = REG(io, csr, ucause);
	values.cpu_gpio_oen = REG(io, csr, cpu_gpio_oen);
	values.cpu_gpio_out = REG(io, csr, cpu_gpio_out);
#endif
	if (io->mode == ATHRILL_STATE_CHECK || io->mode == ATHRILL_STATE_ASK) {
#if CPU_CONFIG_XLEN == 32
		check_csr32(&values, io);
#else
		if (values.mstatus != riscv_normalize_mstatus(values.mstatus)) {
			io->refuse(io->context, "invalid mstatus");
		}
#endif
	}
}

void riscv_core_state(TargetCoreType *core, const AthrillStateIo *io)
{
	registers(&core->reg, io);
	csrs(&core->reg.csr, io);
	std_bool halted = ATHRILL_STATE_BOOL(io, core, is_halt);
	ATHRILL_STATE_U64(io, core, internal_cycle);
	ATHRILL_STATE_U64(io, core, internal_instret);
#if CPU_CONFIG_ESP32C3
	ATHRILL_STATE_BOOL(io, core, warned_trigger);
	ATHRILL_STATE_BOOL(io, core, warned_counter);
	/* The system model has yet to report the restored clock. */
	uint64 busy = ATHRILL_STATE_U64(io, core, busy);
	uint64 previous = ATHRILL_STATE_U64(io, core, previous_period);
	if ((busy && halted) || (previous && (!busy || busy >= previous))) {
		io->refuse(io->context, "invalid CPU wait");
	}
#else
	(void)halted;
#endif
	if (io->mode == ATHRILL_STATE_SAVE) {
		memset(&core->memory_window, 0, sizeof(core->memory_window));
	}
}

void riscv_core_loaded(TargetCoreType *core)
{
	riscv_decode_cache_clear(core);
	memset(&core->memory_window, 0, sizeof(core->memory_window));
	memset(&core->pmp_table, 0, sizeof(core->pmp_table));
#if CPU_CONFIG_XLEN == 32
	core->pmp_read_page.valid = FALSE;
	core->pmp_write_page.valid = FALSE;
#endif
	core->pmp_epoch = 0U;
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
	riscv_jit_memory_clear(core);
#endif
	core->reg.x[0] = 0U;
	core->real_elaps = 0U;
	core->current_code = NULL;
	core->decoded_code = NULL;
	core->access_fault = FALSE;
	core->trace_store_address = 0U;
	core->trace_store_value = 0U;
	core->trace_store_size = 0U;
	core->trace_store_valid = FALSE;
#if CPU_CONFIG_ESP32C3
	core->counter_events = 0U;
	core->counter_mode = 0U;
#elif CPU_CONFIG_XLEN == 32
	core->counter_inhibit = 0U;
#endif
}
