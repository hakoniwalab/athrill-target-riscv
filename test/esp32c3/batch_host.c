/* Only the test's copy of device_tree.c calls this wrapper. */
#undef athrill_device_tick
#include "athrill_device_if.h"
#include <stdio.h>
#include <stdlib.h>

static unsigned ticks;

static void report(void)
{
	fprintf(stderr, "TICKS %u\n", ticks);
}

sint32 batch_tick(AthrillDeviceRuntime *runtime, uint64 now, AthrillDeviceTickResult *result)
{
	if (ticks++ == 0U) {
		if (atexit(report) || athrill_device_console_input(runtime, 0U, 'A') ||
		    athrill_device_console_input(runtime, 0U, 'B')) {
			return -1;
		}
	}
	return athrill_device_tick(runtime, now, result);
}
