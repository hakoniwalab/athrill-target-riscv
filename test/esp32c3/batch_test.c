/* Register reads on the ESP32-C3, with one clock per instruction. */
typedef unsigned int u32;

#define WORD(address) (*(volatile u32 *)(address))
#define UART(offset) WORD(0x60000000U + (offset))
#define SYS(offset) WORD(0x60023000U + (offset))
#define TIMG(offset) WORD(0x6001f000U + (offset))
#define SHA(offset) WORD(0x6003b000U + (offset))
#define RANDOM WORD(0x600260b0U)
#define INTC(offset) WORD(0x600c2000U + (offset))
#define UART_CLOCK 0x03700000U
#define TX_COUNT(status) (((status) >> 16) & 0x3ffU)

static u32 sum;
static volatile u32 trap_pc __attribute__((used)), trap_clock __attribute__((used));

static void put(char c)
{
	while (TX_COUNT(UART(0x1c)) >= 128U) {
	}
	UART(0) = (u32)c;
}

static void print(const char *text)
{
	while (*text) {
		put(*text++);
	}
}

static void hex(u32 value)
{
	put(' ');
	for (int shift = 28; shift >= 0; shift -= 4) {
		put("0123456789abcdef"[(value >> shift) & 15U]);
	}
}

static void report(const char *name, u32 first, u32 second)
{
	print(name);
	hex(first);
	hex(second);
	hex(sum);
	put('\n');
}

