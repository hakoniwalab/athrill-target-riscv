#include <stdio.h>
#include <string.h>

#include "riscv_decode.h"
#include "riscv_encoding.h"

typedef struct {
	uint32 instruction;
	const char *mnemonic;
	uint8 rd;
	uint8 rs1;
	uint8 rs2;
	RiscvReg immediate;
} DecodeExpectation;

static RiscvReg reference_sign_extend(RiscvReg value, uint32 width)
{
	uint32 shift = CPU_CONFIG_XLEN - width;

	return (RiscvReg)((RiscvSreg)(value << shift) >> shift);
}

static RiscvReg reference_immediate(uint32 instruction)
{
	uint32 opcode = instruction & 127U;
	RiscvReg value;

	if ((opcode == 0x03U) || (opcode == 0x13U) ||
	    (opcode == 0x1bU) || (opcode == 0x67U)) {
		return reference_sign_extend(instruction >> 20U, 12U);
	}
	if (opcode == 0x23U) {
		value = ((instruction >> 25U) << 5U);
		value |= (instruction >> 7U) & 31U;
		return reference_sign_extend(value, 12U);
	}
	if (opcode == 0x63U) {
		value = ((RiscvReg)instruction >> 31U) << 12U;
		value |= ((instruction >> 7U) & 1U) << 11U;
		value |= ((instruction >> 25U) & 63U) << 5U;
		value |= ((instruction >> 8U) & 15U) << 1U;
		return reference_sign_extend(value, 13U);
	}
	if ((opcode == 0x17U) || (opcode == 0x37U)) {
		return reference_sign_extend(instruction & 0xfffff000U, 32U);
	}
	if (opcode == 0x6fU) {
		value = ((RiscvReg)instruction >> 31U) << 20U;
		value |= instruction & 0x000ff000U;
		value |= ((instruction >> 20U) & 1U) << 11U;
		value |= ((instruction >> 21U) & 1023U) << 1U;
		return reference_sign_extend(value, 21U);
	}
	return 0U;
}

static int check_instruction(const DecodeExpectation *expected)
{
	RiscvDecodedInsn decoded;
	const RiscvDispatchEntry *entry;

	entry = riscv_decode(expected->instruction);
	if (entry == 0) {
		printf("0x%08x: illegal\n", expected->instruction);
		return 1;
	}
	if (strcmp(entry->mnemonic, expected->mnemonic) != 0) {
		printf("0x%08x: expected %s, got %s\n",
		       expected->instruction, expected->mnemonic, entry->mnemonic);
		return 1;
	}
	if (!riscv_decode_fill(0x40000238U, expected->instruction, 4U,
	                       &decoded)) {
		return 1;
	}
	if ((decoded.rd != expected->rd) || (decoded.rs1 != expected->rs1) ||
	    (decoded.rs2 != expected->rs2) ||
	    (decoded.immediate != expected->immediate) ||
	    (decoded.immediate != reference_immediate(expected->instruction))) {
		printf("0x%08x: fields %u/%u/%u/0x%llx\n",
		       expected->instruction, decoded.rd, decoded.rs1, decoded.rs2,
		       (unsigned long long)decoded.immediate);
		return 1;
	}
	if (decoded.execute != entry->execute) {
		printf("0x%08x: wrong handler\n", expected->instruction);
		return 1;
	}
	return 0;
}

#if CPU_CONFIG_XLEN == 32
static int check_rv32(void)
{
	static const uint32 illegal[] = {
		MATCH_LD, MATCH_SD, MATCH_LWU, MATCH_ADDIW, MATCH_SLLIW,
		MATCH_SRLIW, MATCH_SRAIW, MATCH_ADDW, MATCH_SUBW, MATCH_SLLW,
		MATCH_SRLW, MATCH_SRAW, MATCH_MULW, MATCH_DIVW, MATCH_DIVUW,
		MATCH_REMW, MATCH_REMUW,
		MATCH_FLW, MATCH_FSW, MATCH_FMADD_S, MATCH_FMSUB_S,
		MATCH_FNMSUB_S, MATCH_FNMADD_S, MATCH_FADD_S, MATCH_FSUB_S,
		MATCH_FMUL_S, MATCH_FDIV_S, MATCH_FSQRT_S, MATCH_FSGNJ_S,
		MATCH_FSGNJN_S, MATCH_FSGNJX_S, MATCH_FMIN_S, MATCH_FMAX_S,
		MATCH_FCVT_W_S, MATCH_FCVT_WU_S, MATCH_FMV_X_W, MATCH_FEQ_S,
		MATCH_FLT_S, MATCH_FLE_S, MATCH_FCLASS_S, MATCH_FCVT_S_W,
		MATCH_FCVT_S_WU, MATCH_FMV_W_X, MATCH_FCVT_L_S,
		MATCH_FCVT_LU_S, MATCH_FCVT_S_L, MATCH_FCVT_S_LU,
		0x02011093U, 0x02015093U, 0x42015093U
	};
	static const uint16 illegal_compressed[] = {
		/* These RV64 loads and stores encode floating-point operations on RV32. */
		0x6000U, 0xe000U, 0x6082U, 0xe006U,
		0x9c01U, 0x9c21U, 0x1082U, 0x9001U, 0x9401U,
		0x0000U, 0x4002U, 0x6101U, 0x6181U, 0x8002U
	};
	static const struct {
		uint16 instruction;
		uint32 expanded;
	} compressed[] = {
		/* c.jal shares its encoding with RV64 c.addiw. */
		{0x2001U, 0x000000efU},
		{0x3ffdU, 0xfffff0efU},
		{0x20b1U, 0x04c000efU},
		{0x00feU, 0x01f09093U},
		{0x807dU, 0x01f45413U},
		{0x847dU, 0x41f45413U},
		/* HINTs with rd = x0 or a zero shift. */
		{0x0005U, 0x00100013U},
		{0x4005U, 0x00100013U},
		{0x6005U, 0x00001037U},
		{0x8006U, 0x00100033U},
		{0x9006U, 0x00100033U},
		{0x0006U, 0x00101013U},
		{0x0082U, 0x00009093U},
		{0x8001U, 0x00045413U},
		{0x8401U, 0x40045413U}
	};
	uint32 expanded;
	uint32 index;

	for (index = 0U; index < sizeof(illegal) / sizeof(illegal[0]); index++) {
		if (riscv_decode(illegal[index]) != NULL) {
			printf("0x%08x: expected illegal\n", illegal[index]);
			return 1;
		}
	}
	for (index = 0U; index < sizeof(illegal_compressed) / sizeof(illegal_compressed[0]); index++) {
		if (riscv_expand_compressed(illegal_compressed[index], &expanded)) {
			printf("0x%04x: expected illegal\n", illegal_compressed[index]);
			return 1;
		}
	}
	for (index = 0U; index < sizeof(compressed) / sizeof(compressed[0]); index++) {
		if (!riscv_expand_compressed(compressed[index].instruction, &expanded) ||
		    expanded != compressed[index].expanded || riscv_decode(expanded) == NULL) {
			printf("0x%04x: expected expansion 0x%08x\n",
			       compressed[index].instruction, compressed[index].expanded);
			return 1;
		}
	}
	return 0;
}
#endif

