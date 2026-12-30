#pragma STDC FENV_ACCESS ON
#pragma STDC FP_CONTRACT OFF

#include "op_exec_fpu_internal.h"
#include "op_exec_memory.h"

#include <fenv.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "bus.h"
#include "cpu_config.h"
#include "pmp.h"
#include "riscv_decode.h"

/*
 * The common case without the host's exception flags (reading and
 * clearing them costs more than the operation): round to nearest even,
 * finite operands, and an exact result that is 0 or whose magnitude lies in
 * (2^-126, 2^127], so that no flag but inexact can be raised and the
 * result is a normal float or an exact zero. The result is the host's
 * float operation as on the other path; inexact is decided exactly in
 * double:
 *   + and -: TwoSum gives the exact sum as s + t (round to nearest);
 *   *: the product of two floats is exact in double;
 *   /: the quotient f is exact when f * right == left (exact in double).
 * FALSE: not the common case, the caller takes the path with host flags.
 */
#define FP_FAST_MIN_MAGNITUDE 0x1p-126
#define FP_FAST_MAX_MAGNITUDE 0x1p127

#ifdef ATHRILL_FPU_FAST_TEST
static std_bool fp_fast_test_disabled;
static uint64 fp_fast_test_hits;

void riscv_fpu_fast_test_set_disabled(std_bool disabled)
{
	fp_fast_test_disabled = disabled;
}

uint64 riscv_fpu_fast_test_hits(void)
{
	return fp_fast_test_hits;
}

#define FP_FAST_TEST_ALLOWED() (!fp_fast_test_disabled)
#define FP_FAST_TEST_HIT() (fp_fast_test_hits++)
#else
#define FP_FAST_TEST_ALLOWED() TRUE
#define FP_FAST_TEST_HIT() ((void)0)
#endif

static std_bool fp_fast_finite(float value)
{
	return isfinite(value);
}

static std_bool fp_fast_magnitude(double value)
{
	double magnitude = fabs(value);

	return (magnitude > FP_FAST_MIN_MAGNITUDE) && (magnitude <= FP_FAST_MAX_MAGNITUDE);
}

/* s + t = x + y exactly (round to nearest, no overflow). */
static void fp_two_sum(double x, double y, double *s, double *t)
{
	double sum = x + y;
	double y_part = sum - x;

	*s = sum;
	*t = (x - (sum - y_part)) + (y - y_part);
}

/*
 * The double next to s that has its last bit set, when the exact value is s
 * plus a remainder ("above": of positive sign) and s has it clear. Rounding
 * that value to float gives the same float and flags as rounding the exact
 * value, in every mode: 53 bits are more than two above the 24 of a float.
 */
static double fp_round_to_odd(double s, std_bool above)
{
	uint64 bits;

	memcpy(&bits, &s, sizeof(bits));
	if ((bits & 1U) == 0U) {
		bits += (above == (s > 0.0)) ? 1U : UINT64_MAX;
		memcpy(&s, &bits, sizeof(s));
	}
	return s;
}

/*
 * RISC-V judges an underflow after rounding, some hosts (Arm) before. They
 * differ only for a result rounded up to the smallest normal float: it is no
 * underflow when 24 bits without a limit of the exponent round up to it too.
 */
static uint32 fp_flags_after_rounding(uint32 flags, uint32 bits, double exact)
{
	float scaled;

	if (((flags & FFLAG_UF) != 0U) && ((bits & 0x7fffffffU) == 0x00800000U)) {
		scaled = (float)(exact * 0x1p64);
		if (fabsf(scaled) >= 0x1p-62f) {
			flags &= ~(uint32)FFLAG_UF;
		}
	}
	return flags;
}

static int fp_fast_finish(TargetCoreType *core, const RiscvDecodedInsn *decoded, float result, std_bool inexact)
{
	FP_FAST_TEST_HIT();
	if (inexact) {
		core->reg.fcsr |= FFLAG_NX;
	}
	fp_write(core, decoded->rd, float_bits(result));
	return op_exec_advance(core, decoded);
}

static std_bool fp_binary_fast(TargetCoreType *core, const RiscvDecodedInsn *decoded, char operation,
			       float left, float right, int *retired)
{
	float result;
	double s;
	double t;

	if (!fp_fast_finite(left) || !fp_fast_finite(right)) {
		return FALSE;
	}
	if ((operation == '+') || (operation == '-')) {
		fp_two_sum((double)left, (operation == '+') ? (double)right : -(double)right, &s, &t);
		if ((s != 0.0) && !fp_fast_magnitude(s)) {
			return FALSE;
		}
		result = (operation == '+') ? (left + right) : (left - right);
		*retired = fp_fast_finish(core, decoded, result, (s != (double)result) || (t != 0.0));
		return TRUE;
	}
	if (operation == '*') {
		s = (double)left * (double)right;
		if ((s != 0.0) && !fp_fast_magnitude(s)) {
			return FALSE;
		}
		result = left * right;
		*retired = fp_fast_finish(core, decoded, result, s != (double)result);
		return TRUE;
	}
	if (right == 0.0f) {
		return FALSE;	/* division by zero, 0 / 0 */
	}
	s = (double)left / (double)right;
	if ((s != 0.0) && !fp_fast_magnitude(s)) {
		return FALSE;
	}
	result = left / right;
	*retired = fp_fast_finish(core, decoded, result, ((double)result * (double)right) != (double)left);
	return TRUE;
}

