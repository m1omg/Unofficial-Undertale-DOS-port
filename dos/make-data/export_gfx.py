"""Palette building and GFX.DAT export (8-bit indexed, zlib-compressed)."""
import io
import struct
import zlib
import numpy as np
from PIL import Image


def srgb_to_oklab(rgb):
    c = rgb.astype(np.float64) / 255.0
    c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    l = 0.4122214708 * c[..., 0] + 0.5363325363 * c[..., 1] + 0.0514459929 * c[..., 2]
    m = 0.2119034982 * c[..., 0] + 0.6806995451 * c[..., 1] + 0.1073969566 * c[..., 2]
    s = 0.0883024619 * c[..., 0] + 0.2817188376 * c[..., 1] + 0.6299787005 * c[..., 2]
    l, m, s = np.cbrt(l), np.cbrt(m), np.cbrt(s)
    return np.stack([0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
                     1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
                     0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s], axis=-1)


GM_COLORS = [
    (0, 0, 0), (255, 255, 255), (255, 0, 0), (255, 255, 0), (0, 255, 0), (0, 255, 255), (0, 0, 255),
    (255, 0, 255), (128, 128, 128), (192, 192, 192), (64, 64, 64), (255, 160, 64), (128, 0, 0),
    (0, 0, 128), (128, 128, 0), (128, 0, 128), (0, 128, 128), (0, 128, 0),
]


class Pages:
    def __init__(self, d):
        self.pages = [np.array(Image.open(io.BytesIO(t)).convert('RGBA')) for t in d.textures]

    def region(self, t):
        a = self.pages[t.page][t.src_y:t.src_y + t.src_h, t.src_x:t.src_x + t.src_w]
        if (t.tgt_w, t.tgt_h) != (t.src_w, t.src_h) and t.tgt_w > 0 and t.tgt_h > 0:
            a = np.array(Image.fromarray(a).resize((t.tgt_w, t.tgt_h), Image.NEAREST))
        return a


