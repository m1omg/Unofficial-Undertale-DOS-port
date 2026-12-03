"""Parser for GameMaker: Studio 1.4 data files (data.win / game.unx), bytecode 15/16.

Only reads the user's own game file; produces Python objects consumed by the
DOS asset converter (build_dos.py).
"""
import struct


class Reader:
    def __init__(self, buf):
        self.b = buf

    def u8(self, o):
        return self.b[o]

    def u16(self, o):
        return struct.unpack_from('<H', self.b, o)[0]

    def i16(self, o):
        return struct.unpack_from('<h', self.b, o)[0]

    def u32(self, o):
        return struct.unpack_from('<I', self.b, o)[0]

    def i32(self, o):
        return struct.unpack_from('<i', self.b, o)[0]

    def f32(self, o):
        return struct.unpack_from('<f', self.b, o)[0]

    def f64(self, o):
        return struct.unpack_from('<d', self.b, o)[0]

    def i64(self, o):
        return struct.unpack_from('<q', self.b, o)[0]

    def string(self, ptr):
        """String pointers point to the character data; length precedes it."""
        if ptr == 0:
            return None
        n = self.u32(ptr - 4)
        return self.b[ptr:ptr + n].decode('utf-8', errors='replace')

    def ptrlist(self, o):
        n = self.u32(o)
        return [self.u32(o + 4 + 4 * i) for i in range(n)]


class Obj:
    def __init__(self, **kw):
        self.__dict__.update(kw)

    def __repr__(self):
        return 'Obj(%s)' % ', '.join('%s=%r' % kv for kv in self.__dict__.items() if not isinstance(kv[1], (list, bytes)))


