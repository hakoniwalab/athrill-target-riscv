/*
 * PMP address matching and permissions (RISC-V privileged specification).
 *
 * pmpcfg bytes used: R 0x01, W 0x02, X 0x04, A = TOR 0x08 / NA4 0x10 /
 * NAPOT 0x18, L 0x80. pmpaddr holds the address shifted right by 2.
 */
#include "pmp.h"
#if CPU_CONFIG_XLEN == 32
#include "csr_rv32.h"
#endif
#include <stdio.h>
#include <string.h>

#define PMP_TOR_RW 0x0bU
#define PMP_NA4_RW 0x13U
#define PMP_NAPOT_RWX 0x1fU
#define PMP_LOCKED_NAPOT_X 0x9cU

static unsigned failures;

static void check(const char *name, int passed)
{
	printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	if (!passed) {
		failures++;
	}
}

static void start(TargetCoreType *core, RiscvPrivilege privilege)
{
	memset(core, 0, sizeof(*core));
	core->reg.privilege = privilege;
}

static void set_config(TargetCoreType *core, unsigned entry, uint8 config)
{
	core->reg.csr.pmpcfg[entry / 8U] |= (uint64)config << ((entry % 8U) * 8U);
}

static void check_tor(void)
{
	TargetCoreType core;

	start(&core, RISCV_PRIV_U);
	set_config(&core, 0, PMP_TOR_RW);
	core.reg.csr.pmpaddr[0] = 0x1000 >> 2;	/* [0, 0x1000) */
	check("TOR: read inside", riscv_pmp_check(&core, 0x100, 4, CpuMemoryAccess_READ));
	check("TOR: no execute without X", !riscv_pmp_check(&core, 0x100, 4, CpuMemoryAccess_EXEC));
	check("TOR: access across the top fails", !riscv_pmp_check(&core, 0xfff, 2, CpuMemoryAccess_READ));
}

static void check_na4(void)
{
	TargetCoreType core;

	start(&core, RISCV_PRIV_U);
	set_config(&core, 0, PMP_NA4_RW);
	core.reg.csr.pmpaddr[0] = 0x2000 >> 2;	/* [0x2000, 0x2004) */
	check("NA4: write inside", riscv_pmp_check(&core, 0x2000, 4, CpuMemoryAccess_WRITE));
	check("NA4: next word not covered", !riscv_pmp_check(&core, 0x2004, 1, CpuMemoryAccess_READ));
}

static void check_napot_and_lock(void)
{
	TargetCoreType core;

	start(&core, RISCV_PRIV_U);
	set_config(&core, 0, PMP_NAPOT_RWX);
	core.reg.csr.pmpaddr[0] = (0x4000 >> 2) | 1U;	/* 16 bytes at 0x4000 */
	check("NAPOT: execute the whole 16 bytes", riscv_pmp_check(&core, 0x4000, 16, CpuMemoryAccess_EXEC));
	check("NAPOT: User denied outside any entry", !riscv_pmp_check(&core, 0x4010, 1, CpuMemoryAccess_READ));
	core.reg.privilege = RISCV_PRIV_M;
	check("Machine allowed outside any entry", riscv_pmp_check(&core, 0x4010, 1, CpuMemoryAccess_READ));
	core.reg.csr.pmpcfg[0] = PMP_LOCKED_NAPOT_X;
	core.pmp_epoch++;	/* a CSR write advances the epoch */
	check("locked entry without R restricts Machine too", !riscv_pmp_check(&core, 0x4000, 1, CpuMemoryAccess_READ));
}

