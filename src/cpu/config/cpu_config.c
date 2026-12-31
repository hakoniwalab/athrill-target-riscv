#include "cpu.h"
#include "cpuemu_ops.h"
#include "bus.h"
#include "std_cpu_ops.h"
#include "mpu_types.h"
#include "riscv_block.h"
#ifdef ATHRILL_ENABLE_JIT
#include "riscv_jit.h"
#endif
#include "csr_rv32.h"
#include "pmp.h"
#include "intc.h"
#include "device_access.h"
#if CPU_CONFIG_ESP32C3
#include "esp32c3_bluetooth.h"
#include "mpu_ops.h"
#endif
#include "athrill_idle_spin_halt.h"
#include <stddef.h>
#include <string.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#include "athrill_machine_thread.h"
#endif

ATHRILL_CPU_DEFINITION

void riscv_trace_store(
    TargetCoreType *core,
    uint64 address,
    uint8 size,
    uint64 value)
{
	core->trace_store_address = address;
	core->trace_store_size = size;
	core->trace_store_value = (size < 8U) ?
	                          (value & ((1ULL << (size * 8U)) - 1U)) : value;
	core->trace_store_valid = TRUE;
}

static void reset_core(TargetCoreType *core)
{
	CoreIdType id = core->core_id;
#if CPU_CONFIG_ESP32C3
	std_bool warned_trigger = core->warned_trigger;
	std_bool warned_counter = core->warned_counter;
#endif
	riscv_decode_cache_clear(core);
	memset(core, 0, sizeof(*core));
	core->core_id = id;
	core->reg.privilege = RISCV_PRIV_M;
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
	riscv_jit_memory_clear(core);
#endif
#if CPU_CONFIG_XLEN == 32
	core->reg.csr.misa = RISCV_MISA32;
#if CPU_CONFIG_ESP32C3
	core->warned_trigger = warned_trigger;
	core->warned_counter = warned_counter;
	riscv_esp32c3_reset(core);
#endif
#else
	core->reg.csr.misa = (RiscvReg)((2ULL << 62) | (1ULL << ('I' - 'A')) | (1ULL << ('M' - 'A')) |
	                     (1ULL << ('C' - 'A')) | (1ULL << ('F' - 'A')));
#endif
	if (CPU_CONFIG_ERBIUM_COMPAT) {
		core->reg.csr.mstatus = (RiscvReg)0x0000000a00001800ULL;
	}
	core->reg.csr.mhartid = id;
}

/*
 * The run's end state on stderr, for comparing runs exactly: the
 * instructions-retired counter (minstret, which the guest may also write)
 * and the registers that tell where the hart stopped.
 */
void riscv_print_final_state(FILE *stream)
{
	const TargetCoreType *core = &virtual_cpu.cores[0].core;

	fprintf(stream, "FINAL minstret=%llu pc=0x%016llx ra=0x%016llx sp=0x%016llx priv=%u halt=%d"
		" mstatus=0x%016llx mcause=0x%016llx\n",
		(uint64)core->internal_instret, (uint64)core->reg.pc,
		(uint64)core->reg.x[1], (uint64)core->reg.x[CPU_REG_SP],
		(unsigned)core->reg.privilege, (int)core->is_halt,
		(uint64)core->reg.csr.mstatus, (uint64)core->reg.csr.mcause);
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	athrill_poll_fast_forward_report(&virtual_cpu.poll_fast_forward, stream);
#endif
}

static void print_final_state(void)
{
	riscv_print_final_state(stderr);
}

