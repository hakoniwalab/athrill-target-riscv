#include "cpu.h"
#include "device_access.h"
#include "intc.h"
#include "pmp.h"
#include "riscv_decode.h"
#include "std_cpu_ops.h"
#ifdef ATHRILL_ENABLE_GDB_RSP
#include "debugger/rsp/gdb_rsp_target.h"
#endif
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define HOST_MEMORY_SIZE 256U
#include "common/host_memory_stub.h"

std_bool riscv_device_accessed;
static TargetCoreType *const core = &virtual_cpu.cores[0].core;
static unsigned failures;

static void check(const char *name, uint64 expected, uint64 actual)
{
	printf("%s %s expected 0x%" PRIx64 " got 0x%" PRIx64 "\n",
		expected == actual ? "PASS" : "FAIL", name, expected, actual);
	if (expected != actual) {
		failures++;
	}
}

static uint32 csr_insn(uint32 number, uint32 funct3, uint32 rs1)
{
	return (number << 20U) | (rs1 << 15U) | (funct3 << 12U) | 0x173U;
}

static int execute(uint32 instruction)
{
	RiscvDecodedInsn decoded;

	if (!riscv_decode_fill(core->reg.pc, instruction, 4U, &decoded)) {
		check("decode", TRUE, FALSE);
		return RISCV_EXEC_TRAP;
	}
	return decoded.execute(core, &decoded);
}

static void write_csr(uint32 number, uint32 value)
{
	core->reg.x[1] = value;
	check("csrrw retires", RISCV_EXEC_RETIRED, execute(csr_insn(number, 1U, 1U)));
}

static void read_csr(const char *name, uint32 number, uint32 expected)
{
	check("csrrs retires", RISCV_EXEC_RETIRED, execute(csr_insn(number, 2U, 0U)));
	check(name, expected, core->reg.x[2]);
}

static void illegal(const char *name, uint32 instruction)
{
	uint32 pc = core->reg.pc;

	core->reg.x[2] = 0x12345678U;
	check(name, RISCV_EXEC_TRAP, execute(instruction));
	check("illegal instruction cause", 2U, core->reg.csr.mcause);
	check("illegal instruction bits", instruction, core->reg.csr.mtval);
	check("illegal instruction pc", pc, core->reg.csr.mepc);
	check("destination preserved", 0x12345678U, core->reg.x[2]);
}

static void check_machine(void)
{
	static const uint32 absent[] = {
		0x001U, 0x002U, 0x003U, 0x100U, 0x104U, 0x105U, 0x106U, 0x140U,
		0x141U, 0x142U, 0x143U, 0x144U, 0x180U, 0x302U, 0x303U, 0x30aU,
		0x3a4U, 0x3c0U, 0xb01U, 0xb81U, 0xc01U, 0xc81U, 0xc03U, 0xfffU
	};
	unsigned i;

	cpu_reset(0);
	read_csr("misa at reset", 0x301U, 0x40101104U);
	write_csr(0x301U, 0U);
	read_csr("fixed misa", 0x301U, 0x40101104U);
	for (i = 0xf11U; i <= 0xf15U; i++) {
		read_csr("machine identification", i, 0U);
		illegal("read-only identification", csr_insn(i, 1U, 0U));
	}
	write_csr(0x300U, 0xffffffffU);
	read_csr("mstatus writable fields", 0x300U, 0x00201888U);
	write_csr(0x300U, 0x800U);
	read_csr("MPP 1 becomes U", 0x300U, 0U);
	write_csr(0x300U, 0x1000U);
	read_csr("MPP 2 becomes U", 0x300U, 0U);
	write_csr(0x310U, 0xffffffffU);
	read_csr("mstatush", 0x310U, 0U);
	write_csr(0x304U, 0xffffffffU);
	read_csr("mie", 0x304U, 0x888U);
	intc_set_local_interrupt(0, 7U, TRUE);
	intc_set_local_interrupt(0, 9U, TRUE);
	write_csr(0x344U, 0xffffffffU);
	read_csr("mip follows timer", 0x344U, 0x80U);
	write_csr(0x344U, 0U);
	read_csr("mip ignores clear", 0x344U, 0x80U);
	intc_set_local_interrupt(0, 7U, FALSE);
	read_csr("mip after timer clears", 0x344U, 0U);
	write_csr(0x305U, 0x100U);
	read_csr("mtvec direct", 0x305U, 0x100U);
	write_csr(0x305U, 0x201U);
	write_csr(0x305U, 0x302U);
	read_csr("mtvec mode 2 ignored", 0x305U, 0x201U);
	write_csr(0x305U, 0x403U);
	read_csr("mtvec mode 3 ignored", 0x305U, 0x201U);
	write_csr(0x341U, 0xffffffffU);
	read_csr("mepc halfword aligned", 0x341U, 0xfffffffeU);
	write_csr(0x340U, 0x89abcdefU);
	read_csr("mscratch", 0x340U, 0x89abcdefU);
	write_csr(0x342U, 0xfedcba98U);
	read_csr("mcause", 0x342U, 0xfedcba98U);
	write_csr(0x343U, 0x87654321U);
	read_csr("mtval", 0x343U, 0x87654321U);
	check("csrrsi retires", RISCV_EXEC_RETIRED, execute(csr_insn(0x340U, 6U, 16U)));
	check("csrrsi returns previous value", 0x89abcdefU, core->reg.x[2]);
	check("csrrci retires", RISCV_EXEC_RETIRED, execute(csr_insn(0x340U, 7U, 3U)));
	read_csr("immediate set and clear", 0x340U, 0x89abcdfcU);
	for (i = 0; i < sizeof(absent) / sizeof(absent[0]); i++) {
		illegal("absent CSR", csr_insn(absent[i], 2U, 0U));
	}
	core->reg.x[1] = 0U;
	illegal("zero-valued register still writes", csr_insn(0xf14U, 3U, 1U));
}

