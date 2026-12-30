/*
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#include "cpu.h"
#include "std_errno.h"
#include "mpu.h"
#include "athrill_machine_thread.h"
#include "cpuemu_ops.h"
#include "athrill_device_if.h"

/* The host tests exercise one CPU without the main loop. */
static CpuType cpu;
static MpuAddressMapType map;

CpuType *athrill_current_cpu(void)
{
	return &cpu;
}

MpuAddressMapType *athrill_current_mpu(void)
{
	return &map;
}

void *athrill_current_thread_machine(void)
{
	return &cpu;
}

int athrill_machine_is_process(void *machine)
{
	return machine == &cpu;
}

int athrill_machine_console_write(void *machine, unsigned int channel, unsigned char data)
{
	(void)machine;
	(void)channel;
	return putchar(data);
}

FILE *athrill_machine_diagnostics(void *machine)
{
	(void)machine;
	return stderr;
}

uint32 athrill_machine_index(void *machine)
{
	(void)machine;
	return 0U;
}

Std_ReturnType athrill_machine_get_devcfg_string(void *machine, const char *key, char **value, std_bool echo)
{
	(void)machine;
	(void)key;
	(void)value;
	(void)echo;
	return STD_E_INVALID;
}

std_bool cpuemu_console_input_read(uint64 since, uint8 *data)
{
	(void)since;
	(void)data;
	return FALSE;
}

/* A host test has no board. */
void athrill_device_state(AthrillDeviceRuntime *runtime, const AthrillStateParts *parts)
{
	(void)runtime;
	(void)parts;
}
