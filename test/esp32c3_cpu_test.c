#include "cpu.h"
#include "csr_rv32.h"
#include "device_access.h"
#include "esp32c3_memory.h"
#include "intc.h"
#include "mpu.h"
#include "mpu_ops.h"
#include "pmp.h"
#include "riscv_decode.h"
#include "std_cpu_ops.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SRAM_DATA 0x3fc80000U
#define SRAM_CODE 0x40380000U
#define SRAM_SIZE (384U * 1024U)
#define ROM_DATA 0x3ff00000U
#define ROM_CODE 0x40040000U
#define ROM_SIZE (128U * 1024U)
#define ROM_BASE 0x40000000U
#define ROM_CODE_SIZE (384U * 1024U)
#define FLASH_BASE 0x42000000U
#define FLASH_BLOCK_SIZE (64U * 1024U)

#ifndef ATHRILL_ENABLE_MULTI_INSTANCE
MpuAddressMapType mpu_address_map;
#endif
static TargetCoreType *core;
static unsigned failures;

/* The memory map can load external devices, which this test has not. */
void device_add_athrill_exdev(void *devp, void *region, void *library_handle)
{
	(void)devp;
	(void)region;
	(void)library_handle;
}

int cpu_config_get_core_id_num(void)
{
	return 1;
}

