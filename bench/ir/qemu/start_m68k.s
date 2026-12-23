| Process entry for freestanding qemu-user runs (m68k): call test_main, exit.
	.text
	.globl _start
_start:
	jsr test_main
	move.l %d0,%d1
	moveq #1,%d0
	trap #0
	.section .note.GNU-stack,"",@progbits
