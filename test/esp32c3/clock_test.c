/* The system timer counts at 16 MHz throughout. The hart starts at 20 MHz. */
typedef unsigned int u32;

#define WORD(address) (*(volatile u32 *)(address))
#define UART(offset) WORD(0x60000000U + (offset))
#define TIMER(offset) WORD(0x60023000U + (offset))
#define MATRIX(offset) WORD(0x600c2000U + (offset))
#define SYSCLK WORD(0x600c0058U)
#define CPU_PER WORD(0x600c0008U)
#define RESET WORD(0x60008000U)
#define STEP WORD(0x50000000U)
#define LATCH (1U << 30)
#define PLL (1U << 10)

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

static void elapsed(u32 ticks, u32 clocks)
{
	/* Each latch rounds down to a multiple of ten simulation clocks. */
	check(ticks == clocks / 10 || ticks == (clocks + 9) / 10);
}

static void rate(u32 period)
{
	u32 before, after, first, last;
	/* 100 iterations of ten instructions. The two CSR reads are 1002
	 * instructions apart, the two latches 1005. */
	__asm__ volatile (
		"sw %[latch], 4(%[timer])\n"
		"csrr %[before], 0x7e2\n"
		"li t0, 100\n"
		"1: .rept 8\nnop\n.endr\n"
		"addi t0, t0, -1\n"
		"bnez t0, 1b\n"
		"csrr %[after], 0x7e2\n"
		"lw %[first], 0x44(%[timer])\n"
		"sw %[latch], 4(%[timer])\n"
		"lw %[last], 0x44(%[timer])"
		: [before] "=&r"(before), [after] "=&r"(after), [first] "=&r"(first), [last] "=r"(last)
		: [timer] "r"(&TIMER(0)), [latch] "r"(LATCH) : "t0", "memory");
	check(after - before == 1002);
	elapsed(last - first, 1005 * period);
}

/* Repeat the same straight-line code so the write also runs in a cached block. */
__attribute__((noinline)) static void change(volatile u32 *reg, u32 value, u32 old, u32 next)
{
	u32 first, last;
	__asm__ volatile (
		"sw %[latch], 4(%[timer])\n"
		"lw %[first], 0x44(%[timer])\n"
		"sw %[value], 0(%[reg])\n"
		"nop\n"
		"sw %[latch], 4(%[timer])\n"
		"lw %[last], 0x44(%[timer])"
		: [first] "=&r"(first), [last] "=r"(last)
		: [timer] "r"(&TIMER(0)), [latch] "r"(LATCH), [value] "r"(value), [reg] "r"(reg)
		: "memory");
	elapsed(last - first, 3 * old + next);
	rate(next);
}

static volatile u32 interrupted;

__attribute__((interrupt)) void interrupt_main(void)
{
	u32 cause;
	__asm__ volatile ("csrr %0, mcause\ncsrr %1, mepc" : "=r"(cause), "=r"(interrupted));
	check(cause == 0x80000003U);
	TIMER(0x6c) = 1;
	TIMER(0x64) = 0;
	change(&SYSCLK, PLL, 8, 1);
}

static void interrupt(int sleep)
{
	u32 pc;
	interrupted = 0;
	MATRIX(37 * 4) = 3;
	MATRIX(0x120) = 1;
	MATRIX(0x104) = 1U << 3;
	TIMER(0) = LATCH;
	TIMER(0x6c) = 1;
	TIMER(0x34) = LATCH | (sleep ? 4U : 1U);
	TIMER(0x50) = 1;
	TIMER(0x64) = 1;
	__asm__ volatile ("csrsi mstatus, 8" ::: "memory");
	/* Enable the alarm immediately before the instruction under test.
	 * The first tick falls 1 to 10 clocks later, the fourth 31 to 40. */
	if (sleep) {
		__asm__ volatile ("la %0, 1f\nsw %1, 0(%2)\nwfi\n1:"
			: "=&r"(pc) : "r"(LATCH | (1U << 24)), "r"(&TIMER(0)) : "memory");
		check(interrupted == pc);
	} else {
		__asm__ volatile ("la %0, 1f\nsw %1, 0(%2)\n1: nop\nnop\nnop"
			: "=&r"(pc) : "r"(LATCH | (1U << 24)), "r"(&TIMER(0)) : "memory");
		check(interrupted == pc || interrupted == pc + 2);
	}
	__asm__ volatile ("csrci mstatus, 8" ::: "memory");
	rate(1);
}

int main(void)
{
	__asm__ volatile ("csrwi 0x7e0, 1" ::: "memory");
	if (STEP == 1) {
		check(SYSCLK == PLL && (CPU_PER & 3) == 1);
		rate(1);
		STEP = 2;
		RESET = 1U << 31;
		trap_main();
	}
	check(SYSCLK == 1 && CPU_PER == 12);
	rate(8);
	if (STEP == 2) {
		print("SELFTEST PASS\n");
		/* Give the sleeping hart a deadline every ten clocks, so both
		 * skipping modes stop on the requested clock. Leave IRQs masked. */
		TIMER(0x34) = LATCH | 1;
		TIMER(0x50) = 1;
		TIMER(0) = LATCH | (1U << 24);
		return 0;
	}
	check(STEP == 0);
	change(&SYSCLK, 0, 8, 4);
	change(&SYSCLK, 3, 4, 16);
	change(&SYSCLK, PLL, 16, 2);
	change(&CPU_PER, 13, 2, 1);
	change(&CPU_PER, 12, 1, 2);
	change(&SYSCLK, 0x801, 2, 18);
	change(&CPU_PER, 13, 18, 18);
	/* Put a shared microsecond boundary inside the clock write's wait. */
	__asm__ volatile ("nop");
	change(&SYSCLK, 1, 18, 8);
	interrupt(0);
	change(&SYSCLK, 1, 1, 8);
	interrupt(1);
	STEP = 1;
	RESET = 1U << 5;
	trap_main();
}