void cpu_init(void)
{
	TargetCpuStateType *state = &virtual_cpu.target_state;
	CoreIdType i;

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (athrill_machine_is_process(athrill_current_thread_machine()))
#endif
	{
		if (!state->final_registered) {
			(void)atexit(print_final_state);
			state->final_registered = TRUE;
		}
	}
#ifdef ATHRILL_ENABLE_JIT
	riscv_jit_init();
#endif
	riscv_idle_spin_halt_init();
	riscv_decode_init();
#if CPU_CONFIG_ESP32C3
	state->device.clocks_per_instruction = 1U;
#endif
	for (i = 0; i < cpu_config_get_core_id_num(); i++) {
		virtual_cpu.cores[i].core.core_id = i;
		cpu_reset(i);
	}
}
void cpu_reset(CoreIdType id)
{
	reset_core(&virtual_cpu.cores[id].core);
}
void cpu_set_current_core(CoreIdType id)
{
	virtual_cpu.current_core = &virtual_cpu.cores[id];
}
std_bool cpu_is_halt(CoreIdType id)
{
	return virtual_cpu.cores[id].core.is_halt;
}
std_bool cpu_is_halt_all(void)
{
	return cpu_is_halt(0);
}
void cpu_mpu_construct_containers(CoreIdType id)
{
	(void)id;
}

static Std_ReturnType fetch(TargetCoreType *core, uint32 *instruction, uint8 *length,
	std_bool *cacheable)
{
	uint8 *p;
	uint8 *upper;
	uint16 lo;
#if CPU_CONFIG_ESP32C3
	/* TRM 3.3.1: the instruction bus cannot reach the lower address space. */
	if (core->reg.pc < 0x40000000U) {
		riscv_raise_exception(core, 1, core->reg.pc);
		core->access_fault = TRUE;
		return STD_E_OK;
	}
#else
	if ((core->reg.pc & 1U) != 0) {
		riscv_raise_exception(core, 0, core->reg.pc);
		core->access_fault = TRUE;
		return STD_E_OK;
	}
#endif
	if (!riscv_pmp_check(core, core->reg.pc, 2, CpuMemoryAccess_EXEC)) {
		riscv_raise_exception(core, 1, core->reg.pc);
		core->access_fault = TRUE;
		return STD_E_OK;
	}
	if (bus_get_pointer(core->core_id, core->reg.pc, &p) != STD_E_OK) {
		riscv_raise_exception(core, 1, core->reg.pc);
		core->access_fault = TRUE;
		return STD_E_OK;
	}
	lo = (uint16)p[0] | ((uint16)p[1] << 8);
	*cacheable = TRUE;
	*length = ((lo & 3U) == 3U) ? 4U : 2U;
	*instruction = lo;
	if (*length == 4U) {
		if (!riscv_pmp_check(core, core->reg.pc, 4, CpuMemoryAccess_EXEC)) {
			riscv_raise_exception(core, 1, core->reg.pc);
			core->access_fault = TRUE;
			return STD_E_OK;
		}
		/*
		 * The upper half is fetched through its own pointer: Athrill keeps
		 * each memory region in its own buffer, so an instruction may span two
		 * regions. Unmapped upper half: instruction access fault.
		 */
		if (bus_get_pointer(core->core_id, core->reg.pc + 2U, &upper) != STD_E_OK) {
			riscv_raise_exception(core, 1, core->reg.pc + 2U);
			core->access_fault = TRUE;
			return STD_E_OK;
		}
		/* The decode cache re-reads all four bytes through one pointer. */
		*cacheable = (upper == p + 2);
		*instruction |= (uint32)upper[0] << 16 | (uint32)upper[1] << 24;
	}
	return STD_E_OK;
}

static void decode_cache_remember_permission(const TargetCoreType *core, RiscvDecodedInsn *decoded)
{
	decoded->pmp_epoch = core->pmp_epoch;
	decoded->privilege = core->reg.privilege;
}

Std_ReturnType cpu_supply_clock(CoreIdType id)
{
	return cpu_supply_clock_for(&virtual_cpu, id);
}

#if CPU_CONFIG_ESP32C3
static int jump_to_rom(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	core->reg.pc = decoded->immediate;
	return RISCV_EXEC_RETIRED;
}

