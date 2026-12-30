/*
 * Core function stubs for host tools and tests linked with the device
 * library but without Athrill's main loop.
 */
#include "std_types.h"
#ifdef ATHRILL_ENABLE_JIT
#include "cpuemu_ops.h"
#include "std_errno.h"

Std_ReturnType cpuemu_get_devcfg_value(const char *key, uint32 *value)
{
	(void)key;
	(void)value;
	return STD_E_INVALID;
}
#endif

uint64 cpuemu_get_clock(void)
{
	return 0;
}
