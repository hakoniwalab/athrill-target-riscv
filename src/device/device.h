#ifndef ATHRILL_RISCV_DEVICE_H
#define ATHRILL_RISCV_DEVICE_H
#include "std_types.h"
#include "cpu.h"
#include "mpu.h"
#include "std_device_ops.h"
void riscv_device_fail(RiscvDeviceState *device);
#if CPU_CONFIG_ESP32C3
void riscv_request_system_reset(void *target, uint32 reason);
void riscv_request_cpu_reset(void *target, uint32 reason);
void riscv_set_cpu_clock(void *target, uint64 hz);
#endif
void device_raise_int(uint16 intno);
#endif
