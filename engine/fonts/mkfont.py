#!/usr/bin/env python3
"""mkfont.py: the low-resolution battle fonts (fonts/*.txt) -> src/lrfont.h (C tables for gfx.c).

  python3 fonts/mkfont.py            checks the fonts, writes src/lrfont.h from every fonts/*.txt
  python3 fonts/mkfont.py --check    only parses, checks and prints a summary

The .txt format is described at the top of fonts/plain.txt.  Each glyph is stored as its ink box:
first ink row and column, width, height and one byte per row (bit x = column x of the box), so
gfx.c can turn a row into a 32-bit byte mask with a table and write 4 pixels at a time.

The check: every pair of plain glyph forms, placed as the game's writers place them (the spacings given
with check= on the font line, plus the writer's per-letter adjustments adj=), at both pen parities, must
keep a blank column between them; it fails otherwise.  (The wider forms are only taken by gfx.c where
the neighbours leave room, so they need no check; nor do the reg forms, which gfx.c lays out itself.)

reg forms (fnt_plain): the speech-bubble letters of version 6.24, laid out a line at a time by gfx.c (the writer's
whole text known): proportional, 1-5 pixels wide; the plain forms are their narrow fallback."""
import os, sys, glob

HERE = os.path.dirname(os.path.abspath(__file__))


def parse(path):
    """-> dict(name, rows, glyphs={ch: [variant...]}) with variant = dict(b, wide, bits=[row strings])"""
    font = None
    cur = None
    lines = open(path, encoding='utf-8').read().split('\n')
    for ln, raw in enumerate(lines, 1):
        line = raw.rstrip()
        if not line or (line.startswith('#') and cur is None): continue    # blank lines, comments before the glyphs
        if line.startswith('# ') and len(cur['bits']) == font['rows']: continue   # (between glyphs: '# ' and text)
        if line.startswith('font '):
            parts = line.split()
            font = dict(name=parts[1], rows=int(parts[2]), pitch=9, check=None, adj={}, glyphs={}, path=path)
            for p in parts[3:]:
                if p.startswith('pitch='): font['pitch'] = int(p[6:])
                elif p.startswith('check='): font['check'] = [] if p[6:] == 'none' else [int(v) for v in p[6:].split(',')]
                elif p.startswith('adj='):
                    for a in p[4:].split(','): font['adj'][a[0]] = int(a[1:])
                else: raise SystemExit('%s:%d: bad font option %r' % (path, ln, p))
            if font['check'] is None: font['check'] = [font['pitch']]
            continue
        if line.startswith('= '):
            parts = line[2:].split()
            ch = parts[0]
            if ch == 'space': code = 32
            elif ch.startswith('0x') and len(ch) > 2: code = int(ch, 16)
            elif len(ch) == 1: code = ord(ch)
            else: raise SystemExit('%s:%d: bad character %r' % (path, ln, ch))
            v = dict(b=0, wide=0, bits=[], line=ln)
            for p in parts[1:]:
                if p == 'wide': v['wide'] = 2
                elif p == 'mid': v['wide'] = 1
                elif p == 'reg': v['wide'] = 3
                elif p.startswith('b='): v['b'] = int(p[2:])
                else: raise SystemExit('%s:%d: bad option %r' % (path, ln, p))
            font['glyphs'].setdefault(code, []).append(v)
            cur = v
            continue
        if cur is not None and len(cur['bits']) < font['rows']:
            if any(c not in '.#' for c in line): raise SystemExit('%s:%d: bad glyph row %r' % (path, ln, line))
            cur['bits'].append(line)
            continue
        raise SystemExit('%s:%d: unexpected line %r' % (path, ln, line))
    for code, vs in font['glyphs'].items():
        for v in vs:
            if len(v['bits']) != font['rows']: raise SystemExit('%s:%d: glyph %r has %d rows, not %d' % (path, v['line'], chr(code), len(v['bits']), font['rows']))
        # the plain form first, then the mid and wide ones (and the reg one)
        vs.sort(key=lambda v: v['wide'])
        if vs[0]['wide'] or len(set(v['wide'] for v in vs)) != len(vs):
            raise SystemExit('%s: glyph %r needs one plain form and at most one mid, one wide and one reg form' % (path, chr(code)))
    return font


def ink_box(v):
    rows = [r.ljust(8, '.') for r in v['bits']]
    ys = [y for y, r in enumerate(rows) if '#' in r]
    if not ys: return 0, 0, 0, 0, []
    xs = [x for r in rows for x, c in enumerate(r) if c == '#']
    x0, x1, y0, y1 = min(xs), max(xs) + 1, ys[0], ys[-1] + 1
    out = []
    for y in range(y0, y1):
        m = 0
        for x in range(x0, x1):
            if rows[y][x] == '#': m |= 1 << (x - x0)
        out.append(m)
    return x0, y0, x1 - x0, y1 - y0, out


def all_fonts():
    return [parse(p) for p in sorted(glob.glob(os.path.join(HERE, '*.txt')))]


