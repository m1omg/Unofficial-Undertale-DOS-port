"""GameMaker bytecode (BC15/16) -> DOS VM byte code.

translate()    decodes every code entry into a list of VM instructions (Node), runs the
               peephole pass (fused compare-and-branch, immediate arithmetic, ...), and encodes it.
build_pages()  groups consecutive code entries into pages.  A page is the unit the runtime loads
               from GAME.DAT on demand; it carries the string literals of its entries.

Everything here is derived from the structure of the bytecode, never from the game's content.
"""
import struct
import collections
import disasm
from opcodes import OP, FMT, LEN, BRANCH, EFFECT, CONDS, IMM_MIN, IMM_MAX, IMM_SIZE, VAR_KEY_MUL

CMP_SWAP_BRANCH = {'BF': 'BT', 'BT': 'BF'}
PUSH_VAR = {'PUSHV': 'V', 'PUSHG': 'G', 'PUSHL': 'L', 'PUSHB': 'B'}
IMM_ARITH = {'ADD': 'ADDI', 'SUB': 'SUBI', 'MUL': 'MULI', 'DIV': 'DIVI'}
SET_IMM = {'POPV': 'SETI_V', 'POPG': 'SETI_G', 'POPL': 'SETI_L'}
CALL_Z = {'CALL_BI': 'CALL_BI_Z', 'CALL_SCR': 'CALL_SCR_Z'}
INC_DEC = {('PUSHL', 'ADDI', 'POPL'): 'INCL', ('PUSHL', 'SUBI', 'POPL'): 'DECL',
           ('PUSHV', 'ADDI', 'POPV'): 'INCV', ('PUSHV', 'SUBI', 'POPV'): 'DECV'}
PUSHI = ('PUSHI8', 'PUSHI16')
COND_BRANCH = ('BF', 'BT')
NEGATED = {1: 5, 2: 6, 3: 4, 4: 3, 5: 1, 6: 2}   # the comparison that holds when this one fails
# op -> index of the string operand / of the operand written as variable key (slot + 1)
STRING_OPERAND = {'PUSHS': 0, 'JC_S': 1, 'JC_S_EQ': 0, 'JC_S_NE': 0, 'JC_LS_EQ': 1, 'JC_LS_NE': 1}
KEY_OPERAND = {'PUSHV': 0, 'POPV': 0, 'SETI_V': 1, 'INCV': 0, 'DECV': 0, 'JCR_V': 1,
               'PUSHA_V': 0, 'POPA_V': 0, 'PUSHA_VK': 0, 'POPA_VK': 0}
ARRAY_K = {'PUSHA_V': 'PUSHA_VK', 'PUSHA_G': 'PUSHA_GK', 'POPA_V': 'POPA_VK', 'POPA_G': 'POPA_GK'}
for _c in CONDS:
    KEY_OPERAND['JCI_V_' + _c] = 0


def effect(n):
    """(values popped, values pushed) of a node"""
    eff = EFFECT[n.op]
    if eff is None:
        if n.op == 'DUP':
            return (0, n.args[0])
        return (n.args[0], 0 if n.op.endswith('_Z') else 1)
    return eff


def cond_of(cmp_node, branch_node):
    """the comparison (1..6) under which the branch is taken"""
    k = cmp_node.args[0]
    return k if branch_node.op == 'BT' else NEGATED[k]


def imm_ok(node):
    return node.op in PUSHI and IMM_MIN <= node.args[0] <= IMM_MAX


def imm_arg(node):
    return (node.args[0] - IMM_MIN) * IMM_SIZE


class Node:
    """One VM instruction.  lab = original offset of the branch target (None if not a branch),
    offs = original instruction offsets that now start at this node, orig = the unfused nodes."""
    __slots__ = ('op', 'args', 'lab', 'offs', 'orig')

    def __init__(self, op, args=(), lab=None):
        self.op = op
        self.args = list(args)
        self.lab = lab
        self.offs = []
        self.orig = None

    def __repr__(self):
        return '%s%r%s' % (self.op, self.args, '' if self.lab is None else '->%d' % self.lab)


def _pushi(v):
    return Node('PUSHI8' if -128 <= v <= 127 else 'PUSHI16', [v])