static void check(const char *name, uint64 expected, uint64 actual)
{
	printf("%s %s expected 0x%" PRIx64 " got 0x%" PRIx64 "\n",
		expected == actual ? "PASS" : "FAIL", name, expected, actual);
	if (expected != actual) {
		failures++;
	}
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

static uint32 csr_insn(uint32 number, uint32 funct3, uint32 rs1)
{
	return (number << 20U) | (rs1 << 15U) | (funct3 << 12U) | 0x173U;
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
	static const struct {
		const char *name;
		uint32 number;
		uint32 reset;
		uint32 written;
	} registers[] = {
		{"mstatus", 0x300U, 0U, 0x00201899U},
		{"misa", 0x301U, RISCV_MISA32, RISCV_MISA32},
		{"mtvec", 0x305U, 1U, 0xffffff01U},
		{"mscratch", 0x340U, 0U, 0xffffffffU},
		{"mepc", 0x341U, 0U, 0xfffffffeU},
		{"mcause", 0x342U, 0U, 0x8000001fU},
		{"mtval", 0x343U, 0U, 0xffffffffU},
		{"utvec", 0x005U, 1U, 0xffffff01U},
		{"uepc", 0x041U, 0U, 0xfffffffeU},
		{"ucause", 0x042U, 0U, 0x8000001fU},
		{"tcontrol", 0x7a5U, 0U, 0x88U},
		{"mpcer", 0x7e0U, 0U, 0x7ffU},
		{"mpcmr", 0x7e1U, 3U, 3U},
		{"mpccr", 0x7e2U, 0U, 0xffffffffU},
		{"cpu_gpio_oen", 0x803U, 0U, 0xffU},
		{"cpu_gpio_out", 0x805U, 0U, 0xffU}
	};
	static const uint32 ids[] = {0x612U, 0x80000001U, 1U, 0U};
	static const uint32 absent[] = {
		0x001U, 0x004U, 0x040U, 0x043U, 0x044U, 0x806U, 0x100U, 0x302U, 0x303U, 0x304U, 0x306U, 0x30aU, 0x310U,
		0x320U, 0x323U, 0x344U, 0x3a4U, 0x3c0U, 0x723U, 0x7a3U,
		0x7b0U, 0x7b1U, 0x7b2U, 0x7b3U, 0xb00U, 0xb02U, 0xb03U,
		0xb80U, 0xb82U, 0xb83U, 0xc00U, 0xc01U, 0xc02U, 0xc80U,
		0xc81U, 0xc82U, 0xf15U, 0xfffU
	};
	unsigned i;

	cpu_reset(0);
	for (i = 0U; i < sizeof(registers) / sizeof(registers[0]); i++) {
		read_csr(registers[i].name, registers[i].number, registers[i].reset);
		write_csr(registers[i].number, 0xffffffffU);
		read_csr(registers[i].name, registers[i].number, registers[i].written);
	}
	write_csr(0x301U, 0U);
	read_csr("fixed misa", 0x301U, RISCV_MISA32);
	write_csr(0x300U, 0x800U);
	read_csr("MPP follows bit 11", 0x300U, 0x1800U);
	write_csr(0x300U, 0x1000U);
	read_csr("MPP ignores bit 12", 0x300U, 0U);
	write_csr(0x305U, 0x403812feU);
	read_csr("vectored mtvec", 0x305U, 0x40381201U);
	write_csr(0x340U, 0x89abcdefU);
	check("csrrsi retires", RISCV_EXEC_RETIRED, execute(csr_insn(0x340U, 6U, 16U)));
	check("old value", 0x89abcdefU, core->reg.x[2]);
	check("csrrci retires", RISCV_EXEC_RETIRED, execute(csr_insn(0x340U, 7U, 3U)));
	read_csr("immediate set and clear", 0x340U, 0x89abcdfcU);
	for (i = 0U; i < 4U; i++) {
		read_csr("machine identification", 0xf11U + i, ids[i]);
		illegal("read-only identification", csr_insn(0xf11U + i, 1U, 0U));
	}
	read_csr("cpu_gpio_in", 0x804U, 0U);
	illegal("read-only input", csr_insn(0x804U, 1U, 0U));
	core->reg.x[1] = 0U;
	illegal("zero-valued register still writes", csr_insn(0x804U, 3U, 1U));
	for (i = 0U; i < sizeof(absent) / sizeof(absent[0]); i++) {
		illegal("absent CSR", csr_insn(absent[i], 2U, 0U));
	}
	core->reg.privilege = RISCV_PRIV_U;
	illegal("U-mode machine read", csr_insn(0x300U, 2U, 0U));
	core->reg.privilege = RISCV_PRIV_U;
	/* The TRM has no other rule for them, so bits 9:8 of the number decide, as in standard RISC-V. */
	write_csr(0x805U, 0x5aU);
	read_csr("U-mode GPIO", 0x805U, 0x5aU);
	check("still in U-mode", RISCV_PRIV_U, core->reg.privilege);
	illegal("U-mode counter read", csr_insn(0x7e2U, 2U, 0U));
}

/* The mask ROM needs these, and the TRM does not list them. */
static void check_unlisted_csrs(void)
{
	static const uint32 counters[][2] = {{0x7e0U, 0x800U}, {0x7e1U, 0x801U}, {0x7e2U, 0x802U}};
	unsigned i;

	cpu_reset(0);
	read_csr("ustatus reset", 0x000U, 0U);
	write_csr(0x300U, 0x1888U);
	write_csr(0x000U, 0xffffffffU);
	read_csr("ustatus fields", 0x000U, 0x11U);
	read_csr("ustatus is part of mstatus", 0x300U, 0x1899U);
	write_csr(0x300U, 0x10U);
	read_csr("mstatus reaches ustatus", 0x000U, 0x10U);
	write_csr(0x005U, 0x40000101U);
	read_csr("utvec apart from mtvec", 0x305U, 1U);
	write_csr(0x7e1U, 0U);
	for (i = 0U; i < 3U; i++) {
		write_csr(counters[i][0], 2U);
		read_csr("counter at the user address", counters[i][1], 2U);
		write_csr(counters[i][1], 1U);
		read_csr("counter from the user address", counters[i][0], 1U);
	}
}

static void check_triggers(void)
{
	unsigned i;

	cpu_reset(0);
	read_csr("tselect reset", 0x7a0U, 0U);
	for (i = 0U; i < 8U; i++) {
		write_csr(0x7a0U, i);
		read_csr("tselect", 0x7a0U, i);
		read_csr("tdata1 reset", 0x7a1U, 0x23e00000U);
		read_csr("tdata2 reset", 0x7a2U, 0U);
		write_csr(0x7a1U, i);
		write_csr(0x7a2U, 0x12345670U + i);
	}
	for (i = 0U; i < 8U; i++) {
		write_csr(0x7a0U, i);
		read_csr("independent tdata1", 0x7a1U, 0x23e00000U | i);
		read_csr("independent tdata2", 0x7a2U, 0x12345670U + i);
	}
	write_csr(0x7a0U, 0xffffffffU);
	read_csr("tselect clamps", 0x7a0U, 7U);
	write_csr(0x7a1U, 0xffffffffU);
	read_csr("tdata1 fields", 0x7a1U, 0x23f000cfU);
	write_csr(0x7a1U, 0x08001080U);
	read_csr("dmode and action ignored", 0x7a1U, 0x23e00080U);
	write_csr(0x7a1U, 0x44U);
	write_csr(0x7a2U, core->reg.pc + 4U);
	check("trigger never fires", RISCV_EXEC_RETIRED, execute(0x00000013U));
}

static void check_traps(void)
{
	cpu_reset(0);
	write_csr(0x305U, SRAM_CODE + 0x1ffU);
	write_csr(0x300U, 8U);
	write_csr(0x7a5U, 8U);
	core->reg.pc = SRAM_CODE;
	check("ecall", RISCV_EXEC_TRAP, execute(0x00000073U));
	check("exception vector", SRAM_CODE + 0x100U, core->reg.pc);
	read_csr("saved MIE and MPP", 0x300U, 0x1880U);
	read_csr("saved MTE", 0x7a5U, 0x80U);
	check("mret", RISCV_EXEC_RETIRED, execute(0x30200073U));
	check("return pc", SRAM_CODE, core->reg.pc);
	check("return privilege", RISCV_PRIV_M, core->reg.privilege);
	read_csr("MPIE and MPP clear", 0x300U, 8U);
	read_csr("MPTE clear", 0x7a5U, 8U);
	write_csr(0x300U, RISCV_MSTATUS_TW);
	write_csr(0x7a5U, 0x80U);
	check("trap overwrites old MPTE", RISCV_EXEC_TRAP, execute(0x00000073U));
	read_csr("disabled MTE saved", 0x7a5U, 0U);
	write_csr(0x300U, RISCV_MSTATUS_TW);
	check("mret to U", RISCV_EXEC_RETIRED, execute(0x30200073U));
	check("user privilege", RISCV_PRIV_U, core->reg.privilege);
	illegal("TW forbids U-mode wfi", 0x10500073U);
	read_csr("disabled MIE", 0x300U, RISCV_MSTATUS_TW);
	read_csr("disabled MTE", 0x7a5U, 0U);
}

static void check_pmp(void)
{
	unsigned i;

	cpu_reset(0);
	for (i = 0U; i < 16U; i++) {
		read_csr("pmpaddr reset", 0x3b0U + i, 0U);
		write_csr(0x3b0U + i, 0x100U + i);
		read_csr("pmpaddr", 0x3b0U + i, 0x100U + i);
	}
	for (i = 0U; i < 4U; i++) {
		read_csr("pmpcfg reset", 0x3a0U + i, 0U);
		write_csr(0x3a0U + i, 0xffffffffU);
		read_csr("pmpcfg mask", 0x3a0U + i, 0x9f9f9f9fU);
	}
	write_csr(0x3a3U, 0U);
	write_csr(0x3bfU, 0U);
	read_csr("locked pmpcfg", 0x3a3U, 0x9f9f9f9fU);
	read_csr("locked pmpaddr", 0x3bfU, 0x10fU);

	cpu_reset(0);
	/* A locked NA4 at 0x100 overlaps a 16-byte NAPOT region. */
	write_csr(0x3b0U, 0x40U);
	write_csr(0x3b1U, 0x41U);
	write_csr(0x3a0U, 0x1b90U);
	core->reg.privilege = RISCV_PRIV_U;
	check("second entry grants read", TRUE, riscv_pmp_check(core, 0x100U, 4U, CpuMemoryAccess_READ));
	check("second entry grants write", TRUE, riscv_pmp_check(core, 0x102U, 4U, CpuMemoryAccess_WRITE));
	check("neither grants execute", FALSE, riscv_pmp_check(core, 0x100U, 4U, CpuMemoryAccess_EXEC));
	check("U outside", FALSE, riscv_pmp_check(core, 0x110U, 4U, CpuMemoryAccess_READ));
	core->reg.privilege = RISCV_PRIV_M;
	check("unlocked entry grants M execute", TRUE, riscv_pmp_check(core, 0x100U, 4U, CpuMemoryAccess_EXEC));
	check("partial overlap fails in M", FALSE, riscv_pmp_check(core, 0x10eU, 4U, CpuMemoryAccess_READ));
	check("M outside", TRUE, riscv_pmp_check(core, 0x110U, 4U, CpuMemoryAccess_READ));
	write_csr(0x3a0U, 0x9890U);
	check("locked entries deny M", FALSE, riscv_pmp_check(core, 0x100U, 4U, CpuMemoryAccess_READ));
}

static void run(uint64 count)
{
	uint64 clock = 0U;
	uint64 executed;

	check("batch", STD_E_OK, cpu_supply_clocks(0, count, &clock, &executed));
	check("executed clocks", count, executed);
}

static void check_counter_paths(uint32 events, uint32 mode, uint32 start, uint32 expected)
{
	unsigned path;
	unsigned i;

	cpu_reset(0);
	for (i = 0U; i < 3U; i++) {
		mpu_put_data32(0, SRAM_CODE + 4U * i, 0x00000013U);
	}
	mpu_put_data32(0, SRAM_CODE + 12U, 0x00000073U);
	write_csr(0x7e0U, events);
	write_csr(0x7e1U, mode);
	for (path = 0U; path < 3U; path++) {
		write_csr(0x7e2U, start);
		core->reg.pc = SRAM_CODE;
		core->internal_instret = 0U;
		/* Cold fetches, then a budget too short for the block, then the block. */
		if (path == 0U) {
			for (i = 0U; i < 4U; i++) {
				check("single clock", STD_E_OK, cpu_supply_clock(0));
			}
		}
		else if (path == 1U) {
			for (i = 0U; i < 4U; i++) {
				run(1U);
			}
			check("block exceeds budget", 4U, riscv_decode_lookup(core, SRAM_CODE)->block_length);
		}
		else {
			run(4U);
		}
		check("ecall traps", 11U, core->reg.csr.mcause);
		check("internal instret", 3U, core->internal_instret);
		check("mpccr", expected, core->reg.csr.mpccr);
	}
}

static void check_counters(void)
{
	unsigned i;

	check_counter_paths(0U, 3U, 10U, 10U);
	check_counter_paths(1U, 3U, 10U, 14U);
	check_counter_paths(2U, 3U, 10U, 13U);
	check_counter_paths(3U, 3U, 10U, 14U);
	check_counter_paths(0x7ffU, 3U, 10U, 14U);
	check_counter_paths(0x7fcU, 3U, 10U, 10U);
	check_counter_paths(1U, 0U, 10U, 10U);
	check_counter_paths(2U, 2U, 10U, 10U);
	check_counter_paths(1U, 3U, 0xfffffffeU, 0xffffffffU);
	check_counter_paths(1U, 1U, 0xfffffffeU, 2U);
	check_counter_paths(2U, 3U, 0xffffffffU, 0xffffffffU);
	check_counter_paths(2U, 1U, 0xffffffffU, 2U);

	cpu_reset(0);
	mpu_put_data32(0, SRAM_CODE, 0x00000013U);
	mpu_put_data32(0, SRAM_CODE + 4U, csr_insn(0x7e2U, 2U, 0U));
	mpu_put_data32(0, SRAM_CODE + 8U, csr_insn(0x7e2U, 1U, 1U));
	mpu_put_data32(0, SRAM_CODE + 12U, csr_insn(0x7e0U, 5U, 0U));
	mpu_put_data32(0, SRAM_CODE + 16U, csr_insn(0x7e0U, 5U, 1U));
	mpu_put_data32(0, SRAM_CODE + 20U, csr_insn(0x7e1U, 5U, 0U));
	mpu_put_data32(0, SRAM_CODE + 24U, csr_insn(0x7e1U, 5U, 3U));
	mpu_put_data32(0, SRAM_CODE + 28U, 0x00000013U);
	for (i = 0U; i < 2U; i++) {
		write_csr(0x7e0U, 1U);
		write_csr(0x7e2U, 10U);
		core->reg.x[1] = 40U;
		core->reg.pc = SRAM_CODE;
		run(2U);
		check("read includes preceding nop", 11U, core->reg.x[2]);
		check("read counts", 12U, core->reg.csr.mpccr);
		run(1U);
		check("write suppresses increment", 40U, core->reg.csr.mpccr);
		run(1U);
		check("deselect counts old event", 41U, core->reg.csr.mpccr);
		run(1U);
		check("selection takes effect next", 41U, core->reg.csr.mpccr);
		run(1U);
		check("disable counts old mode", 42U, core->reg.csr.mpccr);
		run(1U);
		check("enable takes effect next", 42U, core->reg.csr.mpccr);
		run(1U);
		check("enabled again", 43U, core->reg.csr.mpccr);
	}
}

static void check_fetch_and_wfi(void)
{
	uint32 cause;

	cpu_reset(0);
	mpu_put_data32(0, SRAM_DATA, 0x00100293U);
	core->reg.pc = SRAM_DATA;
	check("data bus fetch", STD_E_OK, cpu_supply_clock(0));
	check("fetch fault", 1U, core->reg.csr.mcause);
	check("fault address", SRAM_DATA, core->reg.csr.mtval);
	check("fault pc", SRAM_DATA, core->reg.csr.mepc);
	check("no execution", 0U, core->reg.x[5]);
	core->reg.pc = 0x3ffffffeU;
	check("below instruction bus", STD_E_OK, cpu_supply_clock(0));
	check("last data halfword", 0x3ffffffeU, core->reg.csr.mtval);
	core->reg.pc = SRAM_CODE + 1U;
	run(1U);
	check("odd fetch", 1U, core->reg.x[5]);
	check("aligned next pc", SRAM_CODE + 4U, core->reg.pc);
	mpu_put_data32(0, SRAM_CODE + 4U, 0x10500073U);
	write_csr(0x7e0U, 3U);
	write_csr(0x300U, 8U);
	core->reg.pc = SRAM_CODE + 4U;
	run(1U);
	check("wfi retires", 1U, core->reg.csr.mpccr);
	check("no interrupt", FALSE, intc_take_interrupt(core, &cause));
	check("still waiting", TRUE, cpu_is_halt(0));
	check("waiting clock", STD_E_OK, cpu_supply_clock(0));
	check("waiting does not count", 1U, core->reg.csr.mpccr);
	check("waiting pc", SRAM_CODE + 8U, core->reg.pc);
}

static void check_wait(void)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;
	device->clocks_per_instruction = 8;
	cpu_reset(0);
	mpu_put_data32(0, SRAM_CODE, 0x00000013U); /* nop */
	mpu_put_data32(0, SRAM_CODE + 4, 0x10500073U); /* wfi */
	write_csr(0x7e0U, 1);
	write_csr(0x300U, 8);
	core->reg.pc = SRAM_CODE;
	uint64 elapsed = virtual_cpu.cores[0].elaps;
	run(1);
	check("wait after nop", 7, core->busy);
	run(2);
	check("budget leaves five clocks", 5, core->busy);
	intc_set_local_interrupt(0, 3, TRUE);
	run(5);
	check("interrupt waits for the next instruction", SRAM_CODE + 4, core->reg.pc);
	check("wait does not count", 1, core->reg.csr.mpccr);
	check("wait does not add to elaps", 1, virtual_cpu.cores[0].elaps - elapsed);
	run(1);
	check("interrupt after wait", 0x80000003U, core->reg.csr.mcause);
	cpu_reset(0);
	check("reset ends wait", 0, core->busy);
	core->reg.pc = SRAM_CODE;
	run(9);
	check("wfi ends wait", 0, core->busy);
	check("wfi halts", TRUE, core->is_halt);
	intc_set_local_interrupt(0, 3, TRUE);
	check("woken", FALSE, core->is_halt);
	cpu_reset(0);
	core->reg.pc = SRAM_CODE + 4;
	check("single wfi", STD_E_OK, cpu_supply_clock(0));
	check("single wfi ends wait", 0, core->busy);
	cpu_reset(0);
	device->clocks_per_instruction = 1;
}

