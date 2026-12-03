"""Translate GameMaker data into GAME.DAT for the DOS runtime.

GAME.DAT = header + sections.  All integers little endian, 4-byte aligned.
"""
import struct
import gmdata
import disasm
import codegen
import opcodes


class Buf:
    def __init__(self):
        self.parts = []
        self.n = 0

    def raw(self, b):
        self.parts.append(b)
        self.n += len(b)

    def u8(self, v): self.raw(struct.pack('<B', v))
    def u16(self, v): self.raw(struct.pack('<H', v))
    def i16(self, v): self.raw(struct.pack('<h', v))
    def u32(self, v): self.raw(struct.pack('<I', v & 0xFFFFFFFF))
    def i32(self, v): self.raw(struct.pack('<i', v))
    def f32(self, v): self.raw(struct.pack('<f', v))
    def f64(self, v): self.raw(struct.pack('<d', v))

    def align(self, a=4):
        while self.n % a:
            self.u8(0)

    def bytes(self):
        return b''.join(self.parts)


class StringTable:
    """Names used by the data sections (objects, sprites, rooms, variables, ...).
    String literals of the code are not here: they travel with the code pages."""

    def __init__(self):
        self.strings = []
        self.index = {}

    def id(self, s):
        if s is None:
            s = ''
        i = self.index.get(s)
        if i is None:
            i = len(self.strings)
            self.strings.append(s)
            self.index[s] = i
        return i

    def blob(self):
        """Each string: i32 refcount(-1 = static), i32 len, u32 0, bytes, NUL, pad to 4 (GMStr of gm.h)."""
        b = Buf()
        offs = []
        for s in self.strings:
            enc = s.encode('utf-8')
            offs.append(b.n)
            b.i32(-1)
            b.i32(len(enc))
            b.u32(0)
            b.raw(enc + b'\0')
            b.align(4)
        return offs, b.bytes()


class GfxRegistry:
    """Assigns graphic ids to texture page items (sprite frames, backgrounds, fonts)."""

    def __init__(self):
        self.ids = {}
        self.items = []  # (tpag, kind)

    def id(self, t, kind):
        if t is None:
            return -1
        k = t.addr
        if k not in self.ids:
            self.ids[k] = len(self.items)
            self.items.append((t, kind))
        return self.ids[k]


# event slots of the runtime (src/gm.h): Create, Destroy, Alarm 0-11, Step, Draw..., Other
EV_CREATE, EV_DESTROY, EV_ALARM0, EV_STEP_BEGIN, EV_STEP, EV_STEP_END = 0, 1, 2, 14, 15, 16
EV_DRAW, EV_DRAW_GUI, EV_DRAW_BEGIN, EV_DRAW_END, EV_DRAW_GUI_BEGIN, EV_DRAW_GUI_END = 17, 18, 19, 20, 21, 22
EV_PRE_DRAW, EV_POST_DRAW, EV_DRAW_RESIZE = 23, 24, 25
EV_OTHER0, EV_OTHER_CLOSE, EV_OTHER_VIEW, EV_OTHER_ASYNC, EV_SLOTS = 26, 52, 53, 69, 85
DRAW_SLOT = {0: EV_DRAW, 64: EV_DRAW_GUI, 65: EV_DRAW_RESIZE, 72: EV_DRAW_BEGIN, 73: EV_DRAW_END,
             74: EV_DRAW_GUI_BEGIN, 75: EV_DRAW_GUI_END, 76: EV_PRE_DRAW, 77: EV_POST_DRAW}
# event types kept as lists searched by subtype: -> list kind (0 keyboard, 1 key press, 2 key
# release, 3 mouse, 4 collision)
SUB_KIND = {4: 4, 5: 0, 9: 1, 10: 2, 6: 3}