class GMData:
    def __init__(self, path):
        self.raw = open(path, 'rb').read()
        r = self.r = Reader(self.raw)
        assert self.raw[:4] == b'FORM'
        self.chunks = {}
        p = 8
        while p < len(self.raw):
            name = self.raw[p:p + 4].decode()
            sz = r.u32(p + 4)
            self.chunks[name] = (p + 8, sz)
            p += 8 + sz
        self.parse_gen8()
        self.parse_strg()
        self.parse_txtr()
        self.parse_tpag()
        self.parse_sprt()
        self.parse_bgnd()
        self.parse_path()
        self.parse_font()
        self.parse_sond()
        self.parse_audo()
        self.parse_objt()
        self.parse_room()
        self.parse_code()
        self.parse_vari()
        self.parse_func()
        self.parse_scpt()
        self.parse_optn()

    # ------------------------------------------------------------------
    def parse_gen8(self):
        r = self.r
        o, _ = self.chunks['GEN8']
        g = Obj()
        g.debug_disabled = r.u8(o)
        g.bytecode = r.u8(o + 1)
        g.filename = r.string(r.u32(o + 4))
        g.config = r.string(r.u32(o + 8))
        g.last_obj = r.u32(o + 12)
        g.last_tile = r.u32(o + 16)
        g.game_id = r.u32(o + 20)
        g.name = r.string(r.u32(o + 40))
        g.major, g.minor, g.release, g.build = [r.u32(o + 44 + 4 * i) for i in range(4)]
        g.win_w = r.u32(o + 60)
        g.win_h = r.u32(o + 64)
        g.info = r.u32(o + 68)
        q = o + 72 + 4 + 16 + 8
        g.display_name = r.string(r.u32(q))
        q += 4 + 8 + 8 + 4 + 4
        n = r.u32(q)
        g.room_order = [r.u32(q + 4 + 4 * i) for i in range(n)]
        self.gen8 = g

    def parse_optn(self):
        r = self.r
        o, sz = self.chunks['OPTN']
        self.optn_raw = self.raw[o:o + sz]

    def parse_strg(self):
        r = self.r
        o, _ = self.chunks['STRG']
        self.strings = []
        self.string_index_by_ptr = {}
        for i, p in enumerate(r.ptrlist(o)):
            s = r.string(p + 4)
            self.string_index_by_ptr[p + 4] = i
            self.strings.append(s)

    def parse_txtr(self):
        r = self.r
        o, sz = self.chunks['TXTR']
        ptrs = r.ptrlist(o)
        self.textures = []
        datap = []
        for p in ptrs:
            scaled = r.u32(p)
            dp = r.u32(p + 4)
            datap.append(dp)
        for i, dp in enumerate(datap):
            # find end of PNG: walk chunks until IEND
            assert self.raw[dp:dp + 8] == b'\x89PNG\r\n\x1a\n', hex(dp)
            q = dp + 8
            while True:
                ln = struct.unpack_from('>I', self.raw, q)[0]
                ty = self.raw[q + 4:q + 8]
                q += 12 + ln
                if ty == b'IEND':
                    break
            self.textures.append(self.raw[dp:q])

    def parse_tpag(self):
        r = self.r
        o, _ = self.chunks['TPAG']
        self.tpag = {}
        for p in r.ptrlist(o):
            t = Obj(src_x=r.u16(p), src_y=r.u16(p + 2), src_w=r.u16(p + 4), src_h=r.u16(p + 6),
                    tgt_x=r.u16(p + 8), tgt_y=r.u16(p + 10), tgt_w=r.u16(p + 12), tgt_h=r.u16(p + 14),
                    bnd_w=r.u16(p + 16), bnd_h=r.u16(p + 18), page=r.i16(p + 20), addr=p)
            self.tpag[p] = t

    def parse_sprt(self):
        r = self.r
        o, _ = self.chunks['SPRT']
        self.sprites = []
        for p in r.ptrlist(o):
            s = Obj()
            s.name = r.string(r.u32(p))
            s.width = r.u32(p + 4)
            s.height = r.u32(p + 8)
            s.margin_left = r.i32(p + 12)
            s.margin_right = r.i32(p + 16)
            s.margin_bottom = r.i32(p + 20)
            s.margin_top = r.i32(p + 24)
            s.transparent = r.u32(p + 28)
            s.smooth = r.u32(p + 32)
            s.preload = r.u32(p + 36)
            s.bbox_mode = r.u32(p + 40)
            s.sep_masks = r.u32(p + 44)
            s.origin_x = r.i32(p + 48)
            s.origin_y = r.i32(p + 52)
            q = p + 56
            assert r.i32(q) != -1, 'GMS2 sprite format not supported'
            tl = r.ptrlist(q)
            s.frames = [self.tpag[t] for t in tl]
            q += 4 + 4 * len(tl)
            nmask = r.u32(q)
            q += 4
            ln = (s.width + 7) // 8 * s.height
            s.masks = []
            for i in range(nmask):
                s.masks.append(self.raw[q:q + ln])
                q += ln
            self.sprites.append(s)

    def parse_bgnd(self):
        r = self.r
        o, _ = self.chunks['BGND']
        self.backgrounds = []
        for p in r.ptrlist(o):
            b = Obj(name=r.string(r.u32(p)), transparent=r.u32(p + 4), smooth=r.u32(p + 8),
                    preload=r.u32(p + 12), tex=self.tpag.get(r.u32(p + 16)))
            self.backgrounds.append(b)

    def parse_path(self):
        r = self.r
        o, _ = self.chunks['PATH']
        self.paths = []
        for p in r.ptrlist(o):
            pa = Obj(name=r.string(r.u32(p)), smooth=r.u32(p + 4), closed=r.u32(p + 8), precision=r.u32(p + 12))
            n = r.u32(p + 16)
            pa.points = [(r.f32(p + 20 + 12 * i), r.f32(p + 24 + 12 * i), r.f32(p + 28 + 12 * i)) for i in range(n)]
            self.paths.append(pa)

    def parse_font(self):
        r = self.r
        o, _ = self.chunks['FONT']
        self.fonts = []
        for p in r.ptrlist(o):
            f = Obj()
            f.name = r.string(r.u32(p))
            f.display_name = r.string(r.u32(p + 4))
            f.em_size = r.u32(p + 8)
            f.bold = r.u32(p + 12)
            f.italic = r.u32(p + 16)
            f.range_start = r.u16(p + 20)
            f.charset = r.u8(p + 22)
            f.antialias = r.u8(p + 23)
            f.range_end = r.u32(p + 24)
            f.tex = self.tpag[r.u32(p + 28)]
            f.scale_x = r.f32(p + 32)
            f.scale_y = r.f32(p + 36)
            f.glyphs = []
            for gp in r.ptrlist(p + 40):
                g = Obj(ch=r.u16(gp), x=r.u16(gp + 2), y=r.u16(gp + 4), w=r.u16(gp + 6), h=r.u16(gp + 8),
                        shift=r.i16(gp + 10), offset=r.i16(gp + 12))
                nk = r.u16(gp + 14)
                g.kerning = [(r.i16(gp + 16 + 4 * i), r.i16(gp + 18 + 4 * i)) for i in range(nk)]
                f.glyphs.append(g)
            self.fonts.append(f)

    def parse_sond(self):
        r = self.r
        o, _ = self.chunks['SOND']
        self.sounds = []
        for p in r.ptrlist(o):
            s = Obj(name=r.string(r.u32(p)), flags=r.u32(p + 4), type=r.string(r.u32(p + 8)),
                    file=r.string(r.u32(p + 12)), effects=r.u32(p + 16), volume=r.f32(p + 20),
                    pitch=r.f32(p + 24), group=r.i32(p + 28), audio_id=r.i32(p + 32))
            self.sounds.append(s)

    def parse_audo(self):
        r = self.r
        o, _ = self.chunks['AUDO']
        self.audio = []
        for p in r.ptrlist(o):
            n = r.u32(p)
            self.audio.append(self.raw[p + 4:p + 4 + n])

    def parse_objt(self):
        r = self.r
        o, _ = self.chunks['OBJT']
        self.objects = []
        for p in r.ptrlist(o):
            ob = Obj()
            ob.name = r.string(r.u32(p))
            ob.sprite = r.i32(p + 4)
            ob.visible = r.u32(p + 8)
            ob.solid = r.u32(p + 12)
            ob.depth = r.i32(p + 16)
            ob.persistent = r.u32(p + 20)
            ob.parent = r.i32(p + 24)
            ob.mask = r.i32(p + 28)
            q = p + 32
            ob.physics = r.u32(q)
            nverts = r.i32(q + 32)
            q += 48 + 8 * nverts
            ob.events = []
            for etp in r.ptrlist(q):
                evs = []
                for ep in r.ptrlist(etp):
                    sub = r.u32(ep)
                    acts = []
                    for ap in r.ptrlist(ep + 4):
                        acts.append(Obj(lib=r.u32(ap), id=r.u32(ap + 4), kind=r.u32(ap + 8),
                                        exe_type=r.u32(ap + 24), code=r.i32(ap + 32), who=r.i32(ap + 40)))
                    evs.append((sub, acts))
                ob.events.append(evs)
            self.objects.append(ob)

    def parse_room(self):
        r = self.r
        o, _ = self.chunks['ROOM']
        self.rooms = []
        bc = self.gen8.bytecode
        for p in r.ptrlist(o):
            rm = Obj()
            rm.name = r.string(r.u32(p))
            rm.caption = r.string(r.u32(p + 4))
            rm.width = r.u32(p + 8)
            rm.height = r.u32(p + 12)
            rm.speed = r.u32(p + 16)
            rm.persistent = r.u32(p + 20)
            rm.bg_color = r.u32(p + 24)
            rm.draw_bg_color = r.u32(p + 28)
            rm.code = r.i32(p + 32)
            rm.flags = r.u32(p + 36)
            bgp, vwp, obp, tlp = r.u32(p + 40), r.u32(p + 44), r.u32(p + 48), r.u32(p + 52)
            rm.bgs = []
            for q in r.ptrlist(bgp):
                rm.bgs.append(Obj(enabled=r.u32(q), foreground=r.u32(q + 4), bg=r.i32(q + 8), x=r.i32(q + 12),
                                  y=r.i32(q + 16), tile_x=r.i32(q + 20), tile_y=r.i32(q + 24),
                                  speed_x=r.i32(q + 28), speed_y=r.i32(q + 32), stretch=r.u32(q + 36)))
            rm.views = []
            for q in r.ptrlist(vwp):
                rm.views.append(Obj(enabled=r.u32(q), x=r.i32(q + 4), y=r.i32(q + 8), w=r.i32(q + 12), h=r.i32(q + 16),
                                    px=r.i32(q + 20), py=r.i32(q + 24), pw=r.i32(q + 28), ph=r.i32(q + 32),
                                    bx=r.u32(q + 36), by=r.u32(q + 40), sx=r.i32(q + 44), sy=r.i32(q + 48),
                                    obj=r.i32(q + 52)))
            rm.insts = []
            for q in r.ptrlist(obp):
                it = Obj(x=r.i32(q), y=r.i32(q + 4), obj=r.i32(q + 8), id=r.u32(q + 12), code=r.i32(q + 16),
                         sx=r.f32(q + 20), sy=r.f32(q + 24), color=r.u32(q + 28), rot=r.f32(q + 32))
                it.precode = r.i32(q + 36) if bc >= 16 else -1
                rm.insts.append(it)
            rm.tiles = []
            for q in r.ptrlist(tlp):
                rm.tiles.append(Obj(x=r.i32(q), y=r.i32(q + 4), bg=r.i32(q + 8), sx=r.u32(q + 12), sy=r.u32(q + 16),
                                    w=r.u32(q + 20), h=r.u32(q + 24), depth=r.i32(q + 28), id=r.u32(q + 32),
                                    scx=r.f32(q + 36), scy=r.f32(q + 40), color=r.u32(q + 44)))
            self.rooms.append(rm)

    def parse_code(self):
        r = self.r
        o, sz = self.chunks['CODE']
        self.code = []
        for p in r.ptrlist(o):
            c = Obj()
            c.name = r.string(r.u32(p))
            c.length = r.u32(p + 4)
            c.locals_count = r.u16(p + 8)
            c.args_count = r.u16(p + 10)
            rel = r.i32(p + 12)
            c.addr = p + 12 + rel
            c.offset = r.u32(p + 16)
            c.bytecode = self.raw[c.addr:c.addr + c.length]
            self.code.append(c)

    def parse_vari(self):
        r = self.r
        o, sz = self.chunks['VARI']
        self.vari_counts = (r.u32(o), r.u32(o + 4), r.u32(o + 8))
        self.variables = []
        q = o + 12
        while q < o + sz:
            v = Obj(name=r.string(r.u32(q)), inst_type=r.i32(q + 4), var_id=r.i32(q + 8),
                    occ=r.u32(q + 12), first=r.u32(q + 16))
            self.variables.append(v)
            q += 20

    def parse_func(self):
        r = self.r
        o, sz = self.chunks['FUNC']
        n = r.u32(o)
        self.functions = []
        q = o + 4
        for i in range(n):
            self.functions.append(Obj(name=r.string(r.u32(q)), occ=r.u32(q + 4), first=r.u32(q + 8)))
            q += 12
        n = r.u32(q)
        q += 4
        self.code_locals = {}
        for i in range(n):
            cnt = r.u32(q)
            name = r.string(r.u32(q + 4))
            q += 8
            lst = []
            for j in range(cnt):
                lst.append((r.u32(q), r.string(r.u32(q + 4))))
                q += 8
            self.code_locals[name] = lst

    def parse_scpt(self):
        r = self.r
        o, _ = self.chunks['SCPT']
        self.scripts = []
        for p in r.ptrlist(o):
            self.scripts.append(Obj(name=r.string(r.u32(p)), code=r.i32(p + 4)))


if __name__ == '__main__':
    import sys
    d = GMData(sys.argv[1])
    g = d.gen8
    print(g)
    print('strings', len(d.strings), 'textures', len(d.textures), 'tpag', len(d.tpag))
    print('sprites', len(d.sprites), 'bgs', len(d.backgrounds), 'paths', len(d.paths), 'fonts', len(d.fonts))
    print('sounds', len(d.sounds), 'audio', len(d.audio), 'objects', len(d.objects), 'rooms', len(d.rooms))
    print('code', len(d.code), 'vars', len(d.variables), d.vari_counts, 'funcs', len(d.functions), 'scripts', len(d.scripts))
