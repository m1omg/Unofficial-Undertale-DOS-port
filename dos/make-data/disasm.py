"""Bytecode 15/16 decoder: resolves variable/function reference chains and
produces a decoded instruction list per code entry."""
import struct
import gmdata

OPS = {
    0x07: 'conv', 0x08: 'mul', 0x09: 'div', 0x0A: 'rem', 0x0B: 'mod', 0x0C: 'add', 0x0D: 'sub',
    0x0E: 'and', 0x0F: 'or', 0x10: 'xor', 0x11: 'neg', 0x12: 'not', 0x13: 'shl', 0x14: 'shr',
    0x15: 'cmp', 0x45: 'pop', 0x86: 'dup', 0x9C: 'ret', 0x9D: 'exit', 0x9E: 'popz', 0xB6: 'b',
    0xB7: 'bt', 0xB8: 'bf', 0xBA: 'pushenv', 0xBB: 'popenv', 0xC0: 'push', 0xC1: 'pushloc',
    0xC2: 'pushglb', 0xC3: 'pushbltn', 0x84: 'pushi', 0xD9: 'call', 0xFF: 'break',
}
TYPES = {0: 'd', 1: 'f', 2: 'i', 3: 'l', 4: 'b', 5: 'v', 6: 's', 7: 'inst', 8: 'del', 9: 'undef', 10: 'u', 15: 'e'}
CMPS = {1: 'LT', 2: 'LE', 3: 'EQ', 4: 'NE', 5: 'GE', 6: 'GT'}


def build_refs(d):
    """Map absolute instruction address -> variable index / function index."""
    var_at = {}
    for vi, v in enumerate(d.variables):
        a = v.first
        for k in range(v.occ):
            var_at[a] = vi
            nxt = struct.unpack_from('<I', d.raw, a + 4)[0] & 0x07FFFFFF
            a += nxt
    func_at = {}
    for fi, f in enumerate(d.functions):
        a = f.first
        for k in range(f.occ):
            func_at[a] = fi
            nxt = struct.unpack_from('<I', d.raw, a + 4)[0] & 0x07FFFFFF
            a += nxt
    return var_at, func_at


def decode(d, c, var_at, func_at):
    """Yield (offset_in_words, opname, t1, t2, extra dict)."""
    raw = d.raw
    base = c.addr
    p = 0
    out = []
    while p < c.length:
        a = base + p
        w = struct.unpack_from('<I', raw, a)[0]
        op = w >> 24
        t1 = (w >> 16) & 0xF
        t2 = (w >> 20) & 0xF
        val = w & 0xFFFF
        name = OPS.get(op, '??%02x' % op)
        ins = {'off': p // 4, 'op': name, 't1': t1, 't2': t2}
        size = 4
        if name in ('b', 'bt', 'bf', 'pushenv', 'popenv'):
            o = w & 0x7FFFFF
            if o & 0x400000:
                o -= 0x800000
            ins['target'] = p // 4 + o
        elif name == 'cmp':
            ins['cmp'] = (w >> 8) & 0xFF
        elif name in ('push', 'pushloc', 'pushglb', 'pushbltn', 'pushi'):
            if t1 == 15:  # int16
                v = val - 0x10000 if val & 0x8000 else val
                ins['value'] = v
            elif t1 == 0:
                ins['value'] = struct.unpack_from('<d', raw, a + 4)[0]; size = 12
            elif t1 == 1:
                ins['value'] = struct.unpack_from('<f', raw, a + 4)[0]; size = 8
            elif t1 == 2:
                ins['value'] = struct.unpack_from('<i', raw, a + 4)[0]; size = 8
            elif t1 == 3:
                ins['value'] = struct.unpack_from('<q', raw, a + 4)[0]; size = 12
            elif t1 == 4:
                ins['value'] = struct.unpack_from('<i', raw, a + 4)[0]; size = 8
            elif t1 == 6:
                ins['value'] = struct.unpack_from('<I', raw, a + 4)[0]; size = 8  # string index
            elif t1 == 5:
                inst = val - 0x10000 if val & 0x8000 else val
                ref = struct.unpack_from('<I', raw, a + 4)[0]
                ins['inst'] = inst
                ins['vtype'] = (ref >> 24) & 0xF8
                ins['var'] = var_at[a]
                size = 8
            else:
                raise ValueError('push type %d at %s+%d' % (t1, c.name, p))
        elif name == 'pop':
            inst = val - 0x10000 if val & 0x8000 else val
            ref = struct.unpack_from('<I', raw, a + 4)[0]
            ins['inst'] = inst
            ins['vtype'] = (ref >> 24) & 0xF8
            ins['var'] = var_at[a]
            size = 8
        elif name == 'call':
            ins['argc'] = val
            ins['func'] = func_at[a]
            size = 8
        elif name == 'dup':
            ins['extra'] = val & 0xFF
        elif name in ('popz', 'ret', 'exit', 'conv', 'mul', 'div', 'rem', 'mod', 'add', 'sub', 'and', 'or',
                      'xor', 'neg', 'not', 'shl', 'shr'):
            pass
        elif name == 'break':
            ins['value'] = val
        else:
            raise ValueError('unknown op %02x at %s+%d' % (op, c.name, p))
        ins['size'] = size // 4
        out.append(ins)
        p += size
    return out


def fmt(d, ins):
    n = ins['op']
    s = '%5d  %s' % (ins['off'], n)
    if n in ('b', 'bt', 'bf', 'pushenv', 'popenv'):
        return s + ' -> %d' % ins['target']
    if n == 'cmp':
        return s + '.%s.%s %s' % (TYPES[ins['t1']], TYPES[ins['t2']], CMPS.get(ins['cmp']))
    if 'var' in ins:
        v = d.variables[ins['var']]
        return s + '.%s.%s inst=%d vt=%02x %s(%d,%d)' % (TYPES[ins['t1']], TYPES[ins['t2']], ins['inst'], ins['vtype'],
                                                       v.name, v.inst_type, v.var_id)
    if n == 'call':
        return s + ' %s argc=%d' % (d.functions[ins['func']].name, ins['argc'])
    if 'value' in ins:
        v = ins['value']
        if ins['t1'] == 6:
            v = repr(d.strings[v])[:60]
        return s + '.%s %s' % (TYPES[ins['t1']], v)
    if n == 'dup':
        return s + '.%s %d' % (TYPES[ins['t1']], ins['extra'])
    return s + '.%s.%s' % (TYPES.get(ins['t1']), TYPES.get(ins['t2']))


if __name__ == '__main__':
    import sys
    d = gmdata.GMData(sys.argv[1])
    var_at, func_at = build_refs(d)
    names = sys.argv[2:]
    for c in d.code:
        if c.name in names:
            print('==', c.name, 'locals', c.locals_count, 'args', c.args_count, 'len', c.length)
            print('   locals:', d.code_locals.get(c.name))
            for ins in decode(d, c, var_at, func_at):
                print(fmt(d, ins))
