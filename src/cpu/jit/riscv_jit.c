/*
 * JIT of the straight-line blocks (experiment, DEVICE_CONFIG_RISCV_JIT 1).
 *
 * jit_execute_block() gives the same clocks, counters and results as
 * execute_block(): the same block (build_block()), the same checks after
 * each instruction, the same counter updates. Only how the instructions run
 * differs: integer arithmetic, logic, shifts, branches and jumps have
 * native paths, as do RV32 and RV64 Erbium loads and stores. The rest call the
 * execute functions in the block. Rules kept by the translation:
 *   - (*clock) and pc are up to date before every call and at every exit;
 *     a native instruction only counts, its pc and clock are written later;
 *   - after a called instruction that is not the last one, the block ends
 *     when the pc is off the next entry, on an access fault or when a device
 *     was accessed or decoded code changed (as execute_block() does);
 *   - the idle-function check runs before the instruction at the idle pc
 *     (idle_ready() is FALSE at any other pc);
 *   - an instruction takes jit->period clocks, a number in the translated
 *     code: another CPU clock has other code (the period is in the block's
 *     generation);
 *   - x0 stays 0: a native instruction with rd 0 does nothing, a called one
 *     is followed by x[0] = 0.
 */
#include "riscv_jit.h"
#include "riscv_block.h"
#include "athrill_jit.h"
#include "cpuemu_ops.h"
#include "device_access.h"
#include "op_exec_memory.h"
#include "athrill_machine_thread.h"
#include <inttypes.h>
#include <stddef.h>
#include <stdlib.h>

typedef struct {
	uint64 trapped;
	uint64 *clock;
#if CPU_CONFIG_XLEN == 64
	uint32 word;	/* the 32-bit result of a W instruction */
#endif
	uint32 pending;	/* clocks to add before the next call */
	CoreIdType id;
#if CPU_CONFIG_XLEN == 64
	/*
	 * Native loads and stores (riscv_jit_emit_memory()): the core's memory
	 * window when the block starts (riscv_jit_window()). An access of
	 * 2^k bytes at addr is direct when (addr - lo) < read_limit[k] (or
	 * write_limit[k]); a limit of 0 sends every access to the C path.
	 * A store whose (addr - code_lo) < code_span may overwrite decoded
	 * code: it goes to the C path too, which invalidates the entries.
	 */
	uint64 addr;
	uint64 offset;
	uint64 bias;	/* host address of the window minus its guest start */
	uint64 lo;
	uint64 read_limit[4];
	uint64 write_limit[4];
	uint64 code_lo;
	uint64 code_span;
#endif
	/*
	 * Chaining: the instructions this run may execute (a block's entry check exits
	 * when the blocks so far and itself would go over), and the slot of the
	 * unlinked exit the run ended at (0: none).
	 */
	uint64 budget;
	uint64 chain_slot;
	uint64 indirect_miss;	/* 1: the run ended at a jalr whose target was not in the table */
	uint64 counted;	/* instructions already counted at a SYSTEM instruction */
} RiscvJitCtx;

#if CPU_CONFIG_XLEN == 64
/*
 * The memory window for the direct paths of one block run. The window
 * may change during the block (a C-path access elsewhere refills it), but
 * the region recorded here stays where it is (regions do not move), and
 * PMP and the privilege only change at the last instruction of a block.
 */
typedef struct {
	const TargetCoreType *core;
	std_bool valid;
	AthrillAddrType start;
	uint8 *data;
	uint64 pmp_epoch;
	RiscvPrivilege privilege;
	uint64 decode_lo;
	uint64 decode_hi;
} RiscvJitWindowKey;

#endif
struct RiscvJitState {
	AthrillJitState *domain;
	AthrillJitCache *cache;
	uint64 *clock;
	uint32 period;	/* clocks per instruction, of the links and of new code */
	uint64 epoch;
	uint32 min_length;
	uint64 blocks_run;
	uint64 insns_native;
	uint64 insns_called;
	uint64 translate_failures;
	uint64 run_length[RISCV_BLOCK_MAX_LENGTH + 1U];
	uint64 insns_run;
	uint64 block_length_sum;
	std_bool dumped;
	AthrillJitChainSlot *pending_slot;	/* the last run's unlinked exit */
	std_bool pending_indirect;	/* the last run ended at a jalr the table did not have */
	uint64 link_pmp_epoch;
	RiscvPrivilege link_privilege;
#if CPU_CONFIG_XLEN == 64
	RiscvJitWindowKey window_key;
	std_bool window_known;
#else
	uint64 read_fills, write_fills, memory_clears, write_evictions;
#endif
	RiscvJitCtx ctx;
#ifdef ATHRILL_JIT_DIFF_TEST
	std_bool enabled;
	uint64 test_calls;
	uint64 test_taken_branches;
#endif
};

#if CPU_CONFIG_XLEN == 32
#define RV_PAGE_SIZE (1U << RISCV_DECODE_PAGE_SHIFT)
#define RV_PAGE_MASK (RV_PAGE_SIZE - 1U)
#define RV_EMPTY_TAG UINT64_MAX
#define RV_ENTRY_SHIFT 4U
_Static_assert(sizeof(RiscvJitPage) == (1U << RV_ENTRY_SHIFT), "JIT page entry size");

static RiscvJitPage *riscv_jit_page(RiscvJitPage *pages, uint64 base)
{
	return &pages[(base >> RISCV_DECODE_PAGE_SHIFT) & (RISCV_JIT_PAGE_COUNT - 1U)];
}

void riscv_jit_memory_clear(TargetCoreType *core)
{
	RiscvJitMemory *memory = &core->jit_memory;
	struct RiscvJitState *jit = virtual_cpu.target_state.jit;

	for (uint32 i = 0U; i < RISCV_JIT_PAGE_COUNT; i++) {
		memory->read[i].tag = RV_EMPTY_TAG;
		memory->write[i].tag = RV_EMPTY_TAG;
	}
	memory->refused[0] = RV_EMPTY_TAG;
	memory->refused[1] = RV_EMPTY_TAG;
	memory->pmp_epoch = core->pmp_epoch;
	memory->privilege = core->reg.privilege;
	if (jit != NULL) {
		jit->memory_clears++;
	}
}

static void riscv_jit_drop_write(TargetCoreType *core, uint64 base)
{
	RiscvJitPage *page = riscv_jit_page(core->jit_memory.write, base);

	if (page->tag == base) {
		page->tag = RV_EMPTY_TAG;
		if (virtual_cpu.target_state.jit != NULL) {
			virtual_cpu.target_state.jit->write_evictions++;
		}
	}
}

void riscv_jit_page_decoded(TargetCoreType *core, uint64 base)
{
	/* The last instruction can reach two bytes into the next page.
	 * Translate each affected page separately at the SRAM 1 boundaries. */
	for (uint64 page = base; page <= base + RV_PAGE_SIZE; page += RV_PAGE_SIZE) {
		riscv_jit_drop_write(core, page);
#if CPU_CONFIG_ESP32C3
		if (page - ESP32C3_SRAM1_CODE < ESP32C3_SRAM1_SIZE) {
			riscv_jit_drop_write(core, page - ESP32C3_SRAM1_CODE + ESP32C3_SRAM1_DATA);
		}
#endif
	}
}

static std_bool riscv_jit_writable_page(TargetCoreType *core, uint64 base)
{
#if CPU_CONFIG_ESP32C3
	/* Fetch uses the instruction bus. Find its predecessor after translating. */
	if (base - ESP32C3_SRAM1_DATA < ESP32C3_SRAM1_SIZE) {
		base += ESP32C3_SRAM1_CODE - ESP32C3_SRAM1_DATA;
	}
#endif
	return riscv_decode_page(core, base) == NULL &&
		(base == 0U || riscv_decode_page(core, base - RV_PAGE_SIZE) == NULL);
}

