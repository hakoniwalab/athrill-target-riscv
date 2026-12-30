/*
 * Interrupt controller of the ESP32-C3: the model is athrill-device's
 * (docs/design/state/esp32c3-intmtx.md there), this file connects it.
 * mip shows the one interrupt that the controller offers to the CPU.
 */
#include "esp32c3_intc.h"
#include "cpu.h"
#include "target_host.h"

AthrillEsp32c3Intmtx esp32c3_intc;

static void offer(void)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;
	uint32 chosen = athrill_esp32c3_intmtx_chosen(&esp32c3_intc);

	core->reg.csr.mip = (chosen != 0U) ? 1U << chosen : 0U;
	if (chosen != 0U) {
		core->is_halt = FALSE;
	}
}

static uint32 window_of(uint64 address, uint32 *offset)
{
	if (address >= ESP32C3_INTC_MATRIX) {
		*offset = (uint32)(address - ESP32C3_INTC_MATRIX);
		return 0U;
	}
	*offset = (uint32)(address - ESP32C3_INTC_FROM_CPU);
	return 1U;
}

static sint32 read_register(void *instance, uint64 address, uint32 size, uint64 *value)
{
	uint32 offset;
	uint32 window = window_of(address, &offset);
	uint32 data = 0U;
	sint32 result = athrill_esp32c3_intmtx_read(instance, window, offset, size, &data);

	*value = data;
	return result;
}

static sint32 write_register(void *instance, uint64 address, uint32 size, uint64 value)
{
	uint32 offset;
	uint32 window = window_of(address, &offset);
	sint32 result = athrill_esp32c3_intmtx_write(instance, window, offset, size, (uint32)value);

	offer();
	return result;
}

static const AthrillDeviceMmioOps ops = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceMmioOps), read_register, write_register
};

std_bool esp32c3_intc_init(void)
{
	static std_bool mapped;
	AthrillDeviceMmioToken token;

	if (mapped) {
		return TRUE;
	}
	mapped = (riscv_host_mmio_register(NULL, ESP32C3_INTC_MATRIX, ESP32C3_INTC_MATRIX_SIZE, &ops, &esp32c3_intc, &token) == 0 &&
	        riscv_host_mmio_register(NULL, ESP32C3_INTC_FROM_CPU, ESP32C3_INTC_FROM_CPU_SIZE, &ops, &esp32c3_intc, &token) == 0) ?
		TRUE : FALSE;
	return mapped;
}

void esp32c3_intc_reset(void)
{
	athrill_esp32c3_intmtx_reset(&esp32c3_intc);
	offer();
}

void esp32c3_intc_set_source(uint32 source, std_bool level)
{
	athrill_esp32c3_intmtx_set_source(&esp32c3_intc, source, level != FALSE);
	offer();
}

std_bool esp32c3_intc_source_asserted(uint32 source)
{
	return ((esp32c3_intc.src >> source) & 1U) != 0U ? TRUE : FALSE;
}
