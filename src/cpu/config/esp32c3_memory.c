#include "esp32c3_memory.h"
#include "mpu.h"
#include <stdio.h>
#include <stdlib.h>

static MpuAddressRegionType *find_memory(uint32 address, uint32 size)
{
	uint32 i;

	for (i = 0U; i < mpu_address_map.dynamic_map_num; i++) {
		MpuAddressRegionType *region = &mpu_address_map.dynamic_map[i];

		if ((region->type == GLOBAL_MEMORY || region->type == READONLY_MEMORY) &&
			region->start <= address && region->size >= size &&
			address - region->start <= region->size - size) {
			return region;
		}
	}
	return NULL;
}

std_bool esp32c3_share_memory(uint32 data_address, uint32 code_address, uint32 size)
{
	MpuAddressRegionType *data = find_memory(data_address, size);
	MpuAddressRegionType *code = find_memory(code_address, size);
	uint8 *bytes;
	uint32 i;

	if (data == NULL && code == NULL) {
		return TRUE;
	}
	if (data == NULL || code == NULL) {
		fprintf(stderr, "ESP32-C3: missing memory at 0x%08x\n",
			data == NULL ? data_address : code_address);
		return FALSE;
	}
	if (data->start != data_address || data->size != size) {
		fprintf(stderr, "ESP32-C3: memory at 0x%08x must be a separate %u-byte region\n",
			data_address, size);
		return FALSE;
	}
	if (data->data == NULL || code->data == NULL) {
		fprintf(stderr, "ESP32-C3: missing buffer at 0x%08x\n",
			data->data == NULL ? data_address : code_address);
		return FALSE;
	}
	bytes = code->data + (code_address - code->start);
	if (data->data == bytes) {
		return TRUE;
	}
	/* Check the loaded segments before changing either buffer. */
	for (i = 0U; i < size; i++) {
		if (data->data[i] != 0U && bytes[i] != 0U && data->data[i] != bytes[i]) {
			fprintf(stderr, "ESP32-C3: conflicting bytes at 0x%08x and 0x%08x\n",
				data_address + i, code_address + i);
			return FALSE;
		}
	}
	for (i = 0U; i < size; i++) {
		if (bytes[i] == 0U) {
			bytes[i] = data->data[i];
		}
	}
	free(data->data);
	data->data = bytes;
	return TRUE;
}

void esp32c3_memory_init(void)
{
	/* TRM 3.3.2: SRAM 1 and ROM 1 each have a data and an instruction address. */
	if (!esp32c3_share_memory(ESP32C3_SRAM1_DATA, ESP32C3_SRAM1_CODE, ESP32C3_SRAM1_SIZE) ||
		!esp32c3_share_memory(0x3ff00000U, 0x40040000U, 128U * 1024U)) {
		exit(1);
	}
}