/* Compare only plain memory, even if the signature crosses a region boundary. */
static std_bool matches_code(CoreIdType id, const BluetoothEntry *entry)
{
	uint32 offset = 0U;

	while (offset < entry->size) {
		AthrillAddrType start, size, address = entry->pc + offset;
		uint8 *bytes;
		std_bool writable;

		if (mpu_get_memory_window(id, address, &start, &size, &bytes, &writable) != STD_E_OK) {
			return FALSE;
		}
		uint32 count = size - (address - start);
		if (count > entry->size - offset) {
			count = entry->size - offset;
		}
		if (memcmp(bytes + (address - start), entry->bytes + offset, count) != 0) {
			return FALSE;
		}
		offset += count;
	}
	return TRUE;
}

static const BluetoothEntry *bluetooth_entry(const RiscvBluetooth *bt, TargetCoreType *core)
{
	for (uint32 i = 0U; i < bt->count; i++) {
		const BluetoothEntry *entry = &bt->entries[i];

		if (entry->pc == core->reg.pc) {
			return entry;
		}
	}
	return NULL;
}

/* Keep the real instruction length and raw bits. Both matches and misses
 * depend on the prefix, so changing even its last byte forces a new decode. */
static std_bool decode_instruction(TargetCoreType *core, const RiscvBluetooth *bt,
	uint32 insn, uint8 length, RiscvDecodedInsn *decoded)
{
	const BluetoothEntry *target = bt != NULL ? bluetooth_entry(bt, core) : NULL;
	uint32 expanded = insn;
	std_bool redirect = target != NULL && matches_code(core->core_id, target);

	if (redirect) {
		/* jal x0 ends the block. Its own executor makes the JIT call C. */
		expanded = 0x0000006fU;
	}
	else if (length == 2U && !riscv_expand_compressed((uint16)insn, &expanded)) {
		return FALSE;
	}
	if (!riscv_decode_fill(core->reg.pc, expanded, length, decoded)) {
		return FALSE;
	}
	if (target != NULL && target->size > length) {
		decoded->span = target->size;
		core->has_signatures = TRUE;
	}
	if (redirect) {
		decoded->execute = jump_to_rom;
		decoded->immediate = target->address;
	}
	return TRUE;
}

static void start_wait(CpuType *cpu, TargetCoreType *core, uint64 period)
{
	/* A clock write ends the batch. Its own wait can outlast the new
	 * period, so keep the old bound until the wait has drained. */
	if (!core->is_halt) {
		core->busy = period - 1U;
		if (period > cpu->target_state.device.clocks_per_instruction) {
			core->previous_period = period;
		}
	}
}