def build_palette(d, pages, gfx_items, log=print):
    hist = {}
    heavy = []
    for t, kind in gfx_items:
        if kind == 'font':
            continue
        a = pages.region(t).reshape(-1, 4)
        a = a[a[:, 3] >= 128][:, :3]
        if len(a) == 0:
            continue
        u, c = np.unique(a, axis=0, return_counts=True)
        if len(u) > 256:
            heavy.append(a)
            continue
        for col, n in zip(map(tuple, u), c):
            hist[col] = hist.get(col, 0) + int(n)
    cols = np.array(list(hist.keys()), dtype=np.int64)
    w = np.array(list(hist.values()), dtype=np.float64)
    w = np.sqrt(w)
    if heavy:
        hv = np.concatenate(heavy)
        rng = np.random.default_rng(1)
        hv = hv[rng.choice(len(hv), min(len(hv), 30000), replace=False)]
        u, c = np.unique(hv, axis=0, return_counts=True)
        cols = np.concatenate([cols, u.astype(np.int64)])
        w = np.concatenate([w, np.sqrt(c.astype(np.float64)) * 0.5])
    # forced entries: GM standard colors, gray ramp, most frequent asset colors
    forced = list(GM_COLORS)
    for i in range(32):
        v = min(255, i * 8 + (i * 8) // 32)
        forced.append((v, v, v))
    order = sorted(hist.items(), key=lambda kv: -kv[1])
    for col, n in order[:48]:
        forced.append(tuple(int(x) for x in col))
    seen = set()
    fixed = []
    for c in forced:
        if c not in seen:
            seen.add(c)
            fixed.append(c)
    k = 255 - len(fixed)
    lab = srgb_to_oklab(cols)
    flab = srgb_to_oklab(np.array(fixed))
    # weighted k-means for the free entries; fixed centers participate in assignment
    rng = np.random.default_rng(7)
    # init: weighted sample far from fixed
    dmin = ((lab[:, None, :] - flab[None, :, :]) ** 2).sum(-1).min(1)
    centers = []
    for i in range(k):
        p = w * dmin
        if p.sum() <= 0:
            break
        j = rng.choice(len(lab), p=p / p.sum())
        centers.append(lab[j])
        dmin = np.minimum(dmin, ((lab - lab[j]) ** 2).sum(-1))
    centers = np.array(centers)
    for it in range(25):
        allc = np.concatenate([flab, centers])
        dist = ((lab[:, None, :] - allc[None, :, :]) ** 2).sum(-1)
        asg = dist.argmin(1)
        newc = centers.copy()
        for ci in range(len(centers)):
            m = asg == (ci + len(flab))
            if m.any():
                newc[ci] = (lab[m] * w[m, None]).sum(0) / w[m].sum()
        if np.allclose(newc, centers, atol=1e-6):
            break
        centers = newc
    # convert centers back to rgb: take weighted mean in rgb of assigned colors
    allc = np.concatenate([flab, centers])
    dist = ((lab[:, None, :] - allc[None, :, :]) ** 2).sum(-1)
    asg = dist.argmin(1)
    pal = [tuple(c) for c in fixed]
    for ci in range(len(centers)):
        m = asg == (ci + len(flab))
        if m.any():
            rgb = (cols[m] * w[m, None]).sum(0) / w[m].sum()
            pal.append(tuple(int(round(x)) for x in rgb))
    while len(pal) < 255:
        pal.append((0, 0, 0))
    pal = [(0, 0, 0)] + pal[:255]  # index 0 = transparent (displayed black)
    err = np.sqrt(dist.min(1))
    log('palette: %d fixed, %d k-means, mean err %.4f max err %.4f' % (len(fixed), len(centers), err.mean(), err.max()))
    return np.array(pal, dtype=np.int64)


class Quantizer:
    def __init__(self, pal):
        self.pal = pal
        self.plab = srgb_to_oklab(pal[1:])
        self.cache = {}

    def nearest(self, rgb):
        """rgb: (N,3) int array -> indices 1..255"""
        lab = srgb_to_oklab(rgb)
        out = np.empty(len(rgb), dtype=np.int64)
        for s in range(0, len(rgb), 4096):
            d = ((lab[s:s + 4096, None, :] - self.plab[None, :, :]) ** 2).sum(-1)
            out[s:s + 4096] = d.argmin(1) + 1
        return out

    def convert(self, a, dither=False):
        h, w = a.shape[:2]
        flat = a.reshape(-1, 4)
        alpha = flat[:, 3]
        rgb = flat[:, :3].astype(np.int64)
        if dither:
            bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16.0 - 0.5
            yy, xx = np.mgrid[0:h, 0:w]
            off = (bayer[yy % 4, xx % 4] * 20).reshape(-1, 1)
            rgb = np.clip(rgb + off, 0, 255).astype(np.int64)
        key = rgb[:, 0] << 16 | rgb[:, 1] << 8 | rgb[:, 2]
        u, inv = np.unique(key, return_inverse=True)
        need = [x for x in u.tolist() if x not in self.cache]
        if need:
            na = np.array(need, dtype=np.int64)
            idx = self.nearest(np.stack([na >> 16, (na >> 8) & 255, na & 255], -1))
            for kk, vv in zip(need, idx.tolist()):
                self.cache[kk] = vv
        lut = np.array([self.cache[x] for x in u.tolist()], dtype=np.uint8)
        out = lut[inv]
        out[alpha < 128] = 0
        return out.reshape(h, w)


def inverse_map(pal):
    """RGB565 -> palette index (1..255)."""
    r = (np.arange(32) * 255 + 15) // 31
    g = (np.arange(64) * 255 + 31) // 63
    b = (np.arange(32) * 255 + 15) // 31
    R, G, B = np.meshgrid(r, g, b, indexing='ij')
    rgb = np.stack([R, G, B], -1).reshape(-1, 3)
    q = Quantizer(pal)
    idx = q.nearest(rgb)
    # order: index = r<<11 | g<<5 | b
    return idx.astype(np.uint8).reshape(32, 64, 32)


def palette_blob(pal):
    inv = inverse_map(pal)
    b = bytearray()
    for c in pal:
        b += bytes([int(c[0]), int(c[1]), int(c[2])])
    b += inv.tobytes()
    return bytes(b)


def gfx_compressor():
    # The installed 6.22 graphics were packed with zlib-ng at level 9.
    if "zlib-ng" in zlib.ZLIB_RUNTIME_VERSION:
        return zlib.compress
    try:
        from zlib_ng import zlib_ng
    except ImportError as exc:
        raise ValueError("Install the zlib-ng Python package with this Python's pip. "
                         "The standard zlib produces different GFX.DAT bytes.") from exc
    return zlib_ng.compress


def write_gfx_dat(d, pages, gfx, pal, path, compress, log=print):
    q = Quantizer(pal)
    entries = []
    blobs = []
    pos = 0
    raw_total = 0
    for gid, (t, kind) in enumerate(gfx.items):
        a = pages.region(t)
        h, w = a.shape[:2]
        if kind == 'font':
            px = (a[:, :, 3] >= 128).astype(np.uint8)
        else:
            ncol = len(np.unique(a.reshape(-1, 4)[a.reshape(-1, 4)[:, 3] >= 128][:, :3], axis=0)) if w * h else 0
            px = q.convert(a, dither=ncol > 256) if w * h else np.zeros((h, w), np.uint8)
        data = px.astype(np.uint8).tobytes()
        raw_total += len(data)
        c = compress(data, 9)
        entries.append((pos, len(c), w, h, t.tgt_x, t.tgt_y, t.bnd_w, t.bnd_h, {'spr': 0, 'bg': 1, 'font': 2}[kind]))
        blobs.append(c)
        pos += len(c)
    hdr = bytearray(b'UTGFX001')
    hdr += struct.pack('<I', len(entries))
    base = len(hdr) + 24 * len(entries)
    for (p, ln, w, h, tx, ty, bw, bh, kind) in entries:
        hdr += struct.pack('<IIHHhhHHBBH', base + p, ln, w, h, tx, ty, bw, bh, kind, 0, 0)
    with open(path, 'wb') as f:
        f.write(hdr)
        for c in blobs:
            f.write(c)
    log('GFX.DAT: %d graphics, raw %d KB, compressed %d KB' % (len(entries), raw_total // 1024, (base + pos) // 1024))
