/* Interrupts of the ESP32-C3 without its ROM and ESP-IDF: two that the program raises, and one of UART0. */
typedef unsigned int u32;

#define WORD(address) (*(volatile u32 *)(address))
#define FIFO WORD(0x60000000U)
#define UART_INT_ENA WORD(0x6000000cU)
#define UART_INT_CLR WORD(0x60000010U)
#define UART_CLKDIV WORD(0x60000014U)
#define UART_STATUS WORD(0x6000001cU)
#define UART_CLK_CONF WORD(0x60000078U)
#define TX_DONE (1U << 14)
#define SOURCE_UART0 21U
#define SOURCE_FROM_CPU 50U
#define FROM_CPU(n) WORD(0x600c0028U + 4U * (n))
#define MAP(source) WORD(0x600c2000U + 4U * (source))
#define ENABLE WORD(0x600c2104U)
#define EIP WORD(0x600c2110U)
#define PRIORITY(i) WORD(0x600c2114U + 4U * (i))
#define THRESHOLD WORD(0x600c2194U)
#define MIE 8U

static volatile u32 order;	/* the causes of the interrupts, one hexadecimal digit each */
static volatile u32 printed;

static void put(char c)
{
	while (((UART_STATUS >> 16) & 0x3ffU) >= 128U) {
	}
	FIFO = (u32)c;
}

static void print(const char *text)
{
	while (*text != 0) {
		put(*text++);
	}
}

static void hex(u32 value)
{
	for (int shift = 28; shift >= 0; shift -= 4) {
		put("0123456789abcdef"[(value >> shift) & 15U]);
	}
}

__attribute__((noreturn)) void trap_main(void)
{
	u32 cause;

	__asm__ volatile ("csrr %0, mcause" : "=r"(cause));
	print("trap ");
	hex(cause);
	print("\nSELFTEST FAIL\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

__attribute__((interrupt)) void interrupt_main(void)
{
	u32 cause;

	__asm__ volatile ("csrr %0, mcause" : "=r"(cause));
	order = (order << 4) | (cause & 15U);
	if (cause == 0x80000003U) {
		FROM_CPU(0) = 0U;
	} else if (cause == 0x80000007U) {
		FROM_CPU(1) = 0U;
	} else if (cause == 0x80000009U) {
		UART_INT_ENA = 0U;
		printed = 1U;
	} else {
		trap_main();
	}
}

static int check(const char *what, u32 expected, u32 actual)
{
	print(expected == actual ? "ok   " : "bad  ");
	print(what);
	print(" ");
	hex(actual);
	print("\n");
	return expected != actual;
}

int main(void)
{
	int bad = 0;

	UART_CLK_CONF = 0x03700000U;
	UART_CLKDIV = 347U | (4U << 20);
	MAP(SOURCE_FROM_CPU) = 3U;
	MAP(SOURCE_FROM_CPU + 1U) = 7U;
	MAP(SOURCE_UART0) = 9U;
	PRIORITY(3) = 1U;
	PRIORITY(7) = 5U;
	PRIORITY(9) = 2U;
	ENABLE = (1U << 3) | (1U << 7) | (1U << 9);
	THRESHOLD = 1U;
	FROM_CPU(0) = 1U;
	FROM_CPU(1) = 1U;
	bad += check("both wait", (1U << 3) | (1U << 7), EIP);
	bad += check("none taken", 0U, order);
	__asm__ volatile ("csrs mstatus, %0" : : "r"(MIE));
	bad += check("the higher priority first", 0x73U, order);
	order = 0U;
	THRESHOLD = 5U;
	FROM_CPU(0) = 1U;
	bad += check("below the threshold", 0U, order);
	THRESHOLD = 1U;
	bad += check("threshold lowered", 0x3U, order);
	order = 0U;
	UART_INT_CLR = TX_DONE;
	UART_INT_ENA = TX_DONE;
	__asm__ volatile ("csrc mstatus, %0" : : "r"(MIE));
	while (printed == 0U) {
		__asm__ volatile ("wfi\ncsrs mstatus, %0\ncsrc mstatus, %0" : : "r"(MIE));
	}
	bad += check("the UART has sent all", 0x9U, order);
	print(bad == 0 ? "SELFTEST PASS\n" : "SELFTEST FAIL\n");
	/* The sleep in start.S keeps the UART going: its time does not need the CPU. */
	return 0;
}
