"""unpack.py PKG OUTDIR: unpack a PyInstaller CArchive (the Linux installer's "pydata" section, or a Windows .exe) the
way its bootloader does: binaries, data files and symbolic links. Needs only Python 3 (no PyInstaller)."""
import os, struct, sys, zlib
MAGIC = b'MEI\014\013\012\013\016'
CF = '!8sIIII64s'; CL = struct.calcsize(CF)
TF = '!IIIIBc'; TL = struct.calcsize(TF)
data = open(sys.argv[1], 'rb').read(); out = sys.argv[2]
c = data.rfind(MAGIC); assert c >= 0, 'no PyInstaller archive'
magic, alen, toc_off, toc_len, pyvers, pylib = struct.unpack(CF, data[c:c + CL])
pkg = data[c + CL - alen:c + CL]
toc = pkg[toc_off:toc_off + toc_len]; p = 0; n = 0
while p < len(toc):
    elen, off, clen, ulen, cflag, tc = struct.unpack(TF, toc[p:p + TL])
    name = toc[p + TL:p + elen].rstrip(b'\0').decode().replace('\\', '/'); p += elen
    if tc not in (b'b', b'x', b'n', b'd'):
        continue
    blob = pkg[off:off + clen]
    if cflag:
        blob = zlib.decompress(blob)
    path = os.path.join(out, name)
    os.makedirs(os.path.dirname(path) or out, exist_ok=True)
    if tc == b'n':
        os.symlink(blob.rstrip(b'\0').decode(), path)
    else:
        with open(path, 'wb') as f:
            f.write(blob)
        os.chmod(path, 0o755 if tc == b'b' else 0o644)
    n += 1
print('unpacked %d files (Python %d.%d)' % (n, pyvers // 100, pyvers % 100))
