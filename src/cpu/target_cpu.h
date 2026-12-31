#ifndef ATHRILL_RISCV_TARGET_CPU_H
#define ATHRILL_RISCV_TARGET_CPU_H

#include "riscv_xlen.h"

#if CPU_CONFIG_XLEN == 32
#include "cpu_config.h"
#define ATHRILL_TARGET_ARCH "RV32IMC"
#else
#define ATHRILL_TARGET_ARCH "RV64IMFC"
#endif
#define ATHRILL_TARGET_VERSION "0.3.0"
#define CPU_REG_SP 2U
#define CPU_REG_LP 1U

typedef enum { RISCV_PRIV_U = 0, RISCV_PRIV_S = 1, RISCV_PRIV_M = 3 } RiscvPrivilege;
typedef enum { CpuMemoryAccess_NONE = 0, CpuMemoryAccess_READ, CpuMemoryAccess_WRITE, CpuMemoryAccess_EXEC } CpuMemoryAccessType;
typedef enum { OpCodeId_Illegal = 0, OpCodeId_Num } OpCodeId;
typedef struct { uint32 instruction; uint8 length; } OpDecodedCodeType;

struct TargetCoreTypeTag;
struct RiscvDecodedInsn;
typedef int (*RiscvDecodedExecutor)(struct TargetCoreTypeTag *, const struct RiscvDecodedInsn *);
typedef struct RiscvDecodedInsn {
    RiscvReg pc, immediate;
    uint32 instruction;	/* the base instruction (compressed ones expanded) */
    uint32 raw;	/* the instruction bits in memory, compared on a cache hit */
    RiscvDecodedExecutor execute;
    uint8 *code;
    /*
     * Fetch permission is checked when the entry is filled. A cached entry is
     * reused only under the same PMP setting and privilege it was checked with.
     */
    uint64 pmp_epoch;
    RiscvPrivilege privilege;
    uint8 rd, rs1, rs2, rs3, length, aux, valid;
#if CPU_CONFIG_ESP32C3
    uint8 span;	/* bytes the decode depends on, including a Bluetooth signature */
#endif
    /*
     * The straight-line block that starts here (cpu_config.c): its length in
     * instructions (0: none yet) and the page generation it was built in.
     */
    uint8 block_length;
    uint32 block_generation;
#ifdef ATHRILL_ENABLE_JIT
    /* The JIT code of the block that starts here, valid for these values (riscv_jit.c). */
    const void *jit_code;
    uint64 jit_generation;
    uint64 jit_epoch;
#endif
} RiscvDecodedInsn;

typedef struct {
    RiscvReg mstatus, misa, mhartid, mtvec, mepc, mcause, mtval, mie, mip, mscratch;
    RiscvReg medeleg, mideleg, mcounteren, menvcfg;
#if CPU_CONFIG_XLEN == 32
    RiscvReg mcountinhibit;
#endif
    uint64 mcycle, minstret;
    RiscvReg sstatus, sie, stvec, scounteren, sscratch, sepc, scause, stval, sip, satp;
    RiscvReg pmpcfg[4];
    RiscvReg pmpaddr[16];
#if CPU_CONFIG_ESP32C3
	RiscvReg tselect, tdata1[8], tdata2[8], tcontrol;
	RiscvReg mpcer, mpcmr, mpccr;
	RiscvReg utvec, uepc, ucause;
	RiscvReg cpu_gpio_oen, cpu_gpio_out;
#endif
} RiscvCsrType;

typedef struct {
    RiscvReg x[32];
    RiscvReg pc;
    uint64 f[32];
    uint32 fcsr;
    RiscvPrivilege privilege;
    RiscvCsrType csr;
} CpuRegisterType;

/*
 * The address ranges of the active PMP entries, worked out once per PMP
 * setting (pmp_epoch) instead of on every access.
 */
typedef struct {
    std_bool valid;
    uint64 epoch;
    uint8 count;
    uint8 cfg[16];
    uint64 lo[16];
    uint64 hi[16];
} RiscvPmpTable;

#if CPU_CONFIG_XLEN == 32
typedef struct {
    uint64 epoch;
    uint32 base;
    RiscvPrivilege privilege;
    std_bool valid, allowed;
} RiscvPmpPage;
#endif