static void check_misaligned(uint32 address)
{
	uint8 byte;
	unsigned i;

	cpu_reset(0);
	core->reg.x[1] = address;
	core->reg.x[2] = 0x12345678U;
	check("misaligned sw", RISCV_EXEC_RETIRED, execute(0x0020a023U));
	for (i = 0U; i < 4U; i++) {
		check("read byte", STD_E_OK, mpu_get_data8(0, address + i, &byte));
		check("little endian", (0x12345678U >> (8U * i)) & 0xffU, byte);
	}
	check("misaligned lw", RISCV_EXEC_RETIRED, execute(0x0000a183U));
	check("loaded word", 0x12345678U, core->reg.x[3]);
}

static void check_interrupts(void)
{
	uint32 cause = 0U;

	cpu_reset(0);
	mpu_put_data32(0, SRAM_CODE, 0x10500073U); /* wfi */
	mpu_put_data32(0, SRAM_CODE + 4U, 0x00100293U); /* addi x5, x0, 1 */
	write_csr(0x305U, SRAM_CODE + 0x100U);
	core->reg.pc = SRAM_CODE;
	run(1U);
	check("waits", TRUE, cpu_is_halt(0));
	intc_set_local_interrupt(0, 27U, TRUE);
	check("an interrupt ends the wait", FALSE, cpu_is_halt(0));
	check("mstatus.MIE is off", FALSE, intc_take_interrupt(core, &cause));
	run(1U);
	check("the next instruction runs", 1U, core->reg.x[5]);
	write_csr(0x300U, 8U);
	core->reg.pc = SRAM_CODE + 4U;
	run(1U);
	check("vector", SRAM_CODE + 0x100U + 4U * 27U, core->reg.pc);
	read_csr("mcause", 0x342U, 0x8000001bU);
	read_csr("mepc", 0x341U, SRAM_CODE + 4U);
	read_csr("MIE saved", 0x300U, 0x1880U);
	intc_set_local_interrupt(0, 27U, FALSE);
	write_csr(0x300U, 8U);
	check("gone", FALSE, intc_take_interrupt(core, &cause));
	intc_set_local_interrupt(0, 1U, TRUE);
	check("offered again", TRUE, intc_take_interrupt(core, &cause));
	check("lowest number", 1U, cause);
	intc_set_local_interrupt(0, 1U, FALSE);
	intc_set_local_interrupt(0, 31U, TRUE);
	check("highest number", TRUE, intc_take_interrupt(core, &cause) && cause == 31U);
	core->reg.csr.mstatus = 0U;
	core->reg.privilege = RISCV_PRIV_U;
	check("U-mode always takes it", TRUE, intc_take_interrupt(core, &cause));
}

