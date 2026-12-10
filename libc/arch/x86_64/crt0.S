.text
.global _start
_start:
	xor %ebp, %ebp
	mov %rsp, %rdi
	and $-16, %rsp
	call __libc_start
	hlt
.section .note.GNU-stack,"",@progbits
