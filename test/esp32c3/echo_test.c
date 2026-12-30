/* UART0 of the ESP32-C3 answers what it receives: a line at a time, in upper case, with its length. */
typedef unsigned int u32;

#define REG(address) (*(volatile u32 *)(address))
#define UART(offset) REG(0x60000000U + (offset))

static void put(u32 c)
{
	while (((UART(0x1c) >> 16) & 0x3ffU) >= 128U) {
	}
	UART(0) = c;
}

static void print(const char *text)
{
	while (*text != 0) {
		put((u32)*text++);
	}
}

void trap_main(void)
{
	print("SELFTEST FAIL\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

int main(void)
{
	/* The watchdogs that guard a start from the flash: of timer group 0 and of the RTC */
	REG(0x6001f064U) = 0x50d83aa1U;
	REG(0x6001f048U) = 0U;
	REG(0x600080a8U) = 0x50d83aa1U;
	REG(0x60008090U) = 0U;
	/* 115200 bit/s from the 40 MHz crystal: 347 + 4/16 */
	UART(0x78) = 0x03700000U;
	UART(0x14) = 347U | (4U << 20);
	print("echo ready\n");
	for (u32 count = 0U;;) {
		while ((UART(0x1c) & 0x3ffU) == 0U) {
		}
		u32 c = UART(0);

		if (c == '\n') {
			put(' ');
			put('0' + count / 100U);
			put('0' + count / 10U % 10U);
			put('0' + count % 10U);
			put('\n');
			count = 0U;
			continue;
		}
		count++;
		put(c >= 'a' && c <= 'z' ? c - 32U : c);
	}
}
