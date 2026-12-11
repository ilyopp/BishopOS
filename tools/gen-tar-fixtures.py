import io
import os
import sys
import tarfile

out = sys.argv[1]


def member(t, name, data=b'x', typ=tarfile.REGTYPE, link='', mode=0o644):
    i = tarfile.TarInfo(name)
    i.type = typ
    i.linkname = link
    i.mode = mode
    i.mtime = 1000000000
    if typ == tarfile.REGTYPE:
        i.size = len(data)
        t.addfile(i, io.BytesIO(data))
    else:
        t.addfile(i)


def archive(name, fmt, members):
    with tarfile.open(os.path.join(out, name), 'w', format=fmt) as t:
        for m in members:
            member(t, *m[0], **m[1])


U, P, G = tarfile.USTAR_FORMAT, tarfile.PAX_FORMAT, tarfile.GNU_FORMAT
archive('escape.tar', U, [
    (('../up',), {}),
    (('a/../../up2',), {}),
    (('/abs',), {'data': b'abs\n'}),
    (('ok',), {'data': b'ok\n'}),
])
archive('through-link.tar', U, [
    (('lnk',), {'typ': tarfile.SYMTYPE, 'link': '../victim'}),
    (('lnk/file',), {'data': b'pwned\n'}),
    (('lnk',), {'data': b'plain\n'}),
])
archive('dir-swap.tar', U, [
    (('a',), {'typ': tarfile.DIRTYPE, 'mode': 0o777}),
    (('a',), {'typ': tarfile.SYMTYPE, 'link': '../victim'}),
])
archive('hardlinks.tar', U, [
    (('f',), {'data': b'f\n'}),
    (('f',), {'typ': tarfile.LNKTYPE, 'link': 'f'}),
    (('g',), {'typ': tarfile.LNKTYPE, 'link': 'f'}),
    (('s',), {'typ': tarfile.SYMTYPE, 'link': 'f'}),
    (('h',), {'typ': tarfile.LNKTYPE, 'link': 's'}),
    (('o',), {'typ': tarfile.LNKTYPE, 'link': '../../etc/passwd'}),
])
longdir = '/'.join(['d' * 50] * 3)
archive('long-pax.tar', P, [
    ((longdir + '/' + 'n' * 120,), {'data': b'pax\n'}),
    (('ln',), {'typ': tarfile.SYMTYPE, 'link': 'z' * 150}),
])
archive('long-gnu.tar', G, [
    ((longdir + '/' + 'g' * 120,), {'data': b'gnu\n'}),
])
with open(os.path.join(out, 'long-gnu.tar'), 'rb') as f:
    data = f.read()
with open(os.path.join(out, 'truncated.tar'), 'wb') as f:
    f.write(data[:700])
blk = bytearray(512)
blk[0:4] = b'huge'
blk[100:108] = b'0000644\0'
blk[108:116] = b'0000000\0'
blk[116:124] = b'0000000\0'
blk[124:136] = b'\x80' + b'\xff' * 11
blk[136:148] = b'00000000000\0'
blk[156:157] = b'0'
blk[257:263] = b'ustar\0'
blk[263:265] = b'00'
blk[148:156] = b' ' * 8
blk[148:156] = ('%06o\0 ' % sum(blk)).encode()
with open(os.path.join(out, 'bogus-size.tar'), 'wb') as f:
    f.write(bytes(blk) + bytes(1024))
pax = b'1 x=\n'
hdr = tarfile.TarInfo('PaxHeaders/x')
hdr.type = tarfile.XHDTYPE
hdr.size = len(pax)
with tarfile.open(os.path.join(out, 'bad-pax.tar'), 'w', format=U) as t:
    t.addfile(hdr, io.BytesIO(pax))
    member(t, 'after', b'after\n')
