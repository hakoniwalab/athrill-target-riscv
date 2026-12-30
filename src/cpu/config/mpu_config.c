#include "mpu.h"
#include "cpu.h"
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#include "athrill_machine_thread.h"
#endif
#include "cpu_config.h"
#include <stdio.h>
#include "intc.h"

#define SERIAL_ADDR 0x10000000U
static void serial_write(uint8 data)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	void *machine = athrill_current_thread_machine();
	if (!athrill_machine_is_process(machine)) {
		(void)athrill_machine_console_write(machine, 0U, data);
		return;
	}
#endif
	putchar(data);
	fflush(stdout);
}

static Std_ReturnType get8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 *d)
{
	(void)c;
	*d = r->data[a - r->start];
	return STD_E_OK;
}
static Std_ReturnType get16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 *d)
{
	uint8 *p;
	(void)c;
	p = &r->data[a - r->start];
	*d = (uint16)p[0] | (uint16)p[1] << 8;
	return STD_E_OK;
}
static Std_ReturnType get32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 *d)
{
	uint8 *p;
	(void)c;
	p = &r->data[a - r->start];
	*d = (uint32)p[0] | (uint32)p[1] << 8 | (uint32)p[2] << 16 | (uint32)p[3] << 24;
	return STD_E_OK;
}
static Std_ReturnType put8(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 d)
{
	(void)c;
	r->data[a - r->start] = d;
	if (a == SERIAL_ADDR) {
		serial_write(d);
	}
	return STD_E_OK;
}
static Std_ReturnType put16(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint16 d)
{
	put8(r, c, a, (uint8)d);
	if (a + 1 < SERIAL_ADDR + 8)r->data[a + 1 - r->start] = (uint8)(d >> 8);
	return STD_E_OK;
}
static Std_ReturnType put32(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint32 d)
{
	unsigned i;
	for (i = 0; i < 4; i++)r->data[a + i - r->start] = (uint8)(d >> (8 * i));
	if (a == SERIAL_ADDR) {
		serial_write((uint8)d);
	}
	(void)c;
	return STD_E_OK;
}
static Std_ReturnType ptr(MpuAddressRegionType *r, CoreIdType c, AthrillAddrType a, uint8 **d)
{
	(void)c;
	*d = &r->data[a - r->start];
	return STD_E_OK;
}
/* The MPU takes a non-const pointer to this shared dispatch table. */
static MpuAddressRegionOperationType serial_ops = {get8, get16, get32, put8, put16, put32, ptr};

ATHRILL_MPU_MAP_DEFINITION = {
	.map = {
		{
			.type = DEVICE, .permission = MPU_ADDRESS_REGION_PERM_ALL,
			.start = SERIAL_ADDR, .size = 8, .mask = MPU_ADDRESS_REGION_MASK_ALL,
#ifndef ATHRILL_ENABLE_MULTI_INSTANCE
			.data = virtual_cpu.target_state.device.serial_data,
#endif
			.ops = &serial_ops
		},
#if !CPU_CONFIG_ESP32C3
		{
			.type = DEVICE, .permission = MPU_ADDRESS_REGION_PERM_ALL,
			.start = 0xa0000000ULL, .size = 0x200008, .mask = MPU_ADDRESS_REGION_MASK_ALL,
#ifndef ATHRILL_ENABLE_MULTI_INSTANCE
			.data = virtual_cpu.target_state.device.plic.data,
#endif
			.ops = &intc_plic_ops
		}
#endif
	}
};

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
void target_mpu_init(MpuAddressMapType *map)
{
	RiscvDeviceState *device = &virtual_cpu.target_state.device;

	map->map[MPU_ADDRESS_REGION_INX_SERIAL].data = device->serial_data;
#if !CPU_CONFIG_ESP32C3
	map->map[1].data = device->plic.data;
#endif
}
#endif
