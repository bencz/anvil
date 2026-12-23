# Process entry for freestanding qemu-user runs (s390x): reserve the
# 160-byte register save area a callee stores into, call test_main, exit.
	.text
	.globl _start
	.p2align 3
_start:
	aghi %r15,-160
	brasl %r14,test_main
	svc 1
