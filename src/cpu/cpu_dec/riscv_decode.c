#include "riscv_decode.h"
#ifdef ATHRILL_ENABLE_JIT
#include "riscv_jit.h"
#endif
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>

#define RISCV_OPCODE_COUNT 128U
#define RISCV_FUNCT3_COUNT 8U

/* All harts use the same instruction table. Publish its index once. */
static pthread_once_t decode_once = PTHREAD_ONCE_INIT;
static sint16 decode_heads[RISCV_OPCODE_COUNT][RISCV_FUNCT3_COUNT];
static sint16 decode_links[128];
static atomic_bool decode_initialized;

static RiscvReg sign_extend(RiscvReg value, uint32 width)
{
	uint32 shift = CPU_CONFIG_XLEN - width;

	return (RiscvReg)((RiscvSreg)(value << shift) >> shift);
}

static uint32 compressed_register(
	uint16 instruction,
	const RiscvCompressedRegister *recipe)
{
	uint32 mask;
	uint32 value;

	if (recipe->kind == RISCV_COMPRESSED_REGISTER_NONE) {
		return 0U;
	}
	if (recipe->kind == RISCV_COMPRESSED_REGISTER_FIXED) {
		return recipe->value;
	}
	mask = (1U << recipe->width) - 1U;
	value = ((uint32)instruction >> recipe->value) & mask;
	if (recipe->kind == RISCV_COMPRESSED_REGISTER_PRIME) {
		value += 8U;
	}
	return value;
}

static uint32 encode_compressed_immediate(uint32 value, uint8 kind)
{
	switch (kind) {
	case RISCV_IMMEDIATE_I:
		return (value & 0xfffU) << 20U;
	case RISCV_IMMEDIATE_S:
		return ((value & 0xfe0U) << 20U) |
			((value & 0x1fU) << 7U);
	case RISCV_IMMEDIATE_B:
		return ((value & 0x1000U) << 19U) |
			((value & 0x7e0U) << 20U) |
			((value & 0x1eU) << 7U) |
			((value & 0x800U) >> 4U);
	case RISCV_IMMEDIATE_U:
		return value & 0xfffff000U;
	case RISCV_IMMEDIATE_J:
		return ((value & 0x100000U) << 11U) |
			(value & 0xff000U) |
			((value & 0x800U) << 9U) |
			((value & 0x7feU) << 20U);
	default:
		return 0U;
	}
}

std_bool riscv_expand_compressed(uint16 instruction, uint32 *expanded)
{
	const RiscvCompressedEntry *entry;
	uint32 immediate;
	uint32 index;
	uint32 limit;
	uint32 mask;
	uint32 rd;
	uint32 rs1;
	uint32 rs2;
	uint32 slice;

	index = (((uint32)instruction >> 13U) << 2U) | (instruction & 3U);
	limit = riscv_compressed_ranges[index][0] +
		riscv_compressed_ranges[index][1];
	index = riscv_compressed_ranges[index][0];
	for (; index < limit; index++) {
		entry = &riscv_compressed_table[index];
		if ((instruction & entry->mask) != entry->match) {
			continue;
		}
		immediate = 0U;
		for (slice = 0U; slice < entry->slice_count; slice++) {
			mask = (1U << entry->slices[slice].width) - 1U;
			immediate |= (((uint32)instruction >>
				entry->slices[slice].source) & mask) <<
				entry->slices[slice].destination;
		}
		if (((entry->invalid & RISCV_COMPRESSED_INVALID_IMMEDIATE) != 0U) &&
			(immediate == 0U)) {
			return FALSE;
		}
		if ((entry->immediate_width != 0U) &&
			((immediate & (1U << (entry->immediate_width - 1U))) != 0U)) {
			immediate |= ~((1U << entry->immediate_width) - 1U);
		}
		rd = compressed_register(instruction, &entry->registers[0]);
		rs1 = compressed_register(instruction, &entry->registers[1]);
		rs2 = compressed_register(instruction, &entry->registers[2]);
		if (((entry->invalid & RISCV_COMPRESSED_INVALID_RD_ZERO) != 0U) &&
			(rd == 0U)) {
			return FALSE;
		}
		if (((entry->invalid & RISCV_COMPRESSED_INVALID_RD_X2) != 0U) &&
			(rd == 2U)) {
			return FALSE;
		}
		if (((entry->invalid & RISCV_COMPRESSED_INVALID_RS1_ZERO) != 0U) &&
			(rs1 == 0U)) {
			return FALSE;
		}
		if (((entry->invalid & RISCV_COMPRESSED_INVALID_RS2_ZERO) != 0U) &&
			(rs2 == 0U)) {
			return FALSE;
		}
		*expanded = entry->base | (rd << 7U) | (rs1 << 15U) |
			(rs2 << 20U) |
			encode_compressed_immediate(immediate, entry->immediate_kind);
		return TRUE;
	}
	return FALSE;
}

