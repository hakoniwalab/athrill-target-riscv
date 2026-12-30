#ifndef ATHRILL_RISCV_OP_EXEC_FPU_INTERNAL_H
#define ATHRILL_RISCV_OP_EXEC_FPU_INTERNAL_H

#include "op_exec.h"

#define FFLAG_NX 1U
#define FFLAG_UF 2U
#define FFLAG_OF 4U
#define FFLAG_DZ 8U
#define FFLAG_NV 16U
#define FFLAG_INPUT_DENORM 0x80000000U
#define CANONICAL_NAN 0x7fc00000U

uint32 float_bits(float value);
float bits_float(uint32 bits);
std_bool is_nan_bits(uint32 bits);
std_bool is_snan_bits(uint32 bits);
int fp_illegal(TargetCoreType *core, const RiscvDecodedInsn *decoded);
std_bool fp_enabled(TargetCoreType *core);
void fp_dirty(TargetCoreType *core);
uint32 fp_read(TargetCoreType *core, uint8 reg);
void fp_write(TargetCoreType *core, uint8 reg, uint32 bits);
int set_rounding(TargetCoreType *core, const RiscvDecodedInsn *decoded);
/* flags: what fp_host_end() gave. */
int fp_finish(TargetCoreType *core, const RiscvDecodedInsn *decoded, uint32 bits, uint32 flags);
uint32 rmm_adjust(double exact_high, double exact_low, uint32 rounded_bits);

/*
 * The host's floating-point exception flags as fflags bits. On AArch64 they
 * are the FPSR's cumulative bits, read and written directly (the libm calls
 * cost more than the operation); elsewhere <fenv.h>. Only the functions below
 * use these two: a compiler may move a calculation across them.
 */
#if defined(__aarch64__)
#define FP_HOST_FPSR_FLAGS 0x9fULL	/* IOC DZC OFC UFC IXC, IDC */

static inline void fp_host_clear_flags(void)
{
	uint64 fpsr;

	__asm__ volatile("mrs %0, fpsr" : "=r"(fpsr) : : "memory");
	fpsr &= ~FP_HOST_FPSR_FLAGS;
	__asm__ volatile("msr fpsr, %0" : : "r"(fpsr) : "memory");
}

static inline uint32 fp_host_flags(void)
{
	uint64 fpsr;
	uint32 flags = 0U;

	__asm__ volatile("mrs %0, fpsr" : "=r"(fpsr) : : "memory");
	if ((fpsr & 0x10U) != 0U) {	/* IXC */
		flags |= FFLAG_NX;
	}
	if ((fpsr & 0x08U) != 0U) {	/* UFC */
		flags |= FFLAG_UF;
	}
	if ((fpsr & 0x04U) != 0U) {	/* OFC */
		flags |= FFLAG_OF;
	}
	if ((fpsr & 0x02U) != 0U) {	/* DZC */
		flags |= FFLAG_DZ;
	}
	if ((fpsr & 0x01U) != 0U) {	/* IOC */
		flags |= FFLAG_NV;
	}
	return flags;
}
#else
#include <fenv.h>

static inline void fp_host_clear_flags(void)
{
	feclearexcept(FE_ALL_EXCEPT);
}

static inline uint32 fp_host_flags(void)
{
	int exceptions = fetestexcept(FE_ALL_EXCEPT);
	uint32 flags = 0U;

	if ((exceptions & FE_INEXACT) != 0) {
		flags |= FFLAG_NX;
	}
	if ((exceptions & FE_UNDERFLOW) != 0) {
		flags |= FFLAG_UF;
	}
	if ((exceptions & FE_OVERFLOW) != 0) {
		flags |= FFLAG_OF;
	}
	if ((exceptions & FE_DIVBYZERO) != 0) {
		flags |= FFLAG_DZ;
	}
	if ((exceptions & FE_INVALID) != 0) {
		flags |= FFLAG_NV;
	}
	return flags;
}
#endif

/*
 * The entrance and the exit of a calculation on the host whose flags count.
 * Compilers take a calculation for free of side effects (GCC ignores "#pragma
 * STDC FENV_ACCESS"), so they may move it before the clearing or after the
 * reading of the flags, and another one in between.
 *
 * Every value goes through FP_HOST_PASS(): no instruction, but the compiler
 * must take the value for a new one, made at this point. So a calculation with
 * the values of fp_host_begin() comes after the clearing (and after the
 * setting of the rounding mode), one whose result goes into fp_host_end()
 * comes before the reading, and one with the values after that comes later.
 */
#if !defined(__GNUC__)
#define FP_HOST_PASS(type, value) do { volatile type passed = (value); (value) = passed; } while (0)
#elif defined(__aarch64__)
#define FP_HOST_PASS(type, value) __asm__ volatile("" : "+w"(value) : : "memory")
#elif defined(__SSE2__)
#define FP_HOST_PASS(type, value) __asm__ volatile("" : "+x"(value) : : "memory")
#else
#define FP_HOST_PASS(type, value) __asm__ volatile("" : "+m"(value) : : "memory")
#endif

static inline void fp_host_begin(float *left, float *right)
{
	fp_host_clear_flags();
	FP_HOST_PASS(float, *left);
	FP_HOST_PASS(float, *right);
}

static inline uint32 fp_host_end(float *result, float *left, float *right)
{
	uint32 flags;

	FP_HOST_PASS(float, *result);
	flags = fp_host_flags();
	FP_HOST_PASS(float, *left);
	FP_HOST_PASS(float, *right);
	return flags;
}

/* The same for a conversion from an integer. */
static inline uint64 fp_host_begin_integer(uint64 value)
{
	fp_host_clear_flags();
#if defined(__GNUC__)
	__asm__ volatile("" : "+r"(value) : : "memory");
#else
	FP_HOST_PASS(uint64, value);
#endif
	return value;
}

static inline uint32 fp_host_end_conversion(float *result)
{
	FP_HOST_PASS(float, *result);
	return fp_host_flags();
}

#endif