int main(void)
{
	static const DecodeExpectation expectations[] = {
#if CPU_CONFIG_XLEN == 32
		{0x003100b3U, "add", 1U, 2U, 3U, 0U},
		{0x023100b3U, "mul", 1U, 2U, 3U, 0U},
		{0x023140b3U, "div", 1U, 2U, 3U, 0U},
		{0xfff10093U, "addi", 1U, 2U, 31U, ~0U},
		{0x01f11093U, "slli", 1U, 2U, 31U, 31U},
		{0x01f15093U, "srli", 1U, 2U, 31U, 31U},
		{0x41f15093U, "srai", 1U, 2U, 31U, 0x41fU},
		{0x00312023U, "sw", 0U, 2U, 3U, 0U},
		{0x00310463U, "beq", 8U, 2U, 3U, 8U},
		{0x800000b7U, "lui", 1U, 0U, 0U, 0x80000000U},
		{0x008000efU, "jal", 1U, 0U, 8U, 8U},
		{0x300110f3U, "csrrw", 1U, 2U, 0U, 0U},
		{0x0000000fU, "fence", 0U, 0U, 0U, 0U},
		{0x0000100fU, "fence.i", 0U, 0U, 0U, 0U},
		{0x00000073U, "ecall", 0U, 0U, 0U, 0U},
		{0x00100073U, "ebreak", 0U, 0U, 1U, 0U},
		{0x30200073U, "mret", 0U, 0U, 2U, 0U},
		{0x10500073U, "wfi", 0U, 0U, 5U, 0U},
#endif
		{0x00072783U, "lw", 15U, 14U, 0U, 0U},
		{0x0027f793U, "andi", 15U, 15U, 2U, 2U},
		{0xfe079ce3U, "bne", 25U, 15U, 0U, ~(RiscvReg)7U},
		{0xfef72c23U, "sw", 24U, 14U, 15U, ~(RiscvReg)7U},
		{0xfffff297U, "auipc", 5U, 31U, 31U, ~(RiscvReg)4095U},
		{0xff9ff06fU, "jal", 0U, 31U, 25U, ~(RiscvReg)7U}
	};
#if CPU_CONFIG_XLEN == 32
	const uint64 expected_hash = 0x9b8b167700b68a03ULL;
#else
	const uint64 expected_hash = 0x9f85332ebf3e7a53ULL;
#endif
	uint32 index;
	uint64 compressed_hash = 1469598103934665603ULL;

	for (index = 0U; index <
	     (uint32)(sizeof(expectations) / sizeof(expectations[0])); index++) {
		if (check_instruction(&expectations[index]) != 0) {
			return 1;
		}
	}
#if CPU_CONFIG_XLEN == 32
	if (check_rv32() != 0) {
		return 1;
	}
#endif
	for (index = 0U; index < 65536U; index++) {
		uint32 expanded = 0U;
		std_bool valid = riscv_expand_compressed((uint16)index, &expanded);

		compressed_hash ^= (uint64)valid;
		compressed_hash *= 1099511628211ULL;
		compressed_hash ^= expanded;
		compressed_hash *= 1099511628211ULL;
	}
	/*
	 * Pin all 65536 halfwords for each width. Check changes against
	 * objdump with test/crosscheck_decoder.py before updating the hash.
	 */
	if (compressed_hash != expected_hash) {
		printf("compressed expansion hash: %016llx\n",
		       (unsigned long long)compressed_hash);
		return 2;
	}
	return 0;
}