/* Use the address before execution, since rd can be rs1. The bus lookup
 * supplies a separate window and never calls a device operation. */
static void riscv_jit_memory_fill(TargetCoreType *core, const RiscvDecodedInsn *entry)
{
	uint32 opcode = entry->instruction & 0x7fU;
	if (opcode != 0x03U && opcode != 0x23U) {
		return;
	}
	std_bool store = opcode == 0x23U;
	uint64 address = (RiscvReg)(core->reg.x[entry->rs1] + entry->immediate);
	uint64 base = address & ~(uint64)RV_PAGE_MASK;
	uint32 width = 1U << (entry->aux & 3U);
	uint64 *refused = &core->jit_memory.refused[store ? 1U : 0U];
	AthrillAddrType start, size;
	uint8 *data;
	std_bool writable;

	/* A program that waits for a device reads the same page again and again. */
	if (base == *refused) {
		return;
	}
	*refused = base;
	if (mpu_get_memory_window(core->core_id, address, &start, &size, &data, &writable) != STD_E_OK ||
	    base < start || base + RV_PAGE_SIZE > (uint64)start + size ||
	    address + width > (uint64)start + size) {
		return;
	}
	if (store && (!writable || !riscv_jit_writable_page(core, base))) {
		return;
	}
	if (!riscv_pmp_check(core, base, RV_PAGE_SIZE, store ? CpuMemoryAccess_WRITE : CpuMemoryAccess_READ)) {
		return;
	}
	struct RiscvJitState *jit = virtual_cpu.target_state.jit;
	RiscvJitPage *page = riscv_jit_page(store ? core->jit_memory.write : core->jit_memory.read, base);
	page->bias = (uint64)(uintptr_t)data - start;
	page->tag = base;
	*refused = RV_EMPTY_TAG;
	if (store) {
		jit->write_fills++;
	} else {
		jit->read_fills++;
	}
}
#endif

void riscv_jit_code_changed(void)
{
	struct RiscvJitState *jit = virtual_cpu.target_state.jit;

	if (jit == NULL) {
		return;
	}
	athrill_jit_state_unlink_all(jit->domain);
	jit->pending_slot = NULL;
	jit->pending_indirect = FALSE;
}

#define RV_X_OFFSET(n) (uint32)(offsetof(TargetCoreType, reg.x) + sizeof(((TargetCoreType *)0)->reg.x[0]) * (n))
#define RV_X(n) athrill_jit_core(RV_X_OFFSET(n), sizeof(RiscvReg))
#define RV_PC athrill_jit_core((uint32)offsetof(TargetCoreType, reg.pc), sizeof(RiscvReg))
#define RV_MSTATUS athrill_jit_core((uint32)offsetof(TargetCoreType, reg.csr.mstatus), sizeof(RiscvReg))
#define RV_T0 athrill_jit_temp(0U, 8)
#define RV_T1 athrill_jit_temp(1U, 8)
#if CPU_CONFIG_XLEN == 64
#define RV_X32(n) athrill_jit_core(RV_X_OFFSET(n), 4)
#define RV_WORD athrill_jit_ctx((uint32)offsetof(RiscvJitCtx, word), 4)
#define RV_F(n) athrill_jit_core((uint32)(offsetof(TargetCoreType, reg.f) + 8U * (uint32)(n)), 8)
#define RISCV_JIT_MSTATUS_FS (3ULL << 13U)	/* fp_enabled(), fp_dirty() */
#endif
#define RV_PENDING athrill_jit_ctx((uint32)offsetof(RiscvJitCtx, pending), 4)
#define RV_CTX64(field) athrill_jit_ctx((uint32)offsetof(RiscvJitCtx, field), 8)

void riscv_jit_report(FILE *stream)
{
	const struct RiscvJitState *jit = virtual_cpu.target_state.jit;
	AthrillJitCacheStats st;

	if (jit == NULL) {
		return;
	}

	athrill_jit_cache_get_stats(jit->cache, &st);
	fprintf(stream, "INFO: JIT blocks run=%" PRIu64 " compiled=%" PRIu64 " held=%u code=%" PRIu64
		" bytes stale=%" PRIu64 " flushes=%" PRIu64 " failures=%" PRIu64
		" translated insns native=%" PRIu64 " called=%" PRIu64 "\n",
		jit->blocks_run, st.inserts, st.blocks, st.code_bytes, st.stale, st.flushes,
		jit->translate_failures, jit->insns_native, jit->insns_called);
	fprintf(stream, "INFO: JIT chain links held=%u\n", athrill_jit_state_links(jit->domain));
#if CPU_CONFIG_XLEN == 32
	fprintf(stream, "INFO: JIT read pages fills=%" PRIu64 " clears=%" PRIu64
		" write pages fills=%" PRIu64 " clears=%" PRIu64 " decode evictions=%" PRIu64 "\n",
		jit->read_fills, jit->memory_clears, jit->write_fills, jit->memory_clears, jit->write_evictions);
#endif
	{
		uint32 n;
		uint64 cumulative = 0U;
		char line[(RISCV_BLOCK_MAX_LENGTH + 1U) * 40U];	/* written at once: other machines report too */
		size_t used = 0U;

		line[0] = '\0';
		fprintf(stream, "INFO: JIT insns run by blocks=%" PRIu64 " (%.1f per block run); built block length avg %.1f\n",
			jit->insns_run,
			(jit->blocks_run != 0U) ? (double)jit->insns_run / (double)jit->blocks_run : 0.0,
			(jit->blocks_run != 0U) ? (double)jit->block_length_sum / (double)jit->blocks_run : 0.0);
		for (n = 0U; n <= RISCV_BLOCK_MAX_LENGTH; n++) {
			if (jit->run_length[n] == 0U) {
				continue;
			}
			cumulative += jit->run_length[n];
			used += (size_t)snprintf(&line[used], sizeof(line) - used, " %u:%" PRIu64 "(%.0f%%)", n,
				jit->run_length[n], 100.0 * (double)cumulative / (double)jit->blocks_run);
		}
		fprintf(stream, "INFO: JIT run length histogram (insns: block runs, cumulative %%):%s\n", line);
	}
}

/*
 * The links and the jump table of a machine. With one machine they are static:
 * the table's address then takes one host instruction less in every jalr.
 */
static AthrillJitState *riscv_jit_domain_create(void)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	return athrill_jit_state_create();
#else
	return athrill_jit_process_state();
#endif
}

static void riscv_jit_domain_destroy(AthrillJitState *domain)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	athrill_jit_state_destroy(domain);
#else
	(void)domain;
#endif
}

static struct RiscvJitState *riscv_jit_create(void)
{
	struct RiscvJitState *jit = calloc(1U, sizeof(*jit));

	if (jit == NULL) {
		return NULL;
	}
	jit->domain = riscv_jit_domain_create();
	jit->cache = athrill_jit_cache_create(65536U);
	if ((jit->domain == NULL) || (jit->cache == NULL)) {
		athrill_jit_cache_destroy(jit->cache);
		riscv_jit_domain_destroy(jit->domain);
		free(jit);
		return NULL;
	}
	jit->epoch = 1U;
	jit->min_length = 1U;
	jit->period = 1U;
	jit->link_privilege = RISCV_PRIV_M;
#ifdef ATHRILL_JIT_DIFF_TEST
	jit->enabled = TRUE;
#endif
	return jit;
}