static void check_user(void)
{
	static const uint32 counters[] = {0xc00U, 0xc80U, 0xc02U, 0xc82U};
	unsigned i;

	cpu_reset(0);
	write_csr(0x306U, 0xffffffffU);
	read_csr("mcounteren mask", 0x306U, 5U);
	core->internal_cycle = 0x123456789abcdef0ULL;
	core->internal_instret = 0xabcdef0123456789ULL;
	for (i = 0; i < 4U; i++) {
		illegal("read-only counter", csr_insn(counters[i], 1U, 0U));
	}
	core->reg.privilege = RISCV_PRIV_U;
	read_csr("U cycle", 0xc00U, 0x9abcdef0U);
	read_csr("U cycleh", 0xc80U, 0x12345678U);
	read_csr("U instret", 0xc02U, 0x23456789U);
	read_csr("U instreth", 0xc82U, 0xabcdef01U);
	illegal("U counter write", csr_insn(0xc82U, 6U, 1U));
	for (i = 0; i < 4U; i++) {
		write_csr(0x306U, i < 2U ? 4U : 1U);
		core->reg.privilege = RISCV_PRIV_U;
		illegal("disabled U counter", csr_insn(counters[i], 2U, 0U));
	}
	core->reg.privilege = RISCV_PRIV_U;
	illegal("U machine counter", csr_insn(0xb00U, 2U, 0U));
	core->reg.privilege = RISCV_PRIV_U;
	illegal("U machine CSR", csr_insn(0x300U, 2U, 0U));
}

static void step(uint32 instruction)
{
	check("place instruction", STD_E_OK, mpu_put_data32(0, core->reg.pc, instruction));
	check("clock", STD_E_OK, cpu_supply_clock(0));
}

