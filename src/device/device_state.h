/*
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#ifndef ATHRILL_RISCV_DEVICE_STATE_H
#define ATHRILL_RISCV_DEVICE_STATE_H

#include "std_types.h"
#if CPU_CONFIG_ESP32C3
#include "athrill_esp32c3_intmtx.h"
#endif

#define MAX_MMIO_ADAPTERS 64U
#define MAX_HOST_VALUES 32U
#define MAX_PLUGINS 32U
#define MAX_PLUGIN_MAPPING 1024U

typedef struct {
	const struct AthrillDeviceMmioOps *ops;
	void *instance;
	uint32 region_index;
	std_bool active;
} MmioAdapter;

typedef struct {
	char key[64];
	char value[32];
} NumericHostValue;

typedef struct {
	uint32 pending;
	uint32 asserted;
	uint32 enable;
	uint32 active;
	uint32 threshold;
	uint8 data[0x200008];
} RiscvPlic;

typedef struct TargetDeviceState {
	std_bool accessed;
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	/* Nothing to save: the first two are FALSE between batches, the third is set anew by each read. */
	std_bool poll_watch;	/* a stable read stops the instructions, to look for a polling loop */
	std_bool poll_stop;	/* accessed is set for that alone: the batch goes on */
	std_bool live_read;	/* a model register was read that is not stable */
#endif
	std_bool failed;
	std_bool exdev_initialized;
	std_bool serial_escape;
	uint8 serial_data[8];
	void *machine;
	char machine_index[12];
	struct AthrillDeviceRuntime *runtime;
	std_bool destroy_registered;
	MmioAdapter mmio[MAX_MMIO_ADAPTERS];
	NumericHostValue numeric_host_values[MAX_HOST_VALUES];
	uint32 numeric_host_value_count;
	char plugin_mappings[MAX_PLUGINS][MAX_PLUGIN_MAPPING];
#if CPU_CONFIG_ESP32C3
	struct RiscvBluetooth *bluetooth;
	std_bool has_plugins;
	std_bool system_reset_requested;
	std_bool cpu_reset_requested;
	uint64 clocks_per_instruction;
	AthrillEsp32c3Intmtx esp32c3_intc;
	std_bool intc_mapped;
	/* MMIO registration can move the region table. */
	uint32 shared_regions[3];
	uint32 shared_count;
#endif
	RiscvPlic plic;
} RiscvDeviceState;

#endif