static int fp_binary(
	TargetCoreType *core,
	const RiscvDecodedInsn *decoded,
	char operation)
{
	int retired;
	float left;
	float right;
	float result;
	double exact;
	uint32 bits;
	uint32 flags;
	int rounding;

	rounding = set_rounding(core, decoded);
	if (!fp_enabled(core) || rounding < 0) {
		return fp_illegal(core, decoded);
	}
	left = bits_float(fp_read(core, decoded->rs1));
	right = bits_float(fp_read(core, decoded->rs2));
	if ((rounding == 0) && FP_FAST_TEST_ALLOWED() &&
		fp_binary_fast(core, decoded, operation, left, right, &retired)) {
		return retired;
	}
	fp_host_begin(&left, &right);
	if (operation == '+') {
		result = left + right;
		flags = fp_host_end(&result, &left, &right);
		exact = (double)left + (double)right;
	}
	else if (operation == '-') {
		result = left - right;
		flags = fp_host_end(&result, &left, &right);
		exact = (double)left - (double)right;
	}
	else if (operation == '*') {
		result = left * right;
		flags = fp_host_end(&result, &left, &right);
		exact = (double)left * (double)right;
	}
	else {
		result = left / right;
		flags = fp_host_end(&result, &left, &right);
		exact = (double)left / (double)right;
	}
	bits = float_bits(result);
	flags = fp_flags_after_rounding(flags, bits, exact);
	/*
	 * In double, +, - and * of two floats are exact, and / is exact
	 * whenever the quotient is a float midpoint and cannot round onto one
	 * otherwise (53 >= 2 * 24 + 2 bits), so the low part is 0.
	 */
	return fp_finish(core, decoded, rounding == 4 ? rmm_adjust(exact, 0.0, bits) : bits, flags);
}

/*
 * left * right + addend as a double that rounds to the same float as the exact
 * value (fp_round_to_odd()), and the flags of the operation without underflow
 * and overflow, which come with the rounding to float. The product of two
 * floats is exact in double.
 */
static double fp_fused_exact(float left, float right, float addend, int rounding, uint32 *flags)
{
	double product;
	double sum;
	double s;
	double t;

	fp_host_begin(&left, &right);
	FP_HOST_PASS(float, addend);
	product = (double)left * (double)right;
	FP_HOST_PASS(double, product);
	sum = product + (double)addend;
	FP_HOST_PASS(double, sum);
	*flags = fp_host_flags();
	FP_HOST_PASS(double, sum);
	FP_HOST_PASS(double, product);
	if ((*flags & FFLAG_NX) == 0U) {
		return sum;
	}
	/* On which side of the sum the exact value is, by the host's mode */
	if ((rounding == 0) || (rounding == 4)) {
		fp_two_sum(product, (double)addend, &s, &t);
		return fp_round_to_odd(sum, t > 0.0);
	}
	return fp_round_to_odd(sum, (rounding == 2) || ((rounding == 1) && (sum > 0.0)));
}

/* A double to float in the host's mode; adds the flags. */
static float fp_host_to_float(double value, uint32 *flags)
{
	float result;

	fp_host_clear_flags();
	FP_HOST_PASS(double, value);
	result = (float)value;
	*flags |= fp_host_end_conversion(&result);
	return result;
}

/*
 * left * right + addend, rounded once: with the host's instruction where every
 * CPU has one, else through fp_fused_exact(). A library's fmaf() is not used:
 * some round twice.
 */
#if defined(FP_HOST_FUSED)
#elif defined(__aarch64__)
#define FP_HOST_FUSED 1
#else
#define FP_HOST_FUSED 0
#endif

static int fp_fused(
	TargetCoreType *core,
	const RiscvDecodedInsn *decoded,
	std_bool negate_product,
	std_bool negate_addend)
{
	float left;
	float right;
	float addend;
	float result;
	double exact;
	uint32 bits;
	uint32 flags;
	int rounding;

	rounding = set_rounding(core, decoded);
	if (!fp_enabled(core) || rounding < 0) {
		return fp_illegal(core, decoded);
	}
	left = bits_float(fp_read(core, decoded->rs1));
	right = bits_float(fp_read(core, decoded->rs2));
	addend = bits_float(fp_read(core, decoded->rs3));
	if (negate_product) {
		left = -left;
	}
	if (negate_addend) {
		addend = -addend;
	}
	if ((rounding == 0) && FP_FAST_TEST_ALLOWED() && fp_fast_finite(left) &&
		fp_fast_finite(right) && fp_fast_finite(addend)) {
		double s;
		double t;

		/* the common case (see fp_binary_fast()): the exact sum is s + t */
		fp_two_sum((double)left * (double)right, (double)addend, &s, &t);
		if ((s == 0.0) || fp_fast_magnitude(s)) {
			float rounded = FP_HOST_FUSED ? fmaf(left, right, addend) :
				(float)((t != 0.0) ? fp_round_to_odd(s, t > 0.0) : s);

			return fp_fast_finish(core, decoded, rounded, (s != (double)rounded) || (t != 0.0));
		}
	}
	if (FP_HOST_FUSED) {
		uint32 ignored;

		fp_host_begin(&left, &right);
		FP_HOST_PASS(float, addend);
		result = fmaf(left, right, addend);
		flags = fp_host_end(&result, &left, &right);
		bits = float_bits(result);
		if ((rounding != 4) && ((flags & FFLAG_UF) == 0U)) {
			return fp_finish(core, decoded, bits, flags);
		}
		exact = fp_fused_exact(left, right, addend, rounding, &ignored);
	}
	else {
		exact = fp_fused_exact(left, right, addend, rounding, &flags);
		bits = float_bits(fp_host_to_float(exact, &flags));
	}
	flags = fp_flags_after_rounding(flags, bits, exact);
	return fp_finish(core, decoded, rounding == 4 ? rmm_adjust(exact, 0.0, bits) : bits, flags);
}