void riscv_jit_destroy(void)
{
	struct RiscvJitState *jit = virtual_cpu.target_state.jit;

	if (jit == NULL) {
		return;
	}
#if CPU_CONFIG_XLEN == 32
	riscv_jit_memory_clear(&virtual_cpu.cores[0].core);
#endif
	virtual_cpu.target_state.jit = NULL;
	/* Blocks can call back into decoded entries. Free them before the pages. */
	athrill_jit_cache_destroy(jit->cache);
	riscv_jit_domain_destroy(jit->domain);
	free(jit);
}

static void riscv_jit_process_finish(void)
{
	riscv_jit_report(stderr);
	riscv_jit_destroy();
	riscv_decode_cache_clear(&virtual_cpu.cores[0].core);
}

void riscv_jit_init(void)
{
	struct RiscvJitState *jit;
	uint32 value;
	FILE *stream = stderr;

	if ((virtual_cpu.target_state.jit != NULL) ||
	    (cpuemu_get_devcfg_value("DEVICE_CONFIG_RISCV_JIT", &value) != STD_E_OK) || (value != 1U)) {
		return;
	}
	jit = riscv_jit_create();
	if (jit == NULL) {
		return;
	}
	virtual_cpu.target_state.jit = jit;
	if (cpuemu_get_devcfg_value("DEVICE_CONFIG_RISCV_JIT_MIN_LENGTH", &value) == STD_E_OK) {
		jit->min_length = value;
	}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	void *machine = athrill_current_thread_machine();

	if (!athrill_machine_is_process(machine)) {
		stream = athrill_machine_diagnostics(machine);
	} else
#endif
	{
		(void)atexit(riscv_jit_process_finish);
	}
	fprintf(stream, "INFO: RISC-V JIT on (experiment), blocks of %u or more instructions\n", jit->min_length);
}

/* Bring clock and pc up to date before calling the instruction. */
static inline int riscv_jit_execute(TargetCoreType *core, RiscvJitCtx *ctx, const RiscvDecodedInsn *entry)
{
	int retired;

#ifdef ATHRILL_JIT_DIFF_TEST
	virtual_cpu.target_state.jit->test_calls++;
#endif

	*ctx->clock += ctx->pending;
	core->reg.pc = entry->pc;
#if CPU_CONFIG_XLEN == 32
	riscv_jit_memory_fill(core, entry);
#endif
	retired = entry->execute(core, entry);
	if (core->reg.pc == entry->pc) {
		athrill_idle_spin_halt_after_execute(ctx->id, entry->pc);
	}
	if (retired != RISCV_EXEC_RETIRED) {
		ctx->trapped++;
	}
	core->reg.x[0] = 0;
	return retired;
}

/* A call in the middle of a block can end it early. */
static int riscv_jit_call_insn(void *core_v, void *ctx_v, const void *arg)
{
	TargetCoreType *core = (TargetCoreType *)core_v;
	const RiscvDecodedInsn *entry = (const RiscvDecodedInsn *)arg;

	riscv_jit_execute(core, ctx_v, entry);
	if (core->reg.pc != (RiscvReg)(entry->pc + entry->length)) {
		return 1;
	}
	/* A store can invalidate code ahead of us in this block. */
	if (core->end_block || riscv_device_accessed) {
		return 1;
	}
	return 0;
}

static inline void riscv_jit_count(TargetCoreType *core, uint64 clocks, uint64 retired)
{
#if CPU_CONFIG_XLEN == 32
	riscv_count_rv32(core, clocks, retired);
#else
	core->internal_cycle += clocks;
	core->internal_instret += retired;
#endif
}

/* SYSTEM ends the run. A CSR sees the preceding instructions, including
 * linked blocks, and can change how its own retirement is counted. */
static int riscv_jit_call_system(void *core_v, void *ctx_v, const void *arg)
{
	TargetCoreType *core = core_v;
	RiscvJitCtx *ctx = ctx_v;
	uint64 before = ctx->counted - 1U;
	int retired;

	riscv_jit_count(core, before, before - ctx->trapped);
	retired = riscv_jit_execute(core, ctx, arg);
	riscv_jit_count(core, 1U, retired == RISCV_EXEC_RETIRED);
	return 0;
}

/* Before the instruction at the idle pc: clock and pc up to date, then the check. */
static int riscv_jit_call_idle_ready(void *core_v, void *ctx_v, const void *arg)
{
	TargetCoreType *core = (TargetCoreType *)core_v;
	RiscvJitCtx *ctx = (RiscvJitCtx *)ctx_v;
	const RiscvDecodedInsn *entry = (const RiscvDecodedInsn *)arg;

	*ctx->clock += ctx->pending;
	core->reg.pc = entry->pc;
	return athrill_idle_spin_halt_idle_ready(ctx->id) ? 1 : 0;
}

/* RISC-V M division rules: x / 0 = all ones, x % 0 = x, MIN / -1 = MIN, MIN % -1 = 0. */
static void riscv_jit_emit_division(AthrillJitBuilder *b, AthrillJitAluOp op, const RiscvDecodedInsn *e)
{
	AthrillJitLabel *by_zero = athrill_jit_label_new(b);
	AthrillJitLabel *overflow = athrill_jit_label_new(b);
	AthrillJitLabel *end = athrill_jit_label_new(b);
	std_bool is_signed = (op == ATHRILL_JIT_DIVS) || (op == ATHRILL_JIT_REMS);
	std_bool is_div = (op == ATHRILL_JIT_DIVU) || (op == ATHRILL_JIT_DIVS);

	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, RV_X(e->rs2), athrill_jit_imm(0), by_zero);
	if (is_signed) {
		AthrillJitLabel *normal = athrill_jit_label_new(b);

		athrill_jit_jump_if(b, ATHRILL_JIT_NE, RV_X(e->rs2), athrill_jit_imm(-1), normal);
		athrill_jit_jump_if(b, ATHRILL_JIT_EQ, RV_X(e->rs1), athrill_jit_imm((sint64)RISCV_XLEN_MIN), overflow);
		athrill_jit_label_place(b, normal);
	}
	athrill_jit_alu(b, op, RV_X(e->rd), RV_X(e->rs1), RV_X(e->rs2));
	athrill_jit_jump(b, end);

	athrill_jit_label_place(b, by_zero);
	if (is_div) {
		athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm(-1));
	} else {
		athrill_jit_mov(b, RV_X(e->rd), RV_X(e->rs1));
	}
	athrill_jit_jump(b, end);

	athrill_jit_label_place(b, overflow);
	if (is_div) {
		athrill_jit_mov(b, RV_X(e->rd), RV_X(e->rs1));	/* MIN */
	} else {
		athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm(0));
	}
	athrill_jit_label_place(b, end);
}

/*
 * The logic and shift instructions (op_exec_logic.c, op_exec_shift.c).
 * b == NULL: only says whether e is one of them. Shift counts: the host
 * masks them by (width - 1), the same as RISC-V (6 bits; 5 bits for RV32 and W).
 * W forms work on the low 32 bits and sign-extend the result.
 */
