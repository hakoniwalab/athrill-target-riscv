typedef unsigned int u32;
typedef unsigned char byte;

#define WORD(address) (*(volatile u32 *)(address))
#define GPIO(o) WORD(0x60004000U + (o))
#define MUX(p) WORD(0x60009004U + 4 * (p))
#define I2C(o) WORD(0x60013000U + (o))
#define LEDC(o) WORD(0x60019000U + (o))
#define SPI(o) WORD(0x60024000U + (o))
#define DMA(o) WORD(0x6003f000U + (o))
#define ADC(o) WORD(0x60040000U + (o))
#define MATRIX(o) WORD(0x600c2000U + (o))
#define BUTTON (1U << 9)
#define PIN (1U << 6)

enum { LED, GP, BUS, FRAM, COPY, SAR, PARTS };

/* link.ld puts .rodata first in .data. Keep the interrupt dispatch free of jump tables. */
static volatile struct {
	u32 magic, failure, rounds[PARTS], edges, checksum;
	u32 sent, seen, passed, last[PARTS], period[PARTS];
} state __attribute__((section(".rodata"))) = { .magic = 0x49334333 };

static void put(char c)
{
	while ((WORD(0x6000001c) >> 16 & 0x3ff) >= 128) {
	}
	WORD(0x60000000) = c;
	state.sent++;
}

static void print(const char *s)
{
	while (*s)
		put(*s++);
}

static __attribute__((noinline)) void check(int ok, u32 number)
{
	if (ok)
		return;
	state.failure = number;
	print("SELFTEST FAIL ");
	if (number >= 10)
		put('1');
	put('0' + number % 10);
	put('\n');
	for (;;)
		__asm__ volatile ("wfi");
}

void trap_main(void)
{
	check(0, 1);
}

static void read_value(u32 value)
{
	state.checksum = state.checksum * 33 + value;
}

static void round_done(u32 part, char mark)
{
	WORD(0x60023004) = 1U << 30;
	u32 now = WORD(0x60023044);
	state.period[part] = now - state.last[part];
	state.last[part] = now;
	state.rounds[part]++;
	put(mark);
	if (part == SAR && !(state.rounds[SAR] & 15))
		put('\n');
	if (state.passed)
		return;
	for (u32 i = 0; i < PARTS; i++)
		if (state.rounds[i] < 3)
			return;
	check(state.seen == 3, 2);
	state.passed = 1;
	print("\nSELFTEST PASS\n");
}

static void fade(u32 up)
{
	LEDC(8) = up ? 0 : 16 << 4;
	LEDC(12) = 0x80000000U | (up << 30) | (8 << 20) | (1 << 10) | 2;
	LEDC(0) = 0x14;
}

static void led(void)
{
	LEDC(0xcc) = 16;
	u32 up = state.rounds[LED] & 1;
	u32 duty = LEDC(0x10);
	read_value(duty);
	check(duty == (up ? 0 : 16 << 4), 3);
	fade(up);
	round_done(LED, up ? 'v' : '^');
}

static void gpio(void)
{
	GPIO(0x4c) = BUTTON;
	state.edges++;
	u32 high = !!(GPIO(0x3c) & BUTTON);
	read_value(high);
	put(high ? '+' : '-');
}

#define DATA I2C(0x1c)
#define CMD(n) I2C(0x58 + 4 * (n))
#define START 0x3000
#define SEND(n) (0x900 | (n))
#define STOP 0x1000
#define END 0x2000
#define RX_WATERMARK 1
#define END_DETECT 8
#define FIFO_ERROR 0x44
#define COMPLETE 0x80
#define NACK 0x400

enum { FIRST, SECOND, POLL, PAGE, WAI };
static u32 transfer, received;

static byte value(u32 i)
{
	return state.rounds[BUS] + 17 * i;
}

static void i2c_start(u32 next)
{
	transfer = next;
	I2C(0x24) = ~0U;
	I2C(0x28) = (next == FIRST ? END_DETECT : COMPLETE) | FIFO_ERROR;
	if (next == PAGE)
		I2C(0x28) |= RX_WATERMARK;
	I2C(4) = 0x30;
}

static void write_page(void)
{
	DATA = 0xa0;
	DATA = 0;
	DATA = 0;
	for (u32 i = 0; i < 16; i++)
		DATA = value(i);
	CMD(0) = START;
	CMD(1) = SEND(19);
	CMD(2) = END;
	i2c_start(FIRST);
}

