"""Run inside the frozen Linux installer (in place of its entry script): checks that the bundled libraries work on
this CPU and that the converter's CPU-sensitive steps give the shipped bytes. argv[1] = folder with GAME.DAT, GFX.DAT"""
import sys, os, io, struct, hashlib, time, zlib
t0 = time.time()
def say(*a):
    print(*a, flush=True)
folder = sys.argv[1]
import numpy as np
try:
    from numpy._core._multiarray_umath import __cpu_features__ as F
except ImportError:
    from numpy.core._multiarray_umath import __cpu_features__ as F
say("numpy", np.__version__, "sees:", " ".join(k for k in ("SSE3", "SSSE3", "SSE41", "POPCNT", "SSE42", "AVX", "F16C",
                                                         "FMA3", "AVX2", "AVX512F", "AVX512_SKX") if F.get(k)))
import export_gfx
fails = 0
# 1. Real data: the palette's 65536-entry nearest-colour map in GAME.DAT, recomputed with the converter's code
d = open(os.path.join(folder, "GAME.DAT"), "rb").read()
n = struct.unpack_from("<I", d, 8)[0]
for i in range(n):
    name, off, ln = struct.unpack_from("<4sII", d, 12 + 12 * i)
    if name == b"PALT":
        blob = d[off:off + ln]
pal = np.frombuffer(blob[:768], np.uint8).reshape(256, 3).astype(np.int64)
same = export_gfx.palette_blob(pal) == blob
fails += not same
say("PALT map recomputed:", "IDENTICAL" if same else "DIFFERENT", "(%.0fs)" % (time.time() - t0))
# 2. Real data: every graphic in GFX.DAT recompressed with zlib-ng level 9
from zlib_ng import zlib_ng
g = open(os.path.join(folder, "GFX.DAT"), "rb").read()
cnt = struct.unpack_from("<I", g, 8)[0]
bad = 0
for i in range(cnt):
    off, ln = struct.unpack_from("<II", g, 12 + 24 * i)
    c = g[off:off + ln]
    if zlib_ng.compress(zlib.decompress(c), 9) != c:
        bad += 1
fails += bad > 0
say("GFX.DAT recompressed: %d graphics, %d differ (%.0fs)" % (cnt, bad, time.time() - t0))
# 3. The sRGB curve for all 256 values, and Oklab for every one of the 2^24 colours (hashes, to compare CPUs)
c = np.arange(256, dtype=np.float64) / 255.0
lin = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
gg, bb = np.meshgrid(np.arange(256), np.arange(256), indexing="ij")
gb = np.stack([gg.ravel(), bb.ravel()], -1)
h = hashlib.sha256()
for r in range(256):
    h.update(export_gfx.srgb_to_oklab(np.concatenate([np.full((65536, 1), r), gb], 1)).tobytes())
say("hash pow256 %s oklab_all %s (%.0fs)" % (hashlib.sha256(lin.tobytes()).hexdigest()[:16], h.hexdigest()[:16],
                                             time.time() - t0))
# 4. Synthetic pictures through the converter's palette builder (k-means) and quantizer (hash, to compare CPUs)
class Pages:
    def __init__(self, imgs):
        self.imgs = imgs
    def region(self, t):
        return self.imgs[t]
rng = np.random.default_rng(12345)
imgs = []
for i in range(48):
    hh, ww = int(rng.integers(8, 64)), int(rng.integers(8, 64))
    if i % 4 == 0:
        yy, xx = np.mgrid[0:hh, 0:ww]
        base = np.stack([xx * 255 // max(ww - 1, 1), yy * 255 // max(hh - 1, 1), (xx + yy) * 127 // max(ww + hh - 2, 1)], -1)
        rgb = np.clip(base + rng.integers(-12, 13, (hh, ww, 3)), 0, 255)
    else:
        p = rng.integers(0, 256, (int(rng.integers(2, 40)), 3))
        rgb = p[rng.integers(0, len(p), (hh, ww))]
    alpha = np.where(rng.random((hh, ww)) < 0.9, 255, 0)
    imgs.append(np.concatenate([rgb, alpha[..., None]], -1).astype(np.uint8))
spal = export_gfx.build_palette(None, Pages(imgs), [(i, "spr") for i in range(len(imgs))], log=lambda *a: None)
q = export_gfx.Quantizer(spal)
hq = hashlib.sha256(spal.tobytes())
for a in imgs:
    ncol = len(np.unique(a.reshape(-1, 4)[a.reshape(-1, 4)[:, 3] >= 128][:, :3], axis=0))
    hq.update(q.convert(a, dither=ncol > 256).astype(np.uint8).tobytes())
say("hash palette+quantize %s (%.0fs)" % (hq.hexdigest()[:16], time.time() - t0))
# 5. Pillow (PNG through the bundled zlib, resize as the converter does), numpy's C++ parts, Tk
from PIL import Image
im = Image.fromarray(((np.arange(48 * 64 * 4, dtype=np.uint64) * 2654435761 >> 20) & 255).astype(np.uint8).reshape(48, 64, 4), "RGBA")
buf = io.BytesIO(); im.save(buf, "PNG")
ok = np.array_equal(np.array(Image.open(io.BytesIO(buf.getvalue())).convert("RGBA")), np.array(im))
fails += not ok
small = np.array(im.resize((31, 17), Image.NEAREST))
x = np.random.default_rng(1).integers(0, 1 << 24, 200000)
u, inv = np.unique(x, return_inverse=True)
f = np.fft.rfft(np.sin(np.arange(4096) * 0.01))
import tkinter
say("pillow png %s, resize %s; numpy unique %d fft %s; tk %s" % ("ok" if ok else "BAD", hashlib.sha256(small.tobytes()).hexdigest()[:8],
    len(u), hashlib.sha256(np.round(np.abs(f), 6).tobytes()).hexdigest()[:8], tkinter.TkVersion))
say("SELFTEST", "PASSED" if not fails else "FAILED", "in %.0fs" % (time.time() - t0))
sys.exit(1 if fails else 0)