static std_bool riscv_jit_emit_logic_shift(AthrillJitBuilder *b, const RiscvDecodedInsn *e)
{
	RiscvDecodedExecutor x = e->execute;
	sint64 imm = (sint64)e->immediate;
	AthrillJitAluOp op;
#if CPU_CONFIG_XLEN == 64
	std_bool word = FALSE;
#endif
	std_bool use_imm = TRUE;

	if (x == op_exec_andi) {
		op = ATHRILL_JIT_AND;
	} else if (x == op_exec_ori) {
		op = ATHRILL_JIT_OR;
	} else if (x == op_exec_xori) {
		op = ATHRILL_JIT_XOR;
	} else if (x == op_exec_and) {
		op = ATHRILL_JIT_AND;
		use_imm = FALSE;
	} else if (x == op_exec_or) {
		op = ATHRILL_JIT_OR;
		use_imm = FALSE;
	} else if (x == op_exec_xor) {
		op = ATHRILL_JIT_XOR;
		use_imm = FALSE;
	} else if (x == op_exec_slli) {
		op = ATHRILL_JIT_SHL;
		imm &= CPU_CONFIG_XLEN - 1U;
	} else if (x == op_exec_srli) {
		op = ATHRILL_JIT_SHR;
		imm &= CPU_CONFIG_XLEN - 1U;
	} else if (x == op_exec_srai) {
		op = ATHRILL_JIT_SAR;
		imm &= CPU_CONFIG_XLEN - 1U;
	} else if (x == op_exec_sll) {
		op = ATHRILL_JIT_SHL;
		use_imm = FALSE;
	} else if (x == op_exec_srl) {
		op = ATHRILL_JIT_SHR;
		use_imm = FALSE;
	} else if (x == op_exec_sra) {
		op = ATHRILL_JIT_SAR;
		use_imm = FALSE;
#if CPU_CONFIG_XLEN == 64
	} else if (x == op_exec_slliw) {
		op = ATHRILL_JIT_SHL;
		imm &= 31;
		word = TRUE;
	} else if (x == op_exec_srliw) {
		op = ATHRILL_JIT_SHR;
		imm &= 31;
		word = TRUE;
	} else if (x == op_exec_sraiw) {
		op = ATHRILL_JIT_SAR;
		imm &= 31;
		word = TRUE;
	} else if (x == op_exec_sllw) {
		op = ATHRILL_JIT_SHL;
		use_imm = FALSE;
		word = TRUE;
	} else if (x == op_exec_srlw) {
		op = ATHRILL_JIT_SHR;
		use_imm = FALSE;
		word = TRUE;
	} else if (x == op_exec_sraw) {
		op = ATHRILL_JIT_SAR;
		use_imm = FALSE;
		word = TRUE;
#endif
	} else {
		return FALSE;
	}
	if (b == NULL) {
		return TRUE;
	}
#if CPU_CONFIG_XLEN == 64
	if (word) {
		athrill_jit_alu(b, op, RV_WORD, RV_X32(e->rs1), use_imm ? athrill_jit_imm(imm) : RV_X32(e->rs2));
		athrill_jit_movs(b, RV_X(e->rd), RV_WORD);
		return TRUE;
	}
#endif
	athrill_jit_alu(b, op, RV_X(e->rd), RV_X(e->rs1), use_imm ? athrill_jit_imm(imm) : RV_X(e->rs2));
	return TRUE;
}

/* Emits e natively; FALSE: not one of the native instructions. */
static std_bool riscv_jit_emit_native(AthrillJitBuilder *b, const RiscvDecodedInsn *e)
{
	RiscvDecodedExecutor x = e->execute;
	sint64 imm = (sint64)e->immediate;

	if ((x != op_exec_addi) && (x != op_exec_add) && (x != op_exec_sub) && (x != op_exec_mul)
	    && (x != op_exec_div) && (x != op_exec_divu) && (x != op_exec_rem) && (x != op_exec_remu)
#if CPU_CONFIG_XLEN == 64
	    && (x != op_exec_addiw) && (x != op_exec_addw) && (x != op_exec_subw)
#else
	    && (x != op_exec_mulh) && (x != op_exec_mulhsu) && (x != op_exec_mulhu)
#endif
	    && (x != op_exec_li) && (x != op_exec_lui) && (x != op_exec_auipc)
	    && (x != op_exec_mv) && (x != op_exec_discard)
	    && !riscv_jit_emit_logic_shift(NULL, e)) {
		return FALSE;
	}
	if ((e->rd == 0U) || (x == op_exec_discard)) {
		return TRUE;	/* a write to x0: nothing happens */
	}
	if (riscv_jit_emit_logic_shift(b, e)) {
		/* emitted */
	} else if (x == op_exec_mv) {
		athrill_jit_mov(b, RV_X(e->rd), RV_X(e->rs1));
	} else if (x == op_exec_auipc) {
		/* the pc is known when the block is translated */
		athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm((sint64)(RiscvReg)(e->pc + e->immediate)));
	} else if (x == op_exec_addi) {
		athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_X(e->rd), RV_X(e->rs1), athrill_jit_imm(imm));
	} else if (x == op_exec_add) {
		athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_X(e->rd), RV_X(e->rs1), RV_X(e->rs2));
	} else if (x == op_exec_sub) {
		athrill_jit_alu(b, ATHRILL_JIT_SUB, RV_X(e->rd), RV_X(e->rs1), RV_X(e->rs2));
	} else if (x == op_exec_mul) {
		athrill_jit_alu(b, ATHRILL_JIT_MUL, RV_X(e->rd), RV_X(e->rs1), RV_X(e->rs2));
	} else if (x == op_exec_div) {
		riscv_jit_emit_division(b, ATHRILL_JIT_DIVS, e);
	} else if (x == op_exec_divu) {
		riscv_jit_emit_division(b, ATHRILL_JIT_DIVU, e);
	} else if (x == op_exec_rem) {
		riscv_jit_emit_division(b, ATHRILL_JIT_REMS, e);
	} else if (x == op_exec_remu) {
		riscv_jit_emit_division(b, ATHRILL_JIT_REMU, e);
#if CPU_CONFIG_XLEN == 64
	} else if (x == op_exec_addiw) {
		/* RV64 W: the 32-bit result, sign-extended */
		athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_WORD, RV_X32(e->rs1), athrill_jit_imm(imm));
		athrill_jit_movs(b, RV_X(e->rd), RV_WORD);
	} else if (x == op_exec_addw) {
		athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_WORD, RV_X32(e->rs1), RV_X32(e->rs2));
		athrill_jit_movs(b, RV_X(e->rd), RV_WORD);
	} else if (x == op_exec_subw) {
		athrill_jit_alu(b, ATHRILL_JIT_SUB, RV_WORD, RV_X32(e->rs1), RV_X32(e->rs2));
		athrill_jit_movs(b, RV_X(e->rd), RV_WORD);
#else
	} else if ((x == op_exec_mulh) || (x == op_exec_mulhsu) || (x == op_exec_mulhu)) {
		if (x == op_exec_mulhu) {
			athrill_jit_mov(b, RV_T0, RV_X(e->rs1));
		} else {
			athrill_jit_movs(b, RV_T0, RV_X(e->rs1));
		}
		if (x == op_exec_mulh) {
			athrill_jit_movs(b, RV_T1, RV_X(e->rs2));
		} else {
			athrill_jit_mov(b, RV_T1, RV_X(e->rs2));
		}
		athrill_jit_alu(b, ATHRILL_JIT_MUL, RV_T0, RV_T0, RV_T1);
		athrill_jit_alu(b, ATHRILL_JIT_SHR, RV_T0, RV_T0, athrill_jit_imm(32));
		athrill_jit_mov(b, RV_X(e->rd), RV_T0);
#endif
	} else {
		/* li, lui: the decoded immediate */
		athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm(imm));
	}
	return TRUE;
}

/*
 * The integer loads and stores and flw/fsw: size, sign extension, store,
 * float. FALSE: not one.
 */