static void check_stale_code(void)
{
	static const char *names[] = {"sb", "sh", "sw"};
	unsigned width;
	unsigned i;

	for (width = 0U; width < 3U; width++) {
		cpu_reset(0);
		/* The block checks its first instruction but can reuse a stale second one. */
		mpu_put_data32(0, SRAM_CODE, 0x00000013U);
		mpu_put_data32(0, SRAM_CODE + 4U, 0x00100293U); /* addi x5, x0, 1 */
		mpu_put_data32(0, SRAM_CODE + 8U, 0xff9ff06fU); /* jal x0, -8 */
		core->reg.pc = SRAM_CODE;
		run(12U);
		check("cached block length", 3U, riscv_decode_lookup(core, SRAM_CODE)->block_length);
		check("before store", 1U, core->reg.x[5]);
		i = width == 2U ? 0U : 2U;
		core->reg.x[1] = SRAM_DATA + 4U + i;
		core->reg.x[2] = 0x00200293U >> (8U * i);
		check("store retires", RISCV_EXEC_RETIRED, execute(0x00208023U | (width << 12U)));
		core->reg.pc = SRAM_CODE;
		run(3U);
		check(names[width], 2U, core->reg.x[5]);
	}
}

static void check_decode_pages(void)
{
	const uint32 rom = 0x00100293U; /* addi x5, x0, 1 */
	const uint32 flash = 0x00200293U; /* addi x5, x0, 2 */
	RiscvDecodePage *page;

	cpu_reset(0);
	memcpy(mpu_address_map.dynamic_map[3].data, &rom, sizeof(rom));
	memcpy(mpu_address_map.dynamic_map[5].data, &flash, sizeof(flash));
	core->reg.pc = ROM_BASE;
	run(1U);
	check("ROM instruction", 1U, core->reg.x[5]);
	page = riscv_decode_page(core, ROM_BASE);
	check("ROM page decoded", TRUE, page != NULL);
	core->reg.pc = FLASH_BASE;
	run(1U);
	check("flash instruction", 2U, core->reg.x[5]);
	check("ROM page survives flash", TRUE, riscv_decode_page(core, ROM_BASE) != NULL &&
		riscv_decode_page(core, ROM_BASE) == page);
}

