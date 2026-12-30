/*
 * Loops that wait for UART0, one kind for each letter that comes on the console: poll.py. The two bits above the letter
 * choose the CPU clock: 1 = 80 MHz, 2 = 160 MHz, 3 = 20 MHz, as after a reset.
 */
typedef unsigned int u32;

#define WORD(address) (*(volatile u32 *)(address))
#define UART(offset) WORD(0x60000000U + (offset))
#define SYS(offset) WORD(0x60023000U + (offset))
#define TIMG(offset) WORD(0x6001f000U + (offset))
#define RANDOM WORD(0x600260b0U)
#define INTC(offset) WORD(0x600c2000U + (offset))
#define SYSTEM(offset) WORD(0x600c0000U + (offset))
#define UART_CLOCK 0x03700000U
#define SENDING 0x6cU
#define ROUNDS 5U

/* Waits while the transmitter is busy, with more instructions in each turn. */
#define WAIT(head, body, tail) \
	__asm__ volatile (".option push\n.option norvc\n" head "\n1:\n" body "\nlw t0, 0x6c(%[uart])\nbnez t0, 1b\n" tail \
		"\n.option pop" : [a] "+r"(a), [b] "+r"(b) \
		: [uart] "r"(0x60000000U), [memory] "r"(&memory), [random] "r"(0x600260b0U) \
		: "t0", "t1", "t2", "ra", "memory")

volatile u32 trap_pc, trap_clock;
static volatile u32 memory;
static u32 sum;

