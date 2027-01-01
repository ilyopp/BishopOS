.text
.global __restore_rt
.type __restore_rt, @function
__restore_rt:
	mov $15, %rax
	syscall
.section .note.GNU-stack,"",@progbits