static RiscvReg decode_immediate(uint32 instruction, uint8 kind)
{
	RiscvReg value;

	switch (kind) {
	case RISCV_IMMEDIATE_I:
		value = instruction >> 20U;
		return sign_extend(value, 12U);
	case RISCV_IMMEDIATE_S:
		value = ((instruction >> 25U) << 5U);
		value |= (instruction >> 7U) & 31U;
		return sign_extend(value, 12U);
	case RISCV_IMMEDIATE_B:
		value = ((RiscvReg)instruction >> 31U) << 12U;
		value |= ((instruction >> 7U) & 1U) << 11U;
		value |= ((instruction >> 25U) & 63U) << 5U;
		value |= ((instruction >> 8U) & 15U) << 1U;
		return sign_extend(value, 13U);
	case RISCV_IMMEDIATE_U:
		value = instruction & 0xfffff000U;
		return sign_extend(value, 32U);
	case RISCV_IMMEDIATE_J:
		value = ((RiscvReg)instruction >> 31U) << 20U;
		value |= instruction & 0x000ff000U;
		value |= ((instruction >> 20U) & 1U) << 11U;
		value |= ((instruction >> 21U) & 1023U) << 1U;
		return sign_extend(value, 21U);
	default:
		return 0U;
	}
}

static void build_decode_index(void)
{
	uint32 opcode;
	uint32 funct3;
	uint32 index;
	const RiscvDispatchEntry *entry;

	for (opcode = 0U; opcode < RISCV_OPCODE_COUNT; opcode++) {
		for (funct3 = 0U; funct3 < RISCV_FUNCT3_COUNT; funct3++) {
			decode_heads[opcode][funct3] = -1;
		}
	}
	for (index = 0U; index < riscv_instruction_table_count; index++) {
		entry = &riscv_instruction_table[index];
		opcode = entry->match & 127U;
		if ((entry->mask & 0x7000U) == 0U) {
			for (funct3 = 0U; funct3 < RISCV_FUNCT3_COUNT; funct3++) {
				decode_heads[opcode][funct3] = (sint16)(-2 - index);
			}
		}
		else {
			funct3 = (entry->match >> 12U) & 7U;
			decode_links[index] = decode_heads[opcode][funct3];
			decode_heads[opcode][funct3] = (sint16)index;
		}
	}
	atomic_store_explicit(&decode_initialized, 1, memory_order_release);
}

void riscv_decode_init(void)
{
	pthread_once(&decode_once, build_decode_index);
}

const RiscvDispatchEntry *riscv_decode(uint32 instruction)
{
	sint16 index;
	uint32 direct_index;
	uint32 scan;
	uint32 opcode = instruction & 127U;
	const RiscvDispatchEntry *entry;

	if (!atomic_load_explicit(&decode_initialized, memory_order_acquire)) {
		riscv_decode_init();
	}
	/* OP-FP and the four fused opcodes contain several encodings whose rm
	 * field is variable.  They cannot share the integer decoder's funct3
	 * direct slot, so select them by their generated masks. */
	if ((opcode == 0x53U) || (opcode == 0x43U) || (opcode == 0x47U) ||
		(opcode == 0x4bU) || (opcode == 0x4fU)) {
		for (scan = 0U; scan < riscv_instruction_table_count; scan++) {
			entry = &riscv_instruction_table[scan];
			if ((instruction & entry->mask) == entry->match) {
				return entry;
			}
		}
		return 0;
	}
	index = decode_heads[instruction & 127U][(instruction >> 12U) & 7U];
	if (index <= -2) {
		direct_index = (uint32)(-2 - index);
		entry = &riscv_instruction_table[direct_index];
		if ((instruction & entry->mask) == entry->match) {
			return entry;
		}
		return 0;
	}
	while (index >= 0) {
		entry = &riscv_instruction_table[index];
		if ((instruction & entry->mask) == entry->match) {
			return entry;
		}
		index = decode_links[index];
	}
	return 0;
}