static void check_counters(void)
{
	static const uint32 hpm[] = {0xb03U, 0xb83U, 0x323U, 0x723U};
	uint64 clock = 0U;
	uint64 executed;
	unsigned i;
	unsigned j;

	cpu_reset(0);
	for (i = 0; i < 4U; i++) {
		for (j = 0; j < 29U; j++) {
			write_csr(hpm[i] + j, 0xffffffffU);
			read_csr("unused HPM CSR", hpm[i] + j, 0U);
		}
	}
	cpu_reset(0);
	core->reg.x[1] = 0xffffffffU;
	step(csr_insn(0xb00U, 1U, 1U));
	step(csr_insn(0xc00U, 2U, 0U));
	check("mcycle write before rollover", 0xffffffffU, core->reg.x[2]);
	check("mcycle rollover", 0x100000000ULL, core->internal_cycle);
	step(csr_insn(0xb80U, 5U, 9U));
	step(csr_insn(0xc80U, 2U, 0U));
	check("mcycleh write", 9U, core->reg.x[2]);
	check("mcycleh preserves low half", 0x900000001ULL, core->internal_cycle);
	step(csr_insn(0xb02U, 1U, 1U));
	step(csr_insn(0xc02U, 2U, 0U));
	check("minstret write before rollover", 0xffffffffU, core->reg.x[2]);
	check("minstret rollover", 0x100000000ULL, core->internal_instret);
	step(csr_insn(0xb82U, 5U, 7U));
	step(csr_insn(0xc82U, 2U, 0U));
	check("minstreth write", 7U, core->reg.x[2]);
	check("minstreth preserves low half", 0x700000001ULL, core->internal_instret);
	check("cycle counts minstret writes", 0x900000005ULL, core->internal_cycle);
	step(csr_insn(0x320U, 1U, 1U));
	step(csr_insn(0x320U, 2U, 0U));
	check("mcountinhibit mask", 5U, core->reg.x[2]);
	step(0x00000013U);
	step(csr_insn(0x320U, 5U, 0U));
	check("cycle held through clearing inhibit", 0x900000006ULL, core->internal_cycle);
	check("instret held through clearing inhibit", 0x700000002ULL, core->internal_instret);
	step(0x00000073U);
	check("trap counts a cycle", 0x900000007ULL, core->internal_cycle);
	check("trap does not retire", 0x700000002ULL, core->internal_instret);

	/* Repeat a cached block ending in a counter write, then run just its last instruction. */
	cpu_reset(0);
	step(0x00000013U);
	step(csr_insn(0xb00U, 5U, 12U));
	core->reg.pc = 0U;
	check("cached block", STD_E_OK, cpu_supply_clocks(0, 2U, &clock, &executed));
	check("block clocks", 2U, executed);
	check("block counter write", 12U, core->internal_cycle);
	check("block retired", 4U, core->internal_instret);
	core->reg.pc = 4U;
	check("cached instruction", STD_E_OK, cpu_supply_clocks(0, 1U, &clock, &executed));
	check("cached counter write", 12U, core->internal_cycle);
	write_csr(0x320U, 4U);
	core->reg.pc = 0U;
	check("inhibited block", STD_E_OK, cpu_supply_clocks(0, 2U, &clock, &executed));
	check("inhibited block clocks", 2U, executed);
	check("inhibited block retirement", 5U, core->internal_instret);
	write_csr(0x320U, 1U);
	step(0x00000013U);
	check("cycle alone inhibited", 12U, core->internal_cycle);
	check("instret still counts", 6U, core->internal_instret);
}

static void check_pmp(void)
{
	unsigned i;

	cpu_reset(0);
	for (i = 0; i < 16U; i++) {
		write_csr(0x3b0U + i, 0xfffffff0U + i);
		read_csr("pmpaddr full width", 0x3b0U + i, 0xfffffff0U + i);
	}
	for (i = 0; i < 4U; i++) {
		write_csr(0x3a0U + i, 0x7f766b61U);
		read_csr("pmpcfg permissions and reserved bits", 0x3a0U + i, 0x1f100b01U);
	}
	cpu_reset(0);
	write_csr(0x3b3U, 0x100U);
	write_csr(0x3b4U, 0x200U);
	write_csr(0x3a1U, 0x00009189U);
	write_csr(0x3a1U, 0x001f0000U);
	read_csr("locked bytes and writable neighbour", 0x3a1U, 0x001f9189U);
	write_csr(0x3b3U, 0U);
	write_csr(0x3b4U, 0U);
	read_csr("locked TOR lower bound across cfg words", 0x3b3U, 0x100U);
	read_csr("locked TOR upper bound", 0x3b4U, 0x200U);
	write_csr(0x3b5U, 0x300U);
	read_csr("locked NA4 address", 0x3b5U, 0U);
	core->reg.privilege = RISCV_PRIV_U;
	check("TOR in pmpcfg1", TRUE, riscv_pmp_check(core, 0x400U, 4U, CpuMemoryAccess_READ));
	check("TOR excludes upper bound", FALSE, riscv_pmp_check(core, 0x800U, 4U, CpuMemoryAccess_READ));
	cpu_reset(0);
	write_csr(0x3b0U, 0x40000000U);
	write_csr(0x3a0U, 0x11U);
	core->reg.privilege = RISCV_PRIV_U;
	check("34-bit NA4 does not alias zero", FALSE, riscv_pmp_check(core, 0U, 4U, CpuMemoryAccess_READ));
	core->reg.privilege = RISCV_PRIV_M;
	write_csr(0x3b0U, 0xffffffffU);
	write_csr(0x3a0U, 0x1fU);
	core->reg.privilege = RISCV_PRIV_U;
	check("NAPOT covers last word", TRUE, riscv_pmp_check(core, 0xfffffffcU, 4U, CpuMemoryAccess_WRITE));
	check("NAPOT cannot allow wrap", FALSE, riscv_pmp_check(core, 0xfffffffeU, 4U, CpuMemoryAccess_EXEC));
	cpu_reset(0);
	core->reg.x[1] = 0xfffffffeU;
	check("wrapping load traps", RISCV_EXEC_TRAP, execute(0x0000a103U));
	check("load access fault", 5U, core->reg.csr.mcause);
	check("wrapping store traps", RISCV_EXEC_TRAP, execute(0x0020a023U));
	check("store access fault", 7U, core->reg.csr.mcause);
	core->reg.pc = 0x41U;
	check("misaligned fetch clock", STD_E_OK, cpu_supply_clock(0));
	check("misaligned fetch cause", 0U, core->reg.csr.mcause);
	check("trap clears mepc bit zero", 0x40U, core->reg.csr.mepc);
	check("misaligned address retained", 0x41U, core->reg.csr.mtval);
}

