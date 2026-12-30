#ifndef ATHRILL_RISCV_MPU_CONFIG_H
#define ATHRILL_RISCV_MPU_CONFIG_H
#include "std_types.h"
#include "loader/elf.h"
#include "cpu_config.h"
#define ATHRILL_TARGET_MPU_INIT
#if CPU_CONFIG_ESP32C3
#define MPU_CONFIG_REGION_NUM UINT_C(1)
#else
#define MPU_CONFIG_REGION_NUM UINT_C(2)
#endif
#define MPU_ADDRESS_REGION_INX_SERIAL 0U
#define ELF_MACHINE_TYPE EM_RISCV
#endif
