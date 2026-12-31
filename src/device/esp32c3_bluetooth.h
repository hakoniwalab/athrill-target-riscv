#ifndef ATHRILL_ESP32C3_BLUETOOTH_H
#define ATHRILL_ESP32C3_BLUETOOTH_H

#include "device_state.h"

#define BLUETOOTH_ELF "DEVICE_CONFIG_ESP32_BLUETOOTH_ELF"
#define BLUETOOTH_VHCI 0x600f0000U
#define BLUETOOTH_FUNCTIONS 10U

typedef struct {
	uint32 pc;
	uint32 address;
	uint32 size;		/* 0: the ELF has only symbols */
	uint8 bytes[16];
} BluetoothEntry;

typedef struct RiscvBluetooth {
	const char *path;
	uint32 count;
	BluetoothEntry entries[BLUETOOTH_FUNCTIONS];
} RiscvBluetooth;

std_bool esp32c3_bluetooth_init(RiscvDeviceState *device);

#endif
