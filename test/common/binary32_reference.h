#ifndef BINARY32_REFERENCE_H
#define BINARY32_REFERENCE_H
/*
 * Binary32 arithmetic of the RISC-V F extension in integers only, to compare
 * the simulator with: it depends on neither the host's floating point nor its
 * math library. The value being rounded is significand * 2^exponent, and
 * "sticky" says that a part below the significand's last bit was cut off.
 */
#include "std_types.h"
#include "op_exec_fpu_internal.h"

typedef unsigned __int128 RefWide;
typedef struct { uint32 bits; uint32 flags; } RefResult;
typedef struct { uint32 sign; sint32 exponent; RefWide significand; std_bool sticky; } RefValue;

static std_bool ref_is_infinity(uint32 bits) { return (bits & 0x7fffffffU) == 0x7f800000U; }
static std_bool ref_is_zero(uint32 bits) { return (bits & 0x7fffffffU) == 0U; }

static RefValue ref_unpack(uint32 bits)
{
	const uint32 exponent = (bits >> 23U) & 0xffU;
	RefValue value = { bits >> 31U, (exponent == 0U) ? -149 : (sint32)exponent - 150,
		(bits & 0x7fffffU) | ((exponent == 0U) ? 0U : 0x800000U), FALSE };

	return value;
}

static sint32 ref_width(RefWide value)
{
	sint32 width = 0;

	while (value != 0U) {
		value >>= 1U;
		width++;
	}
	return width;
}

/* The value in units of 2^unit, rounded; *inexact when that changes it. */
static RefWide ref_round_to(const RefValue *value, sint32 unit, uint8 rm, std_bool *inexact)
{
	const sint32 cut = unit - value->exponent;
	RefWide whole, rest, half;
	std_bool above_half, at_half, away;

	if (cut <= 0) {
		*inexact = value->sticky;	/* callers keep enough bits for this to be exact */
		return value->significand << -cut;
	}
	if (cut >= 127) {
		whole = 0U; above_half = FALSE; at_half = FALSE;
		*inexact = TRUE;
	}
	else {
		whole = value->significand >> cut;
		rest = value->significand - (whole << cut);
		half = (RefWide)1U << (cut - 1);
		*inexact = (rest != 0U) || value->sticky;
		above_half = (rest > half) || ((rest == half) && value->sticky);
		at_half = (rest == half) && !value->sticky;
	}
	switch (rm) {
	case 0U: away = above_half || (at_half && ((whole & 1U) != 0U)); break;
	case 1U: away = FALSE; break;
	case 2U: away = *inexact && (value->sign != 0U); break;
	case 3U: away = *inexact && (value->sign == 0U); break;
	default: away = above_half || at_half; break;
	}
	return whole + (away ? 1U : 0U);
}

/* A nonzero value to binary32. An underflow is judged after rounding. */
static RefResult ref_round(const RefValue *value, uint8 rm)
{
	const sint32 top = value->exponent + ref_width(value->significand) - 1;
	const sint32 unit = (top - 23 < -149) ? -149 : top - 23;
	const uint32 sign = value->sign << 31U;
	std_bool inexact, ignored;
	RefWide rounded = ref_round_to(value, unit, rm, &inexact);
	RefWide unbounded;
	RefResult result = { sign, inexact ? FFLAG_NX : 0U };

	unbounded = ref_round_to(value, top - 23, rm, &ignored);
	if (inexact && ((top - 23 + ref_width(unbounded) - 1) < -126)) {
		result.flags |= FFLAG_UF;
	}
	if (unit + ref_width(rounded) - 1 > 127) {
		const std_bool to_infinity = (rm == 0U) || (rm == 4U) ||
			((rm == 2U) && (value->sign != 0U)) || ((rm == 3U) && (value->sign == 0U));

		result.bits |= to_infinity ? 0x7f800000U : 0x7f7fffffU;
		result.flags = FFLAG_OF | FFLAG_NX;
		return result;
	}
	/* The hidden bit adds one to the exponent field. */
	result.bits |= ((uint32)(unit + 149) << 23U) + (uint32)rounded;
	return result;
}

static RefResult ref_nan(std_bool invalid)
{
	RefResult result = { CANONICAL_NAN, invalid ? FFLAG_NV : 0U };

	return result;
}

static RefResult ref_exact(uint32 bits)
{
	RefResult result = { bits, 0U };

	return result;
}