static std_bool riscv_jit_memory_kind(RiscvDecodedExecutor x, uint8 *size, std_bool *sign_extend, std_bool *store,
				      std_bool *fp)
{
	*sign_extend = FALSE;
	*store = FALSE;
	*fp = FALSE;
#if CPU_CONFIG_XLEN == 64
	if (x == op_exec_flw) {
		*size = 4U;
		*fp = TRUE;
	} else if (x == op_exec_fsw) {
		*size = 4U;
		*store = TRUE;
		*fp = TRUE;
	} else
#endif
	if (x == op_exec_lb) {
		*size = 1U;
		*sign_extend = TRUE;
	} else if (x == op_exec_lh) {
		*size = 2U;
		*sign_extend = TRUE;
	} else if (x == op_exec_lw) {
		*size = 4U;
		*sign_extend = TRUE;
#if CPU_CONFIG_XLEN == 64
	} else if (x == op_exec_ld) {
		*size = 8U;
#endif
	} else if (x == op_exec_lbu) {
		*size = 1U;
	} else if (x == op_exec_lhu) {
		*size = 2U;
#if CPU_CONFIG_XLEN == 64
	} else if (x == op_exec_lwu) {
		*size = 4U;
#endif
	} else if (x == op_exec_sb) {
		*size = 1U;
		*store = TRUE;
	} else if (x == op_exec_sh) {
		*size = 2U;
		*store = TRUE;
	} else if (x == op_exec_sw) {
		*size = 4U;
		*store = TRUE;
#if CPU_CONFIG_XLEN == 64
	} else if (x == op_exec_sd) {
		*size = 8U;
		*store = TRUE;
#endif
	} else {
		return FALSE;
	}
	return TRUE;
}

#if CPU_CONFIG_XLEN == 64
static uint32 riscv_jit_size_index(uint8 size)
{
	if (size == 1U) {
		return 0U;
	}
	if (size == 2U) {
		return 1U;
	}
	if (size == 4U) {
		return 2U;
	}
	return 3U;
}

#endif
/*
 * A load or store with a direct path and the C path. RV32 looks up the
 * page on each access. RV64 Erbium uses the window at the start of the run:
 *
 *   t0 = addr = x[rs1] + imm
 *   if (addr - lo) >= limit -> C path          (outside the window, or PMP)
 *   store: if (addr - code_lo) < code_span -> C path   (may hit decoded code)
 *   direct: x[rd] = host[addr] / host[addr] = x[rs2]
 *
 * The direct path is what op_exec_memory_direct() + op_exec_memory_read()
 * / _write() do for an access inside the window that PMP allows (Erbium
 * mode: any alignment), with no fault and no device access, so the block
 * goes on as execute_block() does. The C path is a called instruction,
 * placed after the block's end (riscv_jit_emit_c_paths()) so that the
 * direct paths run straight through.
 * A load to x0 stays called so it can still trap or access a device.
 */
typedef struct {
	AthrillJitLabel *start;
	AthrillJitLabel *resume;
	const RiscvDecodedInsn *entry;
	uint32 pending;
	std_bool last;
	std_bool taken;	/* a taken branch's exit (riscv_jit_emit_branch()), not a call */
	uint64 target;
} RiscvJitCPath;

static std_bool riscv_jit_emit_memory(AthrillJitBuilder *b, const RiscvDecodedInsn *e, uint32 pending, std_bool last,
				      RiscvJitCPath *c_path)
{
	uint8 size;
	std_bool sign_extend;
	std_bool store;
	std_bool fp;
#if CPU_CONFIG_XLEN == 64
	uint32 k;

	if (!CPU_CONFIG_ERBIUM_COMPAT) {
		return FALSE;
	}
#endif
	if (!riscv_jit_memory_kind(e->execute, &size, &sign_extend, &store, &fp)) {
		return FALSE;
	}
	if (!store && !fp && (e->rd == 0U)) {
		return FALSE;	/* f0 is a register like any other */
	}
	c_path->start = athrill_jit_label_new(b);
	c_path->resume = athrill_jit_label_new(b);
	c_path->entry = e;
	c_path->pending = pending;
	c_path->last = last;
	c_path->taken = FALSE;
	c_path->target = 0U;

#if CPU_CONFIG_XLEN == 32
	AthrillJitTable table = {
		.entries = store ? offsetof(TargetCoreType, jit_memory.write) : offsetof(TargetCoreType, jit_memory.read),
		.address_shift = RISCV_DECODE_PAGE_SHIFT - RV_ENTRY_SHIFT,
		.offset_mask = (RISCV_JIT_PAGE_COUNT - 1U) * sizeof(RiscvJitPage),
		.tag = offsetof(RiscvJitPage, tag),
		.bias = offsetof(RiscvJitPage, bias),
		.compared = ~(uint64)RV_PAGE_MASK,
		.maximum = RV_PAGE_SIZE - size,
	};
	if (!CPU_CONFIG_MISALIGNED_DATA) {
		table.compared |= size - 1U;
	}
	/* Wrap the sum to XLEN before using it as a host address offset. */
	AthrillJitOperand address = athrill_jit_temp(0U, 4);
	athrill_jit_alu(b, ATHRILL_JIT_ADD, address, RV_X(e->rs1), athrill_jit_imm(e->immediate));
	athrill_jit_mov(b, RV_T0, address);
	athrill_jit_look_up(b, RV_T1, RV_T0, &table, c_path->start);
	if (store) {
		athrill_jit_store_host(b, RV_X(e->rs2), RV_T0, RV_T1, size);
	} else {
		athrill_jit_load_host(b, RV_T1, RV_T0, RV_T1, size, sign_extend);
		athrill_jit_mov(b, RV_X(e->rd), RV_T1);
	}
#else
	k = riscv_jit_size_index(size);
	if (fp) {
		/* the FPU off (mstatus.FS = 0): the C path (an illegal instruction) */
		athrill_jit_alu(b, ATHRILL_JIT_AND, RV_T1, RV_MSTATUS, athrill_jit_imm((sint64)RISCV_JIT_MSTATUS_FS));
		athrill_jit_jump_if(b, ATHRILL_JIT_EQ, RV_T1, athrill_jit_imm(0), c_path->start);
	}
	athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_T0, RV_X(e->rs1), athrill_jit_imm((sint64)e->immediate));
	athrill_jit_alu(b, ATHRILL_JIT_SUB, RV_T1, RV_T0, RV_CTX64(lo));
	if (store && fp) {
		/* fsw: the low 32 bits of f[rs2], as op_exec_fsw() */
		athrill_jit_jump_if(b, ATHRILL_JIT_GEU, RV_T1, RV_CTX64(write_limit[k]), c_path->start);
		athrill_jit_alu(b, ATHRILL_JIT_SUB, RV_T1, RV_T0, RV_CTX64(code_lo));
		athrill_jit_jump_if(b, ATHRILL_JIT_LTU, RV_T1, RV_CTX64(code_span), c_path->start);
		athrill_jit_store_host(b, RV_F(e->rs2), RV_T0, RV_CTX64(bias), size);
	} else if (fp) {
		/* flw: f[rd] = the 32 bits NaN-boxed, the FPU state dirty (fp_write()) */
		athrill_jit_jump_if(b, ATHRILL_JIT_GEU, RV_T1, RV_CTX64(read_limit[k]), c_path->start);
		athrill_jit_load_host(b, RV_T1, RV_T0, RV_CTX64(bias), size, FALSE);
		athrill_jit_alu(b, ATHRILL_JIT_OR, RV_F(e->rd), RV_T1, athrill_jit_imm((sint64)0xffffffff00000000ULL));
		athrill_jit_alu(b, ATHRILL_JIT_OR, RV_MSTATUS, RV_MSTATUS, athrill_jit_imm((sint64)RISCV_JIT_MSTATUS_FS));
	} else if (store) {
		athrill_jit_jump_if(b, ATHRILL_JIT_GEU, RV_T1, RV_CTX64(write_limit[k]), c_path->start);
		athrill_jit_alu(b, ATHRILL_JIT_SUB, RV_T1, RV_T0, RV_CTX64(code_lo));
		athrill_jit_jump_if(b, ATHRILL_JIT_LTU, RV_T1, RV_CTX64(code_span), c_path->start);
		athrill_jit_store_host(b, RV_X(e->rs2), RV_T0, RV_CTX64(bias), size);
	} else {
		athrill_jit_jump_if(b, ATHRILL_JIT_GEU, RV_T1, RV_CTX64(read_limit[k]), c_path->start);
		athrill_jit_load_host(b, RV_X(e->rd), RV_T0, RV_CTX64(bias), size, sign_extend);
	}
