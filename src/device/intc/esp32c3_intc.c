/*
 * Interrupt controller of the ESP32-C3: the model is athrill-device's
 * (docs/design/state/esp32c3-intmtx.md there), this file connects it.
 * mip shows the one interrupt that the controller offers to the CPU.
 */
#include "esp32c3_intc.h"
#include "cpu.h"
#include "target_host.h"

uint32 esp32c3_intc_pending(const AthrillEsp32c3Intmtx *controller)
{
	uint32 chosen = athrill_esp32c3_intmtx_chosen(controller);

	return (chosen != 0U) ? 1U << chosen : 0U;
}

static void offer(AthrillEsp32c3Intmtx *controller)
{
	TargetCoreType *core = &virtual_cpu.cores[0].core;

	core->reg.csr.mip = esp32c3_intc_pending(controller);
	if (core->reg.csr.mip != 0U) {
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

	offer(instance);
	return result;
}

static const AthrillDeviceMmioOps ops = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceMmioOps), read_register, write_register
};

std_bool esp32c3_intc_init(void)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;
	AthrillDeviceMmioToken token;

	if (device->intc_mapped) {
		return TRUE;
	}
	if (riscv_host_mmio_register(device, ESP32C3_INTC_MATRIX, ESP32C3_INTC_MATRIX_SIZE,
		&ops, &device->esp32c3_intc, &token) != 0 ||
		riscv_host_mmio_register(device, ESP32C3_INTC_FROM_CPU, ESP32C3_INTC_FROM_CPU_SIZE,
		&ops, &device->esp32c3_intc, &token) != 0) {
		return FALSE;
	}
	device->intc_mapped = TRUE;
	return TRUE;
}

void esp32c3_intc_reset(void)
{
	AthrillEsp32c3Intmtx *controller = &virtual_cpu.target_state.device.esp32c3_intc;

	athrill_esp32c3_intmtx_reset(controller);
	offer(controller);
}

void esp32c3_intc_set_source(uint32 source, std_bool level)
{
	AthrillEsp32c3Intmtx *controller = &virtual_cpu.target_state.device.esp32c3_intc;

	athrill_esp32c3_intmtx_set_source(controller, source, level != FALSE);
	offer(controller);
}

std_bool esp32c3_intc_source_asserted(uint32 source)
{
	return ((virtual_cpu.target_state.device.esp32c3_intc.src >> source) & 1U) != 0U ? TRUE : FALSE;
}