#if CPU_CONFIG_XLEN == 32
static void check_pages(void)
{
	TargetCoreType core;

	start(&core, RISCV_PRIV_U);
	riscv_write_csr32(&core, 0x3b0U, 0x1000U >> 2);
	riscv_write_csr32(&core, 0x3a0U, PMP_A_TOR | PMP_R);
	check("whole page read", riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_READ));
	check("read page cached", core.pmp_read_page.valid && core.pmp_read_page.allowed);
	check("write denied on read page", !riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_WRITE));
	check("read still allowed", riscv_pmp_check(&core, 0xffcU, 4U, CpuMemoryAccess_READ));
	check("crosses page", !riscv_pmp_check(&core, 0xfffU, 2U, CpuMemoryAccess_READ));
	riscv_write_csr32(&core, 0x3a0U, PMP_A_TOR);
	check("CSR revokes cached read", !riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_READ));
	core.reg.privilege = RISCV_PRIV_M;
	check("Machine read", riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_READ));
	core.reg.privilege = RISCV_PRIV_U;
	check("User after Machine", !riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_READ));
	riscv_write_csr32(&core, 0x3a0U, PMP_TOR_RW);
	riscv_write_csr32(&core, 0x3b0U, 0x800U >> 2);
	check("first half", riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_WRITE));
	check("partial page remembered", core.pmp_write_page.valid && !core.pmp_write_page.allowed);
	check("second half", !riscv_pmp_check(&core, 0x800U, 4U, CpuMemoryAccess_WRITE));
	check("first half again", riscv_pmp_check(&core, 0x7fcU, 4U, CpuMemoryAccess_WRITE));

	/* An earlier partial entry prevents a whole-page grant only under the standard rule. */
	riscv_write_csr32(&core, 0x3b1U, 0x1ffU);
	riscv_write_csr32(&core, 0x3a0U, PMP_A_TOR | (PMP_NAPOT_RWX << 8));
	check("overlapping page", riscv_pmp_check(&core, 0x100U, 4U, CpuMemoryAccess_READ) == CPU_CONFIG_ESP32C3);
	check("overlap cached", core.pmp_read_page.allowed == CPU_CONFIG_ESP32C3);
	check("second entry alone", riscv_pmp_check(&core, 0x900U, 4U, CpuMemoryAccess_READ));
}

static uint32 random_word(void)
{
	static uint32 state = 0x12345678U;
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

static void check_random_pages(void)
{
	TargetCoreType core;
	start(&core, RISCV_PRIV_M);
	for (unsigned setting = 0; setting < 10000U; setting++) {
		uint32 cfg = 0U;
		uint32 base = random_word() & 0xfffff000U;
		for (unsigned i = 0; i < 4U; i++) {
			uint32 addr = (base >> 2) + (random_word() & 0x7ffU);
			if (random_word() & 1U) {
				addr |= 0x1ffU;
			}
			riscv_write_csr32(&core, 0x3b0U + i, addr);
			cfg |= (random_word() & 0x1fU) << (8U * i);
		}
		riscv_write_csr32(&core, 0x3a0U, cfg);
		core.reg.privilege = (random_word() & 1U) ? RISCV_PRIV_M : RISCV_PRIV_U;
		for (unsigned i = 0; i < 8U; i++) {
			uint64 addr = (uint64)base + (random_word() & 0xfffU);
			uint32 size = 1U << (random_word() & 3U);
			CpuMemoryAccessType access = (random_word() & 1U) ? CpuMemoryAccess_READ : CpuMemoryAccess_WRITE;
			if (i == 0U) {
				addr = base + 0xfffU;
				size = 2U;
			}
			if (riscv_pmp_check(&core, addr, size, access) != riscv_pmp_check_uncached(&core, addr, size, access)) {
				printf("FAIL PMP setting %u access %u\n", setting, i);
				failures++;
				return;
			}
		}
	}
	check("10000 settings, 80000 accesses against plain PMP", 1);
}
#endif

int main(void)
{
	check_tor();
	check_na4();
	check_napot_and_lock();
#if CPU_CONFIG_XLEN == 32
	check_pages();
	check_random_pages();
#endif
	printf("%s\n", failures == 0U ? "SELFTEST PASS" : "SELFTEST FAIL");
	return failures == 0U ? 0 : 1;
}