#endif
	athrill_jit_label_place(b, c_path->resume);
	return TRUE;
}

/*
 * An exit to a known pc, with pc and clock written: a chain exit, so that
 * the block that starts at pc can follow without a return to C
 * (jit_execute_block() links it). The idle pc is never chained to: the
 * idle-function check runs before it, in C.
 */
static void riscv_jit_exit_to(AthrillJitBuilder *b, uint64 pc)
{
	AthrillAddrType idle_pc = athrill_idle_spin_halt_idle_pc();

	if ((idle_pc != 0U) && (pc == idle_pc)) {
		athrill_jit_exit(b);
		return;
	}
	athrill_jit_chain_exit(b, RV_CTX64(chain_slot), pc);
}

/*
 * The C paths, after the block's end. Clocks: the call adds the pending
 * clocks; when the block goes on, they are taken off again, as the direct
 * path has not added them yet (pending keeps counting for both paths).
 * The last instruction's C path ends the block: its pc and clock are the
 * instruction's.
 */
static void riscv_jit_emit_c_paths(struct RiscvJitState *jit, AthrillJitBuilder *b,
	const RiscvJitCPath *c_paths, uint32 count)
{
	uint32 i;

	for (i = 0U; i < count; i++) {
		athrill_jit_label_place(b, c_paths[i].start);
		if (c_paths[i].taken) {
			/* a taken branch: the block ends at the target */
#ifdef ATHRILL_JIT_DIFF_TEST
			athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_abs(&jit->test_taken_branches, 8),
				athrill_jit_abs(&jit->test_taken_branches, 8), athrill_jit_imm(1));
#endif
			athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_abs(jit->clock, 8),
					athrill_jit_abs(jit->clock, 8), athrill_jit_imm((sint64)c_paths[i].pending * jit->period));
			athrill_jit_mov(b, RV_PC, athrill_jit_imm((sint64)c_paths[i].target));
			riscv_jit_exit_to(b, c_paths[i].target);
			continue;
		}
		athrill_jit_mov(b, RV_PENDING, athrill_jit_imm((sint64)c_paths[i].pending * jit->period));
		athrill_jit_call(b, riscv_jit_call_insn, c_paths[i].entry);
		if (c_paths[i].last) {
			athrill_jit_exit(b);
			continue;
		}
		athrill_jit_exit_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0));
		athrill_jit_alu(b, ATHRILL_JIT_SUB, athrill_jit_abs(jit->clock, 8), athrill_jit_abs(jit->clock, 8),
				athrill_jit_imm((sint64)c_paths[i].pending * jit->period));
		athrill_jit_jump(b, c_paths[i].resume);
	}
}

/*
 * Conditional branches (op_exec_branch.c). Not taken, the block goes on;
 * taken, it ends with the pc at the target (as execute_block() ends when
 * the pc is off the next entry), through an exit placed after the block's
 * end. The target is known at translation. Stay called: a misaligned
 * target (it traps) and a branch to itself (the idle and spin-halt checks
 * after the instruction need the C path).
 */
static std_bool riscv_jit_emit_branch(AthrillJitBuilder *b, const RiscvDecodedInsn *e, uint32 pending,
				      RiscvJitCPath *taken)
{
	RiscvDecodedExecutor x = e->execute;
	RiscvReg target = e->pc + e->immediate;
	AthrillJitCond cond;

	if (x == op_exec_beq) {
		cond = ATHRILL_JIT_EQ;
	} else if (x == op_exec_bne) {
		cond = ATHRILL_JIT_NE;
	} else if (x == op_exec_blt) {
		cond = ATHRILL_JIT_LTS;
	} else if (x == op_exec_bge) {
		cond = ATHRILL_JIT_GES;
	} else if (x == op_exec_bltu) {
		cond = ATHRILL_JIT_LTU;
	} else if (x == op_exec_bgeu) {
		cond = ATHRILL_JIT_GEU;
	} else {
		return FALSE;
	}
	if (((target & 1U) != 0U) || (target == e->pc)) {
		return FALSE;
	}
	taken->start = athrill_jit_label_new(b);
	taken->resume = NULL;
	taken->entry = e;
	taken->pending = pending;
	taken->last = FALSE;
	taken->taken = TRUE;
	taken->target = target;
	athrill_jit_jump_if(b, cond, RV_X(e->rs1), RV_X(e->rs2), taken->start);
	return TRUE;
}

/*
 * jal and jalr, the last instruction of a block: x[rd] = the next pc, the
 * pc = the target. *pc_written: the epilogue must not set the pc again.
 * jal: the target is known; a misaligned one (it traps) or a jump to itself
 * (idle and spin-halt checks) stays called. jalr: the target is cleared of
 * bit 0, so it cannot be misaligned; a jump to itself goes to the C path,
 * which runs the whole instruction again (nothing is written before it).
 */
static std_bool riscv_jit_emit_jump(AthrillJitBuilder *b, const RiscvDecodedInsn *e, uint32 pending,
				    RiscvJitCPath *c_path, std_bool *pc_written, std_bool *known, uint64 *next_pc)
{
	RiscvReg next = e->pc + e->length;
	RiscvReg target;
	AthrillJitOperand address = athrill_jit_temp(0U, sizeof(RiscvReg));

	if (e->execute == op_exec_jal) {
		target = e->pc + e->immediate;
		if (((target & 1U) != 0U) || (target == e->pc)) {
			return FALSE;
		}
		if (e->rd != 0U) {
			athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm((sint64)next));
		}
		athrill_jit_mov(b, RV_PC, athrill_jit_imm((sint64)target));
		*pc_written = TRUE;
		*next_pc = target;
		return TRUE;
	}
	if (e->execute != op_exec_jalr) {
		return FALSE;
	}
	c_path->start = athrill_jit_label_new(b);
	c_path->resume = NULL;
	c_path->entry = e;
	c_path->pending = pending;
	c_path->last = TRUE;
	c_path->taken = FALSE;
	c_path->target = 0U;
	athrill_jit_alu(b, ATHRILL_JIT_ADD, address, RV_X(e->rs1), athrill_jit_imm((sint64)e->immediate));
	athrill_jit_alu(b, ATHRILL_JIT_AND, address, address, athrill_jit_imm(-2));
#if CPU_CONFIG_XLEN == 32
	/* The self-jump check and indirect table use 64-bit addresses. */
	athrill_jit_mov(b, RV_T0, address);
#endif
	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, RV_T0, athrill_jit_imm((sint64)e->pc), c_path->start);
	if (e->rd != 0U) {
		athrill_jit_mov(b, RV_X(e->rd), athrill_jit_imm((sint64)next));
	}
	athrill_jit_mov(b, RV_PC, RV_T0);
	*pc_written = TRUE;
	*known = FALSE;	/* the target is only known at run time */
	return TRUE;
}

