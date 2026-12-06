"""repack.py IN_PKG OUT_PKG PAYLOAD_DIR [NAME=FILE ...]: rewrite a PyInstaller CArchive (PKG) with the files of PAYLOAD_DIR in
place of the entries dos-files/<name> (or dos-files\\<name>); every other entry's stored bytes, the order of the
entries and the cookie's Python version and library name are kept exactly."""
import struct, sys, zlib, os
MAGIC = b'MEI\014\013\012\013\016'
CF = '!8sIIII64s'; CL = struct.calcsize(CF)
TF = '!IIIIBc'; TL = struct.calcsize(TF)
data = open(sys.argv[1], 'rb').read()
c = data.rfind(MAGIC); assert c >= 0
magic, alen, toc_off, toc_len, pyvers, pylib = struct.unpack(CF, data[c:c + CL])
start = c + CL - alen                      # the archive's first byte in this file
assert start >= 0 and c + CL == len(data), (start, c + CL, len(data))
pkg = data[start:c + CL]
toc = pkg[toc_off:toc_off + toc_len]
entries = []; p = 0
while p < len(toc):
    elen, off, clen, ulen, cflag, tc = struct.unpack(TF, toc[p:p + TL])
    name = toc[p + TL:p + elen].rstrip(b'\0')
    entries.append([off, clen, ulen, cflag, tc, name]); p += elen
extra = dict(a.split('=', 1) for a in sys.argv[4:])
extra = {k.encode(): open(v, 'rb').read() for k, v in extra.items()}
payload = {f: open(os.path.join(sys.argv[3], f), 'rb').read() for f in os.listdir(sys.argv[3])}
out = bytearray(); newtoc = []; replaced = []
for off, clen, ulen, cflag, tc, name in entries:
    n = name.decode('utf-8')
    base = n.replace('\\', '/')
    if base.startswith('dos-files/') and base[10:] in payload:
        raw = payload[base[10:]]
        blob = zlib.compress(raw, 9); cflag2 = 1; ulen2 = len(raw); replaced.append(base[10:])
    elif name in extra:
        raw = extra[name]; blob = zlib.compress(raw, 9) if cflag else raw; cflag2 = cflag; ulen2 = len(raw)
        replaced.append(n)
    else:
        blob = pkg[off:off + clen]; cflag2 = cflag; ulen2 = ulen
    newtoc.append((len(out), len(blob), ulen2, cflag2, tc, name)); out += blob
assert sorted(r for r in replaced if r in payload) == sorted(payload) and len(replaced) == len(payload) + len(extra), (replaced, list(payload))
ser = bytearray()
for off, clen, ulen, cflag, tc, name in newtoc:
    nl = len(name) + 1
    el = TL + nl
    if el % 16: nl += 16 - el % 16
    ser += struct.pack(TF + f'{nl}s', TL + nl, off, clen, ulen, cflag, tc, name)
toc_off2 = len(out); out += ser
out += struct.pack(CF, MAGIC, toc_off2 + len(ser) + CL, toc_off2, len(ser), pyvers, pylib)
open(sys.argv[2], 'wb').write(data[:start] + bytes(out))
print(f"python {pyvers}, {pylib.rstrip(bytes(1)).decode()}, {len(entries)} entries, replaced {sorted(replaced)}; "
      f"archive {len(pkg)} -> {len(out)} bytes, {start} bytes before it kept")