class Translator:
    def __init__(self, d, fuse=True):
        self.d = d
        self.fuse = fuse
        self.var_at, self.func_at = disasm.build_refs(d)
        script_by_name = {s.name: s for s in d.scripts}
        self.bi_funcs = []
        self.func_map = {}
        for fi, f in enumerate(d.functions):
            s = script_by_name.get(f.name)
            if s is not None:
                self.func_map[fi] = ('CALL_SCR', s.code)
            else:
                self.func_map[fi] = ('CALL_BI', len(self.bi_funcs))
                self.bi_funcs.append(f.name)
        self.bv_names = []
        self.bv_idx = {}
        self.consts = []
        self.const_idx = {}
        self.stats = collections.Counter()

    def bvar(self, name):
        if name not in self.bv_idx:
            self.bv_idx[name] = len(self.bv_names)
            self.bv_names.append(name)
        return self.bv_idx[name]

    def const(self, v):
        v = float(v)
        k = struct.pack('<d', v)
        if k not in self.const_idx:
            self.const_idx[k] = len(self.consts)
            self.consts.append(v)
        return self.const_idx[k]

    # ------------------------------------------------------------------ decoding
    def decode(self, c):
        """-> (nodes, number of locals, set of branch target offsets)"""
        d = self.d
        ins = disasm.decode(d, c, self.var_at, self.func_at)
        locs = [n for (_, n) in sorted(d.code_locals.get(c.name, []))]
        nodes = []
        pending = []

        def emit(op, args=(), lab=None):
            n = Node(op, args, lab)
            n.offs = pending[:]
            del pending[:]
            nodes.append(n)

        def varop(x):
            v = d.variables[x['var']]
            if v.var_id == -6:
                return 1, self.bvar(v.name)
            if v.inst_type == -7:
                if v.name in locs:
                    li = locs.index(v.name)
                else:
                    locs.append(v.name)
                    li = len(locs) - 1
                return 2, li
            return 0, v.var_id

        targets = set()
        for x in ins:
            pending.append(x['off'])
            op = x['op']
            t1, t2 = x['t1'], x['t2']
            if op in ('push', 'pushloc', 'pushglb', 'pushbltn', 'pushi'):
                if t1 == 5:
                    flags, slot = varop(x)
                    inst, vt = x['inst'], x['vtype']
                    a = 1 if flags == 1 else 0
                    if vt == 0x00:
                        emit('PUSHV_ARR', [a | (2 if flags == 2 else 0), slot])
                    elif vt == 0x80:
                        emit('PUSHV_STK', [a, slot])
                    elif flags == 2 or inst == -7:
                        assert flags == 2, (c.name, x)
                        emit('PUSHL', [slot])
                    elif inst == -1 or (inst == -5 and a):
                        emit('PUSHB' if a else 'PUSHV', [slot])
                    elif inst == -2:
                        emit('PUSHBO' if a else 'PUSHVO', [slot])
                    elif inst == -5:
                        emit('PUSHG', [slot])
                    else:
                        emit('PUSHV_OBJ', [a, slot, inst])
                elif t1 == 15:
                    nodes.append(_pushi(x['value'])); nodes[-1].offs = pending[:]; del pending[:]
                elif t1 == 6:
                    emit('PUSHS', [x['value']])
                elif t1 in (2, 4) and -32768 <= x['value'] <= 32767:
                    nodes.append(_pushi(x['value'])); nodes[-1].offs = pending[:]; del pending[:]
                elif t1 in (0, 1, 2, 3, 4):
                    emit('PUSHC', [self.const(x['value'])])
                else:
                    raise ValueError(x)
            elif op == 'pop':
                flags, slot = varop(x)
                inst, vt = x['inst'], x['vtype']
                a = 1 if flags == 1 else 0
                top = 4 if t1 == 2 else 0
                if vt == 0x00:
                    emit('POP_ARR', [a | (2 if flags == 2 else 0) | top, slot])
                elif vt == 0x80:
                    emit('POP_STK', [a | top, slot])
                elif flags == 2 or inst == -7:
                    assert flags == 2
                    emit('POPL', [slot])
                elif inst == -1 or (inst == -5 and a):
                    emit('POPB' if a else 'POPV', [slot])
                elif inst == -2:
                    emit('POPBO' if a else 'POPVO', [slot])
                elif inst == -5:
                    emit('POPG', [slot])
                else:
                    emit('POP_OBJ', [a, slot, inst])
            elif op == 'popz':
                emit('POPZ')
            elif op == 'dup':
                emit('DUP', [x['extra'] + 1])
            elif op == 'conv':
                if t2 in (2, 3, 10):
                    if t1 in (0, 1, 5):
                        emit('CONV_I')
                elif t2 == 4:
                    emit('CONV_B')
            elif op in ('add', 'sub', 'mul', 'div', 'rem', 'mod', 'and', 'or', 'xor', 'shl', 'shr', 'neg'):
                emit(op.upper())
            elif op == 'not':
                emit('NOT_B' if t1 == 4 else 'NOT_I')
            elif op == 'cmp':
                emit('CMP', [x['cmp']])
            elif op in ('b', 'bt', 'bf'):
                emit(op.upper(), [], x['target'])
                targets.add(x['target'])
            elif op == 'pushenv':
                # taken when there is no instance: continue after the matching popenv (1 word)
                emit('PUSHENV', [], x['target'] + 1)
                targets.add(x['target'] + 1)
            elif op == 'popenv':
                raw = struct.unpack_from('<I', d.raw, c.addr + x['off'] * 4)[0]
                if (raw & 0xFFFFFF) == 0xF00000:
                    emit('POPENV_X')
                else:
                    emit('POPENV', [], x['target'])
                    targets.add(x['target'])
            elif op == 'call':
                kind, idx = self.func_map[x['func']]
                emit(kind, [x['argc'], idx])
            elif op == 'ret':
                emit('RET')
            elif op == 'exit':
                emit('EXIT')
            elif op == 'break':
                pass  # chkindex
            else:
                raise ValueError('unhandled %s in %s' % (op, c.name))
        pending.append(c.length // 4)
        emit('EXIT')
        return nodes, len(locs), targets

    # ------------------------------------------------------------------ peephole
    def thread(self, nodes, targets):
        """Jump threading.  GML's && and || leave chains like "... b L2; L1: pushi 0; L2: bf T":
        branches to branches go straight to the final target, a constant followed by a
        conditional branch becomes a plain branch, unreachable code is dropped."""
        st = self.stats
        synth = [min([-1] + list(targets)) - 1]

        def label_of(i):
            """a label for node i (a new one if it has none)"""
            n = nodes[i]
            for o in n.offs:
                if o in targets:
                    return o
            lab = synth[0]
            synth[0] -= 1
            n.offs.append(lab)
            targets.add(lab)
            return lab

        changed_any = False
        for _ in range(20):
            changed = False
            where = {}
            for i, n in enumerate(nodes):
                for o in n.offs:
                    where[o] = i
            out = []
            for i, n in enumerate(nodes):
                if n.op in ('B', 'BF', 'BT'):
                    t = where[n.lab]
                    y = nodes[t]
                    if y.op == 'B' and y is not n and y.lab != n.lab:
                        n.lab = y.lab           # branch to a branch
                        st['thread jump'] += 1
                        changed = True
                    elif n.op == 'B' and y.op in COND_BRANCH and t + 1 < len(nodes):
                        # branch to a conditional branch: test here
                        c = Node(y.op, [], y.lab)
                        c.offs = n.offs
                        out.append(c)
                        out.append(Node('B', [], label_of(t + 1)))
                        st['thread test'] += 1
                        changed = True
                        continue
                elif (n.op in PUSHI and i + 1 < len(nodes) and nodes[i + 1].op in COND_BRANCH
                      and i + 2 < len(nodes)):
                    z = nodes[i + 1]
                    taken = (z.op == 'BT') == (n.args[0] >= 1)      # truthiness: value > 0.5
                    c = Node('B', [], z.lab if taken else label_of(i + 2))
                    c.offs = n.offs
                    out.append(c)
                    st['thread const'] += 1
                    changed = True
                    continue
                out.append(n)
            nodes = out
            if not changed:
                break
            changed_any = True
            # a branch to the next instruction does nothing
            where = {}
            for i, n in enumerate(nodes):
                for o in n.offs:
                    where[o] = i
            out = []
            for i, n in enumerate(nodes):
                if n.op == 'B' and where[n.lab] == i + 1:
                    nodes[i + 1].offs = n.offs + nodes[i + 1].offs
                    continue
                out.append(n)
            nodes = out
        if changed_any:
            # drop what can no longer be reached
            where = {}
            for i, n in enumerate(nodes):
                for o in n.offs:
                    where[o] = i
            live = [False] * len(nodes)
            todo = [0]
            while todo:
                i = todo.pop()
                while i < len(nodes) and not live[i]:
                    live[i] = True
                    n = nodes[i]
                    if n.lab is not None:
                        todo.append(where[n.lab])
                    if n.op in ('B', 'RET', 'EXIT'):
                        break
                    i += 1
            st['dead'] += live.count(False)
            nodes = [n for n, l in zip(nodes, live) if l]
            targets.clear()
            targets.update(n.lab for n in nodes if n.lab is not None)
        return nodes

    def peephole(self, nodes, targets):
        st = self.stats

        def is_tgt(n):
            return any(o in targets for o in n.offs)

        def int_top_consumer(n):
            """does n use the top of the stack only through a C (int) conversion?"""
            if n.op in ('PUSHV_ARR', 'PUSHV_STK', 'PUSHENV'):
                return True
            return n.op in ('POP_ARR', 'POP_STK') and not (n.args[0] & 4)

        # 1. instructions that change nothing for the one that follows; jump threading
        changed = True
        while changed:
            changed = False
            out = []
            i = 0
            while i < len(nodes):
                n = nodes[i]
                nx = nodes[i + 1] if i + 1 < len(nodes) else None
                drop = False
                if nx is not None:
                    if n.op == 'CONV_B' and nx.op in ('BF', 'BT'):
                        drop = True          # the branch tests truthiness itself
                    elif n.op == 'NOT_B' and nx.op in ('BF', 'BT') and not is_tgt(nx):
                        nx.op = CMP_SWAP_BRANCH[nx.op]
                        drop = True
                    elif n.op == 'CONV_I' and int_top_consumer(nx):
                        drop = True          # (int)trunc(x) == (int)x
                if drop:
                    st['drop ' + n.op] += 1
                    nx.offs = n.offs + nx.offs
                    changed = True
                else:
                    out.append(n)
                i += 1
            nodes = out
            n0 = len(nodes), sum(st[k] for k in ('thread jump', 'thread test', 'thread const'))
            nodes = self.thread(nodes, targets)
            if (len(nodes), sum(st[k] for k in ('thread jump', 'thread test', 'thread const'))) != n0:
                changed = True

        # 1b. array accesses whose instance is a constant pushed in straight-line code: the access
        # becomes an instruction for that kind of variable and the push goes away
        dropped = set()
        for j, n in enumerate(nodes):
            if n.op not in ('PUSHV_ARR', 'POP_ARR') or (n.args[0] & 4):
                continue
            d = 1               # the instance lies below the index
            i = j - 1
            prod = None
            while i >= 0 and not is_tgt(nodes[i + 1]):
                m = nodes[i]
                if m.lab is not None or m.op in ('RET', 'EXIT', 'DUP', 'POPENV_X') or id(m) in dropped:
                    break
                eff = effect(m)
                if d < eff[1]:
                    prod = m
                    break
                d += eff[0] - eff[1]
                i -= 1
            if prod is None or prod.op not in PUSHI:
                continue
            flags, slot = n.args
            k = prod.args[0]
            if flags & 2:
                kind = 'L'
            elif flags & 1:
                kind = 'B' if k == -1 else None
            else:
                kind = 'V' if k == -1 else 'G' if k == -5 else None
            if kind is None:
                continue
            n.op = ('PUSHA_' if n.op == 'PUSHV_ARR' else 'POPA_') + kind
            n.args = [slot]
            dropped.add(id(prod))
            st['array ' + kind] += 1
        if dropped:
            out = []
            carry = []
            for n in nodes:
                if id(n) in dropped:
                    carry += n.offs
                else:
                    if carry:
                        n.offs = carry + n.offs
                        carry = []
                    out.append(n)
            nodes = out

        def fuse_pass(nodes, rules):
            out = []
            i = 0
            N = len(nodes)
            while i < N:
                for k, rule in rules:
                    if i + k <= N and not any(is_tgt(nodes[i + j]) for j in range(1, k)):
                        parts = nodes[i:i + k]
                        r = rule(*parts)
                        if r is not None:
                            n = Node(r[0], r[1], r[2] if len(r) > 2 else None)
                            n.offs = parts[0].offs
                            n.orig = parts
                            st['fuse ' + n.op] += 1
                            out.append(n)
                            i += k
                            break
                else:
                    out.append(nodes[i])
                    i += 1
            return out

        # 2. constants into arithmetic, assignments and calls
        def r_imm_arith(a, b):
            if a.op in PUSHI and b.op in IMM_ARITH and not (b.op == 'DIV' and a.args[0] == 0):
                return IMM_ARITH[b.op], [a.args[0]]

        def r_set_imm(a, b):
            if a.op == 'PUSHI8' and b.op in SET_IMM:
                return SET_IMM[b.op], [a.args[0], b.args[0]]

        def r_call_z(a, b):
            if a.op in CALL_Z and b.op == 'POPZ':
                return CALL_Z[a.op], a.args

        def r_array_k(a, b):
            if a.op in PUSHI and b.op in ARRAY_K:
                return ARRAY_K[b.op], [b.args[0], a.args[0]]

        nodes = fuse_pass(nodes, [(2, r_imm_arith), (2, r_set_imm), (2, r_call_z), (2, r_array_k)])

        # 3. compare and branch, increments
        def r_jci_var(a, b, c, d):
            if a.op in PUSH_VAR and imm_ok(b) and c.op == 'CMP' and d.op in COND_BRANCH:
                return 'JCI_%s_%s' % (PUSH_VAR[a.op], CONDS[cond_of(c, d) - 1]), [a.args[0], imm_arg(b)], d.lab

        def r_jc_ls(a, b, c, d):
            if a.op == 'PUSHL' and b.op == 'PUSHS' and c.op == 'CMP' and d.op in COND_BRANCH and cond_of(c, d) in (3, 4):
                return 'JC_LS_' + CONDS[cond_of(c, d) - 1], [a.args[0], b.args[0]], d.lab

        def r_jci_top(a, b, c):
            if imm_ok(a) and b.op == 'CMP' and c.op in COND_BRANCH:
                return 'JCI_T_' + CONDS[cond_of(b, c) - 1], [imm_arg(a)], c.lab

        def r_jc_s(a, b, c):
            if a.op == 'PUSHS' and b.op == 'CMP' and c.op in COND_BRANCH:
                k = cond_of(b, c)
                if k in (3, 4):
                    return 'JC_S_' + CONDS[k - 1], [a.args[0]], c.lab
                return 'JC_S', [k, a.args[0]], c.lab

        def r_jcr(a, b, c):
            if a.op in PUSH_VAR and b.op == 'CMP' and c.op in COND_BRANCH:
                return 'JCR_' + PUSH_VAR[a.op], [cond_of(b, c), a.args[0]], c.lab

        def r_jc_tt(a, b):
            if a.op == 'CMP' and b.op in COND_BRANCH:
                return 'JC_TT_' + CONDS[cond_of(a, b) - 1], [], b.lab

        def r_inc(a, b, c):
            op = INC_DEC.get((a.op, b.op, c.op))
            if op and a.args[0] == c.args[0]:
                return op, [a.args[0], b.args[0]]

        nodes = fuse_pass(nodes, [(4, r_jci_var), (4, r_jc_ls), (3, r_jci_top), (3, r_jc_s), (3, r_jcr),
                                  (2, r_jc_tt), (3, r_inc)])

        # 4. pairs of small constants (call arguments)
        def r_pushi2(a, b):
            if a.op == 'PUSHI8' and b.op == 'PUSHI8':
                return 'PUSHI8_2', [a.args[0], b.args[0]]

        return fuse_pass(nodes, [(2, r_pushi2)])

    # ------------------------------------------------------------------ encoding
    @staticmethod
    def max_depth(nodes, name, problems):
        """largest number of values the entry keeps on the stack"""
        where = {}
        for i, n in enumerate(nodes):
            for o in n.offs:
                where[o] = i
        at = {}
        depth = 0
        top = 0
        for i, n in enumerate(nodes):
            if i in at:
                if depth is None:
                    depth = at[i]
                elif at[i] != depth:
                    problems.append('%s: stack depth %d/%d at instruction %d' % (name, depth, at[i], i))
                    depth = max(depth, at[i])
            if depth is None:
                depth = 0     # unreachable code
            eff = effect(n)
            depth -= eff[0]
            if depth < 0:
                problems.append('%s: stack underflow at instruction %d (%s)' % (name, i, n.op))
                depth = 0
            if n.lab is not None:
                t = where[n.lab]
                if t in at and at[t] != depth:
                    problems.append('%s: stack depth %d/%d at branch target %d' % (name, depth, at[t], t))
                at[t] = max(at.get(t, 0), depth)
            depth += eff[1]
            top = max(top, depth)
            if n.op in ('B', 'B_W', 'RET', 'EXIT'):
                depth = None
        return top

    def encode(self, nodes, name):
        """-> (code bytes, [(byte position, string id)], byte offsets where the code may be cut:
        instruction starts that no branch reaches across)"""
        while True:
            pos = []
            p = 0
            for n in nodes:
                pos.append(p)
                p += LEN[n.op]
            where = {}
            for i, n in enumerate(nodes):
                for o in n.offs:
                    where[o] = i
            far = None
            for i, n in enumerate(nodes):
                if n.lab is not None and not n.op.endswith('_W'):
                    rel = pos[where[n.lab]] - pos[i]
                    if not -32768 <= rel <= 32767:
                        far = i
                        break
            if far is None:
                break
            n = nodes[far]
            self.stats['far branch'] += 1
            if BRANCH[n.op] is not None:
                n.op = BRANCH[n.op]
            else:           # fused compare and branch: back to its parts, with a wide branch
                parts = n.orig
                parts[0].offs = n.offs
                parts[-1].lab = n.lab
                parts[-1].op = BRANCH[parts[-1].op]
                nodes[far:far + 1] = parts
        out = bytearray()
        relocs = []
        for i, n in enumerate(nodes):
            args = list(n.args)
            if n.lab is not None:
                args.append(pos[where[n.lab]] - pos[i])
            if n.op in STRING_OPERAND:
                k = STRING_OPERAND[n.op]
                relocs.append((len(out) + 1 + struct.calcsize('<' + FMT[n.op][:k]), args[k]))
                args[k] = 0
            if n.op in KEY_OPERAND:      # VAR_KEY of src/gm.h
                assert args[KEY_OPERAND[n.op]] < 65535
                args[KEY_OPERAND[n.op]] = ((args[KEY_OPERAND[n.op]] + 1) * VAR_KEY_MUL) & 0xFFFF
            try:
                out += struct.pack('<B' + FMT[n.op], OP[n.op], *args)
            except struct.error as e:
                raise ValueError('%s: cannot encode %r: %s' % (name, n, e))
        cross = [0] * (len(nodes) + 2)
        for i, n in enumerate(nodes):
            if n.lab is not None:
                t = where[n.lab]
                cross[min(i, t) + 1] += 1
                cross[max(i, t) + 1] -= 1
        splits = []
        acc = 0
        for i in range(1, len(nodes)):
            acc += cross[i]
            if acc == 0:
                splits.append(pos[i])
        return bytes(out), relocs, splits

    def translate(self):
        entries = []
        problems = []
        deepest = 0
        for c in self.d.code:
            nodes, nlocals, targets = self.decode(c)
            if self.fuse:
                nodes = self.peephole(nodes, targets)
            code, relocs, splits = self.encode(nodes, c.name)
            deepest = max(deepest, self.max_depth(nodes, c.name, problems))
            assert nlocals < 256, c.name
            entries.append(dict(name=c.name, nlocals=nlocals, code=code, relocs=relocs, splits=splits))
            self.stats['instructions'] += len(nodes)
        return dict(entries=entries, consts=self.consts, bi_funcs=self.bi_funcs, bv_names=self.bv_names,
                    problems=problems, max_depth=deepest, stats=self.stats)


def split_entry(e, enc, limit):
    """Cut a long entry into pieces of about `limit` bytes (code and strings) at the offsets where
    that is allowed.  -> [(start, end)]"""
    relocs = [(pos, s) for (pos, _), s in zip(e['relocs'], enc)]
    end = len(e['code'])
    cuts = e['splits'] + [end]
    parts = []
    start = 0
    i = 0
    ri = 0
    while start < end:
        seen = set()
        size = 0
        best = None
        r = ri
        for j in range(i, len(cuts)):
            while r < len(relocs) and relocs[r][0] < cuts[j]:
                if relocs[r][1] not in seen:
                    seen.add(relocs[r][1])
                    size += len(relocs[r][1]) + 7
                r += 1
            if best is not None and cuts[j] - start + size > limit:
                break
            best = j
        parts.append((start, cuts[best]))
        start = cuts[best]
        i = best + 1
        while ri < len(relocs) and relocs[ri][0] < start:
            ri += 1
    return parts


def build_pages(entries, strings, target=2048, chunk=16384):
    """Group consecutive entries into pages of about `target` bytes.  An entry is not split, except
    that long entries are cut into pieces of about `chunk` bytes where no branch reaches across
    (straight-line initialisation scripts with thousands of string literals): each piece is a
    page of its own that ends in CHAIN to the next.

    page blob:  u32 code bytes, u32 number of strings, code (padded to 4),
                u32 slot per string = offset of its record in the blob * 2 + 1,
                records: u16 length, bytes, NUL
    -> (list of page blobs, [(page, offset of the entry in the page code)])
    """
    pages = []
    table = []
    state = {'cur': None}

    def flush():
        cur = state['cur']
        state['cur'] = None
        if cur is None:
            return
        code = b''.join(cur['code'])
        code += b'\0' * (-len(code) % 4)
        recs = bytearray()
        slots = []
        base = 8 + len(code) + 4 * len(cur['pool'])
        for s in cur['pool']:
            slots.append(((base + len(recs)) << 1) | 1)
            assert len(s) < 65536
            recs += struct.pack('<H', len(s)) + s + b'\0'
        blob = struct.pack('<II', len(code), len(slots)) + code + struct.pack('<%dI' % len(slots), *slots) + bytes(recs)
        blob += b'\0' * (-len(blob) % 4)
        pages.append(blob)

    def add(code, relocs, size, name):
        """append code (its string operands given as (position, bytes)) to the current page"""
        cur = state['cur']
        if cur is None:
            cur = state['cur'] = dict(code=[], pool=[], index={}, size=0, nbytes=0)
        code = bytearray(code)
        for pos, s in relocs:
            k = cur['index'].get(s)
            if k is None:
                k = cur['index'][s] = len(cur['pool'])
                cur['pool'].append(s)
            assert k < 65536, 'too many strings in one code page (%s)' % name
            struct.pack_into('<H', code, pos, k)
        off = cur['nbytes']
        cur['code'].append(bytes(code))
        cur['nbytes'] += len(code)
        cur['size'] += size
        return off

    for e in entries:
        enc = [strings[sid].encode('utf-8') for (_, sid) in e['relocs']]
        size = len(e['code']) + sum(len(s) + 7 for s in set(enc))
        parts = split_entry(e, enc, chunk) if size > 2 * chunk else []
        if len(parts) > 1:
            flush()
            first = len(pages)
            table.append((first, 0))
            for k, (a, b) in enumerate(parts):
                code = e['code'][a:b]
                rl = [(pos - a, s) for (pos, _), s in zip(e['relocs'], enc) if a <= pos < b]
                if k + 1 < len(parts):
                    code += struct.pack('<BH', OP['CHAIN'], first + k + 1)
                add(code, rl, 0, e['name'])
                flush()
            continue
        cur = state['cur']
        if cur is not None and (cur['size'] + size > target or cur['nbytes'] + len(e['code']) > 65535):
            flush()
        off = add(e['code'], [(pos, s) for (pos, _), s in zip(e['relocs'], enc)], size, e['name'])
        table.append((len(pages), off))
    flush()
    assert len(pages) < 65536
    return pages, table
