# Built with test/esp32c3/build.sh, using its start, vectors and SRAM aliases.
	.section .data
results:
	.word	0, 0, 0, 0, 0	# failure, rounds, checksum, depth, UART interrupts

	.text
	.globl	main
main:
	la	s0, results
	li	s1, 0x600c2000
	li	s2, 0x60023000
	li	s3, 0x60000000
	li	t0, -1
	csrw	pmpaddr0, t0
	li	t0, 0x1f		# allow User access to SRAM
	csrw	pmpcfg0, t0
	li	t0, 1
	csrw	0x7e0, t0		# count cycles
	li	t0, 3
	sw	t0, 37*4(s1)		# SYSTIMER comparator 0
	sw	t0, 0x120(s1)
	li	t0, 7
	sw	t0, 21*4(s1)		# UART0
	sw	t0, 0x130(s1)
	li	t0, 0x88
	sw	t0, 0x104(s1)
	li	t0, 0x03700000
	sw	t0, 0x78(s3)
	li	t0, 6
	sw	t0, 0x14(s3)
	li	t0, 0x41000000
	sw	t0, 0(s2)
	li	t0, 0x40000100		# period of 256 ticks at 16 MHz
	sw	t0, 0x34(s2)
	li	t0, 1
	sw	t0, 0x50(s2)
	sw	t0, 0x64(s2)
	la	t0, user
	csrw	mepc, t0
	csrw	mstatus, zero
	mret

# User code uses a0, t0-t2 and ra. The two handlers have private registers.
user:
	lw	t0, 4(s0)
	addi	t0, t0, 1
	sw	t0, 4(s0)
	andi	t1, t0, 1
	addi	t1, t1, 1
	slli	t2, t1, 20
	li	a0, 0x50513		# addi a0, a0, 1 or 2
	or	t2, t2, a0
	la	a0, patched
	li	t0, 0x700000
	sub	a0, a0, t0
	sw	t2, 0(a0)
	fence.i
	li	a0, 0
	call	patched
	bne	a0, t1, trap_main
	lw	t0, 8(s0)
	li	t2, 180
1:	mul	t0, t0, t2
	add	t0, t0, a0
	xor	t0, t0, t2
	addi	t2, t2, -1
	bnez	t2, 1b
	sw	t0, 8(s0)
	wfi
	j	user

	.balign 4
	.option push
	.option norvc
patched:
	addi	a0, a0, 1
	ret
	.option pop

	.globl	interrupt_main
interrupt_main:
	csrr	t3, mcause
	li	t4, 0x80000007
	beq	t3, t4, uart
	li	t4, 0x80000003
	bne	t3, t4, trap_main
	csrr	s4, mepc
	csrr	s5, mstatus
	lw	t3, 12(s0)
	bnez	t3, trap_main
	li	t3, 1
	sw	t3, 12(s0)
	sw	t3, 0x6c(s2)		# acknowledge timer
	li	t3, 4
	sw	t3, 0x194(s1)		# only higher priorities may enter
	li	t3, 0x4000
	sw	t3, 0x10(s3)
	sw	t3, 0xc(s3)
	li	t3, 'O'
	sw	t3, 0(s3)
	li	t3, 'K'
	sw	t3, 0(s3)
	li	t3, 10
	sw	t3, 0(s3)
	lw	s6, 16(s0)
	csrsi	mstatus, 8
1:	lw	t3, 16(s0)
	beq	t3, s6, 1b
	csrci	mstatus, 8
	sw	zero, 0x194(s1)
	sw	zero, 12(s0)
	csrw	mepc, s4
	csrw	mstatus, s5
	mret

uart:
	lw	t5, 12(s0)
	li	t6, 1
	bne	t5, t6, trap_main
	li	t5, 2
	sw	t5, 12(s0)
	sw	zero, 0xc(s3)
	li	t5, 0x4000
	sw	t5, 0x10(s3)
	li	t5, 100
1:	addi	t5, t5, -1
	bnez	t5, 1b
	lw	t5, 16(s0)
	addi	t5, t5, 1
	sw	t5, 16(s0)
	sw	t6, 12(s0)
	mret

	.globl	trap_main
trap_main:
	li	t0, 1
	sw	t0, 0(s0)
1:	j	1b
