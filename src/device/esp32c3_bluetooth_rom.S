/* ESP32-C3 companion ROM. Only the device registers hold writable state. */
	.set STATUS, 0
	.set TX, 4
	.set READY, 8
	.set LENGTH, 12
	.set RX, 16
	.set SENT, 20
	.set AVAILABLE, 24
	.set RECEIVE, 28
	.set HANDLE, 32

	.text
	.option norelax
name:	.asciz "btAthrill"

	/* Addresses from the program's ELF, filled at startup. */
	.org 0x40
	.global create, delete, delay
create:	.word 0
delete:	.word 0
delay:	.word 0

	.macro function label
	.balign 4
	.global \label
\label:
	li t0, 0x600f0000
	.endm

	.macro call_guest slot
	la t1, \slot
	lw t1, 0(t1)
	jalr t1
	.endm

	function init
	lw t1, STATUS(t0)
	bnez t1, bad_state
	beqz a0, bad_argument
	addi sp, sp, -16
	sw ra, 12(sp)
	la a0, task
	la a1, name
	li a2, 4096
	li a3, 0
	li a4, 23
	addi a5, t0, HANDLE
	li a6, 0
	call_guest create
	lw ra, 12(sp)
	addi sp, sp, 16
	beqz a0, no_memory
	li t0, 0x600f0000
	li t1, 1
	sw t1, STATUS(t0)
	j ok
no_memory:
	li a0, 0x101
	ret
bad_argument:
	li a0, 0x102
	ret
bad_state:
	li a0, 0x103
	ret

	function enable
	lw t1, STATUS(t0)
	li t2, 1
	bne t1, t2, bad_state
	bne a0, t2, bad_argument
	li t1, 2
	sw t1, STATUS(t0)
	j ok

	function disable
	lw t1, STATUS(t0)
	li t2, 2
	bne t1, t2, bad_state
	li t1, 1
	sw t1, STATUS(t0)
	sw zero, AVAILABLE(t0)
	sw zero, RECEIVE(t0)
	j ok

	function deinit
	lw t1, STATUS(t0)
	li t2, 1
	bne t1, t2, bad_state
	addi sp, sp, -16
	sw ra, 12(sp)
	lw a0, HANDLE(t0)
	call_guest delete
	lw ra, 12(sp)
	addi sp, sp, 16
	li t0, 0x600f0000
	sw zero, STATUS(t0)
	j ok

	function get_status
	lw a0, STATUS(t0)
	ret

	function check_send_available
	lw a0, READY(t0)
	ret

	function send_packet
	lw t1, STATUS(t0)
	li t2, 2
	bne t1, t2, done
	slli a1, a1, 16
	srli a1, a1, 16
	beqz a1, done
send:
	lbu t1, 0(a0)
	sw t1, TX(t0)
	addi a0, a0, 1
	addi a1, a1, -1
	bnez a1, send
done:
	ret

	function register_callback
	lw t1, STATUS(t0)
	li t2, 2
	bne t1, t2, disabled
	lw t1, 0(a0)
	lw t2, 4(a0)
	sw t1, AVAILABLE(t0)
	sw t2, RECEIVE(t0)
	j ok
disabled:
	li a0, -1
	ret

	.global power
power:
ok:
	li a0, 0
	ret

	/* The task never returns. Its stack holds up to 258 bytes of H4 event
	 * or 32 bytes of ACL data. s0 survives the calls back into the host. */
task:
	addi sp, sp, -272
	li s0, 0x600f0000
again:
	lw t0, SENT(s0)
	beqz t0, next
	sw t0, SENT(s0)
	lw t0, AVAILABLE(s0)
	beqz t0, next
	jalr t0
next:
	lw a1, LENGTH(s0)
	beqz a1, sleep
	mv t0, sp
	add t1, sp, a1
read:
	lw t2, RX(s0)
	sb t2, 0(t0)
	addi t0, t0, 1
	bne t0, t1, read
	lw t0, RECEIVE(s0)
	beqz t0, next
	mv a0, sp
	jalr t0
	j next
sleep:
	li a0, 1
	call_guest delay
	j again
