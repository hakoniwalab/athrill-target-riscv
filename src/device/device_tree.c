/*
 * athrill-device target adapter for the RISC-V target, after the STM32
 * target's (athrill-target-stm32 src/device/device_tree.c).
 *
 * Builds the Devicetree runtime (athrill_device_build) and hands it the
 * AthrillDeviceTargetOps table: the REQUIRED operations in target_host.c,
 * the TO BE REMOVED bridges all NULL (models use the runtime's resources).
 *
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#include "device_tree.h"
#include "device.h"
#include "athrill_machine_thread.h"
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#include "target_console_input.h"
#include "machine/machine_state.h"
#include "riscv_decode.h"
#ifdef ATHRILL_ENABLE_JIT
#include "riscv_jit.h"
#endif
#if CPU_CONFIG_ESP32C3
#include "esp32c3_memory.h"
#endif
#endif

#include "athrill_device_if.h"
#include "cpuemu_ops.h"
#include "std_errno.h"
#include "target_host.h"
#include "mpu.h"
#if CPU_CONFIG_ESP32C3
#include "esp32c3_bluetooth.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
static std_bool console_read(void *context, uint32 channel, uint64 since, uint8 *data)
{
	(void)context;
	return channel == 0U && cpuemu_console_input_read(since, data);
}

static std_bool restoring(void *context)
{
	(void)context;
	return athrill_machine_restoring();
}

static const char *changes_directory(void *context)
{
	(void)context;
	return athrill_machine_changes_directory();
}
#endif

static const AthrillDeviceTargetOps target_ops = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceTargetOps),
	/* REQUIRED operations: target_host.c */
	riscv_host_mmio_register, riscv_host_mmio_unregister, riscv_host_irq_resolve, riscv_host_irq_set,
	riscv_host_irq_is_active, riscv_host_time_now, riscv_host_time_frequency_hz,
	riscv_host_clock_frequency_hz, riscv_host_memory_read, riscv_host_memory_write,
	/* TO BE REMOVED bridge operations: all NULL (the layout of ABI 1.x) */
	NULL, NULL, NULL,	/* spi_bind, spi_set_chip_select, spi_exchange_byte */
	NULL, NULL,	/* i2c_bind, i2c_transfer */
	NULL, NULL, NULL,	/* uart_bind, uart_peripheral, uart_controller */
	NULL, NULL, NULL, NULL,	/* gpio_resolve, gpio_read, gpio_drive, gpio_subscribe */
	NULL, NULL,	/* dma_resolve, dma_request */
	NULL /* model_adapter_connect */, NULL /* spi_bind_node */, riscv_host_value,
	NULL /* sensor_sample */, NULL /* i2c_bind_node */, NULL /* uart_bind_nodes */,
	NULL /* uart_send_from_node */, NULL /* gps_sample */, NULL /* actuator_output */,
	NULL,	/* gpio_outputs */
	/* ABI 1.10 REQUIRED operations: target_host.c */
	riscv_host_console_write, riscv_host_end_batch,
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	.console_read = console_read,
	.restoring = restoring,
	.changes_directory = changes_directory,
#endif
#if CPU_CONFIG_ESP32C3
	.request_system_reset = riscv_request_system_reset,
	.request_cpu_reset = riscv_request_cpu_reset,
#if ATHRILL_DEVICE_ABI_MINOR >= 39
	.set_cpu_clock = riscv_set_cpu_clock,
#endif
#endif
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	.stable_read = riscv_host_stable_read,
#endif
};

/* Host-only values the device runtime and the Erbium models read (logged with the DTB's hash). */
static uint32 collect_host_values(RiscvDeviceState *device, AthrillDeviceHostValue values[MAX_HOST_VALUES])
{
	static const char *const keys[] = {
		"DEVICE_CONFIG_ERBIUM_UART_RX_FILE", "DEVICE_CONFIG_ERBIUM_UART_TCP_PORT",
		ATHRILL_DEVICE_TICK_SKIP_HOST_VALUE
	};
	uint32 count = 0U, i;
	const char *value;
	for (i = 0U; i < sizeof(keys) / sizeof(keys[0]) && count < MAX_HOST_VALUES; i++) {
		value = NULL;
		if (riscv_host_value(device, keys[i], &value) == 0) {
			values[count].key = keys[i];
			values[count].value = value;
			count++;
		}
	}
	return count;
}