__attribute__((noreturn)) void trap_main(void)
{
	print("SELFTEST FAIL\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

static void mix(u32 value, u32 clock)
{
	sum = (sum ^ value) * 16777619U;
	sum = (sum ^ clock) * 16777619U;
}

static u32 sample(volatile u32 *reg)
{
	u32 value, clock;

	/* The CSR is read one instruction after the load. */
	__asm__ volatile ("lw %0, 0(%2)\ncsrr %1, 0x7e2"
		: "=&r"(value), "=r"(clock) : "r"(reg) : "memory");
	mix(value, clock - 1U);
	return value;
}

static void systimer(void)
{
	struct { u32 value, clock; } samples[41];
	u32 first = 0, last = 0;

	SYS(0) = 1U << 30;
	for (unsigned round = 0; round < 8; round++) {
		/* Each latch is followed by exactly 0 to 40 instructions before the load. */
		void *out = samples;
		__asm__ volatile (
			".set delay, 0\n"
			".rept 41\n"
			"sw %[latch], 4(%[base])\n"
			".rept delay\nnop\n.endr\n"
			"lw t0, 0x44(%[base])\n"
			"csrr t1, 0x7e2\n"
			"sw t0, 0(%[out])\n"
			"sw t1, 4(%[out])\n"
			"addi %[out], %[out], 8\n"
			".set delay, delay + 1\n"
			".endr"
			: [out] "+&r"(out) : [base] "r"(&SYS(0)), [latch] "r"(1U << 30)
			: "t0", "t1", "memory");
		for (unsigned i = 0; i < 41; i++) {
			mix(samples[i].value, samples[i].clock - 1U);
		}
		if (round == 0) {
			first = samples[0].value;
		}
		last = samples[40].value;
	}
	report("SYSTIMER", first, last);
}

static void timer_group(void)
{
	u32 reads = 0;

	TIMG(0) = 0xc0004000U;	/* count up, divide the APB clock by two */
	TIMG(0x68) = 0x80040000U;	/* four periods of the slow clock */
	do {
		reads++;
	} while (!(sample(&TIMG(0x68)) & 0x8000U));
	u32 result = sample(&TIMG(0x6c));
	report("CALI", reads, result);
	TIMG(0x0c) = 1U;
	u32 low = sample(&TIMG(4));
	u32 high = sample(&TIMG(8));
	report("TIMG0", low, high);
}

static void sha(void)
{
	/* One padded SHA-256 block for "abc", in little-endian words. */
	SHA(0) = 2U;
	SHA(0x80) = 0x80636261U;
	for (unsigned i = 1; i < 15; i++) {
		SHA(0x80 + 4U * i) = 0U;
	}
	SHA(0xbc) = 0x18000000U;
	SHA(0x10) = 1U;
	u32 busy = sample(&SHA(0x18));
	u32 digest = sample(&SHA(0x40));
	for (unsigned i = 1; i < 8; i++) {
		sample(&SHA(0x40 + 4U * i));
	}
	report("SHA", busy, digest);
}

static void random_reads(void)
{
	u32 first = 0, last = 0;

	for (unsigned i = 0; i < 100; i++) {
		last = sample(&RANDOM);
		if (i == 0) {
			first = last;
		}
		sample(&SYS(0x44));
		sample(&UART(0x1c));
	}
	report("RANDOM", first, last);
}

static void transmit(u32 divider)
{
	/* Fill the FIFO with TX stopped. Enabling TX takes one byte out. */
	while (TX_COUNT(sample(&UART(0x1c))) || sample(&UART(0x6c))) {
	}
	UART(0x78) = UART_CLOCK & ~(1U << 24);
	UART(0x14) = divider;
	for (unsigned i = 0; i < 128; i++) {
		UART(0) = '.';
	}
	UART(0x78) = UART_CLOCK;
	UART(0) = '\n';
	u32 reads = 0, status;
	do {
		reads++;
		status = sample(&UART(0x1c));
	} while (TX_COUNT(status) >= 128U);
	if (reads == 1U) {
		trap_main();
	}
	while (TX_COUNT(sample(&UART(0x1c))) || sample(&UART(0x6c))) {
	}
	UART(0x14) = 8U;
	report("UART", divider, reads);
}

static void receive(void)
{
	/* The test host supplies two bytes on the console before the first instruction. */
	UART(0x24) = 0U;
	UART(0x0c) = 1U;
	u32 count = sample(&UART(0x1c)) & 0x3ffU;
	u32 bytes = sample(&UART(0));
	bytes = (bytes << 8) | sample(&UART(0));
	report("RX", count, bytes);
	u32 remaining = sample(&UART(0x1c)) & 0x3ffU;
	u32 irq = sample(&UART(8));
	report("RX after", remaining, irq);
	UART(0x0c) = 0U;
}

__attribute__((naked)) void interrupt_main(void)
{
	/* Count back past trap entry, the vector jump and the three saves. */
	__asm__ volatile (
		"addi sp, sp, -16\n"
		"sw t0, 0(sp)\n"
		"sw t1, 4(sp)\n"
		"csrr t0, 0x7e2\n"
		"addi t0, t0, -5\n"
		"la t1, trap_clock\n"
		"sw t0, 0(t1)\n"
		"csrr t0, mepc\n"
		"la t1, trap_pc\n"
		"sw t0, 0(t1)\n"
		"li t1, 0x60023000\n"
		"li t0, 1\n"
		"sw t0, 0x6c(t1)\n"
		"sw zero, 0x64(t1)\n"
		"lw t0, 0(sp)\n"
		"lw t1, 4(sp)\n"
		"addi sp, sp, 16\n"
		"mret");
}

static void interrupt(void)
{
	INTC(37U * 4U) = 3U;
	INTC(0x120) = 1U;
	INTC(0x104) = 1U << 3;
	SYS(0x34) = 0x40000100U;	/* 256 ticks at 16 MHz */
	SYS(0x50) = 1U;
	SYS(0x64) = 1U;
	SYS(0) = 0x41000000U;
	__asm__ volatile ("csrsi mstatus, 8" : : : "memory");
	while (!trap_pc) {
		sample(&SYS(0x68));
		sample(&UART(0x1c));
	}
	report("TRAP", trap_pc, trap_clock);
}

int main(void)
{
	__asm__ volatile ("csrwi 0x7e0, 1" : : : "memory");
	UART(0x78) = UART_CLOCK;
	UART(0x14) = 8U;
	print("BATCH START\n");
	systimer();
	timer_group();
	sha();
	random_reads();
	transmit(40U);
	transmit(80U);
	receive();
	interrupt();
	print("SELFTEST PASS\n");
	while (TX_COUNT(UART(0x1c)) || UART(0x6c)) {
	}
	/* With interrupts masked, the final sleep can skip to each 10-clock
	 * boundary, including the clock limit of the test. */
	SYS(0x34) = 0x40000001U;
	SYS(0x50) = 1U;
	return 0;
}
