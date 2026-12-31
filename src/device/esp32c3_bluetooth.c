/*
 * The companion ROM of the ESP32-C3. Read the ELF independently of the
 * program loader: the file may be a symbol table for a program in flash.
 */
#include "esp32c3_bluetooth.h"
#include "esp32c3_bluetooth_rom.h"
#include "athrill_machine_thread.h"
#include "target_host.h"
#include "loader/elf.h"
#include "mpu.h"
#include "mpu_ops.h"
#include <stdlib.h>
#include <string.h>

#define ROM_BASE 0x41ff0000U
#define ROM_SIZE 4096U

static const struct {
	const char *name;
	uint32 address;		/* entry in the ROM, or a word for a call out of it */
} functions[] = {
	{ "esp_bt_controller_init", BT_INIT },
	{ "esp_bt_controller_enable", BT_ENABLE },
	{ "esp_bt_controller_disable", BT_DISABLE },
	{ "esp_bt_controller_deinit", BT_DEINIT },
	{ "esp_bt_controller_get_status", BT_GET_STATUS },
	{ "esp_vhci_host_check_send_available", BT_CHECK_SEND_AVAILABLE },
	{ "esp_vhci_host_send_packet", BT_SEND_PACKET },
	{ "esp_vhci_host_register_callback", BT_REGISTER_CALLBACK },
	{ "esp_ble_tx_power_set", BT_POWER },
	{ "esp_ble_tx_power_set_enhanced", BT_POWER },
	{ "xTaskCreatePinnedToCore", BT_CREATE },
	{ "vTaskDelete", BT_DELETE },
	{ "vTaskDelay", BT_DELAY },
};

#define FUNCTION_COUNT (sizeof(functions) / sizeof(functions[0]))
_Static_assert(FUNCTION_COUNT == BLUETOOTH_FUNCTIONS + 3U, "Bluetooth entries");
_Static_assert(sizeof(bluetooth_rom) <= ROM_SIZE, "Bluetooth ROM");

typedef struct {
	const uint8 *data;
	size_t size;
	Elf32_Ehdr header;
} Elf;

static std_bool inside(const Elf *elf, uint32 offset, size_t size)
{
	return offset <= elf->size && size <= elf->size - offset;
}

/* The section table has already been checked. No alignment is assumed. */
static Elf32_Shdr section(const Elf *elf, uint32 index)
{
	Elf32_Shdr result;

	memcpy(&result, elf->data + (size_t)elf->header.e_shoff + index * sizeof(result), sizeof(result));
	return result;
}

static std_bool valid_header(Elf *elf)
{
	Elf32_Ehdr *h = &elf->header;
	uint32 i;

	if (elf->size < sizeof(*h)) {
		return FALSE;
	}
	memcpy(h, elf->data, sizeof(*h));
	if (!IS_ELF(*h) || h->e_ident[EI_CLASS] != ELFCLASS32 || h->e_ident[EI_DATA] != ELFDATA2LSB
		|| h->e_ident[EI_VERSION] != EV_CURRENT || h->e_version != EV_CURRENT
		|| h->e_machine != EM_RISCV || h->e_type != ET_EXEC || h->e_ehsize != sizeof(*h)
		|| h->e_shentsize != sizeof(Elf32_Shdr) || h->e_shnum == 0U || h->e_shstrndx >= h->e_shnum
		|| !inside(elf, h->e_shoff, h->e_shnum * sizeof(Elf32_Shdr))
		|| (h->e_phnum != 0U && (h->e_phentsize != sizeof(Elf32_Phdr)
			|| !inside(elf, h->e_phoff, h->e_phnum * sizeof(Elf32_Phdr))))) {
		return FALSE;
	}
	for (i = 0U; i < h->e_phnum; i++) {
		Elf32_Phdr ph;

		memcpy(&ph, elf->data + h->e_phoff + i * sizeof(ph), sizeof(ph));
		/* A symbols-only ELF can have a page-aligned offset beyond EOF
		 * for a segment with no bytes in the file. */
		if (ph.p_filesz != 0U && !inside(elf, ph.p_offset, ph.p_filesz)) {
			return FALSE;
		}
	}
	for (i = 0U; i < h->e_shnum; i++) {
		Elf32_Shdr sh = section(elf, i);

		if (sh.sh_type != SHT_NOBITS && !inside(elf, sh.sh_offset, sh.sh_size)) {
			return FALSE;
		}
	}
	return TRUE;
}