static void check_decode_directory(void)
{
	/* TRM 3.2: instruction ranges, including SRAM 0 before SRAM 1. */
	static const struct {
		uint32 start;
		uint32 size;
	} ranges[] = {
		{ROM_BASE, ROM_CODE_SIZE},
		{0x4037c000U, 400U * 1024U},
		{FLASH_BASE, 8U * 1024U * 1024U},
		{0x50000000U, 8U * 1024U}
	};
	uint8 used[RISCV_DECODE_DIRECTORY_SIZE] = {0};
	uint32 pc;
	uint64 index;
	unsigned i;

	for (i = 0U; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
		for (pc = ranges[i].start; pc < ranges[i].start + ranges[i].size; pc += 1U << RISCV_DECODE_PAGE_SHIFT) {
			index = riscv_decode_page_index(pc);
			if (index >= RISCV_DECODE_DIRECTORY_SIZE || used[index]) {
				check("unique decode directory index", TRUE, FALSE);
				return;
			}
			used[index] = 1U;
		}
	}
	check("unique decode directory index", TRUE, TRUE);
}

static void check_flash_invalidation(void)
{
	uint8 *flash = mpu_address_map.dynamic_map[5].data;
	const uint32 middle = FLASH_BASE + FLASH_BLOCK_SIZE / 2U;
	const uint32 last = FLASH_BLOCK_SIZE - (1U << RISCV_DECODE_PAGE_SHIFT);
	const uint32 code[] = {
		0x00000013U, /* nop */
		0x00100293U, /* addi x5, x0, 1 */
		0xff9ff06fU  /* jal x0, -8 */
	};
	const uint32 changed = 0x00200293U; /* addi x5, x0, 2 */
	RiscvDecodedInsn *first;
	RiscvDecodedInsn *second;

	cpu_reset(0);
	memcpy(flash + FLASH_BLOCK_SIZE / 2U, code, sizeof(code));
	core->reg.pc = middle;
	run(3U);
	first = riscv_decode_lookup(core, middle);
	check("flash middle page cached", TRUE, first->valid);
	check("flash first page absent", TRUE, riscv_decode_page(core, FLASH_BASE) == NULL);
	check("flash last page absent", TRUE, riscv_decode_page(core, FLASH_BASE + last) == NULL);
	riscv_code_range_changed(core, FLASH_BASE, FLASH_BLOCK_SIZE);
	check("flash middle page invalidated", FALSE, first->valid);

	memcpy(flash, code, sizeof(code));
	memcpy(flash + last, code, sizeof(code));
	core->reg.pc = FLASH_BASE;
	run(6U);
	first = riscv_decode_lookup(core, FLASH_BASE);
	check("flash block length", 3U, first->block_length);
	check("flash before change", 1U, core->reg.x[5]);
	core->reg.pc = FLASH_BASE + last;
	run(6U);
	second = riscv_decode_lookup(core, FLASH_BASE + last + 4U);
	check("flash last page cached", TRUE, second->valid);

	/* A new mapping changes the middle of each block behind the CPU's back. */
	memcpy(flash + 4U, &changed, sizeof(changed));
	memcpy(flash + last + 4U, &changed, sizeof(changed));
	riscv_code_range_changed(core, FLASH_BASE, FLASH_BLOCK_SIZE);
	check("flash first page invalidated", FALSE, first->valid);
	check("flash last page invalidated", FALSE, second->valid);

	/* Refill, then run a block and a single cached instruction. */
	core->reg.pc = FLASH_BASE;
	run(3U);
	core->reg.x[5] = 0U;
	run(3U);
	check("flash execute_block", 2U, core->reg.x[5]);
	check("flash rebuilt block length", 3U, first->block_length);
	core->reg.pc = FLASH_BASE + last;
	run(3U);
	core->reg.x[5] = 0U;
	core->reg.pc = FLASH_BASE + last + 4U;
	run(1U);
	check("flash execute_cached", 2U, core->reg.x[5]);
	check("flash block exceeds budget", 2U, second->block_length);
}

