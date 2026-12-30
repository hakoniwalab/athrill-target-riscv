#pragma STDC FENV_ACCESS ON

#include "op_exec_fpu_internal.h"

#include <math.h>
#include <stdint.h>

#include "cpu_config.h"
#include "pmp.h"

int op_exec_fmv_x_w(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	uint32 bits;

	if (!fp_enabled(core)) {
		return fp_illegal(core, decoded);
	}
	bits = (uint32)core->reg.f[decoded->rs1];
	if (decoded->rd != 0U) {
		core->reg.x[decoded->rd] = op_exec_sign_extend(bits, 32U);
	}
	return op_exec_advance(core, decoded);
}

int op_exec_fmv_w_x(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	if (!fp_enabled(core)) {
		return fp_illegal(core, decoded);
	}
	fp_write(core, decoded->rd, (uint32)core->reg.x[decoded->rs1]);
	return op_exec_advance(core, decoded);
}

/*
 * Rounds a binary32 value to an integer, with neither the host's rounding mode
 * (an earlier instruction may have changed it) nor its math library's functions for it. A double
 * holds the value and every step here exactly. No branch depends on the
 * fraction or the sign: a host cannot predict those.
 */
static double round_integer(double value, uint32 rm)
{
	sint32 whole;
	sint32 odd;
	double rest;

	if (fabs(value) >= 0x1p23) {	/* no fraction bits; infinity too */
		return value;
	}
	whole = (sint32)value;	/* towards zero, so the rest has the value's sign */
	rest = value - (double)whole;
	odd = whole & 1;
	switch (rm) {
	case 1U:	/* RTZ */
		break;
	case 2U:	/* RDN */
		whole -= (rest < 0.0);
		break;
	case 3U:	/* RUP */
		whole += (rest > 0.0);
		break;
	case 0U:	/* RNE: ties to even */
		whole += (rest > 0.5) | ((rest == 0.5) & odd);
		whole -= (rest < -0.5) | ((rest == -0.5) & odd);
		break;
	default:	/* RMM: ties away from zero */
		whole += (rest >= 0.5);
		whole -= (rest <= -0.5);
		break;
	}
	return (double)whole;
}

static int fp_to_integer(
	TargetCoreType *core,
	const RiscvDecodedInsn *decoded,
	std_bool unsigned_value,
	std_bool long_value)
{
	uint32 bits;
	uint32 rm;
	double value;
	double rounded;
	double minimum;
	double upper_limit;
	uint64 result;

	if (!fp_enabled(core)) {
		return fp_illegal(core, decoded);
	}
	if (CPU_CONFIG_ERBIUM_COMPAT && long_value) {
		riscv_raise_exception(core, 30U, decoded->instruction);
		return RISCV_EXEC_TRAP;
	}
	rm = decoded->aux == 7U ? ((core->reg.fcsr >> 5U) & 7U) : decoded->aux;
	if (rm > 4U) {
		return fp_illegal(core, decoded);
	}
	bits = fp_read(core, decoded->rs1);
	value = bits_float(bits);
	minimum = unsigned_value ? 0.0 : (long_value ? -0x1p63 : -0x1p31);
	upper_limit = unsigned_value ? (long_value ? 0x1p64 : 0x1p32) :
		(long_value ? 0x1p63 : 0x1p31);
	if (is_nan_bits(bits)) {
		result = unsigned_value ? (long_value ? UINT64_MAX : UINT32_MAX) :
			(long_value ? INT64_MAX : INT32_MAX);
		core->reg.fcsr |= FFLAG_NV;
	}
	else {
		rounded = round_integer(value, rm);
		if (rounded < minimum) {
			result = unsigned_value ? 0U :
				(long_value ? (uint64)INT64_MIN : (uint64)INT32_MIN);
			core->reg.fcsr |= FFLAG_NV;
		}
		else if (rounded >= upper_limit) {
			result = unsigned_value ? (long_value ? UINT64_MAX : UINT32_MAX) :
				(long_value ? INT64_MAX : INT32_MAX);
			core->reg.fcsr |= FFLAG_NV;
		}
		else {
			result = unsigned_value ? (uint64)rounded : (uint64)(sint64)rounded;
			if (rounded != value) {
				core->reg.fcsr |= FFLAG_NX;
			}
		}
	}
	if (!long_value) {
		result = op_exec_sign_extend(result, 32U);
	}
	if (decoded->rd != 0U) {
		core->reg.x[decoded->rd] = result;
	}
	fp_dirty(core);
	return op_exec_advance(core, decoded);
}

int op_exec_fcvt_w_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_to_integer(core, decoded, FALSE, FALSE);
}

int op_exec_fcvt_wu_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_to_integer(core, decoded, TRUE, FALSE);
}

int op_exec_fcvt_l_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_to_integer(core, decoded, FALSE, TRUE);
}

int op_exec_fcvt_lu_s(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return fp_to_integer(core, decoded, TRUE, TRUE);
}

static int integer_to_fp(
	TargetCoreType *core,
	const RiscvDecodedInsn *decoded,
	std_bool unsigned_value,
	std_bool long_value)
{
	uint64 value;
	float result;
	uint32 bits;
	uint32 flags;
	uint64 magnitude;
	int rounding;

	rounding = set_rounding(core, decoded);
	if (!fp_enabled(core) || rounding < 0) {
		return fp_illegal(core, decoded);
	}
	if (CPU_CONFIG_ERBIUM_COMPAT && long_value) {
		riscv_raise_exception(core, 30U, decoded->instruction);
		return RISCV_EXEC_TRAP;
	}
	value = fp_host_begin_integer(core->reg.x[decoded->rs1]);
	if (unsigned_value && long_value) {
		result = (float)value;
	}
	else if (unsigned_value) {
		result = (float)(uint32)value;
	}
	else if (long_value) {
		result = (float)(sint64)value;
	}
	else {
		result = (float)(sint32)value;
	}
	flags = fp_host_end_conversion(&result);
	bits = float_bits(result);
	if (rounding == 4) {
		magnitude = long_value ? value : (uint32)value;
		if ((bits >> 31U) != 0U) {
			magnitude = long_value ? 0U - magnitude : (uint32)(0U - magnitude);
		}
		/*
		 * A midpoint between two floats has 25 significant bits, so a value
		 * of 54 bits or more with one of its lowest 11 bits set is none.
		 * All others are exact in double.
		 */
		if ((magnitude < (1ULL << 53U)) || ((magnitude & 0x7ffU) == 0U)) {
			bits = (bits & 0x80000000U) |
				rmm_adjust((double)magnitude, 0.0, bits & 0x7fffffffU);
		}
	}
	return fp_finish(core, decoded, bits, flags);
}

int op_exec_fcvt_s_w(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return integer_to_fp(core, decoded, FALSE, FALSE);
}

int op_exec_fcvt_s_wu(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return integer_to_fp(core, decoded, TRUE, FALSE);
}

int op_exec_fcvt_s_l(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return integer_to_fp(core, decoded, FALSE, TRUE);
}

int op_exec_fcvt_s_lu(TargetCoreType *core, const RiscvDecodedInsn *decoded)
{
	return integer_to_fp(core, decoded, TRUE, TRUE);
}