/* The exact sum of two finite values, in 127 bits and "sticky". */
static RefResult ref_sum(RefValue a, RefValue b, uint8 rm)
{
	RefValue sum;
	RefWide small;
	sint32 up, down;

	if ((a.significand == 0U) && (b.significand == 0U)) {
		return ref_exact(((a.sign == b.sign) ? a.sign : (uint32)(rm == 2U)) << 31U);
	}
	if ((a.significand == 0U) || ((b.significand != 0U) &&
		(b.exponent + ref_width(b.significand) > a.exponent + ref_width(a.significand)))) {
		RefValue other = a;

		a = b;
		b = other;
	}
	up = 120 - ref_width(a.significand);
	sum.sign = a.sign;
	sum.exponent = a.exponent - up;
	sum.significand = a.significand << up;
	sum.sticky = FALSE;
	small = b.significand;
	if (small != 0U) {
		down = sum.exponent - b.exponent;
		if (down <= 0) {
			small <<= -down;
		}
		else if (down >= 127) {
			small = 0U;
			sum.sticky = TRUE;
		}
		else {
			sum.sticky = (small & (((RefWide)1U << down) - 1U)) != 0U;
			small >>= down;
		}
	}
	if (a.sign == b.sign) {
		sum.significand += small;
	}
	else if (small > sum.significand) {
		sum.significand = small - sum.significand;	/* the same width, so nothing was cut */
		sum.sign = b.sign;
	}
	else {
		sum.significand -= small + (sum.sticky ? 1U : 0U);
	}
	if (sum.significand == 0U) {
		return ref_exact((uint32)(rm == 2U) << 31U);
	}
	return ref_round(&sum, rm);
}

/* left * right + addend */
static RefResult ref_fused(uint32 left, uint32 right, uint32 addend, uint8 rm)
{
	const uint32 sign = (left ^ right) >> 31U;
	const std_bool invalid = (ref_is_infinity(left) && ref_is_zero(right)) ||
		(ref_is_zero(left) && ref_is_infinity(right));
	RefValue a, b;

	if (is_nan_bits(left) || is_nan_bits(right) || is_nan_bits(addend) || invalid) {
		return ref_nan(invalid || is_snan_bits(left) || is_snan_bits(right) || is_snan_bits(addend));
	}
	if (ref_is_infinity(left) || ref_is_infinity(right)) {
		if (ref_is_infinity(addend) && ((addend >> 31U) != sign)) {
			return ref_nan(TRUE);
		}
		return ref_exact((sign << 31U) | 0x7f800000U);
	}
	if (ref_is_infinity(addend)) {
		return ref_exact(addend);
	}
	a = ref_unpack(left);
	b = ref_unpack(right);
	a.sign = sign;
	a.exponent += b.exponent;
	a.significand *= b.significand;
	return ref_sum(a, ref_unpack(addend), rm);
}

static RefResult ref_multiply(uint32 left, uint32 right, uint8 rm)
{
	/* Adding a zero of the product's sign changes nothing. */
	return ref_fused(left, right, (left ^ right) & 0x80000000U, rm);
}

static RefResult ref_divide(uint32 left, uint32 right, uint8 rm)
{
	const uint32 sign = (left ^ right) & 0x80000000U;
	RefValue a, b;
	RefWide remainder;
	sint32 up;
	RefResult result;

	if (is_nan_bits(left) || is_nan_bits(right)) {
		return ref_nan(is_snan_bits(left) || is_snan_bits(right));
	}
	if ((ref_is_infinity(left) && ref_is_infinity(right)) || (ref_is_zero(left) && ref_is_zero(right))) {
		return ref_nan(TRUE);
	}
	if (ref_is_infinity(left) || ref_is_zero(right)) {
		result.bits = sign | 0x7f800000U;
		result.flags = ref_is_infinity(left) ? 0U : FFLAG_DZ;
		return result;
	}
	if (ref_is_zero(left) || ref_is_infinity(right)) {
		return ref_exact(sign);
	}
	a = ref_unpack(left);
	b = ref_unpack(right);
	up = 120 - ref_width(a.significand);
	a.significand <<= up;
	remainder = a.significand % b.significand;
	a.significand /= b.significand;
	a.exponent -= up + b.exponent;
	a.sign = sign >> 31U;
	a.sticky = remainder != 0U;
	return ref_round(&a, rm);
}

static RefResult ref_square_root(uint32 bits, uint8 rm)
{
	RefValue value;
	RefWide root = 0U, bit;
	sint32 up;

	if (is_nan_bits(bits)) {
		return ref_nan(is_snan_bits(bits));
	}
	if (ref_is_zero(bits) || (bits == 0x7f800000U)) {
		return ref_exact(bits);
	}
	if ((bits >> 31U) != 0U) {
		return ref_nan(TRUE);
	}
	value = ref_unpack(bits);
	up = 100 - ref_width(value.significand);
	if (((value.exponent - up) & 1) != 0) {
		up++;
	}
	value.significand <<= up;
	value.exponent = (value.exponent - up) / 2;
	for (bit = (RefWide)1U << 60U; bit != 0U; bit >>= 1U) {
		if ((root + bit) * (root + bit) <= value.significand) {
			root += bit;
		}
	}
	value.sticky = root * root != value.significand;
	value.significand = root;
	return ref_round(&value, rm);
}

static RefResult ref_from_integer(std_bool negative, uint64 magnitude, uint8 rm)
{
	RefValue value = { negative ? 1U : 0U, 0, magnitude, FALSE };

	return (magnitude == 0U) ? ref_exact(0U) : ref_round(&value, rm);
}
#endif