static void read_register(u32 address, u32 count)
{
	DATA = address;
	DATA = 0;
	if (count > 1)
		DATA = 0;
	DATA = address + 1;
	CMD(0) = START;
	CMD(1) = SEND(count > 1 ? 3 : 2);
	CMD(2) = START;
	CMD(3) = SEND(1);
	u32 last = 4;
	if (count > 1)
		CMD(last++) = 0x1800 | (count - 1);
	CMD(last) = 0x1c01;
	CMD(last + 1) = STOP;
	received = 0;
	i2c_start(count == 1 ? WAI : PAGE);
}

static void i2c(void)
{
	u32 raw = I2C(0x20);
	check(!(raw & FIFO_ERROR) && (!(raw & NACK) || transfer == POLL), 4);
	if (transfer == PAGE) {
		while ((I2C(8) >> 8) & 63) {
			u32 byte = DATA;
			read_value(byte);
			check(byte == value(received++), 5);
		}
		I2C(0x24) = RX_WATERMARK;
		if (!(raw & COMPLETE))
			return;
	}
	if (transfer == FIRST) {
		/* END keeps the bus between the two halves of the page. */
		for (u32 i = 16; i < 32; i++)
			DATA = value(i);
		CMD(0) = SEND(16);
		CMD(1) = STOP;
		i2c_start(SECOND);
	} else if (transfer == SECOND || (transfer == POLL && (raw & NACK))) {
		DATA = 0xa0;
		CMD(0) = START;
		CMD(1) = SEND(1);
		CMD(2) = STOP;
		i2c_start(POLL);
	} else if (transfer == POLL) {
		read_register(0xa0, 32);
	} else if (transfer == PAGE) {
		check(received == 32, 6);
		read_register(0x1c, 1);
	} else {
		u32 wai = DATA;
		read_value(wai);
		check(wai == 0x10, 7);
		round_done(BUS, 'i');
		write_page();
	}
}

struct descriptor {
	u32 header, buffer, next;
};

static void link(volatile struct descriptor *d, volatile void *buffer, u32 size, u32 next)
{
	d->header = 0x80000000U | (next ? 0 : 0x40000000U) | (size << 12) | size;
	d->buffer = (u32)buffer;
	d->next = next;
}

static volatile struct descriptor tx[2], rx[2], from, to;
static volatile byte block[32], reply[32];
static volatile u32 source[512], target[512];

static void copy(void)
{
	for (u32 i = 0; i < 512; i++)
		source[i] = state.rounds[COPY] + i;
	link(&from, source, sizeof(source), 0);
	link(&to, target, sizeof(target), 0);
	DMA(0x140) = 0x400000 | ((u32)&to & 0xfffff);
	DMA(0x1a0) = 0x200000 | ((u32)&from & 0xfffff);
}

static void copied(void)
{
	DMA(0x1c) = ~0U;
	for (u32 i = 0; i < 512; i++) {
		u32 word = target[i];
		check(word == source[i], 8);
		read_value(word);
	}
	round_done(COPY, 'd');
	copy();
}

enum { MCP = 0, WRITE = 2, READ = 3, WREN = 6 };
static u32 opcode;

static void spi_start(u32 op)
{
	opcode = op;
	SPI(0x38) = ~0U;
	SPI(0x20) = op ? 0x3d : 0x3e;
	SPI(0x30) = 0;
	SPI(0x18) = (7 << 28) | op;
	SPI(0x1c) = 255;
	if (op == WREN) {
		SPI(0x10) = 0x80000000U;
	} else if (op == WRITE || op == READ) {
		SPI(0x10) = op == WRITE ? 0xc8000000U : 0xd0000000U;
		SPI(0x30) = op == WRITE ? 1 << 28 : 1 << 27;
	} else {
		SPI(0x10) = 0x18000001;
		SPI(0x1c) = 23;
		SPI(0x98) = 0x4006;
	}
	SPI(0) = 1 << 24;
}

