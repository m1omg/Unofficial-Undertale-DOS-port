"""repack_libs.py IN_PKG OUT_PKG [-NAME ...] [NAME=FILE ...]: rewrite a PyInstaller CArchive (PKG), dropping the entries
named -NAME and storing FILE's bytes as entry NAME (compressed as the old entry was); every other entry's stored bytes,
their order and the cookie are kept exactly."""
import struct, sys, zlib
MAGIC = b'MEI\014\013\012\013\016'
CF = '!8sIIII64s'; CL = struct.calcsize(CF)
TF = '!IIIIBc'; TL = struct.calcsize(TF)
data = open(sys.argv[1], 'rb').read()
c = data.rfind(MAGIC); assert c >= 0
magic, alen, toc_off, toc_len, pyvers, pylib = struct.unpack(CF, data[c:c + CL])
start = c + CL - alen
assert start >= 0 and c + CL == len(data)
pkg = data[start:c + CL]
toc = pkg[toc_off:toc_off + toc_len]
entries = []; p = 0
while p < len(toc):
    elen, off, clen, ulen, cflag, tc = struct.unpack(TF, toc[p:p + TL])
    entries.append([off, clen, ulen, cflag, tc, toc[p + TL:p + elen].rstrip(b'\0')]); p += elen
drop = {a[1:].encode() for a in sys.argv[3:] if a.startswith('-')}
put = {k.encode(): open(v, 'rb').read() for k, v in (a.split('=', 1) for a in sys.argv[3:] if not a.startswith('-'))}
names = {e[5] for e in entries}
assert drop <= names and set(put) <= names, (drop - names, set(put) - names)
out = bytearray(); newtoc = []; done = []
for off, clen, ulen, cflag, tc, name in entries:
    if name in drop:
        done.append('dropped ' + name.decode()); continue
    if name in put:
        raw = put[name]; blob = zlib.compress(raw, 9) if cflag else raw
        done.append('replaced %s (%d -> %d bytes)' % (name.decode(), ulen, len(raw))); ulen = len(raw)
    else:
        blob = pkg[off:off + clen]
    newtoc.append((len(out), len(blob), ulen, cflag, tc, name)); out += blob
ser = bytearray()
for off, clen, ulen, cflag, tc, name in newtoc:
    nl = len(name) + 1; el = TL + nl
    if el % 16: nl += 16 - el % 16
    ser += struct.pack(TF + f'{nl}s', TL + nl, off, clen, ulen, cflag, tc, name)
toc_off2 = len(out); out += ser
out += struct.pack(CF, MAGIC, toc_off2 + len(ser) + CL, toc_off2, len(ser), pyvers, pylib)
open(sys.argv[2], 'wb').write(data[:start] + bytes(out))
print('; '.join(done), '| entries %d -> %d, archive %d -> %d bytes' % (len(entries), len(newtoc), len(pkg), len(out)))
