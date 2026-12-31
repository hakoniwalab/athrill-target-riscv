/*
 * The RISC-V target's devices: the PLIC (the ESP32-C3's interrupt controller)
 * and the hart's local interrupts are the target's (intc); the board's devices come only from the Devicetree
 * (DEVICE_CONFIG_DEVICE_TREE, athrill-device boards/erbium/erbium.dtb):
 * Erbium's UART, machine timer and register blocks are athrill-device
 * models. Without a Devicetree Athrill runs the hart with no board (the
 * bare-metal selftests).
 */
#include "cpu.h"
#include "std_cpu_ops.h"
#include "cpuemu_ops.h"
#include "intc.h"
#include "device.h"
#include "target_host.h"
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#include "athrill_machine_thread.h"
#endif
#include "std_device_ops.h"
#include "device_tree.h"
#ifdef ATHRILL_TARGET_HAS_STATE
#include "machine/machine_state.h"
#include "riscv_state.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#if defined(ATHRILL_TARGET_HAS_STATE) || CPU_CONFIG_ESP32C3
#include "athrill_device_if.h"
#endif
#if CPU_CONFIG_ESP32C3
#include "esp32c3_intc.h"
#include "esp32c3_memory.h"
#include "esp32c3_bluetooth.h"
#include "mpu_ops.h"
#endif
#ifdef EXDEV_ENABLE
#include "athrill_device.h"
#endif

#ifdef ATHRILL_TARGET_HAS_STATE
void target_cpu_state(const AthrillStateParts *parts)
{
	CpuType *cpu = &virtual_cpu;
	TargetCoreType *core = &cpu->cores[0].core;
	TargetCpuStateType *state = &cpu->target_state;
	RiscvDeviceState *device = &state->device;

	if (parts->mode == ATHRILL_STATE_LOADED) {
		cpu->current_core = &cpu->cores[0];
		riscv_core_loaded(core);
#if CPU_CONFIG_ESP32C3
		/* Restore the offer without waking a sleeping hart. */
		core->reg.csr.mip = esp32c3_intc_pending(&device->esp32c3_intc);
#endif
		return;
	}
#if CPU_CONFIG_ESP32C3
	const AthrillStateIo *io = parts->begin(parts->context, "cpu", "", "riscv-esp32c3", 3U);
#elif CPU_CONFIG_XLEN == 32
	const AthrillStateIo *io = parts->begin(parts->context, "cpu", "", "riscv-rv32", 1U);
#else
	const AthrillStateIo *io = parts->begin(parts->context, "cpu", "", "riscv-rv64", 1U);
#endif
	if (io != NULL) {
		if (io->mode == ATHRILL_STATE_ASK) {
			if (state->trace_enabled) {
				io->refuse(io->context, "DEBUG_FUNC_RISCV_TRACE is active");
			}
			if (device->failed) {
				io->refuse(io->context, "a device has failed");
			}
#if !CPU_CONFIG_ESP32C3
			io->refuse(io->context, "PLIC has no snapshot support");
#endif
		}
		riscv_core_state(core, io);
		ATHRILL_STATE_BOOL(io, device, accessed);
		ATHRILL_STATE_BYTES(io, device, serial_data);
#if CPU_CONFIG_ESP32C3
		std_bool system = ATHRILL_STATE_BOOL(io, device, system_reset_requested);
		std_bool hart = ATHRILL_STATE_BOOL(io, device, cpu_reset_requested);
		uint32 start = ATHRILL_STATE_U32(io, state, start_pc, UINT32_MAX);
		if (system && hart) {
			io->refuse(io->context, "conflicting reset requests");
		}
		/* The host configures the initial PC before checking a restore. */
		if (start < 0x40000000U || (start & 1U) || start != state->start_pc) {
			io->refuse(io->context, "invalid start address");
		}
#endif
		if (io->mode == ATHRILL_STATE_SAVE) {
			mpu_address_map.read_hint = 0U;
			mpu_address_map.write_hint = 0U;
		}
		parts->end(parts->context);
	}
#if CPU_CONFIG_ESP32C3
	io = parts->begin(parts->context, "interrupt-controller", "", "espressif,esp32c3-intmtx", 1U);
	if (io != NULL) {
		athrill_esp32c3_intmtx_fields(&device->esp32c3_intc, io);
		parts->end(parts->context);
	}
	if (device->bluetooth != NULL) {
		io = parts->begin(parts->context, "bluetooth", "", "esp32c3-bluetooth", 1U);
		if (io != NULL) {
			io->disk(io->context, BLUETOOTH_ELF, device->bluetooth->path);
			parts->end(parts->context);
		}
	}
#endif
}

void target_device_state(const AthrillStateParts *parts)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;

	if (device->runtime != NULL) {
		athrill_device_state(device->runtime, parts);
	}
#if CPU_CONFIG_ESP32C3
	if (parts->mode == ATHRILL_STATE_LOADED) {
		const TargetCoreType *core = &virtual_cpu.cores[0].core;
		if (core->previous_period > riscv_host_time_frequency_hz(NULL) ||
		    (core->previous_period ? core->previous_period <= device->clocks_per_instruction :
		     core->busy >= device->clocks_per_instruction)) {
			parts->refuse(parts->context, "cpu", "", "invalid CPU wait");
		}
	}
#endif
}
#endif

void riscv_device_fail(RiscvDeviceState *device)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!athrill_machine_is_process(device->machine)) {
		device->failed = TRUE;
		return;
	}
#else
	(void)device;
#endif
	exit(1);
}