static Std_ReturnType supply_instruction(CpuType *cpu, CoreIdType id)
#else
Std_ReturnType cpu_supply_clock_for(CpuType *cpu, CoreIdType id)
#endif
{
	TargetCoreType *core = &cpu->cores[id].core;
	RiscvDecodedInsn *decoded;
	uint32 insn = 0U;	/* stays 0 in the trace when no instruction is fetched */
	uint32 raw;
	std_bool use_entry;
	uint8 length;
	std_bool cacheable;
	int retired = RISCV_EXEC_TRAP;
	uint32 interrupt_cause;
#if CPU_CONFIG_ESP32C3
	/* TRM 1.4.2: ignore bit 0 before looking up the decoded instruction. */
	core->reg.pc &= ~1U;
#endif
	RiscvReg trace_pc = core->reg.pc;
	CpuRegisterType trace_registers;
	uint32 trace_index;
#if CPU_CONFIG_XLEN == 32
	riscv_begin_count_rv32(core);
#endif

	/* The register snapshot is only needed to print the trace deltas. */
	if (cpu->target_state.trace_enabled) {
		trace_registers = core->reg;
	}
	core->reg.x[0] = 0;
	core->access_fault = FALSE;
	core->trace_store_valid = FALSE;
	if (intc_take_interrupt(core, &interrupt_cause)) {
		riscv_raise_interrupt(core, interrupt_cause);
		core->is_halt = FALSE;
		goto clock_done;
	}
	if (cpu->halt.idle_pc != 0U && core->reg.pc == cpu->halt.idle_pc &&
		athrill_idle_spin_halt_before_execute(id)) {
		goto clock_done;
	}
	decoded = riscv_decode_lookup(core, core->reg.pc);
	use_entry = !core->is_halt && (decoded != NULL) && decode_cache_hit(core, decoded, core->reg.pc);
	if (use_entry) {
		/*
		 * Reuse the entry only while the bytes in memory are unchanged;
		 * modified code (any length) is fetched and decoded again below.
		 */
		raw = (uint32)decoded->code[0] | (uint32)decoded->code[1] << 8;
		if (decoded->length == 4U) raw |= (uint32)decoded->code[2] << 16 | (uint32)decoded->code[3] << 24;
		use_entry = (raw == decoded->raw);
	}
	if (use_entry) {
		insn = decoded->instruction;
		retired = decoded->execute(core, decoded);
	} else if (!core->is_halt && fetch(core, &insn, &length, &cacheable) == STD_E_OK
		&& !core->access_fault) {
		uint8 *code = NULL;
#if !CPU_CONFIG_ESP32C3
		uint32 expanded = insn;
#endif
		decoded = riscv_decode_slot(core, core->reg.pc);
		if ((decoded != NULL) &&
#if CPU_CONFIG_ESP32C3
		    decode_instruction(core, cpu->target_state.device.bluetooth, insn, length, decoded) &&
#else
		    (length == 4U || riscv_expand_compressed((uint16)insn, &expanded)) &&
		    riscv_decode_fill(core->reg.pc, expanded, length, decoded) &&
#endif
		    bus_get_pointer(core->core_id, core->reg.pc, &code) == STD_E_OK) {
			decoded->code = code;
			decoded->raw = insn;
			decode_cache_remember_permission(core, decoded);
			retired = decoded->execute(core, decoded);
			if (!cacheable) {
				decoded->valid = 0;
			}
		} else {
			if (decoded != NULL) {
				decoded->valid = 0;
			}
			core->decoded_code = NULL;
			riscv_raise_exception(core, 2, insn);
		}
	}
	if (!core->is_halt && (core->reg.pc == trace_pc) && cpu->halt.spin_halt) {
		athrill_idle_spin_halt_after_execute(id, trace_pc);
	}
clock_done:
	if (cpu->target_state.trace_enabled && !core->is_halt) {
		/* clk is the virtual clock, so interrupt and task-switch times can be compared. */
		printf("I hart=%u seq=%" PRIu64 " clk=%" PRIu64 " prv=%u pc=%016" PRIx64 " insn=%08x\n",
		       (unsigned)id, cpu->target_state.trace_sequence++, cpuemu_get_clock(),
		       (unsigned)core->reg.privilege, (uint64)trace_pc, insn);
		for (trace_index = 1U; trace_index < 32U; trace_index++) {
			if (core->reg.x[trace_index] != trace_registers.x[trace_index]) printf("X hart=%u reg=%u value=%016"
				    PRIx64 "\n", (unsigned)id, trace_index, (uint64)core->reg.x[trace_index]);
			if (core->reg.f[trace_index] != trace_registers.f[trace_index]) printf("F hart=%u reg=%u value=%016"
				        PRIx64 "\n", (unsigned)id, trace_index, core->reg.f[trace_index]);
		}
		if (core->reg.f[0] != trace_registers.f[0]) printf("F hart=%u reg=0 value=%016" PRIx64 "\n",
			        (unsigned)id, core->reg.f[0]);
#define TRACE_CSR(number, member) if (core->reg.csr.member != trace_registers.csr.member) printf("C hart=%u csr=%03x value=%016" PRIx64 "\n", (unsigned)id, number, (uint64)core->reg.csr.member)
		TRACE_CSR(0x300U, mstatus);
		TRACE_CSR(0x301U, misa);
		TRACE_CSR(0x304U, mie);
		TRACE_CSR(0x305U, mtvec);
		TRACE_CSR(0x340U, mscratch);
		TRACE_CSR(0x341U, mepc);
		TRACE_CSR(0x342U, mcause);
		TRACE_CSR(0x343U, mtval);
		TRACE_CSR(0x344U, mip);
		TRACE_CSR(0x302U, medeleg);
		TRACE_CSR(0x303U, mideleg);
		TRACE_CSR(0x306U, mcounteren);
		TRACE_CSR(0x30aU, menvcfg);
		TRACE_CSR(0x100U, sstatus);
		TRACE_CSR(0x104U, sie);
		TRACE_CSR(0x105U, stvec);
		TRACE_CSR(0x106U, scounteren);
		TRACE_CSR(0x140U, sscratch);
		TRACE_CSR(0x141U, sepc);
		TRACE_CSR(0x142U, scause);
		TRACE_CSR(0x143U, stval);
		TRACE_CSR(0x144U, sip);
		TRACE_CSR(0x180U, satp);
#undef TRACE_CSR
		if (core->reg.fcsr != trace_registers.fcsr) printf("C hart=%u csr=003 value=%016" PRIx64 "\n",
			        (unsigned)id, (uint64)core->reg.fcsr);
		if (core->trace_store_valid) printf("W hart=%u addr=%016" PRIx64 " size=%u value=%016" PRIx64 "\n",
			                                    (unsigned)id, core->trace_store_address, (unsigned)core->trace_store_size, core->trace_store_value);
		if (core->reg.csr.mcause != trace_registers.csr.mcause) printf("T hart=%u cause=%016" PRIx64
			        " tval=%016" PRIx64 " epc=%016" PRIx64 "\n", (unsigned)id, (uint64)core->reg.csr.mcause,
			        (uint64)core->reg.csr.mtval, (uint64)core->reg.csr.mepc);
	}
#if CPU_CONFIG_XLEN == 32
	riscv_count_rv32(core, 1U, retired == RISCV_EXEC_RETIRED);
#else
	core->internal_cycle++;
	if (retired == RISCV_EXEC_RETIRED) core->internal_instret++;
#endif
	core->reg.x[0] = 0;
	cpu->cores[id].elaps++;
	return STD_E_OK;
}

