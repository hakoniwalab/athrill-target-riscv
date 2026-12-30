/*
 * The flag every device register access sets (the target's own PLIC and
 * every athrill-device model): cpu_batch_can_continue() ends the CPU batch
 * on it, so devices see the clock of the access.
 */
#ifndef ATHRILL_RISCV_DEVICE_ACCESS_H
#define ATHRILL_RISCV_DEVICE_ACCESS_H

#include "cpu.h"

#define riscv_device_accessed (virtual_cpu.target_state.device.accessed)

#endif