#if CPU_CONFIG_XLEN == 64
static inline std_bool riscv_jit_window_unchanged(const struct RiscvJitState *jit, const TargetCoreType *core)
{
	const RiscvJitWindowKey *key = &jit->window_key;

	return jit->window_known && (key->core == core) && (key->valid == core->memory_window.valid)
	       && (key->start == core->memory_window.start) && (key->data == core->memory_window.data)
	       && (key->pmp_epoch == core->pmp_epoch) && (key->privilege == core->reg.privilege)
	       && (key->decode_lo == core->decode_lo) && (key->decode_hi == core->decode_hi);
}

/* Works out ctx's window fields again (they stay in ctx between runs). */
static void riscv_jit_window(struct RiscvJitState *jit, TargetCoreType *core)
{
	RiscvJitCtx *ctx = &jit->ctx;
	RiscvMemoryWindow *window = &core->memory_window;
	uint64 size;
	uint64 width;
	uint32 k;

	for (k = 0U; k < 4U; k++) {
		ctx->read_limit[k] = 0U;
		ctx->write_limit[k] = 0U;
	}
	ctx->lo = 0U;
	ctx->bias = 0U;
	if (window->valid) {
		/* brings the window's PMP answers up to date (as the next access would) */
		(void)op_exec_memory_direct(core, window->start, 1U, CpuMemoryAccess_READ);
		size = window->end - window->start;
		ctx->lo = window->start;
		ctx->bias = (uint64)(uintptr_t)window->data - window->start;
		for (k = 0U; k < 4U; k++) {
			width = 1ULL << k;
			if (size < width) {
				continue;
			}
			if (window->pmp_read) {
				ctx->read_limit[k] = size - width + 1U;
			}
			if (window->pmp_write) {
				ctx->write_limit[k] = size - width + 1U;
			}
		}
	}
	/*
	 * A store of up to 8 bytes at addr overwrites instructions starting in
	 * [addr - 3, addr + 7]: it may hit decoded code when that meets
	 * [decode_lo, decode_hi). No decode page: no store can.
	 */
	if (core->decode_hi == 0U) {
		ctx->code_lo = 0U;
		ctx->code_span = 0U;
	} else {
		ctx->code_lo = (core->decode_lo >= 7U) ? core->decode_lo - 7U : 0U;
		ctx->code_span = core->decode_hi + 3U - ctx->code_lo;
	}
	jit->window_key.core = core;
	jit->window_key.valid = window->valid;
	jit->window_key.start = window->start;
	jit->window_key.data = window->data;
	jit->window_key.pmp_epoch = core->pmp_epoch;
	jit->window_key.privilege = core->reg.privilege;
	jit->window_key.decode_lo = core->decode_lo;
	jit->window_key.decode_hi = core->decode_hi;
	jit->window_known = TRUE;
}

#endif
static void riscv_jit_flush_clock(struct RiscvJitState *jit, AthrillJitBuilder *b, uint32 *pending)
{
	if (*pending == 0U) {
		return;
	}
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_abs(jit->clock, 8), athrill_jit_abs(jit->clock, 8),
			athrill_jit_imm((sint64)*pending * jit->period));
	*pending = 0U;
}

static AthrillJitCode *riscv_jit_translate(struct RiscvJitState *jit, const RiscvDecodedInsn *first, uint64 length)
{
	AthrillJitBuilder *b = athrill_jit_builder_create_in(jit->domain);
	const RiscvDecodedInsn *e = first;
	AthrillAddrType idle_pc = athrill_idle_spin_halt_idle_pc();
	uint32 pending = 0U;
	std_bool last_native = FALSE;
	RiscvJitCPath c_paths[RISCV_BLOCK_MAX_LENGTH];
	uint32 c_path_count = 0U;
	std_bool pc_written = FALSE;
	std_bool next_known = TRUE;
	uint64 next_pc = 0U;
	uint64 i;

	if (b == NULL) {
		return NULL;
	}
	/* entry check: a chained run stops before a block that would go over its budget */
	athrill_jit_alu(b, ATHRILL_JIT_ADD, RV_T0, athrill_jit_done(), athrill_jit_imm((sint64)length));
	athrill_jit_exit_if(b, ATHRILL_JIT_GTU, RV_T0, RV_CTX64(budget));
	for (i = 0U; i < length; i++) {
		std_bool last = (i + 1U == length);

		if ((idle_pc != 0U) && (e->pc == idle_pc)) {
			athrill_jit_mov(b, RV_PENDING, athrill_jit_imm((sint64)pending * jit->period));
			pending = 0U;
			athrill_jit_call(b, riscv_jit_call_idle_ready, e);
			athrill_jit_exit_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0));
		}
		athrill_jit_count(b, 1U);
		pending++;
		if (riscv_jit_emit_memory(b, e, pending, last, &c_paths[c_path_count])) {
			c_path_count++;
			jit->insns_native++;
			last_native = TRUE;
		} else if (riscv_jit_emit_branch(b, e, pending, &c_paths[c_path_count])) {
			c_path_count++;
			jit->insns_native++;
			last_native = TRUE;
		} else if (last && riscv_jit_emit_jump(b, e, pending, &c_paths[c_path_count], &pc_written, &next_known,
						     &next_pc)) {
			if (e->execute == op_exec_jalr) {
				c_path_count++;
			}
			jit->insns_native++;
			last_native = TRUE;
		} else if (riscv_jit_emit_native(b, e)) {
			jit->insns_native++;
			last_native = TRUE;
		} else {
			athrill_jit_mov(b, RV_PENDING, athrill_jit_imm((sint64)pending * jit->period));
			pending = 0U;
			if ((e->instruction & 0x7fU) == 0x73U) {
				athrill_jit_mov(b, RV_CTX64(counted), athrill_jit_done());
				athrill_jit_call(b, riscv_jit_call_system, e);
			} else {
				athrill_jit_call(b, riscv_jit_call_insn, e);
			}
			if (!last) {
				athrill_jit_exit_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0));
			}
			jit->insns_called++;
			last_native = FALSE;
		}
		if (!last) {
			e += e->length >> 1U;
		}
	}
	if (last_native) {
		riscv_jit_flush_clock(jit, b, &pending);
		if (!pc_written) {
			next_pc = (RiscvReg)(e->pc + e->length);
			athrill_jit_mov(b, RV_PC, athrill_jit_imm((sint64)next_pc));
		}
		if (next_known) {
			riscv_jit_exit_to(b, next_pc);
		} else {
			/* jalr: the target (t0) through the core's table; not found, report it */
			athrill_jit_chain_indirect(b, RV_T0);
			athrill_jit_mov(b, RV_CTX64(indirect_miss), athrill_jit_imm(1));
		}
	}
	if (c_path_count != 0U) {
		athrill_jit_exit(b);
		riscv_jit_emit_c_paths(jit, b, c_paths, c_path_count);
	}
	return athrill_jit_builder_finish(b);
}

/* Clocks from one instruction to the next. */
static inline uint32 riscv_jit_period(const CpuType *cpu)
{
#if CPU_CONFIG_ESP32C3
	return (uint32)cpu->target_state.device.clocks_per_instruction;
#else
	(void)cpu;
	return 1U;
#endif
}

/* A block without translated code. */
static uint64 riscv_jit_interpret(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 budget, uint64 *clock)
{
	return execute_block_body(cpu, core, id, budget, clock, riscv_jit_period(cpu));
}

