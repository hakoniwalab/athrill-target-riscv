/*
 * RISC-V local interrupt controller and Erbium PLIC.
 *
 * PLIC register map (base 0xa0000000):
 *   0x000004..0x000018  source priorities 1..6 (fixed to priority 1)
 *   0x001000             pending bits
 *   0x002000             hart 0 machine-context enables
 *   0x200000             hart 0 machine-context threshold
 *   0x200004             hart 0 machine-context claim/complete
 */
#include "intc.h"
#include "std_errno.h"
#include "mmio_register.h"
#if CPU_CONFIG_ESP32C3
#include "esp32c3_intc.h"
#endif

#include <string.h>

#define PLIC_BASE 0xa0000000ULL
#define PLIC_PENDING_OFFSET 0x1000U
#define PLIC_ENABLE_OFFSET 0x2000U
#define PLIC_THRESHOLD_OFFSET 0x200000U
#define PLIC_CLAIM_OFFSET 0x200004U
#define PLIC_SOURCE_MASK 0x7eU
#define MIP_MEIP 11U

static void intc_plic_update(void)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	uint32 eligible = plic->pending & plic->enable & PLIC_SOURCE_MASK;

	intc_set_local_interrupt(0U, MIP_MEIP,
	                         (eligible != 0U) && (plic->threshold < 1U));
}

void intc_plic_set_source(uint32 source, std_bool level)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	uint32 bit;

	if ((source < INTC_PLIC_SOURCE_MIN) || (source > INTC_PLIC_SOURCE_MAX)) {
		return;
	}
	bit = 1U << source;
	if (level) {
		plic->asserted |= bit;
		if (plic->active != source) {
			plic->pending |= bit;
		}
	} else {
		plic->asserted &= ~bit;
	}
	intc_plic_update();
}

std_bool intc_plic_source_asserted(uint32 source)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	if ((source < INTC_PLIC_SOURCE_MIN) || (source > INTC_PLIC_SOURCE_MAX)) {
		return FALSE;
	}
	return ((plic->asserted & (1U << source)) != 0U) ? TRUE : FALSE;
}

int intc_raise_intr(uint32 intno)
{
#if CPU_CONFIG_ESP32C3
	/* External interrupt numbers are the sources of the interrupt matrix. */
	if (intno >= ATHRILL_ESP32C3_INTMTX_SOURCES) {
		return -1;
	}
	esp32c3_intc_set_source(intno, TRUE);
	esp32c3_intc_set_source(intno, FALSE);
#else
	/* External interrupt numbers are the PLIC source IDs 1 through 6. */
	if ((intno < INTC_PLIC_SOURCE_MIN) || (intno > INTC_PLIC_SOURCE_MAX)) {
		return -1;
	}
	intc_plic_set_source(intno, TRUE);
	intc_plic_set_source(intno, FALSE);
#endif
	return 0;
}

static uint32 intc_plic_claim(void)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	uint32 source;

	for (source = INTC_PLIC_SOURCE_MIN;
	     source <= INTC_PLIC_SOURCE_MAX; source++) {
		if ((plic->pending & plic->enable & (1U << source)) != 0U) {
			plic->pending &= ~(1U << source);
			plic->active = source;
			intc_plic_update();
			return source;
		}
	}
	return 0U;
}

static uint32 intc_plic_read_register(AthrillAddrType address)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	uint32 offset = (uint32)(address - PLIC_BASE);

	if (offset < 0x1cU) {
		return ((offset / 4U) <= INTC_PLIC_SOURCE_MAX) ? 1U : 0U;
	}
	if (offset == PLIC_PENDING_OFFSET) {
		return plic->pending;
	}
	if (offset == PLIC_ENABLE_OFFSET) {
		return plic->enable;
	}
	if (offset == PLIC_THRESHOLD_OFFSET) {
		return plic->threshold;
	}
	if (offset == PLIC_CLAIM_OFFSET) {
		return intc_plic_claim();
	}
	return 0U;
}

static void intc_plic_write_register(AthrillAddrType address, uint32 value)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	uint32 offset = (uint32)(address - PLIC_BASE);

	if (offset == PLIC_ENABLE_OFFSET) {
		plic->enable = value & PLIC_SOURCE_MASK;
	} else if (offset == PLIC_THRESHOLD_OFFSET) {
		plic->threshold = value;
	} else if ((offset == PLIC_CLAIM_OFFSET) && (value == plic->active)) {
		uint32 bit = 1U << plic->active;

		plic->active = 0U;
		if ((plic->asserted & bit) != 0U) {
			plic->pending |= bit;
		}
	}
	intc_plic_update();
}

static Std_ReturnType intc_plic_get8(MpuAddressRegionType *region,
                                     CoreIdType core_id, AthrillAddrType address, uint8 *data)
{
	(void)region;
	(void)core_id;
	*data = (uint8)mmio_read(intc_plic_read_register, address, 1U);
	return STD_E_OK;
}

static Std_ReturnType intc_plic_get16(MpuAddressRegionType *region,
                                      CoreIdType core_id, AthrillAddrType address, uint16 *data)
{
	(void)region;
	(void)core_id;
	*data = (uint16)mmio_read(intc_plic_read_register, address, 2U);
	return STD_E_OK;
}

static Std_ReturnType intc_plic_get32(MpuAddressRegionType *region,
                                      CoreIdType core_id, AthrillAddrType address, uint32 *data)
{
	(void)region;
	(void)core_id;
	*data = mmio_read(intc_plic_read_register, address, 4U);
	return STD_E_OK;
}

static Std_ReturnType intc_plic_put8(MpuAddressRegionType *region,
                                     CoreIdType core_id, AthrillAddrType address, uint8 data)
{
	(void)region;
	(void)core_id;
	mmio_write(intc_plic_write_register, address, 1U, data);
	return STD_E_OK;
}

static Std_ReturnType intc_plic_put16(MpuAddressRegionType *region,
                                      CoreIdType core_id, AthrillAddrType address, uint16 data)
{
	(void)region;
	(void)core_id;
	mmio_write(intc_plic_write_register, address, 2U, data);
	return STD_E_OK;
}

static Std_ReturnType intc_plic_put32(MpuAddressRegionType *region,
                                      CoreIdType core_id, AthrillAddrType address, uint32 data)
{
	(void)region;
	(void)core_id;
	mmio_write(intc_plic_write_register, address, 4U, data);
	return STD_E_OK;
}

/* The MPU takes a non-const pointer to this shared dispatch table. */
MpuAddressRegionOperationType intc_plic_ops = {
	intc_plic_get8,
	intc_plic_get16,
	intc_plic_get32,
	intc_plic_put8,
	intc_plic_put16,
	intc_plic_put32,
	NULL
};

void intc_reset(void)
{
	RiscvPlic *plic = &virtual_cpu.target_state.device.plic;
	plic->pending = 0U;
	plic->asserted = 0U;
	plic->enable = 0U;
	plic->active = 0U;
	plic->threshold = 0U;
	memset(plic->data, 0, sizeof(plic->data));
	intc_plic_update();
}