#if CPU_CONFIG_ESP32C3
Std_ReturnType cpu_supply_clock_for(CpuType *cpu, CoreIdType id)
{
	TargetCoreType *core = &cpu->cores[id].core;
	if (core->busy) {
		if (--core->busy == 0U) {
			core->previous_period = 0U;
		}
		return STD_E_OK;
	}
	uint64 period = cpu->target_state.device.clocks_per_instruction;
	Std_ReturnType err = supply_instruction(cpu, id);
	start_wait(cpu, core, period);
	return err;
}
#endif

/*
 * Batched execution (ATHRILL_TARGET_BATCH_CLOCKS, see std_cpu_ops.h).
 *
 * A batch continues unless the CPU halted or a device needs a tick
 * before the next instruction.
 */
static std_bool batch_can_continue(CpuType *cpu, const TargetCoreType *core)
{
	if (core->is_halt) {
		return FALSE;
	}
	if (cpu->target_state.device.accessed) {
		cpu->target_state.device.accessed = FALSE;
		return FALSE;
	}
	return TRUE;
}

/*
 * The common case of cpu_supply_clock(), without its general handling:
 * no interrupt to take (intc_interrupt_takeable()), the instruction in the decode cache with its bytes
 * unchanged, and no trace. Returns FALSE (nothing done) otherwise, and the
 * caller runs cpu_supply_clock().
 */