def check_pairs(f):
    """pairs of plain forms that touch when a writer places them (see the module comment)"""
    bad = []
    for pitch in f['check']:
        for c1, vs1 in f['glyphs'].items():
            v1 = vs1[0]; a0, b0, w1, h1, r1 = ink_box(v1)
            if not w1: continue
            adv = pitch + f['adj'].get(chr(c1), 0)
            for c2, vs2 in f['glyphs'].items():
                v2 = vs2[0]; a2, b2, w2, h2, r2 = ink_box(v2)
                if not w2: continue
                for X in (0, 1):
                    right1 = (X + v1['b']) // 2 + a0 + w1 - 1
                    left2 = (X + adv + v2['b']) // 2 + a2
                    if left2 < right1 + 2:
                        bad.append('%r before %r at spacing %d' % (chr(c1), chr(c2), pitch))
                        break
    return bad


def emit(fonts, out):
    o = []
    o.append('/* Generated by fonts/mkfont.py from the .txt files in fonts/ - edit those, then run python3 fonts/mkfont.py */')
    o.append('/* Low-resolution battle fonts (gfx.c, lr_draw_char): per glyph its ink box relative to the pen position')
    o.append(' * (x0, y0 in pixels, b = bearing in half pixels), size and one row mask byte per row (bit x = column x). */')
    o.append('typedef struct { int8_t x0, y0, b; uint8_t w, h; uint16_t row; } LrGlyph;   /* row: index into lr_rows */')
    o.append('/* pitch: the usual distance of two characters in half pixels (the writers\' spacing), for a lone glyph */')
    o.append('/* g: the plain forms; alt[0] the wide forms, alt[1] the mid ones (NULL: none; w = 0 in an entry: none); reg: the')
    o.append(' * speech-bubble letters gfx.c lays out a line at a time (lr_bubble_*), NULL: none */')
    o.append('struct LrFontDef { const char *name; uint8_t rows, pitch; const LrGlyph *g; const LrGlyph *alt[2]; const LrGlyph *reg; };   /* typedef in gfx.h */')
    o.append('')
    rows = []
    for fi, f in enumerate(fonts):
        for kind, lev in (('g', 0), ('wide', 2), ('mid', 1), ('reg', 3)):
            o.append('static const LrGlyph lr_%s_%d[95] = {' % (kind, fi))
            ents = []
            for code in range(32, 127):
                vs = f['glyphs'].get(code)
                v = None
                if vs:
                    m = [x for x in vs if x['wide'] == lev]
                    v = m[0] if m else None
                if v is None:
                    ents.append('{0, 0, 0, 0, 0, 0}')
                    continue
                x0, y0, w, h, bits = ink_box(v)
                if w > 8: raise SystemExit('%s: glyph %r wider than 8 px' % (f['path'], chr(code)))
                idx = len(rows)
                rows.extend(bits)
                ents.append('{%d, %d, %d, %d, %d, %d}' % (x0, y0, v['b'], w, h, idx))
            if lev and not any(x['wide'] == lev for vs in f['glyphs'].values() for x in vs):
                o.pop()
                continue
            for k in range(0, 95, 4):
                o.append('    ' + ', '.join(ents[k:k + 4]) + ',')
            o.append('};')
    o.append('static const uint8_t lr_rows[%d] = {' % max(1, len(rows)))
    for k in range(0, len(rows), 24):
        o.append('    ' + ', '.join('%d' % r for r in rows[k:k + 24]) + ',')
    o.append('};')
    o.append('static const LrFontDef lr_fontdefs[%d] = {' % len(fonts))
    for fi, f in enumerate(fonts):
        has = lambda lev: any(x['wide'] == lev for vs in f['glyphs'].values() for x in vs)
        o.append('    {"%s", %d, %d, lr_g_%d, {%s, %s}, %s},' % (f['name'], f['rows'], f['pitch'], fi, ('lr_wide_%d' % fi) if has(2) else 'NULL',
                                                       ('lr_mid_%d' % fi) if has(1) else 'NULL', ('lr_reg_%d' % fi) if has(3) else 'NULL'))
    o.append('};')
    o.append('#define LR_NFONTS %d' % len(fonts))
    open(out, 'w').write('\n'.join(o) + '\n')


if __name__ == '__main__':
    fonts = all_fonts()
    failed = False
    for f in fonts:
        nw = sum(1 for vs in f['glyphs'].values() if any(v['wide'] in (1, 2) for v in vs))
        nreg = sum(1 for vs in f['glyphs'].values() if any(v['wide'] == 3 for v in vs))
        missing = [chr(c) for c in range(32, 127) if c not in f['glyphs']]
        bad = check_pairs(f)
        print('%s: %s, %d glyphs (%d with wider forms%s), missing %r, spacing %s: %d touching pairs' %
              (os.path.basename(f['path']), f['name'], len(f['glyphs']), nw, ', %d reg forms' % nreg if nreg else '', ''.join(missing),
               ','.join(map(str, f['check'])) or 'not checked', len(bad)))
        for b in bad[:20]: print('   ', b)
        failed = failed or bool(bad)
    if failed: raise SystemExit('glyphs touch: lrfont.h not written')
    if '--check' not in sys.argv:
        out = os.path.join(HERE, '..', 'src', 'lrfont.h')
        emit(fonts, out)
        print('wrote', os.path.normpath(out))