static void select_specialisation(RiscvDecodedInsn *decoded)
{
	if (decoded->execute != op_exec_addi) {
		return;
	}
	if (decoded->rd == 0U) {
		decoded->execute = op_exec_discard;
	}
	else if (decoded->rs1 == 0U) {
		decoded->execute = op_exec_li;
	}
	else if (decoded->immediate == 0U) {
		decoded->execute = op_exec_mv;
	}
}

std_bool riscv_decode_fill(
	uint64 pc,
	uint32 instruction,
	uint8 length,
	RiscvDecodedInsn *decoded)
{
	const RiscvDispatchEntry *entry = riscv_decode(instruction);

	if (entry == 0) {
		return FALSE;
	}
	decoded->pc = pc;
	decoded->instruction = instruction;
	decoded->length = length;
#if CPU_CONFIG_ESP32C3
	decoded->span = length;
#endif
	decoded->rd = (uint8)((instruction >> 7U) & 31U);
	decoded->rs1 = (uint8)((instruction >> 15U) & 31U);
	decoded->rs2 = (uint8)((instruction >> 20U) & 31U);
	decoded->rs3 = (uint8)((instruction >> 27U) & 31U);
	decoded->aux = (uint8)((instruction >> 12U) & 7U);
	decoded->immediate = decode_immediate(instruction, entry->immediate_kind);
	decoded->execute = entry->execute;
	select_specialisation(decoded);
	decoded->block_length = 0U;
	decoded->valid = 1U;
	return TRUE;
}

RiscvDecodedInsn *riscv_decode_slot(TargetCoreType *core, uint64 pc)
{
	uint64 base = pc & ~((1ULL << RISCV_DECODE_PAGE_SHIFT) - 1U);
	RiscvDecodePage **slot = &core->decode_pages[riscv_decode_page_index(pc)];

	if ((*slot == NULL) || ((*slot)->base != base)) {
#ifdef ATHRILL_ENABLE_JIT
		if (*slot != NULL) {
			riscv_jit_code_changed();	/* the page's code leaves the decode cache */
		}
#endif
		free(*slot);
		*slot = calloc(1U, sizeof(RiscvDecodePage));
		if (*slot == NULL) {
			return NULL;
		}
		(*slot)->base = base;
#if defined(ATHRILL_ENABLE_JIT) && CPU_CONFIG_XLEN == 32
		riscv_jit_page_decoded(core, base);
#endif
		if ((core->decode_hi == 0U) || (base < core->decode_lo)) {
			core->decode_lo = base;
		}
		if (base + (1ULL << RISCV_DECODE_PAGE_SHIFT) > core->decode_hi) {
			core->decode_hi = base + (1ULL << RISCV_DECODE_PAGE_SHIFT);
		}
	}
	return &(*slot)->entries[(pc & ((1ULL << RISCV_DECODE_PAGE_SHIFT) - 1U)) >> 1U];
}

void riscv_decode_cache_clear(TargetCoreType *core)
{
	uint32 index;

	for (index = 0U; index < RISCV_DECODE_DIRECTORY_SIZE; index++) {
		free(core->decode_pages[index]);
		core->decode_pages[index] = NULL;
	}
	core->decode_lo = 0U;
	core->decode_hi = 0U;
#ifdef ATHRILL_ENABLE_JIT
	riscv_jit_code_changed();
#endif
}

/* A store that overwrites code on the page the core is running ends the block it is in. */
static void note_code_changed(TargetCoreType *core, const RiscvDecodePage *page)
{
	if (page == riscv_decode_page(core, core->reg.pc)) {
		core->code_changed = TRUE;
	}
}

