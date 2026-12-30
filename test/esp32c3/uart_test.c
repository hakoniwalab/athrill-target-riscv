/* Text on UART0 of the ESP32-C3, without its ROM and ESP-IDF: the CPU, .data and .bss at the data address of a
 * RAM whose code runs at the instruction address, and code that is changed through the data address. */
typedef unsigned int u32;

#define UART0 0x60000000U
#define REG(offset) (*(volatile u32 *)(UART0 + (offset)))
#define FIFO REG(0x00)
#define CLKDIV REG(0x14)
#define STATUS REG(0x1c)
#define FSM_STATUS REG(0x6c)
#define CLK_CONF REG(0x78)
#define CODE_TO_DATA 0x700000U

static volatile u32 counter = 5U;	/* .data */
static u32 sum;			/* .bss */

static void put(char c)
{
	while (((STATUS >> 16) & 0x3ffU) >= 128U) {
	}
	FIFO = (u32)c;
}

static void print(const char *text)
{
	while (*text != 0) {
		put(*text++);
	}
}

static void number(u32 value)
{
	if (value >= 10U) {
		number(value / 10U);
	}
	put((char)('0' + (value % 10U)));
}

static void hex(u32 value)
{
	for (int shift = 28; shift >= 0; shift -= 4) {
		put("0123456789abcdef"[(value >> shift) & 15U]);
	}
}

__attribute__((noinline, aligned(16))) static u32 patched(void)
{
	u32 value;

	__asm__ volatile (".option push\n.option norvc\naddi %0, zero, 1\n.option pop" : "=r"(value));
	return value;
}

void trap_main(void)
{
	u32 cause, epc;

	__asm__ volatile ("csrr %0, mcause\ncsrr %1, mepc" : "=r"(cause), "=r"(epc));
	print("trap ");
	hex(cause);
	print(" at ");
	hex(epc);
	print("\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

int main(void)
{
	u32 vendor, arch;

	/* 115200 bit/s from the 40 MHz crystal: 347 + 4/16 */
	CLK_CONF = 0x03700000U;
	CLKDIV = 347U | (4U << 20);
	print("Hello from RV32IMC on UART0\n");
	__asm__ volatile ("csrr %0, mvendorid\ncsrr %1, marchid" : "=r"(vendor), "=r"(arch));
	print("vendor ");
	hex(vendor);
	print(" arch ");
	hex(arch);
	print("\n");
	for (u32 i = 1U; i <= counter; i++) {
		sum += i * i;
	}
	print("1 to 5 squared: ");
	number(sum);
	print("\n");
	/* Change code that has run, through the RAM's other address. */
	u32 before = 0U, after = 0U;
	volatile u32 *code = (volatile u32 *)((u32)&patched - CODE_TO_DATA);
	for (int i = 0; i < 100; i++) {
		before += patched();
	}
	for (int i = 0; i < 8; i++) {
		if (code[i] == 0x00100513U) {
			code[i] = 0x00200513U;
		}
	}
	__asm__ volatile ("fence.i");
	for (int i = 0; i < 100; i++) {
		after += patched();
	}
	print("code before ");
	number(before);
	print(" after ");
	number(after);
	print("\n");
	print((vendor == 0x612U && arch == 0x80000001U && sum == 55U && before == 100U && after == 200U)
		? "SELFTEST PASS\n" : "SELFTEST FAIL\n");
	while (((STATUS >> 16) & 0x3ffU) != 0U || (FSM_STATUS & 0xf0U) != 0U) {
	}
	return 0;
}