static int collect_plugins(RiscvDeviceState *device, AthrillDevicePluginPath plugins[MAX_PLUGINS])
{
	uint32 i;
	char key[64];
	char *mapping;
	for (i = 0U; i < MAX_PLUGINS; i++) {
		char *equals;
		char *encoded;
		snprintf(key, sizeof(key), "DEVICE_CONFIG_DEVICE_PLUGIN_%u", i);
		mapping = NULL;
		if (riscv_host_config_string(key, &mapping) != STD_E_OK) {
			break;
		}
		if (strlen(mapping) >= sizeof(device->plugin_mappings[i])) {
			return -1;
		}
		strcpy(device->plugin_mappings[i], mapping);
		mapping = device->plugin_mappings[i];
		equals = strchr(mapping, '=');
		if (equals == NULL || equals == mapping || equals[1] == 0) {
			return -1;
		}
		*equals = 0;
		/* device_config.txt values cannot hold ','; it is written %2C */
		while ((encoded = strstr(mapping, "%2C")) != NULL ||
		       (encoded = strstr(mapping, "%2c")) != NULL) {
			*encoded = ',';
			memmove(encoded + 1, encoded + 3, strlen(encoded + 3) + 1U);
		}
		plugins[i].compatible = mapping;
		plugins[i].library_path = equals + 1;
	}
	return (int)i;
}

std_bool riscv_device_tree_build(void)
{
	/* The hart and its interrupt controllers are the target's. */
	static const char *const target_compatibles[] = {
		"riscv", "riscv,cpu-intc",
#if CPU_CONFIG_ESP32C3
		"espressif,esp32c3-intmtx"
#else
		"sifive,plic-1.0.0"
#endif
	};
	RiscvDeviceState *device = &virtual_cpu.target_state.device;
	AthrillDeviceBuildOptions options;
	AthrillDevicePluginPath plugins[MAX_PLUGINS];
	AthrillDeviceHostValue host_values[MAX_HOST_VALUES];
	char *path = NULL;
	int plugin_count;
	riscv_device_tree_destroy();
#if CPU_CONFIG_ESP32C3
	device->has_plugins = FALSE;
#endif
	device->numeric_host_value_count = 0U;
	if (riscv_host_config_string("DEVICE_CONFIG_DEVICE_TREE", &path) != STD_E_OK) {
#if CPU_CONFIG_ESP32C3
		if (!esp32c3_bluetooth_init(device)) {
			riscv_device_fail(device);
		}
#endif
		return FALSE;
	}
	/*
	 * An external device of memory.txt (DEV) cannot run with the Devicetree:
	 * the core keeps a pointer to its entry of the region table, and every
	 * model register window reallocates that table. Map the device as a
	 * Devicetree node instead (the Hakoniwa sensor device:
	 * hakoniwa,sensor-registers, athrill-device boards/erbium/erbium-hakoniwa.dtb).
	 */
	{
		uint32 i;
		for (i = 0U; i < mpu_address_map.dynamic_map_num; i++) {
			if (mpu_address_map.dynamic_map[i].type == DEVICE) {
				printf("ERROR: memory.txt DEV at 0x%llx cannot be used with DEVICE_CONFIG_DEVICE_TREE; "
				       "map the device as a Devicetree node (Hakoniwa sensor device: hakoniwa,sensor-registers)\n",
				       (unsigned long long)mpu_address_map.dynamic_map[i].start);
				riscv_device_fail(device);
				return FALSE;
			}
		}
	}
	plugin_count = collect_plugins(device, plugins);
	if (plugin_count < 0) {
		printf("DEVICE_TREE_ERROR code=plugin-config node=/ property=DEVICE_CONFIG_DEVICE_PLUGIN reason=expected-compatible=path\n");
		riscv_device_fail(device);
		return FALSE;
	}
	memset(&options, 0, sizeof(options));
	options.dtb_path = path;
	options.plugins = plugins;
	options.plugin_count = (uint32)plugin_count;
#if CPU_CONFIG_ESP32C3
	/* MMIO registration does not identify the model's provider. */
	device->has_plugins = plugin_count != 0;
#endif
	options.target_compatibles = target_compatibles;
	options.target_compatible_count = sizeof(target_compatibles) / sizeof(target_compatibles[0]);
	options.maximum_dtb_size = 16U * 1024U * 1024U;
	options.host_values = host_values;
	options.host_value_count = collect_host_values(device, host_values);
#if CPU_CONFIG_ESP32C3 && defined(ATHRILL_ENABLE_MULTI_INSTANCE)
	AthrillMachineDeviceBus bus = athrill_machine_device_bus(device->machine);
	options.bus.ops = bus.ops;
	options.bus.bus = bus.bus;
	options.bus.machine = bus.machine;
#endif
	if (athrill_device_build(&options, &target_ops, device, &device->runtime) != 0) {
		printf("ERROR: DEVICE_CONFIG_DEVICE_TREE build failed\n");
		riscv_device_fail(device);
		return FALSE;
	}
#if CPU_CONFIG_ESP32C3
	if (!esp32c3_bluetooth_init(device)) {
		riscv_device_fail(device);
		return FALSE;
	}
#endif
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!athrill_machine_is_process(device->machine)) {
		return TRUE;
	}
