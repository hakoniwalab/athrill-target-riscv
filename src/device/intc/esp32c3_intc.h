#ifndef ATHRILL_ESP32C3_INTC_H
#define ATHRILL_ESP32C3_INTC_H

#include "std_types.h"
#include "athrill_esp32c3_intmtx.h"

/* TRM 3.3.5: the interrupt matrix, and in the SYSTEM registers CPU_INTR_FROM_CPU_0 to 3. */
#define ESP32C3_INTC_MATRIX 0x600c2000U
#define ESP32C3_INTC_MATRIX_SIZE 0x800U
#define ESP32C3_INTC_FROM_CPU 0x600c0028U
#define ESP32C3_INTC_FROM_CPU_SIZE 16U

/* The interrupt controller of the CPU. Its fields and mip are what a snapshot has to keep of it. */
extern AthrillEsp32c3Intmtx esp32c3_intc;

/* Maps the registers, once. FALSE when the address map has no room. */
std_bool esp32c3_intc_init(void);
void esp32c3_intc_reset(void);
/* The level of an interrupt source, 0 to 61. */
void esp32c3_intc_set_source(uint32 source, std_bool level);
std_bool esp32c3_intc_source_asserted(uint32 source);

#endif