static RiscvDecodedInsn *cache_nop(uint32 pc, uint8 length)
{
	RiscvDecodedInsn *entry = riscv_decode_slot(core, pc);

	if (entry == NULL || !riscv_decode_fill(pc, 0x00000013U, length, entry)) {
		abort();
	}
	return entry;
}

static void check_range_boundary(void)
{
	const uint32 boundary = FLASH_BASE + (1U << RISCV_DECODE_PAGE_SHIFT);
	RiscvDecodedInsn *neighbour;
	RiscvDecodedInsn *crossing;
	RiscvDecodedInsn *next;
	RiscvDecodePage *before;
	RiscvDecodePage *after;

	cpu_reset(0);
	neighbour = cache_nop(boundary - 4U, 2U);
	crossing = cache_nop(boundary - 2U, 4U);
	next = cache_nop(boundary + 2U, 4U);
	before = riscv_decode_page(core, boundary - 2U);
	after = riscv_decode_page(core, boundary);

	riscv_code_range_changed(core, boundary + 1U, 0U);
	check("zero size keeps crossing instruction", TRUE, crossing->valid);
	check("zero size keeps generation", 0U, before->generation);
	riscv_code_range_changed(core, boundary + 1U, 1U);
	check("crossing instruction invalidated", FALSE, crossing->valid);
	check("previous neighbour stays valid", TRUE, neighbour->valid);
	check("next neighbour stays valid", TRUE, next->valid);
	check("previous page generation", 1U, before->generation);
	check("next page generation", 0U, after->generation);
	riscv_code_range_changed(core, boundary + 1U, 1U);
	check("already invalid entry keeps generation", 1U, before->generation);
}