/* execute_block_body() with the block's code from the JIT (same result). */
uint64 jit_execute_block(CpuType *cpu, TargetCoreType *core, CoreIdType id, uint64 budget, uint64 *clock)
{
	uint64 pc = core->reg.pc;
	RiscvDecodePage *page;
	RiscvDecodedInsn *entry;
	uint64 length;
	uint64 generation;
	const AthrillJitCode *code;
	AthrillJitCode *fresh;
	struct RiscvJitState *jit = cpu->target_state.jit;
	RiscvJitCtx *ctx = &jit->ctx;
	uint32 period = riscv_jit_period(cpu);
	uint64 limit;	/* the instructions that start within budget */
	uint64 done;

#ifdef ATHRILL_JIT_DIFF_TEST
	if (!jit->enabled) {
		return riscv_jit_interpret(cpu, core, id, budget, clock);
	}
#endif
	if (jit->clock == NULL) {
		jit->clock = clock;
	}
	if (clock != jit->clock) {
		return riscv_jit_interpret(cpu, core, id, budget, clock);
	}
	if ((core->pmp_epoch != jit->link_pmp_epoch) || (core->reg.privilege != jit->link_privilege) ||
	    (period != jit->period)) {
		/* links skip the fetch checks made under the mode they were made in, and lead to code of its period */
		riscv_jit_code_changed();
		jit->link_pmp_epoch = core->pmp_epoch;
		jit->link_privilege = core->reg.privilege;
		jit->period = period;
	}
	if (intc_interrupt_takeable(core)) {
		return 0U;
	}
	page = riscv_decode_page(core, pc);
	if (page == NULL) {
		return 0U;
	}
	entry = riscv_decode_page_entry(page, pc);
	if (!decode_cache_hit(core, entry, pc)) {
		return 0U;
	}
	if ((entry->block_length == 0U) || (entry->block_generation != page->generation)) {
		(void)build_block(core, page, entry);
	}
	length = entry->block_length;
	if (length == 0U) {
		return 0U;
	}
	if (budget == 0U) {
		return 0U;
	}
	limit = 1U + (budget - 1U) / period;
	if ((length > limit) || (length < jit->min_length)) {
		return riscv_jit_interpret(cpu, core, id, budget, clock);
	}
	generation = ((uint64)period << 40) | ((uint64)page->generation << 8) | (uint64)entry->block_length;
	/*
	 * The entry holds its block's code. An entry without it (new, refilled,
	 * or its page re-created after being replaced in the decode directory)
	 * is translated again: the cache only owns the code, as a page that was
	 * away may come back with its generation restarted.
	 */
	code = NULL;
	if ((entry->jit_code != NULL) && (entry->jit_generation == generation) && (entry->jit_epoch == jit->epoch)) {
		code = (const AthrillJitCode *)entry->jit_code;
	}
	if (code == NULL) {
		fresh = riscv_jit_translate(jit, entry, length);
		if (fresh == NULL) {
			jit->translate_failures++;
			return riscv_jit_interpret(cpu, core, id, budget, clock);
		}
		athrill_jit_cache_insert(jit->cache, pc, (uint32)core->reg.privilege, generation, fresh);
		jit->pending_slot = NULL;	/* the insert may have freed the block it belongs to */
		jit->pending_indirect = FALSE;
		{
			AthrillJitCacheStats st;

			athrill_jit_cache_get_stats(jit->cache, &st);
			if (st.flushes + 1U != jit->epoch) {
				jit->epoch = st.flushes + 1U;	/* every entry's jit_code is gone */
			}
		}
		code = fresh;
		if (!jit->dumped && (length >= 8U) && (getenv("RISCV_JIT_DUMP") != NULL)) {
			/* one block's host code, for disassembly */
			FILE *f = fopen(getenv("RISCV_JIT_DUMP"), "wb");

			if (f != NULL) {
				(void)fwrite(athrill_jit_code_entry(code), 1U, athrill_jit_code_size(code), f);
				(void)fclose(f);
				fprintf(stderr, "INFO: JIT dumped block pc=0x%" PRIx64 " length=%" PRIu64 " bytes=%u\n",
					pc, length, athrill_jit_code_size(code));
			}
			jit->dumped = TRUE;
		}
	}
	entry->jit_code = code;
	entry->jit_generation = generation;
	entry->jit_epoch = jit->epoch;
	/* the run before ended at an unlinked exit to this pc: link it here */
	if ((jit->pending_slot != NULL) && (athrill_jit_chain_tag(jit->pending_slot) == pc)) {
		athrill_jit_chain_link(jit->pending_slot, code);
	}
	jit->pending_slot = NULL;
	/* the run before ended at a jalr to this pc that the table did not have */
	if (jit->pending_indirect && (pc != athrill_idle_spin_halt_idle_pc())) {
		athrill_jit_chain_indirect_set(pc, code);
	}
	jit->pending_indirect = FALSE;
	core->end_block = 0U;
	ctx->trapped = 0U;
	ctx->counted = 0U;
	ctx->clock = clock;
	ctx->pending = 0U;
	ctx->id = id;
#if CPU_CONFIG_XLEN == 64
	ctx->word = 0U;
	if (!riscv_jit_window_unchanged(jit, core)) {
		riscv_jit_window(jit, core);
	}
#endif
	ctx->budget = limit;
	ctx->chain_slot = 0U;
	ctx->indirect_miss = 0U;
#if CPU_CONFIG_XLEN == 32
	/* PMP uses only the epoch and privilege. SYSTEM ends the block without
	 * chaining, and a memory trap sets access_fault and exits the run. */
	if (core->jit_memory.pmp_epoch != core->pmp_epoch ||
	    core->jit_memory.privilege != core->reg.privilege) {
		riscv_jit_memory_clear(core);
	}
	riscv_begin_count_rv32(core);
#endif
	/* The first instruction takes one clock here; the caller accounts for the wait after the last one. */
	*clock -= period - 1U;
	done = athrill_jit_code_run(code, core, ctx);
	if (done == 0U) {
		*clock += period - 1U;
	}
	jit->pending_slot = (AthrillJitChainSlot *)(uintptr_t)ctx->chain_slot;
	jit->pending_indirect = (ctx->indirect_miss != 0U);
	jit->blocks_run++;
	jit->insns_run += done;
	jit->block_length_sum += length;
	jit->run_length[(done <= RISCV_BLOCK_MAX_LENGTH) ? done : RISCV_BLOCK_MAX_LENGTH]++;
	if (ctx->counted == 0U) {
		riscv_jit_count(core, done, done - ctx->trapped);
	}
	cpu->cores[id].elaps += done;
	return done;
}

#ifdef ATHRILL_JIT_DIFF_TEST
/* Narrow control/observation surface for test/jit_diff_test.c only. */
void riscv_jit_test_set_enabled(std_bool enabled)
{
	struct RiscvJitState *jit = virtual_cpu.target_state.jit;

	if (enabled && (jit == NULL)) {
		jit = riscv_jit_create();
		virtual_cpu.target_state.jit = jit;
	}
	if (jit != NULL) {
		jit->enabled = enabled;
		jit->min_length = 1U;
#if CPU_CONFIG_XLEN == 64
		jit->window_known = FALSE;
#endif
		riscv_jit_code_changed();	/* no chain link carries over between runs */
	}
}

void riscv_jit_test_get_counters(uint64 *blocks, uint64 *native, uint64 *called, uint64 *runtime_calls,
	uint64 *taken_branches, uint32 *links, std_bool *pending_link)
{
	const struct RiscvJitState *jit = virtual_cpu.target_state.jit;

	*blocks = jit ? jit->blocks_run : 0U;
	*native = jit ? jit->insns_native : 0U;
	*called = jit ? jit->insns_called : 0U;
	*runtime_calls = jit ? jit->test_calls : 0U;
	*taken_branches = jit ? jit->test_taken_branches : 0U;
	*links = jit ? athrill_jit_state_links(jit->domain) : 0U;
	*pending_link = (jit != NULL) && (jit->pending_slot != NULL);
}
#endif
