#include "pmp.h"

static std_bool pmp_range(const TargetCoreType *core, unsigned i, uint64 *lo, uint64 *hi)
{
    uint8 cfg = pmp_cfg(core, i);
    uint64 a = core->reg.csr.pmpaddr[i];
    switch (cfg & PMP_A_MASK) {
    case PMP_A_TOR:
        *lo = i == 0 ? 0 : (uint64)core->reg.csr.pmpaddr[i - 1] << 2;
        *hi = a << 2;
        return TRUE;
    case PMP_A_NA4:
        *lo = a << 2; *hi = *lo + 4; return TRUE;
    case PMP_A_NAPOT: {
        unsigned ones = 0;
        while (ones < 63 && ((a >> ones) & 1U) != 0) ones++;
        uint64 size = 1ULL << (ones + 3U);
        *lo = (a & ~((1ULL << ones) - 1U)) << 2;
        *hi = *lo + size;
        return TRUE;
    }
    default: return FALSE;
    }
}

static void pmp_table_build(TargetCoreType *core)
{
    RiscvPmpTable *table = &core->pmp_table;
    uint64 lo;
    uint64 hi;
    unsigned i;

    table->count = 0U;
    for (i = 0; i < 16; i++) {
        if (!pmp_range(core, i, &lo, &hi)) {
            continue;
        }
        table->cfg[table->count] = pmp_cfg(core, i);
        table->lo[table->count] = lo;
        table->hi[table->count] = hi;
        table->count++;
    }
    table->epoch = core->pmp_epoch;
    table->valid = TRUE;
}

/*
 * In standard RISC-V the first active entry that overlaps the access
 * decides; an access that only partly overlaps it fails, also in Machine
 * mode. Without an overlapping entry only Machine mode is allowed.
 * Every change of a PMP CSR advances pmp_epoch, which rebuilds the table.
 */
#if CPU_CONFIG_XLEN == 32
std_bool riscv_pmp_check_uncached(const TargetCoreType *core, uint64 addr, uint32 size, CpuMemoryAccessType access)
#else
std_bool riscv_pmp_check(const TargetCoreType *core, uint64 addr, uint32 size, CpuMemoryAccessType access)
#endif
{
    TargetCoreType *mutable_core = (TargetCoreType *)core;	/* the table is a cache */
    const RiscvPmpTable *table = &core->pmp_table;
    uint64 end;
    unsigned i;
    uint8 cfg;
#if CPU_CONFIG_ESP32C3
	std_bool overlap = FALSE;
#endif

#if CPU_CONFIG_XLEN == 32
    if (size == 0 || addr > (1ULL << 32) - size) return FALSE;
#else
    if (size == 0 || addr > 0xffffffffffffffffULL - (size - 1U)) return FALSE;
#endif
    if (!table->valid || table->epoch != core->pmp_epoch) {
        pmp_table_build(mutable_core);
    }
    end = addr + size;
    for (i = 0; i < table->count; i++) {
        if (addr >= table->hi[i] || end <= table->lo[i]) continue;
#if CPU_CONFIG_ESP32C3
		/* TRM 1.8.2: any one entry may grant the entire access. */
		overlap = TRUE;
		if (addr < table->lo[i] || end > table->hi[i]) {
			continue;
		}
		cfg = table->cfg[i];
		if ((core->reg.privilege == RISCV_PRIV_M && (cfg & PMP_L) == 0U) ||
			(access == CpuMemoryAccess_READ && (cfg & PMP_R) != 0U) ||
			(access == CpuMemoryAccess_WRITE && (cfg & PMP_W) != 0U) ||
			(access == CpuMemoryAccess_EXEC && (cfg & PMP_X) != 0U)) {
			return TRUE;
		}
#else
        if (addr < table->lo[i] || end > table->hi[i]) return FALSE;
        cfg = table->cfg[i];
        if (core->reg.privilege == RISCV_PRIV_M && (cfg & PMP_L) == 0) return TRUE;
        if (access == CpuMemoryAccess_READ) return (cfg & PMP_R) != 0;
        if (access == CpuMemoryAccess_WRITE) return (cfg & PMP_W) != 0;
        if (access == CpuMemoryAccess_EXEC) return (cfg & PMP_X) != 0;
        return FALSE;
#endif
    }
#if CPU_CONFIG_ESP32C3
	if (overlap) {
		return FALSE;
	}
#endif
    return core->reg.privilege == RISCV_PRIV_M;
}

#if CPU_CONFIG_XLEN == 32
std_bool riscv_pmp_check(const TargetCoreType *core, uint64 addr, uint32 size, CpuMemoryAccessType access)
{
    TargetCoreType *mutable_core = (TargetCoreType *)core;
    RiscvPmpPage *page;
    uint64 base = addr & ~0xfffULL;

    if ((access != CpuMemoryAccess_READ && access != CpuMemoryAccess_WRITE) ||
        size == 0U || addr > 0xffffffffULL || size > 4096U - (addr - base)) {
        return riscv_pmp_check_uncached(core, addr, size, access);
    }
    page = access == CpuMemoryAccess_READ ? &mutable_core->pmp_read_page : &mutable_core->pmp_write_page;
    if (!page->valid || page->base != base || page->epoch != core->pmp_epoch ||
        page->privilege != core->reg.privilege) {
        /*
         * On ESP32-C3 an entry granting the page grants every part of it.
         * In standard RISC-V the first overlap must cover the whole page,
         * so it is also first for every part. With no overlap the Machine
         * default applies throughout. Remember partial pages too, so only
         * the actual access needs checking on the next visit.
         */
        page->allowed = riscv_pmp_check_uncached(core, base, 4096U, access);
        page->base = (uint32)base;
        page->epoch = core->pmp_epoch;
        page->privilege = core->reg.privilege;
        page->valid = TRUE;
    }
    return page->allowed || riscv_pmp_check_uncached(core, addr, size, access);
}
#endif

void riscv_raise_exception(TargetCoreType *core, RiscvReg cause, RiscvReg tval)
{
    RiscvReg old = core->reg.csr.mstatus;
#if CPU_CONFIG_XLEN == 32
    core->reg.csr.mepc = core->reg.pc & ~1U;
#else
    core->reg.csr.mepc = core->reg.pc;
#endif
    core->reg.csr.mcause = cause;
    core->reg.csr.mtval = tval;
    old = (old & ~(3ULL << 11)) | ((RiscvReg)core->reg.privilege << 11);
    if (old & (1ULL << 3)) old |= 1ULL << 7; else old &= ~(1ULL << 7);
    old &= ~(1ULL << 3);
    core->reg.csr.mstatus = old;
#if CPU_CONFIG_ESP32C3
	/* TRM 1.7.5: save MTE and disable triggers in the trap handler. */
	core->reg.csr.tcontrol = (core->reg.csr.tcontrol & 8U) << 4U;
#endif
    core->reg.privilege = RISCV_PRIV_M;
    core->reg.pc = core->reg.csr.mtvec & ~3ULL;
}

void riscv_raise_interrupt(TargetCoreType *core, RiscvReg cause)
{
    riscv_raise_exception(core, RISCV_XLEN_MIN | cause, 0);
    if ((core->reg.csr.mtvec & 3U) == 1U)
        core->reg.pc = (core->reg.csr.mtvec & ~3ULL) + 4U * cause;
}