/*
 * Decode cache: an array of decoded instructions for each 4 KiB page of
 * code (one entry per halfword), allocated when the page is first run and
 * found through a directory indexed by the page number. The directory
 * covers 16 MiB of code without two pages sharing a slot; pages further
 * apart replace each other.
 */
#define RISCV_DECODE_PAGE_SHIFT 12U
#define RISCV_DECODE_PAGE_ENTRIES (1U << (RISCV_DECODE_PAGE_SHIFT - 1U))
#define RISCV_DECODE_DIRECTORY_SIZE 4096U
typedef struct RiscvDecodePage {
    uint64 base;
    /* Advanced whenever an entry is invalidated; drops the page's blocks. */
    uint32 generation;
    RiscvDecodedInsn entries[RISCV_DECODE_PAGE_ENTRIES];
} RiscvDecodePage;

/*
 * The ROM/RAM region a core accessed last, for direct loads and stores, and
 * whether PMP allows reads and writes of all of it, worked out for one PMP
 * setting and privilege (pmp_valid is cleared when the window moves).
 */
typedef struct {
    std_bool valid;
    std_bool writable;
    uint64 start;
    uint64 end;
    uint8 *data;
    std_bool pmp_valid, pmp_read, pmp_write;
    uint64 pmp_epoch;
    RiscvPrivilege pmp_privilege;
} RiscvMemoryWindow;

#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
#define RISCV_JIT_PAGE_COUNT 64U
typedef struct {
    uint64 tag, bias;
} RiscvJitPage;

typedef struct {
    RiscvJitPage read[RISCV_JIT_PAGE_COUNT];
    RiscvJitPage write[RISCV_JIT_PAGE_COUNT];
    uint64 refused[2];	/* the page that was last kept out of each table */
    uint64 pmp_epoch;
    RiscvPrivilege privilege;
} RiscvJitMemory;
#endif

typedef struct TargetCoreTypeTag {
    uint32 real_elaps;
    CoreIdType core_id;
    CpuRegisterType reg;
    std_bool is_halt;
    uint16 *current_code;
    OpDecodedCodeType *decoded_code;
    /* An instruction set one of these: a block of instructions ends after it. */
    union {
        struct { uint8 access_fault, code_changed; };
        uint16 end_block;
    };
    uint64 internal_cycle, internal_instret, pmp_epoch;
#if CPU_CONFIG_ESP32C3
	uint32 counter_events, counter_mode;
#elif CPU_CONFIG_XLEN == 32
    uint32 counter_inhibit;    /* The inhibit mask for the instruction in progress. */
#endif
    RiscvPmpTable pmp_table;
#if CPU_CONFIG_XLEN == 32
    RiscvPmpPage pmp_read_page, pmp_write_page;
#endif
    RiscvMemoryWindow memory_window;
    uint64 trace_store_address, trace_store_value;
    uint8 trace_store_size, trace_store_valid;
    /* Decoded instructions, one page per 4 KiB of code (riscv_decode.h). */
    struct RiscvDecodePage *decode_pages[RISCV_DECODE_DIRECTORY_SIZE];
#if CPU_CONFIG_ESP32C3
    std_bool has_signatures;	/* a decoded entry depends on more bytes than its own */
#endif
    /*
     * The addresses that have held decode pages since the last clear:
     * [decode_lo, decode_hi), only growing (0, 0: none). A store outside
     * it cannot overwrite a decoded instruction (riscv_decode_slot()).
     */
    uint64 decode_lo, decode_hi;
#if CPU_CONFIG_ESP32C3
	std_bool warned_trigger, warned_counter;
	uint64 busy;
	/* Only needed while finishing a clock write at a slower rate. */
	uint64 previous_period;
#endif
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
    RiscvJitMemory jit_memory;
#endif
} TargetCoreType;

static inline AthrillAddrType cpu_get_pc(const TargetCoreType *core) { return core->reg.pc; }
static inline uint32 cpu_get_sp(const TargetCoreType *core) { return (uint32)core->reg.x[CPU_REG_SP]; }

void riscv_idle_spin_halt_init(void);

#endif