static void check_traps(void)
{
	static const uint32 priority[] = {11U, 3U, 7U};
	unsigned i;

	cpu_reset(0);
	write_csr(0x305U, 0x101U);
	write_csr(0x304U, 0x888U);
	write_csr(0x300U, 8U);
	for (i = 0; i < 3U; i++) {
		intc_set_local_interrupt(0, priority[i], TRUE);
	}
	for (i = 0; i < 3U; i++) {
		uint32 pc = core->reg.pc;

		check("interrupt clock", STD_E_OK, cpu_supply_clock(0));
		check("interrupt cause and priority", 0x80000000U | priority[i], core->reg.csr.mcause);
		check("vectored address", 0x100U + 4U * priority[i], core->reg.pc);
		check("interrupted pc", pc, core->reg.csr.mepc);
		intc_set_local_interrupt(0, priority[i], FALSE);
		check("mret retires", RISCV_EXEC_RETIRED, execute(0x30200073U));
		check("mret restores M", RISCV_PRIV_M, core->reg.privilege);
		check("mret clears MPP and restores MIE", 0x88U, core->reg.csr.mstatus);
	}
	write_csr(0x300U, 0x200000U);
	write_csr(0x341U, 0x42U);
	check("mret to U", RISCV_EXEC_RETIRED, execute(0x30200073U));
	check("U privilege", RISCV_PRIV_U, core->reg.privilege);
	illegal("U wfi with TW", 0x10500073U);
	check("synchronous trap uses base", 0x100U, core->reg.pc);
	check("illegal wfi stays awake", FALSE, core->is_halt);
	check("M wfi with TW", RISCV_EXEC_RETIRED, execute(0x10500073U));
	cpu_reset(0);
	core->reg.privilege = RISCV_PRIV_U;
	check("U wfi without TW", RISCV_EXEC_RETIRED, execute(0x10500073U));
	check("wfi waits", TRUE, core->is_halt);
}

static void check_fence_i(void)
{
	cpu_reset(0);
	step(0x00100293U);	/* addi x5, x0, 1 */
	check("original code", 1U, core->reg.x[5]);
	core->reg.x[1] = 0U;
	core->reg.x[2] = 0x00200293U;
	step(0x0020a023U);	/* sw x2, 0(x1) */
	step(0x0000100fU);	/* fence.i */
	core->reg.pc = 0U;
	check("fetch changed code", STD_E_OK, cpu_supply_clock(0));
	check("modified addi after fence.i", 2U, core->reg.x[5]);
}

#ifdef ATHRILL_ENABLE_GDB_RSP
static void check_debugger(void)
{
	const char *xml = dbg_target_gdb_target_xml();
	uint8 bytes[4] = {0x78U, 0x56U, 0x34U, 0x12U};

	cpu_reset(0);
	check("RV32 architecture", TRUE, strstr(xml, "riscv:rv32") != NULL);
	check("32-bit registers", TRUE, strstr(xml, "bitsize=\"64\"") == NULL);
	check("no FPU feature", TRUE, strstr(xml, "riscv.fpu") == NULL);
	check("pc size", 4U, dbg_target_gdb_reg_size(32U));
	check("CSR size", 4U, dbg_target_gdb_reg_size(68U));
	check("FPU unavailable", FALSE, dbg_target_gdb_read_reg(0U, 33U, bytes));
	check("write pc", TRUE, dbg_target_gdb_write_reg(0U, 32U, bytes));
	check("pc value", 0x12345678U, core->reg.pc);
	check("read misa", TRUE, dbg_target_gdb_read_reg(0U, 69U, bytes));
	check("misa low byte", 4U, bytes[0]);
	check("misa high byte", 0x40U, bytes[3]);
}
#endif

int main(void)
{
	check_machine();
	check_user();
	check_counters();
	check_pmp();
	check_traps();
	check_fence_i();
#ifdef ATHRILL_ENABLE_GDB_RSP
	check_debugger();
#endif
	cpu_reset(0);
	printf("SELFTEST %s\n", failures == 0U ? "PASS" : "FAIL");
	return failures == 0U ? 0 : 1;
}
