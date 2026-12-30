# Entry in the RAM's instruction address, everything else through its data address.
	.section .text.start
	.globl _start
_start:
	la	sp, stack_top
	la	t0, trap
	csrw	mtvec, t0
	call	main
	# The end, seen from outside: the CPU sleeps for good.
1:	wfi
	j	1b
	# The vector table: exceptions, then the interrupts 1 to 31, 4 bytes each.
	.balign 256
	.option push
	.option norvc
trap:
	j	trap_main
	.rept	31
	j	interrupt_main
	.endr
	.option pop
	.weak	interrupt_main
interrupt_main:
	j	trap_main