int op_exec_flw(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	uint64 address = core->reg.x[decoded->rs1] + decoded->immediate;
	uint32 value;
	uint8 *pointer;

	if (!fp_enabled(core)) {
		return fp_illegal(core, decoded);
	}
	pointer = op_exec_memory_direct(core, address, 4U, CpuMemoryAccess_READ);
	if (pointer == NULL) {
		if (!riscv_pmp_check(core, address, 4U, CpuMemoryAccess_READ)) {
			return op_exec_memory_fault(core, address, 5U);
		}
		pointer = op_exec_memory_pointer(core, address, 4U, FALSE);
	}
	if (pointer != NULL) {
		value = (uint32)op_exec_memory_read(pointer, 4U);
	}
	else if (bus_get_data32(core->core_id, address, &value) != STD_E_OK) {
		return op_exec_memory_fault(core, address, 5U);
	}
	fp_write(core, decoded->rd, value);
	return op_exec_advance(core, decoded);
}

int op_exec_fsw(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	uint64 address = core->reg.x[decoded->rs1] + decoded->immediate;
	uint32 value;
	uint8 *pointer;

	if (!fp_enabled(core)) {
		return fp_illegal(core, decoded);
	}
	value = (uint32)core->reg.f[decoded->rs2];
	pointer = op_exec_memory_direct(core, address, 4U, CpuMemoryAccess_WRITE);
	if (pointer == NULL) {
		if (!riscv_pmp_check(core, address, 4U, CpuMemoryAccess_WRITE)) {
			return op_exec_memory_fault(core, address, 7U);
		}
		pointer = op_exec_memory_pointer(core, address, 4U, TRUE);
	}
	if (pointer != NULL) {
		op_exec_memory_write(pointer, 4U, value);
	}
	else if (bus_put_data32(core->core_id, address, value) != STD_E_OK) {
		return op_exec_memory_fault(core, address, 7U);
	}
	riscv_trace_store(core, address, 4U, value);
	riscv_decode_cache_invalidate(core, address, 4U);
	return op_exec_advance(core, decoded);
}

int op_exec_fmadd_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_fused(core, decoded, FALSE, FALSE);
}

int op_exec_fmsub_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_fused(core, decoded, FALSE, TRUE);
}

int op_exec_fnmsub_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_fused(core, decoded, TRUE, FALSE);
}

int op_exec_fnmadd_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_fused(core, decoded, TRUE, TRUE);
}

int op_exec_fadd_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_binary(core, decoded, '+');
}

int op_exec_fsub_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_binary(core, decoded, '-');
}

int op_exec_fmul_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_binary(core, decoded, '*');
}

int op_exec_fdiv_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	if (CPU_CONFIG_ERBIUM_COMPAT) {
		riscv_raise_exception(core, 30U, decoded->instruction);
		return RISCV_EXEC_TRAP;
	}
	return fp_binary(core, decoded, '/');
}

int op_exec_fsqrt_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	float value;
	float same;
	float result;
	uint32 bits;
	uint32 flags;
	int rounding;

	if (CPU_CONFIG_ERBIUM_COMPAT) {
		riscv_raise_exception(core, 30U, decoded->instruction);
		return RISCV_EXEC_TRAP;
	}
	rounding = set_rounding(core, decoded);
	if (!fp_enabled(core) || rounding < 0) {
		return fp_illegal(core, decoded);
	}
	bits = fp_read(core, decoded->rs1);
	if (is_nan_bits(bits) || (bits > 0x80000000U)) {	/* NaN, or below zero */
		flags = (is_nan_bits(bits) && !is_snan_bits(bits)) ? 0U : FFLAG_NV;
		return fp_finish(core, decoded, CANONICAL_NAN, flags);
	}
	value = bits_float(bits);
	same = value;
	fp_host_begin(&value, &same);
	result = sqrtf(value);
	flags = fp_host_end(&result, &value, &same);
	bits = float_bits(result);
	return fp_finish(core, decoded, rounding == 4 ?
		rmm_adjust(sqrt((double)value), 0.0, bits) : bits, flags);
}
