	.code16
	.text
	.globl _start
_start:
	cli
	xorw %ax, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %ss
	movw $0x7c00, %sp
	sti
	movw $dap, %si
	movb $0x42, %ah
	int $0x13
	jc fail
	ljmp $0, $0x8000
fail:
	movw $msg, %si
1:	lodsb
	testb %al, %al
	jz 2f
	movb $0x0e, %ah
	xorw %bx, %bx
	int $0x10
	jmp 1b
2:	hlt
	jmp 2b
msg:
	.asciz "Bishop: the boot loader cannot be read"
	.org 0x1a0
dap:
	.byte 16, 0
count:
	.word 0
	.word 0x8000, 0
lba:
	.quad 0
	.org 0x1b8
