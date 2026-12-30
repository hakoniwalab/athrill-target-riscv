#ifndef ATHRILL_RISCV_BLOCK_H
#define ATHRILL_RISCV_BLOCK_H

#include "cpu.h"
#include "riscv_decode.h"
#include "csr_rv32.h"
#include "intc.h"
#include "athrill_idle_spin_halt.h"

static inline std_bool decode_cache_hit(const TargetCoreType *core, const RiscvDecodedInsn *decoded, uint64 pc)
{
	return decoded->valid
		&& decoded->pc == pc
		&& decoded->pmp_epoch == core->pmp_epoch
		&& decoded->privilege == core->reg.privilege;
}

/* The instruction bytes in memory are still the ones the entry was decoded from. */
static inline std_bool code_unchanged(const RiscvDecodedInsn *decoded)
{
	uint32 raw = (uint32)decoded->code[0] | (uint32)decoded->code[1] << 8;

	if (decoded->length == 4U) {
		raw |= (uint32)decoded->code[2] << 16 | (uint32)decoded->code[3] << 24;
	}
	return raw == decoded->raw;
}

/*
 * Straight-line blocks. A cached entry can start a block: the cached
 * instructions from it up to and including the first jump or instruction
 * that may change the machine state (jal, jalr; SYSTEM: CSR access, ecall,
 * mret, wfi; MISC-MEM: fence), all in one decode page. A conditional branch
 * does not end a block: taken, it leaves the pc off the next entry, which
 * ends the block like a trap does; not taken, the block goes on. Each entry
 * of a block is checked like execute_cached() checks one when the block is
 * built, so running it needs no check per instruction. Every store into
 * code (riscv_decode_cache_invalidate) advances the page generation, which
 * drops the page's blocks; a refilled entry starts without one.
 *
 * Within a block nothing but the instructions changes the interrupt state
 * (mip, mie, mstatus.MIE, the privilege): CSR accesses and mret end it,
 * and a device request to end the batch stops it right after the
 * instruction, as in execute_cached(). An instruction that traps leaves the
 * pc off the next entry and ends it too. So a block that starts with no
 * interrupt to take (intc_interrupt_takeable(); one pending but globally
 * disabled is none) gives the same clocks and results as its instructions
 * one by one.
 */
#define RISCV_BLOCK_MAX_LENGTH 64U

static inline std_bool ends_block(uint32 instruction)
{
	switch (instruction & 0x7fU) {
	case 0x6fU:	/* jal */
	case 0x67U:	/* jalr */
	case 0x73U:	/* SYSTEM */
	case 0x0fU:	/* MISC-MEM */
		return TRUE;
	default:
		return FALSE;
	}
}

static inline uint8 build_block(TargetCoreType *core, RiscvDecodePage *page, RiscvDecodedInsn *first)
{
	RiscvDecodedInsn *entry = first;
	uint64 pc = first->pc;
	uint8 length = 0U;

	while ((length < RISCV_BLOCK_MAX_LENGTH) && decode_cache_hit(core, entry, pc) && code_unchanged(entry)) {
		length++;
		if (ends_block(entry->instruction)) {
			break;
		}
		pc += entry->length;
		if (riscv_decode_page(core, pc) != page) {
			break;
		}
		entry = riscv_decode_page_entry(page, pc);
	}
	first->block_length = length;
	first->block_generation = page->generation;
	return length;
}

/*
 * Runs the instructions of the block at the pc that start within budget
 * clocks, one every period clocks. Returns their number (0: none run, the
 * caller goes on one instruction at a time). Only the first clock of the
 * last instruction is charged here. The caller accounts for its remaining
 * wait, even if the block ended early.
 */
static inline __attribute__((always_inline)) uint64 execute_block_body(CpuType *cpu, TargetCoreType *core,
	CoreIdType id, uint64 budget, uint64 *clock, uint64 period)
{
	uint64 pc = core->reg.pc;
	RiscvDecodePage *page;
	RiscvDecodedInsn *entry;
	uint64 length;
	uint64 done = 0U;
	uint64 trapped = 0U;
	int retired;
#if CPU_CONFIG_XLEN == 32
	riscv_begin_count_rv32(core);
#endif

	if (intc_interrupt_takeable(core)) {
		return 0U;
	}
	page = riscv_decode_page(core, pc);
	if (page == NULL) {
		return 0U;
	}
	entry = riscv_decode_page_entry(page, pc);
	if (!decode_cache_hit(core, entry, pc)) {
		return 0U;
	}
	if ((entry->block_length == 0U) || (entry->block_generation != page->generation)) {
		(void)build_block(core, page, entry);
	}
	length = entry->block_length;
	if ((length == 0U) || (budget == 0U)) {
		return 0U;
	}
	if (1U + (length - 1U) * period > budget) {
		length = 1U + (budget - 1U) / period;
	}
	/*
	 * Only CSR instructions read or write the cycle and instruction
	 * counters, and a CSR instruction can only be the last of a block. So
	 * the counters are brought up to date once, before the last
	 * instruction we run or when the block ends early, instead of after each
	 * instruction. An instruction that sets end_block ends the block, so
	 * it is cleared once.
	 */
	core->end_block = 0U;
	while (done + 1U < length) {
		if (cpu->halt.idle_pc != 0U && core->reg.pc == cpu->halt.idle_pc &&
			athrill_idle_spin_halt_idle_ready(id)) {
			goto ended;
		}
		*clock += done ? period : 1U;
		retired = entry->execute(core, entry);
		done++;
		if (core->reg.pc == entry->pc && cpu->halt.spin_halt) {
			athrill_idle_spin_halt_after_execute(id, entry->pc);
		}
		if (retired != RISCV_EXEC_RETIRED) {
			trapped++;
		}
		core->reg.x[0] = 0;
		/* A store may have overwritten an instruction still to run. */
		if ((core->reg.pc != entry->pc + entry->length) || core->end_block ||
			cpu->target_state.device.accessed) {
			goto ended;
		}
		entry += entry->length >> 1U;
	}
#if CPU_CONFIG_XLEN == 32
	riscv_count_rv32(core, done, done - trapped);
#else
	core->internal_cycle += done;
	core->internal_instret += done - trapped;
#endif
	if (cpu->halt.idle_pc != 0U && core->reg.pc == cpu->halt.idle_pc &&
		athrill_idle_spin_halt_idle_ready(id)) {
		cpu->cores[id].elaps += done;
		return done;
	}
	*clock += done ? period : 1U;
	retired = entry->execute(core, entry);
	done++;
	if (core->reg.pc == entry->pc && cpu->halt.spin_halt) {
		athrill_idle_spin_halt_after_execute(id, entry->pc);
	}
#if CPU_CONFIG_XLEN == 32
	riscv_count_rv32(core, 1U, retired == RISCV_EXEC_RETIRED);
#else
	core->internal_cycle++;
	if (retired == RISCV_EXEC_RETIRED) {
		core->internal_instret++;
	}
#endif
	core->reg.x[0] = 0;
	cpu->cores[id].elaps += done;
	return done;
ended:
#if CPU_CONFIG_XLEN == 32
	riscv_count_rv32(core, done, done - trapped);
#else
	core->internal_cycle += done;
	core->internal_instret += done - trapped;
#endif
	cpu->cores[id].elaps += done;
	return done;
}

static inline uint64 execute_block(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 budget, uint64 *clock)
{
	return execute_block_body(cpu, core, id, budget, clock, 1U);
}

#endif