static std_bool find_symbols(const Elf *elf, const Elf32_Shdr *table, Elf32_Sym *symbols)
{
	Elf32_Shdr strings;
	const char *names;
	uint32 i;

	if (table->sh_link >= elf->header.e_shnum || table->sh_entsize != sizeof(Elf32_Sym)
		|| table->sh_size % sizeof(Elf32_Sym) != 0U) {
		return FALSE;
	}
	strings = section(elf, table->sh_link);
	if (strings.sh_type != SHT_STRTAB || strings.sh_size == 0U) {
		return FALSE;
	}
	names = (const char *)elf->data + strings.sh_offset;
	if (names[strings.sh_size - 1U] != '\0') {
		return FALSE;
	}
	for (i = 0U; i < table->sh_size / sizeof(Elf32_Sym); i++) {
		Elf32_Sym sym;
		uint32 j;

		memcpy(&sym, elf->data + table->sh_offset + i * sizeof(sym), sizeof(sym));
		if (sym.st_name >= strings.sh_size
			|| (sym.st_shndx >= elf->header.e_shnum && sym.st_shndx < SHN_LORESERVE)) {
			return FALSE;
		}
		if (sym.st_shndx == SHN_UNDEF || (sym.st_info & 15U) != STT_FUNC) {
			continue;
		}
		for (j = 0U; j < FUNCTION_COUNT; j++) {
			if (strcmp(names + sym.st_name, functions[j].name) == 0) {
				if (symbols[j].st_shndx != SHN_UNDEF && symbols[j].st_value != sym.st_value) {
					return FALSE;
				}
				symbols[j] = sym;
				break;
			}
		}
	}
	return TRUE;
}

static std_bool make_entries(Elf *elf, FILE *diagnostics, RiscvBluetooth *bt, uint8 *rom)
{
	Elf32_Sym symbols[FUNCTION_COUNT] = {0};
	std_bool no_code = FALSE;
	uint32 i;

	if (!valid_header(elf)) {
		return FALSE;
	}
	for (i = 1U; i < elf->header.e_shnum; i++) {
		Elf32_Shdr sh = section(elf, i);

		if (sh.sh_type == SHT_SYMTAB && !find_symbols(elf, &sh, symbols)) {
			return FALSE;
		}
	}
	for (i = 0U; i < FUNCTION_COUNT; i++) {
		const Elf32_Sym *sym = &symbols[i];
		Elf32_Shdr sh;
		uint32 offset;

		if (sym->st_shndx == SHN_UNDEF) {
			if (i == 0U || i >= BLUETOOTH_FUNCTIONS) {
				fprintf(diagnostics, "ERROR: %s: missing %s\n", bt->path, functions[i].name);
				return FALSE;
			}
			continue;
		}
		if (sym->st_shndx >= elf->header.e_shnum || sym->st_value < 0x40000000U || (sym->st_value & 1U) != 0U
			|| (uint64)sym->st_value + sym->st_size > 0x100000000ULL) {
			return FALSE;
		}
		sh = section(elf, sym->st_shndx);
		offset = sym->st_value - sh.sh_addr;
		if (!(sh.sh_flags & SHF_EXECINSTR) || (sh.sh_type != SHT_PROGBITS && sh.sh_type != SHT_NOBITS)
			|| sym->st_value < sh.sh_addr || offset >= sh.sh_size || sym->st_size > sh.sh_size - offset
			|| (uint64)sh.sh_addr + sh.sh_size > 0x100000000ULL) {
			return FALSE;
		}
		for (uint32 j = 0U; j < i; j++) {
			if (symbols[j].st_shndx != SHN_UNDEF && symbols[j].st_value == sym->st_value &&
				functions[j].address != functions[i].address) {
				return FALSE;
			}
		}
		if (i >= BLUETOOTH_FUNCTIONS) {
			memcpy(rom + (functions[i].address - ROM_BASE), &sym->st_value, sizeof(sym->st_value));
		}
		else {
			BluetoothEntry *entry = &bt->entries[bt->count++];

			entry->pc = sym->st_value;
			entry->address = functions[i].address;
			if (sh.sh_type == SHT_NOBITS) {
				no_code = TRUE;
				continue;
			}
			entry->size = sym->st_size < sizeof(entry->bytes) ? sym->st_size : sizeof(entry->bytes);
			if (entry->size == 0U) {
				return FALSE;
			}
			memcpy(entry->bytes, elf->data + sh.sh_offset + offset, entry->size);
		}
	}
	if (no_code) {
		fprintf(diagnostics,
			"NOTICE: %s has no code: cannot check that it belongs to the program\n", bt->path);
	}
	return TRUE;
}

