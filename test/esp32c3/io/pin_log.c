/* SPDX-License-Identifier: MIT
 * A test device for athrill3: prints on stderr when one of its pins changes.
 */
#include "athrill_device_if.h"
#include <stdio.h>
#include <stdlib.h>

#define PINS 8U

typedef struct {
	const AthrillDeviceTargetOps *ops;
	void *target;
	const char *name;
} Pin;

static void changed(void *context, std_bool level)
{
	const Pin *pin = context;
	double seconds = (double)pin->ops->time_now(pin->target) / (double)pin->ops->time_frequency_hz(pin->target);
	fprintf(stderr, "PIN %s=%d at %.6f s\n", pin->name, (int)level, seconds);
}

static sint32 create(const AthrillDeviceCreateArgs *args, void **instance)
{
	Pin *pins = calloc(PINS, sizeof(*pins));
	if (pins == NULL) {
		return -1;
	}
	for (uint32 i = 0U; i < PINS; i++) {
		pins[i].ops = args->target_ops;
		pins[i].target = args->target;
		if (args->node->ops->get_string(args->node->context, "gpio-line-names", i, &pins[i].name) != 0) {
			pins[i].name = "?";
		}
	}
	*instance = pins;
	return 0;
}

static sint32 connect_pins(void *instance, const AthrillDeviceConnectArgs *args)
{
	Pin *pins = instance;
	AthrillDeviceGpioLine line;
	for (uint32 i = 0U; i < PINS && args->resources->get_gpio(args->context, "gpios", i, &line) == 0; i++) {
		if (args->resources->watch_gpio(args->context, line, changed, &pins[i]) != 0) {
			return -1;
		}
	}
	return 0;
}

static const AthrillDeviceModelOps ops = {
	.abi_major = ATHRILL_DEVICE_ABI_MAJOR, .abi_minor = ATHRILL_DEVICE_ABI_MINOR, .struct_size = sizeof(ops),
	.model_name = "pin-log", .model_version = "1",
	.create = create, .destroy = free, .connect = connect_pins
};
static const char *const names[] = { "test,pin-log" };
static const AthrillDeviceModelRegistration models[] = { { names, 1U, &ops } };

#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
const AthrillDevicePlugin athrill_device_plugin_v1 = {
	ATHRILL_DEVICE_PLUGIN_MAGIC, ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDevicePlugin),
	"pin-log", "1", models, 1U
};
