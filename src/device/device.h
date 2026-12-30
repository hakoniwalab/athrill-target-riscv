#ifndef ATHRILL_RISCV_DEVICE_H
#define ATHRILL_RISCV_DEVICE_H
#include "std_types.h"
#include "cpu.h"
#include "mpu.h"
#include "std_device_ops.h"
void riscv_device_fail(RiscvDeviceState *device);
void device_raise_int(uint16 intno);
#endif