static inline std_bool execute_cached(CpuType *cpu, TargetCoreType *core, CoreIdType id)
{
	RiscvDecodedInsn *decoded;
	uint64 pc = core->reg.pc;
	int retired;
#if CPU_CONFIG_XLEN == 32
	riscv_begin_count_rv32(core);
#endif

	if (intc_interrupt_takeable(core)) {
		return FALSE;
	}
	decoded = riscv_decode_lookup(core, core->reg.pc);
	if ((decoded == NULL) || !decode_cache_hit(core, decoded, core->reg.pc) || !code_unchanged(decoded)) {
		return FALSE;
	}
	core->access_fault = FALSE;
	retired = decoded->execute(core, decoded);
	if (core->reg.pc == pc && cpu->halt.spin_halt) {
		athrill_idle_spin_halt_after_execute(id, pc);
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
	cpu->cores[id].elaps++;
	return TRUE;
}

#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
#include "poll_fast_forward.h"
#endif

Std_ReturnType cpu_supply_clocks(CoreIdType core_id, uint64 max_clocks, uint64 *clock, uint64 *executed)
{
	return cpu_supply_clocks_for(&virtual_cpu, core_id, max_clocks, clock, executed);
}

#if CPU_CONFIG_ESP32C3
static uint64 execute_slow_block(CpuType *cpu, TargetCoreType *core, CoreIdType id,
	uint64 budget, uint64 *clock, uint64 period)
{
#ifdef ATHRILL_ENABLE_JIT
	if (cpu->target_state.jit != NULL) {
		return jit_execute_block(cpu, core, id, budget, clock);
	}
#endif
	return execute_block_body(cpu, core, id, budget, clock, period);
}

static Std_ReturnType supply_slow_batch(CpuType *cpu, CoreIdType id, uint64 budget,
	uint64 *clock, uint64 *executed, uint64 period)
{
	TargetCoreType *core = &cpu->cores[id].core;
	uint64 used = 0U;
	Std_ReturnType err = STD_E_OK;

	while (used < budget) {
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
		if (!cpu->target_state.device.poll_stop && !batch_can_continue(cpu, core)) {
			break;
		}
#else
		if (!batch_can_continue(cpu, core)) {
			break;
		}
#endif
		if (core->busy) {
			uint64 wait = core->busy < budget - used ? core->busy : budget - used;
			core->busy -= wait;
			*clock += wait;
			used += wait;
			if (core->busy) {
				break;
			}
			core->previous_period = 0U;
			if (used == budget) {
				break;
			}
		}
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
		if (cpu->target_state.device.poll_stop) {
			used += poll_fast_forward(cpu, core, id, budget - used, clock, period);
			continue;
		}
#endif
		uint64 done = 0U;
		std_bool general = cpu->target_state.trace_enabled ||
			(cpu->halt.idle_pc != 0U && core->reg.pc == cpu->halt.idle_pc &&
			 athrill_idle_spin_halt_idle_ready(id));
		if (!general) {
			done = execute_slow_block(cpu, core, id, budget - used, clock, period);
		}
		if (done) {
			used += 1U + (done - 1U) * period;
		} else {
			(*clock)++;
			used++;
			if (general || !execute_cached(cpu, core, id)) {
				err = supply_instruction(cpu, id);
			}
		}
		start_wait(cpu, core, period);
		if (err != STD_E_OK) {
			break;
		}
	}
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	poll_watch_end(&cpu->target_state.device);
#endif
	*executed = used;
	return err;
}
#endif

Std_ReturnType cpu_supply_clocks_for(CpuType *cpu, CoreIdType core_id, uint64 max_clocks,
	uint64 *clock, uint64 *executed)
{
	TargetCoreType *core = &cpu->cores[core_id].core;
	Std_ReturnType err = STD_E_OK;
	uint64 n = 0U;
	uint64 done;

#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	cpu->target_state.device.poll_watch = cpu->poll_fast_forward.enabled && !cpu->target_state.trace_enabled;
#endif
#if CPU_CONFIG_ESP32C3
	uint64 period = cpu->target_state.device.clocks_per_instruction;
	/* The device ends the batch on a rate change. The only wait at
	 * period one is the tail of an instruction at the previous rate. */
	if (period != 1U || core->busy) {
		return supply_slow_batch(cpu, core_id, max_clocks, clock, executed, period);
	}
#endif
	while (n < max_clocks) {
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
		if (cpu->target_state.device.poll_stop) {
			n += poll_fast_forward(cpu, core, core_id, max_clocks - n, clock, 1U);
			continue;
		}
#endif
		if (!batch_can_continue(cpu, core)) {
			break;
		}
		if (cpu->halt.idle_pc != 0U && core->reg.pc == cpu->halt.idle_pc &&
			athrill_idle_spin_halt_idle_ready(core_id)) {
			(*clock)++;
			n++;
#if CPU_CONFIG_ESP32C3
			err = supply_instruction(cpu, core_id);
#else
			err = cpu_supply_clock_for(cpu, core_id);
#endif
			if (err != STD_E_OK) {
				break;
			}
			continue;
		}
		if (!cpu->target_state.trace_enabled) {
#ifdef ATHRILL_ENABLE_JIT
			if (cpu->target_state.jit != NULL) {
				done = jit_execute_block(cpu, core, core_id, max_clocks - n, clock);
			} else {
				done = execute_block(cpu, core, core_id, max_clocks - n, clock);
			}
#else
			done = execute_block(cpu, core, core_id, max_clocks - n, clock);
#endif
			if (done != 0U) {
				n += done;
				continue;
			}
		}
		(*clock)++;
		n++;
		if (!cpu->target_state.trace_enabled && execute_cached(cpu, core, core_id)) {
			continue;
		}
#if CPU_CONFIG_ESP32C3
		err = supply_instruction(cpu, core_id);
#else
		err = cpu_supply_clock_for(cpu, core_id);
#endif
		if (err != STD_E_OK) {
			break;
		}
	}
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	poll_watch_end(&cpu->target_state.device);
#endif
	*executed = n;
	return err;
}

void cpu_illegal_opcode_trap(CoreIdType id)
{
	riscv_raise_exception(&virtual_cpu.cores[id].core, 2, 0);
}
std_bool cpu_illegal_access(CoreIdType id)
{
	std_bool v = virtual_cpu.cores[id].core.access_fault;
	virtual_cpu.cores[id].core.access_fault = FALSE;
	return v;
}
std_bool cpu_has_permission(CoreIdType id, MpuAddressRegionEnumType region,
                            CpuMemoryAccessType access, AthrillAddrType addr, AthrillAddrType size)
{
	(void)region;
	return riscv_pmp_check(&virtual_cpu.cores[id].core, addr, size, access);
}

uint32 cpu_get_current_core_id(void)
{
	return virtual_cpu.current_core ? virtual_cpu.current_core->core.core_id : 0;
}
uint32 cpu_get_ep(const TargetCoreType *core)
{
	(void)core;
	return 0;
}
uint32 cpu_get_current_core_register(uint32 i)
{
	return (uint32)virtual_cpu.current_core->core.reg.x[i];
}
AthrillAddrType cpu_get_current_core_pc(void)
{
	return virtual_cpu.current_core->core.reg.pc;
}
void cpu_set_core_pc(CoreIdType id, AthrillAddrType pc)
{
#if CPU_CONFIG_ESP32C3
	/* Athrill sets the initial PC here, after loading the ELF. */
	virtual_cpu.target_state.start_pc = pc;
#endif
	virtual_cpu.cores[id].core.reg.pc = pc;
}
uint32 cpu_get_current_core_sp(void)
{
	return (uint32)virtual_cpu.current_core->core.reg.x[2];
}
uint32 cpu_get_current_core_ep(void)
{
	return 0;
}
AthrillAddrType cpu_get_return_addr(const TargetCoreType *core)
{
	return core->reg.x[1];
}
CoreIdType cpu_get_core_id(const TargetCoreType *core)
{
	return core->core_id;
}
