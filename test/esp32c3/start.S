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
	.balign 256
trap:
	j	trap_main
