	.code16
	.section .start, "ax"
	.globl _start
_start:
	jmp 1f
	.ascii "BISHOPBOOT"
1:	cli
	xorw %ax, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %ss
	movl $0x7c00, %esp
	movb %dl, boot_drive
	movw $0x2401, %ax
	int $0x15
	inb $0x92, %al
	orb $2, %al
	andb $0xfe, %al
	outb %al, $0x92
	calll unreal
	sti
	cld
	movl $__bss, %edi
	movl $__end, %ecx
	subl %edi, %ecx
	xorl %eax, %eax
	addr32 rep stosb
	calll bios_main
4:	hlt
	jmp 4b

	.globl bios_int
bios_int:
	pushal
	pushw %es
	movl 38(%esp), %eax
	movb %al, int_n
	movl 42(%esp), %esi
	movl %esi, regs_ptr
	movw 28(%esi), %ax
	movw %ax, %es
	movl 0(%esi), %eax
	movl 4(%esi), %ebx
	movl 8(%esi), %ecx
	movl 12(%esi), %edx
	movl 20(%esi), %edi
	movl 24(%esi), %ebp
	movl 16(%esi), %esi
	.byte 0xcd
int_n:
	.byte 0
	pushfl
	pushl %esi
	movl regs_ptr, %esi
	popl 16(%esi)
	popl 32(%esi)
	movl %eax, 0(%esi)
	movl %ebx, 4(%esi)
	movl %ecx, 8(%esi)
	movl %edx, 12(%esi)
	movl %edi, 20(%esi)
	movl %ebp, 24(%esi)
	movw %es, %ax
	movw %ax, 28(%esi)
	calll unreal
	popw %es
	popal
	retl

unreal:
	pushfl
	cli
	lgdtl gdtr
	movl %cr0, %eax
	orb $1, %al
	movl %eax, %cr0
	jmp 1f
1:	movw $8, %bx
	movw %bx, %ds
	movw %bx, %es
	movw %bx, %fs
	movw %bx, %gs
	andb $0xfe, %al
	movl %eax, %cr0
	ljmp $0, $2f
2:	xorw %ax, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %fs
	movw %ax, %gs
	popfl
	retl

	.globl memcpy
memcpy:
	pushl %esi
	pushl %edi
	movl 12(%esp), %edi
	movl 16(%esp), %esi
	movl 20(%esp), %ecx
	movl %edi, %eax
	cld
	addr32 rep movsb
	popl %edi
	popl %esi
	retl

	.globl memset
memset:
	pushl %edi
	movl 8(%esp), %edi
	movl 12(%esp), %eax
	movl 16(%esp), %ecx
	pushl %edi
	cld
	addr32 rep stosb
	popl %eax
	popl %edi
	retl

	.globl linux_jump
linux_jump:
	cli
	movw $0x2000, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %fs
	movw %ax, %gs
	movw %ax, %ss
	movl $0xe000, %esp
	ljmp $0x2020, $0

	.balign 8
gdt:
	.quad 0
	.quad 0x00cf92000000ffff
gdtr:
	.word 15
	.long gdt
regs_ptr:
	.long 0
	.globl boot_drive
boot_drive:
	.byte 0