static void check_sram_invalidation(void)
{
	const uint32 data_end = SRAM_DATA + SRAM_SIZE;
	const uint32 code_end = SRAM_CODE + SRAM_SIZE;
	RiscvDecodedInsn *first;
	RiscvDecodedInsn *second;
	RiscvDecodedInsn *last;
	RiscvDecodedInsn *before;
	RiscvDecodedInsn *after;
	RiscvDecodedInsn *rom;

	cpu_reset(0);
	first = cache_nop(SRAM_CODE, 4U);
	second = cache_nop(SRAM_CODE + 4U, 4U);
	last = cache_nop(code_end - 4U, 4U);
	riscv_code_range_changed(core, SRAM_DATA, SRAM_SIZE);
	check("SRAM 1 first instruction", FALSE, first->valid);
	check("SRAM 1 second instruction", FALSE, second->valid);
	check("SRAM 1 last instruction", FALSE, last->valid);
	check("SRAM 1 first page generation", 1U, riscv_decode_page(core, SRAM_CODE)->generation);
	check("SRAM 1 last page generation", 1U, riscv_decode_page(core, code_end - 4U)->generation);

	first = cache_nop(SRAM_CODE, 4U);
	second = cache_nop(SRAM_CODE + 4U, 4U);
	last = cache_nop(code_end - 4U, 4U);
	before = cache_nop(SRAM_CODE - 4U, 4U);
	after = cache_nop(code_end, 4U);
	riscv_code_range_changed(core, SRAM_DATA - 4U, 8U);
	check("range enters SRAM 1", FALSE, first->valid);
	check("range ends before second instruction", TRUE, second->valid);
	check("before SRAM 1 alias stays valid", TRUE, before->valid);
	riscv_code_range_changed(core, data_end - 1U, 8U);
	check("range leaves SRAM 1", FALSE, last->valid);
	check("after SRAM 1 alias stays valid", TRUE, after->valid);

	last = cache_nop(code_end - 4U, 4U);
	rom = cache_nop(ROM_BASE, 4U);
	riscv_code_range_changed(core, data_end - 1U, ROM_BASE + 1U - (data_end - 1U));
	check("mixed range reaches SRAM 1 alias", FALSE, last->valid);
	check("mixed range reaches ROM address", FALSE, rom->valid);
	check("mixed range keeps second instruction", TRUE, second->valid);
}

static void check_device_write(void)
{
	const uint8 data[] = {0x93U, 0x02U, 0x20U, 0x00U, 0x5aU}; /* addi x5, x0, 2 */
	uint8 *flash = mpu_address_map.dynamic_map[5].data;
	uint8 *rom = mpu_address_map.dynamic_map[3].data;
	RiscvDecodedInsn *insn;

	cpu_reset(0);
	insn = cache_nop(FLASH_BASE + 8U, 4U);
	check("flash window is written", TRUE, esp32c3_device_write(FLASH_BASE + 8U, data, 5U));
	check("flash window contents", 0, memcmp(flash + 8U, data, 5U));
	check("flash window instruction", FALSE, insn->valid);
	insn = cache_nop(SRAM_CODE + 4U, 4U);
	check("SRAM 1 is written", TRUE, esp32c3_device_write(SRAM_DATA + 4U, data, 4U));
	check("SRAM 1 instruction", FALSE, insn->valid);
	core->reg.pc = SRAM_CODE + 4U;
	run(1U);
	check("new instruction runs", 2U, core->reg.x[5]);
	rom[16] = 9U;
	check("ROM is not written", FALSE, esp32c3_device_write(ROM_BASE + 16U, data, 1U));
	check("ROM contents", 9U, rom[16]);
	flash[FLASH_BLOCK_SIZE - 1U] = 9U;
	check("past the end", FALSE, esp32c3_device_write(FLASH_BASE + FLASH_BLOCK_SIZE - 1U, data, 2U));
	check("nothing written at the end", 9U, flash[FLASH_BLOCK_SIZE - 1U]);
	check("no memory", FALSE, esp32c3_device_write(0x60000000U, data, 4U));
}

