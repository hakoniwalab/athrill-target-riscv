/*
 * The RISC-V target's devices: the PLIC (the ESP32-C3's interrupt controller)
 * and the hart's local interrupts are the target's (intc); the board's devices come only from the Devicetree
 * (DEVICE_CONFIG_DEVICE_TREE, athrill-device boards/erbium/erbium.dtb):
 * Erbium's UART, machine timer and register blocks are athrill-device
 * models. Without a Devicetree Athrill runs the hart with no board (the
 * bare-metal selftests).
 */
#include "cpu.h"
#include "cpuemu_ops.h"
#include "intc.h"
#include "device.h"
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#include "athrill_machine_thread.h"
#endif
#include "std_device_ops.h"
#include "device_tree.h"

#include <stdio.h>
#include <stdlib.h>
#if CPU_CONFIG_ESP32C3
#include "esp32c3_intc.h"
#include "esp32c3_memory.h"
#endif
#ifdef EXDEV_ENABLE
#include "athrill_device.h"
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
	riscv_device_tree_tick(clock);
	if (device->failed) {
		return;
	}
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
