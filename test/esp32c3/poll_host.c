/* Only the test's copy of device_tree.c calls this wrapper. Input comes at a clock, not when somebody types. */
#undef athrill_device_tick
#include "athrill_device_if.h"
#include <stdio.h>
#include <stdlib.h>

static unsigned ticks;

static void report(void)
{
	fprintf(stderr, "TICKS %u\n", ticks);
}

/* TEXT = <clock>:<character> */
static sint32 type_at(AthrillDeviceRuntime *runtime, uint64 now, const char *name, std_bool *typed)
{
	const char *text = getenv(name);
	char *character;

	if (*typed || text == NULL || now < strtoull(text, &character, 10)) {
		return 0;
	}
	*typed = TRUE;
	return athrill_device_console_input(runtime, 0U, (uint8)character[1]);
}

sint32 poll_tick(AthrillDeviceRuntime *runtime, uint64 now, AthrillDeviceTickResult *result)
{
	static std_bool typed[2];

	if (ticks++ == 0U && atexit(report)) {
		return -1;
	}
	if (type_at(runtime, now, "POLL_KIND", &typed[0]) || type_at(runtime, now, "POLL_INPUT", &typed[1])) {
		return -1;
	}
	return athrill_device_tick(runtime, now, result);
}