static void check_address_space_end(void)
{
	RiscvDecodedInsn *last;
	RiscvDecodedInsn *outside;
	RiscvDecodePage *page;

	cpu_reset(0);
	last = cache_nop(0xfffffffcU, 4U);
	page = riscv_decode_page(core, 0xfffffffcU);
	outside = cache_nop(ROM_BASE, 4U);
	riscv_code_range_changed(core, 0xffffffffU, 1U);
	check("end of address space", FALSE, last->valid);
	check("last page generation", 1U, page->generation);
	last = cache_nop(0xfffffffcU, 4U);
	riscv_code_range_changed(core, FLASH_BASE, 0U - FLASH_BASE);
	check("directory walk reaches last page", FALSE, last->valid);
	check("directory walk generation", 2U, page->generation);
	check("directory walk keeps outside entry", TRUE, outside->valid);
	check("outside page generation", 0U, riscv_decode_page(core, ROM_BASE)->generation);
}

static void check_memory(void)
{
	MpuAddressRegionType *regions = mpu_address_map.dynamic_map;
	uint8 *sram = regions[1].data;
	uint8 *rom = regions[3].data + (ROM_CODE - regions[3].start);

	mpu_address_map.dynamic_map_num = 0U;
	esp32c3_memory_init();
	mpu_address_map.dynamic_map_num = 1U;
	check("missing instruction bus", FALSE, esp32c3_share_memory(SRAM_DATA, SRAM_CODE, SRAM_SIZE));
	mpu_address_map.dynamic_map = &regions[1];
	check("missing data bus", FALSE, esp32c3_share_memory(SRAM_DATA, SRAM_CODE, SRAM_SIZE));
	mpu_address_map.dynamic_map = regions;
	mpu_address_map.dynamic_map_num = 6U;
	regions[0].size++;
	check("oversized data region", FALSE, esp32c3_share_memory(SRAM_DATA, SRAM_CODE, SRAM_SIZE));
	regions[0].size--;
	regions[0].data[0] = 1U;
	regions[0].data[2] = 3U;
	sram[1] = 2U;
	sram[2] = 4U;
	check("conflict", FALSE, esp32c3_share_memory(SRAM_DATA, SRAM_CODE, SRAM_SIZE));
	check("conflict leaves code intact", 0U, sram[0]);
	sram[2] = 3U;
	regions[2].data[0] = 5U;
	rom[ROM_SIZE - 1U] = 6U;
	regions[3].data[0] = 7U;
	esp32c3_memory_init();
	check("shared SRAM", TRUE, regions[0].data == sram);
	check("data to code", 1U, sram[0]);
	check("code to data", 2U, regions[0].data[1]);
	check("equal bytes", 3U, sram[2]);
	check("shared ROM", TRUE, regions[2].data == rom);
	check("ROM data to code", 5U, rom[0]);
	check("ROM code to data", 6U, regions[2].data[ROM_SIZE - 1U]);
	check("ROM 0 intact", 7U, regions[3].data[0]);
	esp32c3_memory_init();
	check("SRAM after reset", TRUE, regions[0].data == sram);
	check("ROM after reset", TRUE, regions[2].data == rom);
	check("ROM contents after reset", 6U, regions[2].data[ROM_SIZE - 1U]);
	check("SRAM contents after reset", 2U, regions[0].data[1]);
}

int main(void)
{
	core = &virtual_cpu.cores[0].core;
	MpuAddressRegionType regions[] = {
		{.type = GLOBAL_MEMORY, .start = SRAM_DATA, .size = SRAM_SIZE},
		{.type = GLOBAL_MEMORY, .start = SRAM_CODE, .size = SRAM_SIZE},
		{.type = READONLY_MEMORY, .start = ROM_DATA, .size = ROM_SIZE},
		{.type = READONLY_MEMORY, .start = ROM_BASE, .size = ROM_CODE_SIZE},
		{.type = GLOBAL_MEMORY, .start = SRAM_DATA + SRAM_SIZE, .size = 4U},
		{.type = READONLY_MEMORY, .start = FLASH_BASE, .size = FLASH_BLOCK_SIZE}
	};
	unsigned i;

	for (i = 0U; i < 6U; i++) {
		regions[i].data = calloc(1U, regions[i].size);
		if (regions[i].data == NULL) {
			return 1;
		}
		regions[i].mask = MPU_ADDRESS_REGION_MASK_ALL;
		regions[i].ops = &default_memory_operation;
	}
	mpu_address_map.dynamic_map = regions;
	cpu_init();
	check_memory();
	check_machine();
	check_unlisted_csrs();
	check_triggers();
	check_traps();
	check_pmp();
	check_counters();
	check_fetch_and_wfi();
	check_wait();
	check_misaligned(SRAM_DATA + 1U);
	check_misaligned(SRAM_DATA + SRAM_SIZE - 1U);
	check_interrupts();
	check_stale_code();
	check_decode_pages();
	check_decode_directory();
	check_flash_invalidation();
	check_range_boundary();
	check_sram_invalidation();
	check_device_write();
	check_address_space_end();
	riscv_decode_cache_clear(core);
	free(regions[1].data);
	free(regions[3].data);
	free(regions[4].data);
	free(regions[5].data);
	return failures != 0U;
}