#if CPU_CONFIG_ESP32C3
void riscv_set_cpu_clock(void *target, uint64 hz)
{
	RiscvDeviceState *device = target;
	uint64 base = riscv_host_time_frequency_hz(NULL);	/* the devices' time */
	uint64 period = hz ? (base + hz / 2U) / hz : 0U;
	device->clocks_per_instruction = period ? period : 1U;
}

void riscv_request_system_reset(void *target, uint32 reason)
{
	RiscvDeviceState *device = target;
	(void)reason;
	if (!device->failed) {
		device->system_reset_requested = TRUE;
		device->cpu_reset_requested = FALSE;
		device->accessed = TRUE;
	}
}

void riscv_request_cpu_reset(void *target, uint32 reason)
{
	RiscvDeviceState *device = target;
	(void)reason;
	if (!device->failed && !device->system_reset_requested) {
		device->cpu_reset_requested = TRUE;
		device->accessed = TRUE;
	}
}

/* A restart loses the host task. Stop the radio, then let the controller
 * clear the task handle and callbacks on its way to idle. */
static std_bool esp32c3_bluetooth_restart(void)
{
	uint32 status;

	if (mpu_get_data32(0, BLUETOOTH_VHCI, &status) != STD_E_OK || status > 2U) {
		return FALSE;
	}
	while (status != 0U) {
		if (mpu_put_data32(0, BLUETOOTH_VHCI, --status) != STD_E_OK) {
			return FALSE;
		}
	}
	return TRUE;
}

/* A request can arrive inside a decoded block or a model tick. Both have
 * returned here, so it is safe to free the pages and reset the board.
 * Kept out of device_supply_clock(), which runs at every batch: inlined, its
 * registers would be saved there each time. */
static __attribute__((noinline)) void apply_reset(RiscvDeviceState *device, DeviceClockType *clock)
{
	std_bool system = device->system_reset_requested;
	device->system_reset_requested = FALSE;
	device->cpu_reset_requested = FALSE;
	if (system) {
		esp32c3_intc_reset();
		if (device->runtime != NULL && athrill_device_reset(device->runtime) != 0) {
			riscv_device_fail(device);
			return;
		}
	}
	else if (device->bluetooth != NULL && !esp32c3_bluetooth_restart()) {
		riscv_device_fail(device);
		return;
	}
	cpu_reset(0);
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	core->reg.pc = virtual_cpu.target_state.start_pc;
	core->reg.csr.mip = esp32c3_intc_pending(&device->esp32c3_intc);
	clock->is_halt = FALSE;
	clock->can_skip_clock = FALSE;
	clock->min_intr_interval = 1U;
}
#endif

void device_init(CpuType *cpu, DeviceClockType *clock)
{
	RiscvDeviceState *device = &cpu->target_state.device;
	char *rx_file = NULL;

	clock->target_device = device;
	device->failed = FALSE;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	device->machine = athrill_current_thread_machine();
	(void)snprintf(device->machine_index, sizeof(device->machine_index), "%u",
		athrill_machine_index(device->machine));
#endif

#if CPU_CONFIG_ESP32C3
	device->system_reset_requested = FALSE;
	device->cpu_reset_requested = FALSE;
	device->clocks_per_instruction = 1U;
	if (!esp32c3_memory_init()) {
		riscv_device_fail(device);
		return;
	}
#endif
	(void)cpuemu_get_devcfg_value("DEBUG_FUNC_RISCV_TRACE",
	                              &cpu->target_state.trace_enabled);
	clock->clock = 0U;
	clock->intclock = 0U;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
	clock->can_skip_clock = TRUE;
	clock->is_halt = FALSE;
	intc_reset();
#if CPU_CONFIG_ESP32C3
	esp32c3_intc_reset();
#endif
	(void)riscv_device_tree_build();
	if (device->failed) {
		return;
	}
#if CPU_CONFIG_ESP32C3
	if (!esp32c3_intc_init()) {
		printf("ERROR: no room for the registers of the interrupt controller\n");
		riscv_device_fail(device);
		return;
	}
#endif
	/* The UART model reads its input file as a host value (without an
	 * echo); this lookup keeps the one echo line the console always had. */
	(void)cpuemu_get_devcfg_string("DEVICE_CONFIG_ERBIUM_UART_RX_FILE", &rx_file);
}

void device_reset(CpuType *cpu, DeviceClockType *clock)
{
	device_init(cpu, clock);
}

void device_supply_clock(DeviceClockType *clock)
{
	RiscvDeviceState *device = clock->target_device;

	clock->can_skip_clock = TRUE;
	clock->min_intr_interval = DEVICE_CLOCK_MAX_INTERVAL;
#if CPU_CONFIG_ESP32C3
	if (device->failed) {
		return;
	}
#endif
	riscv_device_tree_tick(clock);
	if (device->failed) {
		return;
	}
#if CPU_CONFIG_ESP32C3
	if (device->system_reset_requested || device->cpu_reset_requested) {
		apply_reset(device, clock);
		return;
	}
#endif
#ifdef EXDEV_ENABLE
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!athrill_machine_is_process(device->machine)) {
		return;
	}
#endif
	/*
	 * External devices (memory.txt DEV) are registered when the program is
	 * loaded, after device_init(): they are initialised at the first tick,
	 * once (a reset keeps them). They may shorten min_intr_interval too.
	 */
	if (!device->exdev_initialized) {
		device_init_athrill_exdev();
		device->exdev_initialized = TRUE;
	}
	device_supply_clock_exdev(clock);
#endif
}

void device_get_clock(DeviceClockType *clock)
{
	(void)clock;
}

void device_raise_int(uint16 intno)
{
	(void)intc_raise_intr(intno);
}
