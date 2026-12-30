/*
 * Set when devices need a tick before the next instruction. See the
 * rules for model registers in target_host.c.
 */
#ifndef ATHRILL_RISCV_DEVICE_ACCESS_H
#define ATHRILL_RISCV_DEVICE_ACCESS_H

#include "cpu.h"

#define riscv_device_accessed (virtual_cpu.target_state.device.accessed)

#endif
