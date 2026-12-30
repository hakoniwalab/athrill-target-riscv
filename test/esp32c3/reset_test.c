/* Re-enter through start.S on every reset. Only RTC RAM records the next step. */
typedef unsigned int u32;

#define WORD(address) (*(volatile u32 *)(address))
#define RTC(offset) WORD(0x60008000U + (offset))
#define UART(offset) WORD(0x60000000U + (offset))
#define MATRIX(offset) WORD(0x600c2000U + (offset))
#define SYSTIMER WORD(0x60023000U)
#define STORE0 RTC(0x50)
#define SRAM WORD(0x3fcd0000U)
#define STEP WORD(0x50000000U)
#define PATTERN WORD(0x50000004U)
#define LAST_TIME WORD(0x50000008U)
#define UNLOCK 0x50d83aa1U
#define MARK 0x1234abcdU

static const u32 causes[] = {0x01, 0x0c, 0x03, 0x0b, 0x07, 0x11, 0x08, 0x0d, 0x09, 0x10};

static void print(const char *text)
{
	while (*text) {
		UART(0) = (u32)*text++;
	}
}

__attribute__((noreturn)) void trap_main(void)
{
	print("SELFTEST FAIL\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

static void check(int ok)
{
	if (!ok) {
		trap_main();
	}
}

static u32 time_now(void)
{
	RTC(0x0c) = 1U << 31;
	return RTC(0x10);
}

/* The second store must never run, even inside a cached block. */
static void software_reset(u32 request)
{
	__asm__ volatile ("sw %0, 0(%1)\n"
	                  "sw zero, 0(%2)" : : "r"(request), "r"(&RTC(0)), "r"(&SRAM) : "memory");
	trap_main();
}

static void user_reset(void)
{
	software_reset(1U << 5);
}

void interrupt_main(void)
{
	u32 cause;
	__asm__ volatile ("csrr %0, mcause" : "=r"(cause));
	check(cause == 0x80000003U);
	software_reset(1U << 31);
}

/* Change the first instruction through the other SRAM alias, without fence.i. */
__attribute__((naked, noinline)) static u32 probe(void)
{
	__asm__ volatile (".option push\n.option norvc\nli a0, 1\nret\n.option pop");
}

static void watchdog(u32 step)
{
	if (step < 6) {
		volatile u32 *group = (volatile u32 *)(step < 4 ? 0x6001f000U : 0x60020000U);
		group[0x64 / 4] = UNLOCK;
		group[0x48 / 4] = 0;
		group[0x4c / 4] = 80U << 16;
		group[0x50 / 4] = 20;
		group[0x48 / 4] = (1U << 31) | ((step % 2 ? 3U : 2U) << 29);
	} else {
		RTC(0xa8) = UNLOCK;
		RTC(0x90) = 0;
		RTC(0x94) = 2;
		RTC(0x90) = (1U << 31) | ((step - 4U) << 28) | (1U << 11);
	}
	__asm__ volatile ("wfi");
	trap_main();
}

int main(u32 vector, u32 saved)
{
	u32 status, config, address, cycles;
	__asm__ volatile ("csrr %0, mstatus\ncsrr %1, pmpcfg0\ncsrr %2, pmpaddr0\ncsrr %3, 0x802"
	                  : "=r"(status), "=r"(config), "=r"(address), "=r"(cycles));
	check(vector == 1 && saved == 0 && status == 0 && config == 0 && address == 0 && cycles == 0);
	u32 step = STEP;
	check(step < sizeof(causes) / sizeof(causes[0]) && (RTC(0x38) & 63U) == causes[step]);
	if (step) {
		int cpu = step == 1 || step == 3 || step == 5 || step == 7;
		check(SRAM == MARK && PATTERN == ~MARK && time_now() > LAST_TIME);
		check(SYSTIMER == (cpu ? 0x46000001U : 0x46000000U));
		check(UART(0x14) == (cpu ? 123U : 0x2b6U));
		check(MATRIX(0) == (cpu ? 7U : 0U));
		check(STORE0 == (step == 9 ? 0U : MARK));
		check(probe() == 2);
	} else {
		SRAM = MARK;
		PATTERN = ~MARK;
		check(probe() == 1);
		WORD((u32)probe - 0x700000U) = 0x00200513U; /* li a0, 2 */
	}
	if (step == 9) {
		print("SELFTEST PASS\n");
		return 0;
	}

	/* Stop a retained watchdog before arming the next one. */
	RTC(0xa8) = UNLOCK;
	RTC(0x90) = 0;
	WORD(0x6001f064U) = UNLOCK;
	WORD(0x6001f048U) = 0;
	WORD(0x60020064U) = UNLOCK;
	WORD(0x60020048U) = 0;
	STORE0 = MARK;
	SYSTIMER = 0x46000001U;
	UART(0x14) = 123;
	MATRIX(0) = 7;
	STEP = step + 1;
	LAST_TIME = time_now();
	while (time_now() == LAST_TIME) {
	}
	__asm__ volatile ("li s11, 1\ncsrwi 0x800, 1\ncsrw pmpaddr0, %0\ncsrw pmpcfg0, %1"
	                  : : "r"(~0U), "r"(0x9fU) : "s11");
	if (step == 0) {
		__asm__ volatile ("csrw mepc, %0\nmret" : : "r"(user_reset) : "memory");
	} else if (step == 1) {
		MATRIX(50 * 4) = 3;
		MATRIX(0x114 + 3 * 4) = 1;
		MATRIX(0x104) = 1U << 3;
		WORD(0x600c0028U) = 1;
		__asm__ volatile ("csrsi mstatus, 8");
	} else {
		watchdog(step);
	}
	trap_main();
}
