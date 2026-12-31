/*
 * Finds a loop that polls a device register and counts its turns at once (athrill_poll_fast_forward.h has the
 * conditions). Included by cpu_config.c alone, for its decode cache.
 *
 * A stable read stops the running instructions (riscv_host_stable_read()), in a block of the interpreter as in compiled
 * code. From there they run one by one until the program is back.
 */
#ifndef ATHRILL_RISCV_POLL_FAST_FORWARD_H
#define ATHRILL_RISCV_POLL_FAST_FORWARD_H

#define POLL_TURN_MAX_LENGTH 32U

static void poll_watch_end(RiscvDeviceState *device)
{
	device->poll_watch = FALSE;
	if (device->poll_stop) {
		device->poll_stop = FALSE;
		device->accessed = FALSE;
	}
}

/* Changes nothing but x registers and the pc. */
static std_bool changes_registers_only(uint32 instruction)
{
	switch (instruction & 0x7fU) {
	case 0x03U:	/* loads */
	case 0x13U:	/* integer arithmetic */
	case 0x17U:
	case 0x1bU:
	case 0x33U:
	case 0x37U:
	case 0x3bU:
	case 0x63U:	/* branches and jumps */
	case 0x67U:
	case 0x6fU:
		return TRUE;
	default:
		return FALSE;
	}
}

static void poll_count(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 instructions, uint64 retired)
{
	riscv_count_rv32(core, instructions, retired);
	cpu->cores[id].elaps += instructions;
}

/* Runs the instruction at the pc if it can be part of a turn. FALSE: not run. *whole: the turn may go on after it. */
static std_bool poll_step(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 *clock, std_bool *whole)
{
	RiscvDeviceState *device = &cpu->target_state.device;
	uint64 pc = core->reg.pc;
	RiscvDecodedInsn *decoded = riscv_decode_lookup(core, pc);
	std_bool retired;

	if (intc_interrupt_takeable(core) || ((cpu->halt.idle_pc != 0U) && (pc == cpu->halt.idle_pc))
		|| (decoded == NULL) || !decode_cache_hit(core, decoded, pc) || !code_unchanged(decoded)
		|| !changes_registers_only(decoded->instruction)) {
		return FALSE;
	}
	riscv_begin_count_rv32(core);
	(*clock)++;
	core->access_fault = FALSE;
	device->live_read = FALSE;
	retired = decoded->execute(core, decoded) == RISCV_EXEC_RETIRED;
	core->reg.x[0] = 0;
	poll_count(cpu, core, id, 1U, retired);
	if (device->poll_stop) {
		device->poll_stop = FALSE;
		device->accessed = FALSE;
	}
	*whole = retired && !device->accessed && !device->live_read;
	if (core->reg.pc == pc) {
		if (cpu->halt.spin_halt) {
			athrill_idle_spin_halt_after_execute(id, pc);
		}
		*whole = FALSE;
	}
	return TRUE;
}

/*
 * Right after a stable read, when the next instruction may start. An instruction starts every period clocks. Returns
 * the clocks used, at most budget. As after any other instruction, the wait after the last one is left in core->busy.
 */
static uint64 poll_fast_forward(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 budget, uint64 *clock,
	uint64 period)
{
	RiscvDeviceState *device = &cpu->target_state.device;
	const uint64 pc = core->reg.pc;
	RiscvReg registers[32];
	uint64 used = 0U;
	uint64 instructions = 0U;
	uint64 skipped = 0U;
	std_bool whole = TRUE;

	device->poll_stop = FALSE;
	device->accessed = FALSE;
	memcpy(registers, core->reg.x, sizeof(registers));
	do {
		/* A turn that can be counted ends with its last wait, so it needs room for that. */
		if ((budget - used < period) || (instructions == POLL_TURN_MAX_LENGTH)
			|| !poll_step(cpu, core, id, clock, &whole)) {
			whole = FALSE;
			break;
		}
		instructions++;
		if (!whole) {
			used++;
			start_wait(cpu, core, period);
			break;
		}
		used += period;
		*clock += period - 1U;
	} while (core->reg.pc != pc);
	if (whole && (memcmp(registers, core->reg.x, sizeof(registers)) == 0)) {
		skipped = athrill_poll_fast_forward_clocks(&cpu->poll_fast_forward, used, budget - used);
		*clock += skipped;
		poll_count(cpu, core, id, skipped / period, skipped / period);
	}
	else {
		/* Not a turn that can be counted: look again in the next batch. */
		device->poll_watch = FALSE;
	}
	return used + skipped;
}

#endif /* ATHRILL_RISCV_POLL_FAST_FORWARD_H */
