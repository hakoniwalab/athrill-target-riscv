#ifndef ATHRILL_RISCV_CPU_CONFIG_H
#define ATHRILL_RISCV_CPU_CONFIG_H
#include "std_types.h"
#include <stdio.h>
#define CPU_CONFIG_CORE_NUM 1
#define CPU_CONFIG_CORE_ID_0 0
#define CPU_CONFIG_MEMORY_PROTECTION_ENABLE
#ifndef CPU_CONFIG_ERBIUM_COMPAT
#define CPU_CONFIG_ERBIUM_COMPAT 1
#endif
#ifndef CPU_CONFIG_ESP32C3
#define CPU_CONFIG_ESP32C3 0
#endif
#define CPU_CONFIG_MISALIGNED_DATA (CPU_CONFIG_ERBIUM_COMPAT || CPU_CONFIG_ESP32C3)
#include "device_state.h"

#define ATHRILL_TARGET_CPU_CONTEXT
#define ATHRILL_TARGET_DEVICE_CONTEXT

typedef struct TargetCpuState {
	uint32 trace_enabled;
	uint64 trace_sequence;
	std_bool final_registered;
#if CPU_CONFIG_ESP32C3
	uint32 start_pc;
#endif
	struct RiscvJitState *jit;
	RiscvDeviceState device;
} TargetCpuStateType;

void riscv_print_final_state(FILE *stream);

struct TargetCoreTypeTag;
void riscv_trace_store(
	struct TargetCoreTypeTag *core,
	uint64 address,
	uint8 size,
	uint64 value);
#endif