def event_slot(etype, sub):
    """slot of an event that has a fixed place in the object's table, or -1"""
    if etype == 0:
        return EV_CREATE
    if etype == 1:
        return EV_DESTROY
    if etype == 2:
        return EV_ALARM0 + sub if 0 <= sub < 12 else -1
    if etype == 3:
        return EV_STEP if sub == 0 else EV_STEP_BEGIN if sub == 1 else EV_STEP_END
    if etype == 7:
        if 0 <= sub <= 25:
            return EV_OTHER0 + sub
        if sub == 30:
            return EV_OTHER_CLOSE
        if 40 <= sub <= 47:
            return EV_OTHER_VIEW + sub - 40
        if 50 <= sub <= 57:
            return EV_OTHER_VIEW + 8 + sub - 50
        if 60 <= sub <= 75:
            return EV_OTHER_ASYNC + sub - 60
        return -1
    if etype == 8:
        return DRAW_SLOT.get(sub, -1)
    return -1


def object_tables(d, st):
    """OBJT section.  Per object the events it responds to, its own and inherited ones:
    slot events as (slot << 24 | handler), keyboard / mouse / collision events as lists of
    (subtype, handler) in the order the parent chain defines them.

    header: u32 objects, handlers, slot entries, list entries, extra codes
    object: u32 name; i32 depth; i16 sprite, mask, parent; u8 visible, solid, persistent, pad[3];
            u32 pre, post (numbers in parent-first order: descendants of an object are pre..post);
            u32 evmask[3]; u32 first slot entry, count; u32 first list entry[5]; u32 count[5]
    handler: i16 object, slot (or -1 - list kind); i32 subtype; i32 codes; i32 code (or first extra code)
    """
    objs = d.objects
    n = len(objs)
    handlers = []       # (obj, slot, sub, codes)
    own_slot = [dict() for _ in objs]
    own_sub = [[[] for _ in range(5)] for _ in objs]
    for oi, o in enumerate(objs):
        for et, lst in enumerate(o.events):
            for sub, acts in lst:
                codes = [a.code for a in acts if a.code >= 0]
                slot = event_slot(et, sub)
                hi = len(handlers)
                if slot >= 0:
                    own_slot[oi][slot] = hi
                elif et in SUB_KIND:
                    own_sub[oi][SUB_KIND[et]].append((sub, hi))
                    slot = -1 - SUB_KIND[et]
                handlers.append((oi, slot, sub, codes))

    def valid_parent(oi):
        p = objs[oi].parent
        return 0 <= p < n and p != oi

    res_slot = [None] * n
    res_sub = [None] * n

    def merge(dst, src):
        for sub, h in src:
            for j, (s2, _) in enumerate(dst):
                if s2 == sub:
                    dst[j] = (sub, h)
                    break
            else:
                dst.append((sub, h))

    def resolve(oi):
        if res_slot[oi] is not None:
            return
        res_slot[oi] = {}
        res_sub[oi] = [[] for _ in range(5)]
        if valid_parent(oi):
            p = objs[oi].parent
            resolve(p)
            res_slot[oi].update(res_slot[p])
            for k in range(5):
                merge(res_sub[oi][k], res_sub[p][k])
        res_slot[oi].update(own_slot[oi])
        for k in range(5):
            merge(res_sub[oi][k], own_sub[oi][k])

    import sys
    sys.setrecursionlimit(max(sys.getrecursionlimit(), n + 100))
    for oi in range(n):
        resolve(oi)

    # parent-first numbering, children by index
    kids = [[] for _ in objs]
    for oi in range(n):
        if valid_parent(oi):
            kids[objs[oi].parent].append(oi)
    pre = [-1] * n
    post = [0] * n
    ctr = [0]

    def number(oi, depth):
        pre[oi] = ctr[0]
        ctr[0] += 1
        if depth < 64:
            for c in kids[oi]:
                if pre[c] < 0:
                    number(c, depth + 1)
        post[oi] = ctr[0] - 1

    for oi in range(n):
        if not valid_parent(oi):
            number(oi, 0)
    for oi in range(n):
        if pre[oi] < 0:     # parent cycles: no descendants
            pre[oi] = post[oi] = ctr[0]
            ctr[0] += 1

    # tables; identical lists are stored once
    ev_tab = []
    ev_at = {}
    sub_tab = []
    sub_at = {}

    def place(items, tab, at):
        key = tuple(items)
        if not key:
            return 0
        if key not in at:
            at[key] = len(tab)
            tab.extend(key)
        return at[key]

    b = Buf()
    extra = []
    recs = Buf()
    for oi, o in enumerate(objs):
        slots = sorted(res_slot[oi].items())
        assert all(h < (1 << 24) for _, h in slots)
        mask = [0, 0, 0]
        for s, _ in slots:
            mask[s >> 5] |= 1 << (s & 31)
        recs.u32(st.id(o.name)); recs.i32(o.depth)
        recs.i16(o.sprite); recs.i16(o.mask); recs.i16(o.parent)
        assert o.visible in (0, 1) and o.solid in (0, 1) and o.persistent in (0, 1)
        recs.u8(o.visible); recs.u8(o.solid); recs.u8(o.persistent); recs.u8(0); recs.u16(0)
        recs.u32(pre[oi]); recs.u32(post[oi])
        for m in mask:
            recs.u32(m)
        recs.u32(place([(s << 24) | h for s, h in slots], ev_tab, ev_at)); recs.u32(len(slots))
        for k in range(5):
            recs.u32(place(res_sub[oi][k], sub_tab, sub_at))
        for k in range(5):
            recs.u32(len(res_sub[oi][k]))
    hb = Buf()
    for (oi, slot, sub, codes) in handlers:
        hb.i16(oi); hb.i16(slot); hb.i32(sub); hb.i32(len(codes))
        if len(codes) == 1:
            hb.i32(codes[0])
        else:
            hb.i32(len(extra))
            extra.extend(codes)
    b.u32(n); b.u32(len(handlers)); b.u32(len(ev_tab)); b.u32(len(sub_tab)); b.u32(len(extra))
    b.raw(recs.bytes())
    b.raw(hb.bytes())
    for v in ev_tab:
        b.u32(v)
    for sub, h in sub_tab:
        b.i32(sub); b.i32(h)
    for c in extra:
        b.i32(c)
    return b.bytes()