void riscv_decode_cache_invalidate_pages(
	TargetCoreType *core,
	uint64 address,
	uint32 size)
{
	uint64 first;
	uint64 last = address + size - 1U;
	uint64 position;
	RiscvDecodePage *page;
	RiscvDecodedInsn *entry;

	/* A 4-byte instruction may start up to 3 bytes before the store. */
	if (address >= 3U) {
		first = address - 3U;
	}
	else {
		first = 0U;
	}
#if CPU_CONFIG_ESP32C3
	if (core->has_signatures) {
		first = riscv_decode_first(address);
	}
#endif
	for (position = first & ~1ULL; position <= last; position += 2U) {
		page = riscv_decode_page(core, position);
		if (page == NULL) {
			continue;
		}
		entry = riscv_decode_page_entry(page, position);
#if CPU_CONFIG_ESP32C3
		if (entry->valid && entry->pc <= last && (uint64)entry->pc + entry->span > address) {
#else
		if (entry->valid && (entry->pc <= last) && (entry->pc + entry->length > address)) {
#endif
			entry->valid = 0U;
			page->generation++;
			note_code_changed(core, page);
#ifdef ATHRILL_ENABLE_JIT
			riscv_jit_code_changed();
#endif
		}
	}
}

#if CPU_CONFIG_ESP32C3
static std_bool invalidate_range(TargetCoreType *core, uint64 start, uint64 end)
{
	/* A signature can reach into the range from the previous page. */
	uint64 first = riscv_decode_first(start);
	uint64 first_page = first >> RISCV_DECODE_PAGE_SHIFT;
	uint64 last_page = (end - 1U) >> RISCV_DECODE_PAGE_SHIFT;
	uint64 count = last_page - first_page + 1U;
	std_bool scan_directory = count > RISCV_DECODE_DIRECTORY_SIZE;
	std_bool changed = FALSE;
	uint64 i;

	if (scan_directory) {
		count = RISCV_DECODE_DIRECTORY_SIZE;
	}
	for (i = 0U; i < count; i++) {
		RiscvDecodePage *page;
		std_bool dropped = FALSE;
		uint32 j;

		page = scan_directory ? core->decode_pages[i] :
			riscv_decode_page(core, (first_page + i) << RISCV_DECODE_PAGE_SHIFT);
		if (page == NULL || page->base >= end || page->base + (1ULL << RISCV_DECODE_PAGE_SHIFT) <= first) {
			continue;
		}
		for (j = 0U; j < RISCV_DECODE_PAGE_ENTRIES; j++) {
			RiscvDecodedInsn *entry = &page->entries[j];

			if (entry->valid && entry->pc < end && (uint64)entry->pc + entry->span > start) {
				entry->valid = 0U;
				dropped = TRUE;
			}
		}
		if (dropped) {
			/* The core may still be executing an instruction on this page. */
			page->generation++;
			note_code_changed(core, page);
			changed = TRUE;
		}
	}
	return changed;
}

void riscv_code_range_changed(TargetCoreType *core, uint32 address, uint32 size)
{
	const uint64 data_end = ESP32C3_SRAM1_DATA + ESP32C3_SRAM1_SIZE;
	const uint64 offset = ESP32C3_SRAM1_CODE - ESP32C3_SRAM1_DATA;
	uint64 start = address;
	uint64 end = start + size;
	std_bool changed = FALSE;

	if (size == 0U) {
		return;
	}
	/* TRM 3.3.2: only the part in SRAM 1 moves to the instruction bus. */
	if (start < data_end && end > ESP32C3_SRAM1_DATA) {
		if (start < ESP32C3_SRAM1_DATA) {
			changed = invalidate_range(core, start, ESP32C3_SRAM1_DATA);
			start = ESP32C3_SRAM1_DATA;
		}
		if (end > data_end) {
			changed |= invalidate_range(core, data_end, end);
			end = data_end;
		}
		start += offset;
		end += offset;
	}
	changed |= invalidate_range(core, start, end);
#ifdef ATHRILL_ENABLE_JIT
	if (changed) {
		riscv_jit_code_changed();
	}
#else
	(void)changed;
#endif
}
#endif