#endif
	if (!device->destroy_registered) {
		if (atexit(riscv_device_tree_destroy) != 0) {
			printf("ERROR: can not register device tree cleanup\n");
			riscv_device_fail(device);
			return FALSE;
		}
		device->destroy_registered = TRUE;
	}
	return TRUE;
}

void riscv_device_tree_tick(DeviceClockType *clock)
{
	RiscvDeviceState *device = clock->target_device;
	AthrillDeviceTickResult result;
	if (device->runtime == NULL) {
		return;
	}
	if (athrill_device_tick(device->runtime, clock->clock, &result) != 0) {
		printf("ERROR: device tree tick failed\n");
		riscv_device_fail(device);
		return;
	}
	if (result.next_event_interval < clock->min_intr_interval) {
		clock->min_intr_interval = result.next_event_interval;
	}
	if (!result.can_skip) {
		clock->can_skip_clock = FALSE;
	}
}

void riscv_device_tree_destroy(void)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;

	if (device->runtime != NULL) {
		athrill_device_destroy(device->runtime);
		device->runtime = NULL;
	}
}

std_bool riscv_device_tree_console_input(uint8 data)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;

	return (device->runtime != NULL &&
		athrill_device_console_input(device->runtime, 0U, data) == 0) ? TRUE : FALSE;
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
int target_machine_validate_config(void *machine, void *process_state_plugin)
{
	/* The core checks plugin support before it calls the target. */
	(void)machine;
	(void)process_state_plugin;
	return 0;
}

void target_machine_finish(void)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;

	FILE *stream = athrill_machine_diagnostics(device->machine);

	riscv_print_final_state(stream);
#ifdef ATHRILL_ENABLE_JIT
	riscv_jit_report(stream);
#endif
	athrill_device_finish(device->runtime);
}

void target_machine_destroy(void)
{
	riscv_device_tree_destroy();
#ifdef ATHRILL_ENABLE_JIT
	riscv_jit_destroy();
#endif
	riscv_decode_cache_clear(&virtual_cpu.cores[0].core);
#if CPU_CONFIG_ESP32C3
	free(virtual_cpu.target_state.device.bluetooth);
	virtual_cpu.target_state.device.bluetooth = NULL;
	esp32c3_release_memory();
#endif
}

std_bool target_console_input_supported(void)
{
	return virtual_cpu.target_state.device.runtime != NULL;
}

void target_console_input_arrived(void)
{
	(void)athrill_device_console_arrived(virtual_cpu.target_state.device.runtime, 0U);
}
#endif