def drop_language_strings(d, lang_scripts=('textdata_ja',)):
    """Blank out strings only referenced by the given (unused) language scripts."""
    var_at, func_at = disasm.build_refs(d)
    users = {}
    for c in d.code:
        for x in disasm.decode(d, c, var_at, func_at):
            if x['op'] in ('push', 'pushi') and x['t1'] == 6:
                users.setdefault(x['value'], set()).add(c.name)
    strings = list(d.strings)
    saved = 0
    for i, u in users.items():
        if all(any(ls in n for ls in lang_scripts) for n in u):
            saved += len(strings[i].encode())
            strings[i] = ''
    return strings, saved


def write_game_dat(d, path, gfx, sounds_meta, palette_blob, log=print, keep_ja=False, code_page=2048):
    strings = d.strings
    if not keep_ja:
        strings, saved = drop_language_strings(d)
        log('dropped %d KB of Japanese-only text' % (saved // 1024))
    st = StringTable()
    tr = codegen.Translator(d)
    tc = tr.translate()
    for msg in tc['problems'][:20]:
        log('code: ' + msg)
    assert tc['max_depth'] <= 192, 'expression stack deeper than the runtime allows for (%d)' % tc['max_depth']
    pages, table = codegen.build_pages(tc['entries'], strings, code_page)
    nbytes = sum(len(e['code']) for e in tc['entries'])
    log('code: %d entries, %d instructions, %d KB in %d pages (%d KB with strings), %d consts, %d builtin funcs, '
        '%d builtin vars, stack depth %d' % (
            len(tc['entries']), tc['stats']['instructions'], nbytes // 1024, len(pages),
            sum(len(pg) for pg in pages) // 1024, len(tc['consts']), len(tc['bi_funcs']), len(tc['bv_names']),
            tc['max_depth']))
    assert len(tc['consts']) < 65536 and len(pages) < 65536
    sections = []

    # --- CODE: entry table and page directory (resident); CPAG: the pages (loaded on demand)
    b = Buf()
    b.u32(len(tc['entries'])); b.u32(len(pages)); b.u32(tc['max_depth']); b.u32(opcodes.signature())
    for e, (pg, off) in zip(tc['entries'], table):
        b.u16(pg); b.u16(off); b.u8(e['nlocals']); b.u8(0); b.u16(0)
    pos = 0
    for pg in pages:
        b.u32(pos); b.u32(len(pg))
        pos += len(pg)
    sections.append((b'CODE', b.bytes()))
    sections.append((b'CPAG', b''.join(pages)))

    # --- CNAM: code entry names, read only for error messages
    b = Buf()
    names = [e['name'].encode('utf-8') + b'\0' for e in tc['entries']]
    pos = 0
    for n in names:
        b.u32(pos)
        pos += len(n)
    b.u32(pos)
    b.raw(b''.join(names))
    sections.append((b'CNAM', b.bytes()))

    b = Buf()
    b.u32(len(tc['consts']))
    for v in tc['consts']:
        b.f64(v)
    sections.append((b'CNST', b.bytes()))

    # --- builtin name tables
    b = Buf()
    b.u32(len(tc['bi_funcs']))
    for n in tc['bi_funcs']:
        b.u32(st.id(n))
    b.u32(len(tc['bv_names']))
    for n in tc['bv_names']:
        b.u32(st.id(n))
    sections.append((b'BINS', b.bytes()))

    # --- variable slot names (self/global namespace)
    nslots = d.vari_counts[0]
    names = [''] * nslots
    for v in d.variables:
        if v.var_id >= 0 and v.inst_type != -7 and v.var_id < nslots:
            names[v.var_id] = v.name
    # (looked up by name only by variable_global_exists and the like: read from disk then)
    b = Buf()
    b.u32(nslots)
    enc = [n.encode('utf-8') + b'\0' for n in names]
    pos = 0
    for e in enc:
        b.u32(pos)
        pos += len(e)
    b.u32(pos)
    b.raw(b''.join(enc))
    sections.append((b'VARS', b.bytes()))

    # --- scripts
    b = Buf()
    b.u32(len(d.scripts))
    for s in d.scripts:
        b.u32(st.id(s.name)); b.i32(s.code)
    sections.append((b'SCPT', b.bytes()))

    # --- objects: events resolved through the parents here, so the runtime only reads tables
    sections.append((b'OBJT', object_tables(d, st)))

    # --- rooms.  RDIR: the room list (resident); ROOM: views, backgrounds, instances and tiles of
    # each room, read when the room is entered
    b = Buf()
    rd = Buf()
    rd.u32(len(d.rooms))
    ninst = ntile = 0
    for r in d.rooms:
        rd.u32(st.id(r.name)); rd.u32(st.id(r.caption)); rd.u32(r.width); rd.u32(r.height); rd.u32(r.speed)
        rd.u32(r.persistent); rd.u32(r.bg_color); rd.u32(r.draw_bg_color); rd.i32(r.code); rd.u32(r.flags)
        rd.u32(b.n); rd.u32(len(r.insts)); rd.u32(len(r.tiles))
        for i in range(8):
            v = r.views[i]
            for val in (v.enabled, v.x, v.y, v.w, v.h, v.px, v.py, v.pw, v.ph, v.bx, v.by, v.sx, v.sy, v.obj):
                b.i32(val)
        for i in range(8):
            g = r.bgs[i]
            for val in (g.enabled, g.foreground, g.bg, g.x, g.y, g.tile_x, g.tile_y, g.speed_x, g.speed_y, g.stretch):
                b.i32(val)
        for it in r.insts:
            b.i32(it.x); b.i32(it.y); b.i32(it.obj); b.u32(it.id); b.i32(it.code)
            b.f32(it.sx); b.f32(it.sy); b.u32(it.color); b.f32(it.rot); b.i32(it.precode)
        for t in r.tiles:
            b.i32(t.x); b.i32(t.y); b.i32(t.bg); b.i32(t.sx); b.i32(t.sy); b.i32(t.w); b.i32(t.h)
            b.i32(t.depth); b.u32(t.id); b.f32(t.scx); b.f32(t.scy); b.u32(t.color)
        ninst += len(r.insts)
        ntile += len(r.tiles)
    log('rooms: %d instances, %d tiles' % (ninst, ntile))
    rd.u32(len(d.gen8.room_order))
    for ri in d.gen8.room_order:
        rd.u32(ri)
    sections.append((b'RDIR', rd.bytes()))
    sections.append((b'ROOM', b.bytes()))

    # --- sprites
    b = Buf()
    mb = Buf()
    b.u32(len(d.sprites))
    for s in d.sprites:
        b.u32(st.id(s.name)); b.u32(s.width); b.u32(s.height); b.i32(s.origin_x); b.i32(s.origin_y)
        b.i32(s.margin_left); b.i32(s.margin_right); b.i32(s.margin_bottom); b.i32(s.margin_top)
        b.u32(s.bbox_mode); b.u32(s.sep_masks); b.u32(len(s.frames))
        for f in s.frames:
            b.i32(gfx.id(f, 'spr'))
        if s.sep_masks == 1 and s.masks:
            b.u32(len(s.masks)); b.u32(mb.n)
            for m in s.masks:
                mb.raw(m)
            mb.align(4)
        else:
            b.u32(0); b.u32(0)
    sections.append((b'SPRT', b.bytes()))
    sections.append((b'MASK', mb.bytes()))
    log('masks: %d KB' % (mb.n // 1024))

    # --- backgrounds
    b = Buf()
    b.u32(len(d.backgrounds))
    for g in d.backgrounds:
        t = g.tex
        b.u32(st.id(g.name)); b.u32(t.bnd_w if t else 0); b.u32(t.bnd_h if t else 0); b.i32(gfx.id(t, 'bg'))
    sections.append((b'BGND', b.bytes()))

    # --- fonts
    b = Buf()
    b.u32(len(d.fonts))
    for f in d.fonts:
        b.u32(st.id(f.name)); b.u32(f.em_size); b.u32(f.bold); b.u32(f.italic)
        b.u32(f.range_start); b.u32(f.range_end); b.f32(f.scale_x); b.f32(f.scale_y)
        b.i32(gfx.id(f.tex, 'font')); b.u32(len(f.glyphs))
        for g in f.glyphs:
            b.u32(g.ch); b.i32(g.x); b.i32(g.y); b.i32(g.w); b.i32(g.h); b.i32(g.shift); b.i32(g.offset)
    sections.append((b'FONT', b.bytes()))

    # --- paths
    b = Buf()
    b.u32(len(d.paths))
    for p in d.paths:
        b.u32(st.id(p.name)); b.u32(p.smooth); b.u32(p.closed); b.u32(p.precision); b.u32(len(p.points))
        for (x, y, sp) in p.points:
            b.f32(x); b.f32(y); b.f32(sp)
    sections.append((b'PATH', b.bytes()))

    # --- sounds
    b = Buf()
    b.u32(len(d.sounds))
    for i, s in enumerate(d.sounds):
        m = sounds_meta[i]
        b.u32(st.id(s.name)); b.u32(m['kind']); b.f32(s.volume); b.f32(s.pitch)
        b.u32(m['offset']); b.u32(m['length']); b.u32(m['rate']); b.u32(m['bits'])
        b.u32(m['loop_start']); b.u32(m['samples'])
    sections.append((b'SOND', b.bytes()))

    # --- palette and lookup tables
    sections.append((b'PALT', palette_blob))

    # --- general info
    b = Buf()
    g = d.gen8
    b.u32(st.id(g.name)); b.u32(g.win_w); b.u32(g.win_h); b.u32(g.last_obj); b.u32(g.last_tile)
    b.u32(g.major); b.u32(g.minor); b.u32(g.release); b.u32(g.build); b.u32(g.info)
    sections.append((b'GEN8', b.bytes()))

    # --- strings last (other sections add names)
    offs, blob = st.blob()
    b = Buf()
    b.u32(len(offs))
    b.raw(struct.pack('<%dI' % len(offs), *offs))
    b.raw(blob)
    sections.insert(0, (b'STRG', b.bytes()))
    log('strings: %d (%d KB)' % (len(offs), len(blob) // 1024))

    out = Buf()
    out.raw(b'UTDOSGM2')
    out.u32(len(sections))
    hdr = 12 + 12 * len(sections)
    pos = hdr
    table = []
    for name, data in sections:
        table.append((name, pos, len(data)))
        pos += len(data)
        pos = (pos + 3) & ~3
    for name, p, ln in table:
        out.raw(name); out.u32(p); out.u32(ln)
    for name, data in sections:
        out.raw(data)
        out.align(4)
    with open(path, 'wb') as f:
        f.write(out.bytes())
    log('GAME.DAT: %d KB' % (out.n // 1024))
    return tc
