#ifndef ATHRILL_ESP32C3_MEMORY_H
#define ATHRILL_ESP32C3_MEMORY_H

#include "std_types.h"

/* TRM 3.3.2: the decoder and the memory map use the same SRAM 1 aliases. */
#define ESP32C3_SRAM1_DATA 0x3fc80000U
#define ESP32C3_SRAM1_CODE 0x40380000U
#define ESP32C3_SRAM1_SIZE (384U * 1024U)
/* TRM 3.3.3: blocks of the flash, at two addresses. */
#define ESP32C3_FLASH_DATA 0x3c000000U
#define ESP32C3_FLASH_CODE 0x42000000U
#define ESP32C3_FLASH_SIZE (8U * 1024U * 1024U)

std_bool esp32c3_share_memory(uint32 data_address, uint32 code_address, uint32 size);
/*
 * A device model writes memory: RAM (DMA), or the flash window, which the CPU
 * can only read. FALSE without a change when the range is not in one of them.
 */
std_bool esp32c3_device_write(uint32 address, const void *data, uint32 size);
std_bool esp32c3_memory_init(void);
void esp32c3_release_memory(void);

#endif
