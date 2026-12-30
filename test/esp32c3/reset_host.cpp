// Drive the real device clock on an independent machine, injecting requests
// inside the test executable's copy of the Devicetree tick.
#undef athrill_device_tick
#include "machine_group.h"
extern "C" {
#include "athrill_device_if.h"
#include "device.h"
#include "riscv_decode.h"
}
#include <cstdlib>

static void check(bool ok)
{
	if (!ok) {
		std::abort();
	}
}

extern "C" sint32 reset_tick(AthrillDeviceRuntime *runtime, uint64 now, AthrillDeviceTickResult *result)
{
	auto &device = virtual_cpu.target_state.device;
	auto &core = virtual_cpu.cores[0].core;
	if (now == 10) {
		riscv_request_cpu_reset(&device, 0x0c);
		check(device.cpu_reset_requested && device.accessed);
		riscv_request_system_reset(&device, 3);
	} else if (now == 11) {
		riscv_request_system_reset(&device, 3);
		riscv_request_cpu_reset(&device, 0x0c);
	} else {
		return athrill_device_tick(runtime, now, result);
	}
	check(device.system_reset_requested && !device.cpu_reset_requested && device.accessed);
	check(core.is_halt && core.reg.x[1] == 42 && device.esp32c3_intc.map[0] == 7);
	return athrill_device_tick(runtime, now, result);
}

int main(int argc, char **argv)
{
	check(argc == 4);
	const char *args[] = {"--machine", "-c1", "-m", argv[1], "-d", argv[2], "-t100", argv[3]};
	MachineGroup group;
	check(group.parse(sizeof(args) / sizeof(args[0]), args, 0) && group.open_outputs(0));
	check(group.create(0, nullptr, false) == 0);
	auto *machine = group.machine.get();
	check(machine->start_background().code == MachineError::Code::none);
	void *previous = athrill_exchange_thread_machine(machine);
	machine->configure_before_run();
	auto &clock = machine->clock.device_clock;
	auto &state = machine->cpu().target_state;
	auto &device = state.device;
	auto &core = machine->cpu().cores[0].core;
	check(state.start_pc == 0x40380000U);
	for (uint64 now = 10; now <= 11; ++now) {
		clock.clock = now;
		clock.is_halt = core.is_halt = TRUE;
		core.reg.x[1] = 42;
		core.reg.pc = state.start_pc + 4;
		core.warned_trigger = core.warned_counter = TRUE;
		device.esp32c3_intc.map[0] = 7;
		device.accessed = FALSE;
		check(riscv_decode_slot(&core, state.start_pc) != nullptr);
		device_supply_clock(&clock);
		check(!device.failed && !device.system_reset_requested && !device.cpu_reset_requested);
		check(clock.clock == now && !clock.is_halt && !clock.can_skip_clock && clock.min_intr_interval == 1);
		check(core.reg.pc == state.start_pc && !core.is_halt && !core.reg.x[1]);
		check(core.warned_trigger && core.warned_counter && !device.esp32c3_intc.map[0]);
		check(riscv_decode_lookup(&core, state.start_pc) == nullptr);
	}
	device.failed = TRUE;
	device.accessed = FALSE;
	core.reg.x[1] = 42;
	riscv_request_cpu_reset(&device, 0x0c);
	riscv_request_system_reset(&device, 3);
	device_supply_clock(&clock);
	check(device.failed && !device.accessed && !device.system_reset_requested && !device.cpu_reset_requested);
	check(core.reg.x[1] == 42);
	athrill_exchange_thread_machine(previous);
	return 0;
}