static void spi(void)
{
	check(!(SPI(0x3c) & 3), 9);
	if (opcode == WREN) {
		for (u32 i = 0; i < 32; i++)
			block[i] = state.rounds[FRAM] ^ i;
		link(tx, block, 16, (u32)&tx[1]);
		link(tx + 1, block + 16, 16, 0);
		DMA(0xe0) = 0x200000 | ((u32)tx & 0xfffff);
		spi_start(WRITE);
	} else if (opcode == WRITE) {
		check(DMA(0) & 0x100, 10);
		link(rx, reply, 16, (u32)&rx[1]);
		link(rx + 1, reply + 16, 16, 0);
		DMA(0x80) = 0x400000 | ((u32)rx & 0xfffff);
		spi_start(READ);
	} else if (opcode == READ) {
		check(DMA(0) & 2, 11);
		DMA(0xc) = ~0U;
		for (u32 i = 0; i < 32; i++) {
			u32 byte = reply[i];
			check(byte == block[i], 12);
			read_value(byte);
		}
		spi_start(MCP);
	} else {
		u32 data = SPI(0x98);
		u32 code = (data & 0xf00) | (data >> 16 & 255);
		read_value(code);
		check(code == 1024, 13);
		round_done(FRAM, 's');
		spi_start(WREN);
	}
}

static u32 channel;

static void sample(void)
{
	ADC(0x20) = 0;
	ADC(0x20) = 0xa1800000U | (channel << 25);
}

static void adc(void)
{
	ADC(0x4c) = 1U << 31;
	u32 code = ADC(0x2c);
	read_value(code);
	/* The board sets full scale to 2805760 uV at attenuation 3. */
	if (!channel) {
		check(code == 802 || code == 1240, 14);
		state.seen |= code == 802 ? 1 : 2;
	} else {
		check(code == (channel == 3 ? 4095 : 1204 * channel), 15);
	}
	channel = (channel + 1) & 3;
	sample();
	if (!channel) {
		round_done(SAR, 'a');
		u32 out = GPIO(4);
		read_value(out);
		GPIO(4) = out ^ PIN;
		round_done(GP, 'g');
	}
}

__attribute__((interrupt)) void interrupt_main(void)
{
	volatile u32 cause;
	__asm__ volatile ("csrr %0, mcause" : "=r"(cause));
	if (cause == 0x80000001U)
		gpio();
	else if (cause == 0x80000002U)
		led();
	else if (cause == 0x80000003U)
		i2c();
	else if (cause == 0x80000004U)
		spi();
	else if (cause == 0x80000005U)
		copied();
	else if (cause == 0x80000006U)
		adc();
	else
		trap_main();
}

int main(void)
{
	WORD(0x600c0058) = 1 << 10;
	WORD(0x600c0008) = 13;
	WORD(0x60000078) = 0x03700000;
	WORD(0x60000014) = 40;

	MATRIX(16 * 4) = 1;
	MATRIX(23 * 4) = 2;
	MATRIX(29 * 4) = 3;
	MATRIX(19 * 4) = 4;
	MATRIX(45 * 4) = 5;
	MATRIX(43 * 4) = 6;
	for (u32 i = 1; i <= 6; i++)
		MATRIX(0x114 + 4 * i) = 1;
	MATRIX(0x194) = 1;
	MATRIX(0x104) = 0x7e;

	MUX(5) = MUX(6) = 0x1000;
	GPIO(0x554 + 5 * 4) = 45;
	GPIO(0x20) = PIN;
	GPIO(0x74 + 9 * 4) = (1 << 13) | (3 << 7);
	LEDC(0xd0) = 1;
	LEDC(0xc8) = 16;
	fade(1);
	LEDC(0xa0) = (1 << 25) | (40 << 12) | 5;

	I2C(0) = 19;
	I2C(0x38) = 18;
	I2C(0x18) = 0x4007;
	write_page();

	DMA(0xa0) = DMA(0x100) = 0;
	DMA(0x130) = 16;
	DMA(0x18) = 2;
	SPI(0xe8) = 3;
	SPI(0x0c) = 19 << 12;
	SPI(0x14) = 15 << 27;
	SPI(0x34) = 1 << 12;
	spi_start(WREN);
	copy();

	ADC(0) = 128 << 7;
	ADC(0x54) = 0;
	ADC(0x40) = 1U << 31;
	sample();
	__asm__ volatile ("csrsi mstatus, 8" ::: "memory");
	for (;;)
		__asm__ volatile ("wfi");
}