static void put(char c)
{
	while (((UART(0x1c) >> 16) & 0x3ffU) >= 128U) {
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

static inline u32 clock(void)
{
	u32 value;

	__asm__ volatile ("csrr %0, 0x7e2" : "=r"(value));
	return value;
}

static void mix(u32 value)
{
	sum = (sum ^ value) * 16777619U;
}

__attribute__((noreturn)) void trap_main(void)
{
	print("SELFTEST FAIL\n");
	for (;;) {
		__asm__ volatile ("wfi");
	}
}

/* The clock and the instruction at which the interrupt came. */
__attribute__((naked)) void interrupt_main(void)
{
	__asm__ volatile (
		"addi sp, sp, -16\n"
		"sw t0, 0(sp)\n"
		"sw t1, 4(sp)\n"
		"csrr t0, 0x7e2\n"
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

/* Traps of the turns: one that goes on behind an ecall, one that goes back to t2 without mret. */
extern char after_ecall[], back_to_t2[];
__asm__ (
	".text\n.option push\n.option norvc\n"
	".balign 256\nafter_ecall: csrr t1, mepc\naddi t1, t1, 4\ncsrw mepc, t1\nmret\n"
	".balign 256\nback_to_t2: jr t2\n"
	".option pop");

/* Returns the vector before. */
static u32 vector(u32 handler)
{
	u32 before;

	__asm__ volatile ("csrrw %0, mtvec, %1" : "=r"(before) : "r"(handler));
	return before;
}

/* One wait of the kind; what it leaves in the registers comes back in the sum. */
static void wait_for(char kind)
{
	u32 a = 0x100U, b = 0U, trap;

	switch (kind) {
	case 'a':	/* only the read */
		WAIT("", "", "");
		break;
	case 'b':	/* five instructions: the end of a batch is anywhere in a turn */
		WAIT("", "lw t1, 0x6c(%[uart])\nadd t1, t1, t1\nxor %[b], t1, t1", "");
		break;
	case 'c':	/* a limit */
		WAIT("", "addi %[a], %[a], 1", "");
		break;
	case 'd':	/* counts in memory */
		WAIT("", "lw t1, 0(%[memory])\naddi t1, t1, 1\nsw t1, 0(%[memory])\nli t1, 0", "");
		a = memory;
		break;
	case 'e':	/* a read with an effect whose value is not used */
		WAIT("", "lw x0, 0(%[random])", "");
		a = RANDOM;
		break;
	case 'g':	/* a trap in each turn, to the next instruction */
		trap = vector((u32)after_ecall);
		WAIT("", "ecall", "");
		vector(trap);
		break;
	case 'h':	/* a load in each turn that faults, and the handler starts the next turn */
		trap = vector((u32)back_to_t2);
		__asm__ volatile (".option push\n.option norvc\nla t2, 1f\n1: lw t0, 0x6c(%[uart])\nbeqz t0, 2f\n"
			"lw t1, 0(x0)\n2: csrr %[a], mstatus\n.option pop" : [a] "=r"(a) : [uart] "r"(0x60000000U) : "t0", "t1", "t2");
		vector(trap);
		break;
	case 'i':	/* a function that writes nothing */
		WAIT("j 1f\n3: lw t0, 0x1c(%[uart])\nret", "jal ra, 3b", "");
		break;
	case 'j':	/* a function that keeps its return address on the stack */
		WAIT("j 1f\n3: addi sp, sp, -16\nsw ra, 12(sp)\nlw t0, 0x1c(%[uart])\nlw ra, 12(sp)\naddi sp, sp, 16\nret",
			"jal ra, 3b", "");
		break;
	case 'n':	/* the state is the same every second turn */
		WAIT("", "xori %[a], %[a], 1", "");
		break;
	case 'o':	/* a long turn */
		WAIT("", ".rept 40\nnop\n.endr", "");
		break;
	case 'q':	/* sets the clock back in each turn */
		WAIT("", "csrwi 0x7e2, 0", "");
		break;
	case 'r':	/* the clock in each turn */
		WAIT("", "csrr %[a], 0x7e2", "");
		break;
	case 's':	/* a store that a later instruction of the turn takes back */
		WAIT("", "li t1, 5\nsw t1, 0(%[memory])\nli t1, 0", "");
		a = memory;
		break;
	default:
		trap_main();
	}
	u32 end = clock();
	mix(end);
	mix(a);
	mix(b);
}

/* The slow clock makes the calibration ready at some time. No event tells of it. */
static u32 calibration(void)
{
	u32 ready;

	TIMG(0x68) = 0U;
	TIMG(0x68) = 0x80040000U;
	__asm__ volatile (".option push\n.option norvc\n1: lw t1, 0x1c(%1)\nlw %0, 0x68(%2)\nslli %0, %0, 16\n"
		"bgez %0, 1b\n.option pop" : "=&r"(ready) : "r"(0x60000000U), "r"(0x6001f000U) : "t1");
	return clock();
}

static void interrupted(void)
{
	INTC(37U * 4U) = 3U;
	INTC(0x120) = 1U;
	INTC(0x104) = 1U << 3;
	SYS(0x34) = 0x40000400U;	/* 1024 ticks at 16 MHz */
	SYS(0x50) = 1U;
	SYS(0x64) = 1U;
	SYS(0) = 0x41000000U;
	__asm__ volatile ("csrsi mstatus, 8\n.option push\n.option norvc\n1: lw t1, 0x1c(%0)\nlw t0, 0(%1)\n"
		"beqz t0, 1b\n.option pop" : : "r"(0x60000000U), "r"(&trap_pc) : "t0", "t1", "memory");
	mix(clock());
	mix(trap_pc);
	mix(trap_clock);
}

int main(void)
{
	char kind;

	__asm__ volatile ("csrwi 0x7e0, 1" : : : "memory");
	UART(0x78) = UART_CLOCK;
	UART(0x14) = 100U;
	kind = (char)UART(0);
	u32 rate = (u32)kind >> 5;
	kind = (char)(0x60U | ((u32)kind & 0x1fU));
	if (rate != 3U) {
		SYSTEM(8) = (SYSTEM(8) & ~7U) | 4U | (rate - 1U);	/* the PLL of 480 MHz, by 6 or by 3 */
		SYSTEM(0x58) = (SYSTEM(0x58) & ~0xfffU) | (1U << 10);
	}
	for (u32 i = 0; i < ROUNDS; i++) {
		if (kind == 'f') {
			mix(calibration());
		} else if (kind == 'k') {
			interrupted();
			break;
		} else if (kind == 'l') {	/* a character from outside */
			while (!(UART(0x1c) & 0x3ffU)) {
			}
			mix(clock());
			mix(UART(0));
			break;
		} else {
			UART(0) = '.';
			wait_for(kind);
		}
	}
	UART(0x14) = 8U;	/* the output fast: its own waits are few */
	print("SUM");
	hex(sum);
	print("\nSELFTEST PASS\n");
	while (((UART(0x1c) >> 16) & 0x3ffU) || UART(SENDING)) {
	}
	return 0;
}