static std_bool read_elf(FILE *diagnostics, RiscvBluetooth *bt, uint8 *rom)
{
	FILE *file = fopen(bt->path, "rb");
	Elf elf;
	long length;
	uint8 *data;
	std_bool ok;

	if (file == NULL) {
		return FALSE;
	}
	if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) <= 0 || fseek(file, 0, SEEK_SET) != 0) {
		fclose(file);
		return FALSE;
	}
	elf.size = (size_t)length;
	data = malloc(elf.size);
	elf.data = data;
	ok = data != NULL && fread(data, 1U, elf.size, file) == elf.size && make_entries(&elf, diagnostics, bt, rom);
	fclose(file);
	free(data);
	return ok;
}

static std_bool room_for_rom(void)
{
	uint32 i;

	for (i = 0U; i < mpu_address_map.dynamic_map_num; i++) {
		const MpuAddressRegionType *r = &mpu_address_map.dynamic_map[i];

		if (r->size != 0U && r->start < ROM_BASE + ROM_SIZE && (uint64)r->start + r->size > ROM_BASE) {
			return FALSE;
		}
	}
	return TRUE;
}

std_bool esp32c3_bluetooth_init(RiscvDeviceState *device)
{
	char *path;
	uint32 base;
	RiscvBluetooth *bt;
	uint8 rom[ROM_SIZE];
	uint8 *memory;
	FILE *diagnostics = stderr;

	if (riscv_host_config_string(BLUETOOTH_ELF, &path) != STD_E_OK) {
		return TRUE;
	}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	diagnostics = athrill_machine_diagnostics(device->machine);
#endif
	if (device->runtime == NULL || athrill_device_target_node_u32(device->runtime, "athrill,esp32-vhci",
		"reg", 0U, &base) != 0 || base != BLUETOOTH_VHCI) {
		fprintf(diagnostics,
			"ERROR: " BLUETOOTH_ELF " needs athrill,esp32-vhci enabled at 0x600f0000\n");
		return FALSE;
	}
	if (device->bluetooth != NULL) {
		/* The host reset rebuilt the board. The ROM stays mapped. */
		return TRUE;
	}
	if (!room_for_rom()) {
		fprintf(diagnostics, "ERROR: no room for the Bluetooth ROM at 0x41ff0000\n");
		return FALSE;
	}
	bt = calloc(1U, sizeof(*bt));
	if (bt == NULL) {
		return FALSE;
	}
	bt->path = path;
	memset(rom, 0, sizeof(rom));
	memcpy(rom, bluetooth_rom, sizeof(bluetooth_rom));
	if (!read_elf(diagnostics, bt, rom)) {
		fprintf(diagnostics, "ERROR: cannot use %s as " BLUETOOTH_ELF "\n", path);
		free(bt);
		return FALSE;
	}
	memory = mpu_address_set_rom_ram(MpuAddressGetType_ROM, ROM_BASE, ROM_SIZE, NULL);
	if (memory == NULL) {
		free(bt);
		return FALSE;
	}
	memcpy(memory, rom, ROM_SIZE);
	device->bluetooth = bt;
	return TRUE;
}
