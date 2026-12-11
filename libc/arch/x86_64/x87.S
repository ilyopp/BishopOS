.text
.global ldexpl
ldexpl:
	mov %edi, -4(%rsp)
	fildl -4(%rsp)
	fldt 8(%rsp)
	fscale
	fstp %st(1)
	ret

.global fmodl
fmodl:
	fldt 24(%rsp)
	fldt 8(%rsp)
1:	fprem
	fnstsw %ax
	testb $4, %ah
	jnz 1b
	fstp %st(1)
	ret

.global sinl
sinl:
	fldt 8(%rsp)
	fsin
	ret

.global cosl
cosl:
	fldt 8(%rsp)
	fcos
	ret

.global atan2l
atan2l:
	fldt 8(%rsp)
	fldt 24(%rsp)
	fpatan
	ret

.global log2l
log2l:
	fld1
	fldt 8(%rsp)
	fyl2x
	ret

.global __exp2_core
__exp2_core:
	fldt 8(%rsp)
	fld %st(0)
	frndint
	fsubr %st(0), %st(1)
	fxch %st(1)
	f2xm1
	fld1
	faddp
	fscale
	fstp %st(1)
	ret

.global __f2xm1
__f2xm1:
	fldt 8(%rsp)
	f2xm1
	ret

.global sqrt
sqrt:
	sqrtsd %xmm0, %xmm0
	ret
.section .note.GNU-stack,"",@progbits
