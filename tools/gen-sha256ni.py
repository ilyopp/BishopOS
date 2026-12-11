import sys

K = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]

RAX, RCX, RSI, RDI = 0, 1, 6, 7
MSG, ST0, ST1, TMP = 0, 1, 2, 7
M = [3, 4, 5, 6]
out = []


def emit(*b):
    out.append('\t.byte ' + ','.join('0x%02x' % x for x in b))


def rr(prefix, op, dst, src, imm=None):
    b = list(prefix) + list(op) + [0xc0 | dst << 3 | src]
    if imm is not None:
        b.append(imm)
    emit(*b)


def rm(prefix, op, reg, base, disp):
    emit(*(list(prefix) + list(op) + [0x80 | reg << 3 | base] + list(disp.to_bytes(4, 'little'))))


def movdqu_load(dst, base, disp):
    rm([0xf3], [0x0f, 0x6f], dst, base, disp)


def movdqu_store(src, base, disp):
    rm([0xf3], [0x0f, 0x7f], src, base, disp)


def movdqa(dst, src):
    rr([0x66], [0x0f, 0x6f], dst, src)


def pshufb(dst, src):
    rr([0x66], [0x0f, 0x38, 0x00], dst, src)


def paddd(dst, src):
    rr([0x66], [0x0f, 0xfe], dst, src)


def pshufd(dst, src, imm):
    rr([0x66], [0x0f, 0x70], dst, src, imm)


def palignr(dst, src, imm):
    rr([0x66], [0x0f, 0x3a, 0x0f], dst, src, imm)


def pblendw(dst, src, imm):
    rr([0x66], [0x0f, 0x3a, 0x0e], dst, src, imm)


def punpckhqdq(dst, src):
    rr([0x66], [0x0f, 0x6d], dst, src)


def rnds2(dst, src):
    rr([], [0x0f, 0x38, 0xcb], dst, src)


def msg1(dst, src):
    rr([], [0x0f, 0x38, 0xcc], dst, src)


def msg2(dst, src):
    rr([], [0x0f, 0x38, 0xcd], dst, src)


def four(i, m0, m1, m2, m3):
    if i < 16:
        movdqu_load(m0, RSI, i * 4)
        movdqu_load(TMP, RCX, 256)
        pshufb(m0, TMP)
    movdqu_load(MSG, RCX, i * 4)
    paddd(MSG, m0)
    rnds2(ST1, ST0)
    if 12 <= i < 60:
        movdqa(TMP, m0)
        palignr(TMP, m3, 4)
        paddd(m1, TMP)
        msg2(m1, m0)
    punpckhqdq(MSG, MSG)
    rnds2(ST0, ST1)
    if 4 <= i < 52:
        msg1(m3, m0)


print('.text')
print('.global __sha256_ni_ok')
print('__sha256_ni_ok:')
print('\tpush %rbx')
print('\txor %eax, %eax')
print('\tcpuid')
print('\tcmp $7, %eax')
print('\tjb .Lno')
print('\tmov $1, %eax')
print('\tcpuid')
print('\tmov %ecx, %esi')
print('\tmov $7, %eax')
print('\txor %ecx, %ecx')
print('\tcpuid')
print('\tshr $29, %ebx')
print('\tand $1, %ebx')
print('\tjz .Lno')
print('\tand $0x80200, %esi')
print('\tcmp $0x80200, %esi')
print('\tjne .Lno')
print('\tmov $1, %eax')
print('\tpop %rbx')
print('\tret')
print('.Lno:')
print('\txor %eax, %eax')
print('\tpop %rbx')
print('\tret')
print()
print('.global __sha256_ni')
print('__sha256_ni:')
print('\tshl $6, %rdx')
print('\tadd %rsi, %rdx')
print('\tlea .Lk(%rip), %rcx')
print('\tlea -40(%rsp), %rax')
movdqu_load(ST0, RDI, 0)
movdqu_load(ST1, RDI, 16)
pshufd(ST0, ST0, 0xb1)
pshufd(ST1, ST1, 0x1b)
movdqa(TMP, ST0)
palignr(ST0, ST1, 8)
pblendw(ST1, TMP, 0xf0)
for line in out:
    print(line)
out.clear()
print('.Lloop:')
movdqu_store(ST0, RAX, 0)
movdqu_store(ST1, RAX, 16)
for i in range(0, 64, 16):
    four(i, M[0], M[1], M[2], M[3])
    four(i + 4, M[1], M[2], M[3], M[0])
    four(i + 8, M[2], M[3], M[0], M[1])
    four(i + 12, M[3], M[0], M[1], M[2])
movdqu_load(TMP, RAX, 0)
paddd(ST0, TMP)
movdqu_load(TMP, RAX, 16)
paddd(ST1, TMP)
for line in out:
    print(line)
out.clear()
print('\tadd $64, %rsi')
print('\tcmp %rdx, %rsi')
print('\tjne .Lloop')
pshufd(ST0, ST0, 0x1b)
pshufd(ST1, ST1, 0xb1)
movdqa(TMP, ST0)
pblendw(ST0, ST1, 0xf0)
palignr(ST1, TMP, 8)
movdqu_store(ST0, RDI, 0)
movdqu_store(ST1, RDI, 16)
for line in out:
    print(line)
print('\tret')
print()
print('.data')
print('.Lk:')
for i in range(0, 64, 4):
    print('\t.long ' + ', '.join('0x%08x' % k for k in K[i:i + 4]))
print('\t.byte ' + ','.join('0x%02x' % x for x in [3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12]))
