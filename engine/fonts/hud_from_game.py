#!/usr/bin/env python3
"""hud_from_game.py GAME.UNX > fonts/hud.txt: a first version of the low-res HUD font, derived from the game's
fnt_curs (the battle HUD: name, LV, HP numbers).  fnt_curs is drawn on a grid of 3x3-pixel blocks (4 x 5 blocks
a glyph, 15 pixels apart), which at 320x240 would be 1.5 pixels each; here every block column becomes 2 or 1
pixels (outer columns 2, inner ones 1: 4 blocks -> 2+1+1+2 = 6 pixels) and every block row 2 or 1 alternately
(5 rows -> 2+1+2+1+2 = 8, the original's 7.5), the same for every glyph and position.  fonts/hud.txt may be edited by hand after."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'conv'))
import gmdata, io
from PIL import Image


def widths(n):
    return {1: [2], 2: [2, 2], 3: [2, 1, 2]}.get(n, [2] + [1] * (n - 2) + [2])


def main(path):
    d = gmdata.GMData(path)
    f = [x for x in d.fonts if x.name == 'fnt_curs'][0]
    t = f.tex
    page = Image.open(io.BytesIO(d.textures[t.page])).convert('RGBA')
    region = page.crop((t.src_x, t.src_y, t.src_x + t.src_w, t.src_y + t.src_h))
    rows = 10
    out = ['# Low-resolution replacement for fnt_curs (the battle HUD: name, LV, HP) at 320x240.',
           '# Made by fonts/hud_from_game.py from the game font\'s 3x3-pixel blocks (see there); edit freely.',
           '# Drawn as whole strings: the font\'s own advance (15 half pixels for most) gives the next position.',
           'font fnt_curs %d pitch=15' % rows, '']
    for g in sorted(f.glyphs, key=lambda g: g.ch):
        if not 32 <= g.ch <= 126: continue
        im = region.crop((g.x, g.y, g.x + g.w, g.y + g.h))
        nbx, nby = (g.w + 2) // 3, (g.h + 2) // 3
        blk = [[im.getpixel((3 * bx, 3 * by))[3] > 127 for bx in range(nbx)] for by in range(nby)]
        cw = widths(nbx)
        rh = [1] + [2, 1, 2, 1, 2] + [1] * max(0, nby - 6)
        grid = []
        for by in range(nby):
            line = ''.join(('#' if blk[by][bx] else '.') * cw[bx] for bx in range(nbx))
            grid += [line] * rh[by]
        if any('#' in r for r in grid[rows:]): raise SystemExit('glyph %r too tall' % chr(g.ch))
        grid = (grid + ['.' * len(grid[0])] * rows)[:rows]
        name = 'space' if g.ch == 32 else chr(g.ch)
        out.append('= %s' % name)
        out += grid
        out.append('')
    sys.stdout.write('\n'.join(out))


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'assets', 'game.unx'))
