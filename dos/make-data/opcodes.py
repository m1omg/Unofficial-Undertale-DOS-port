"""Instruction set of the DOS VM (byte code, version 2).

An instruction is one opcode byte followed by its operands, little endian and unaligned.
Operand letters (as in struct): B u8, b i8, H u16, h i16, i i32.
The value stack grows downwards, so the arguments of a call (pushed last first by the GML
compiler) lie in memory as a plain forward array.

Branch operands are byte offsets relative to the first byte of the branching instruction.
The _W forms carry 32-bit offsets and are only used where 16 bits do not reach.

Operands named "key" are the key of a variable slot in the instance variable tables, VAR_KEY
of src/gm.h: (slot + 1) * 40503 mod 65536; "imm" of
the compare-and-branch family is a small integer as an offset into the runtime's table of
comparison constants: (value - IMM_MIN) * IMM_SIZE.

This file is the single source of truth; gen_header() writes src/opcodes.h.
"""

# name, operand format, comment
OPDEF = [
    ('NOP', '', ''),
    # ---- constants
    ('PUSHI8', 'b', 'small integer'),
    ('PUSHI8_2', 'bb', 'two small integers (the second ends up on top)'),
    ('PUSHI16', 'h', 'integer'),
    ('PUSHC', 'H', 'constant pool index (doubles)'),
    ('PUSHS', 'H', 'string index in the code page'),
    ('PUSHUNDEF', '', ''),
    # ---- variable reads.  slot = variable id, bidx = index in the game\'s builtin name table
    ('PUSHL', 'B', 'local'),
    ('PUSHV', 'H', 'self variable (key)'),
    ('PUSHG', 'H', 'global.slot'),
    ('PUSHB', 'B', 'self builtin'),
    ('PUSHVO', 'H', 'other.slot'),
    ('PUSHBO', 'B', 'other builtin'),
    ('PUSHV_OBJ', 'BHh', 'flags, slot/bidx, object: flags bit0 = builtin'),
    ('PUSHV_STK', 'BH', 'flags, slot/bidx: instance popped from the stack'),
    ('PUSHV_ARR', 'BH', 'flags, slot/bidx: index popped, then instance; bit1 = local'),
    # ---- variable writes.  flags bit2 = value is on top (compound assignment) for STK/ARR
    ('POPL', 'B', ''),
    ('POPV', 'H', 'key'),
    ('POPG', 'H', ''),
    ('POPB', 'B', ''),
    ('POPVO', 'H', ''),
    ('POPBO', 'B', ''),
    ('POP_OBJ', 'BHh', ''),
    ('POP_STK', 'BH', ''),
    ('POP_ARR', 'BH', ''),
    # array elements where the converter knows whose variable it is (the instance was a constant):
    # the index is popped; POPA: the value lies below it.  _VK/_GK: constant index, nothing popped for it
    ('PUSHA_L', 'B', 'local[index]'),
    ('PUSHA_V', 'H', 'self variable (key)[index]'),
    ('PUSHA_G', 'H', 'global.slot[index]'),
    ('PUSHA_B', 'B', 'self builtin[index]'),
    ('PUSHA_VK', 'Hh', 'key, index'),
    ('PUSHA_GK', 'Hh', 'slot, index'),
    ('POPA_L', 'B', ''),
    ('POPA_V', 'H', ''),
    ('POPA_G', 'H', ''),
    ('POPA_B', 'B', ''),
    ('POPA_VK', 'Hh', 'key, index'),
    ('POPA_GK', 'Hh', 'slot, index'),
    ('SETI_L', 'bB', 'local = small integer'),
    ('SETI_V', 'bH', 'self variable (key) = small integer'),
    ('INCL', 'Bh', 'local += integer'),
    ('DECL', 'Bh', 'local -= integer'),
    ('INCV', 'Hh', 'self variable (key) += integer'),
    ('DECV', 'Hh', 'self variable (key) -= integer'),
    ('SETI_G', 'bH', 'global.slot = small integer'),
    ('POPZ', '', ''),
    ('DUP', 'B', 'number of slots to duplicate'),
    ('CONV_I', '', 'truncate to integer'),
    ('CONV_B', '', 'truthiness -> 0/1'),
    # ---- arithmetic (the order ADD..SHR is used by the runtime)
    ('ADD', '', ''), ('SUB', '', ''), ('MUL', '', ''), ('DIV', '', ''), ('REM', '', ''), ('MOD', '', ''),
    ('AND', '', ''), ('OR', '', ''), ('XOR', '', ''), ('SHL', '', ''), ('SHR', '', ''),
    ('NEG', '', ''), ('NOT_B', '', ''), ('NOT_I', '', ''),
    ('ADDI', 'h', 'top += integer'), ('SUBI', 'h', ''), ('MULI', 'h', ''), ('DIVI', 'h', ''),
    ('CMP', 'B', '1 LT, 2 LE, 3 EQ, 4 NE, 5 GE, 6 GT'),
    # ---- branches
    ('B', 'h', ''), ('BT', 'h', ''), ('BF', 'h', ''),
    ('B_W', 'i', ''), ('BT_W', 'i', ''), ('BF_W', 'i', ''),
    # ---- fused compare and branch
    # left operand against a small integer, one instruction per condition (the 12 places that
    # follow each JCI_x_LT are LE EQ NE GE GT in this order): branch if the condition holds
] + [('JCI_V_' + c, 'HHh', 'key, imm, offset') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
] + [('JCI_G_' + c, 'HHh', 'slot, imm, offset') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
] + [('JCI_L_' + c, 'BHh', 'local, imm, offset') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
] + [('JCI_B_' + c, 'BHh', 'bidx, imm, offset') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
] + [('JCI_T_' + c, 'Hh', 'imm, offset: the popped value') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
] + [('JC_TT_' + c, 'h', 'offset: two popped values') for c in ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')] + [
    # popped value (left) against a variable (right).  cb = condition (1 LT .. 6 GT): branch if it holds
    ('JCR_V', 'BHh', 'cb, key, offset'),
    ('JCR_G', 'BHh', 'cb, slot, offset'),
    ('JCR_L', 'BBh', 'cb, local, offset'),
    ('JCR_B', 'BBh', 'cb, bidx, offset'),
    # against a string literal
    ('JC_S_EQ', 'Hh', 'string, offset: the popped value'),
    ('JC_S_NE', 'Hh', ''),
    ('JC_LS_EQ', 'BHh', 'local, string, offset'),
    ('JC_LS_NE', 'BHh', ''),
    ('JC_S', 'BHh', 'cb, string, offset: the popped value, any condition'),
    # ---- with
    ('PUSHENV', 'h', 'offset taken when there are no instances (just after the matching POPENV)'),
    ('POPENV', 'h', 'offset of the body start'),
    ('PUSHENV_W', 'i', ''),
    ('POPENV_W', 'i', ''),
    ('POPENV_X', '', 'leave the with block (break / exit inside it)'),
    # ---- calls: argc, index.  _Z = the result is not used
    ('CALL_BI', 'BH', 'builtin function index (the game\'s table)'),
    ('CALL_BI_Z', 'BH', ''),
    ('CALL_SCR', 'BH', 'code index'),
    ('CALL_SCR_Z', 'BH', ''),
    ('RET', '', ''),
    ('EXIT', '', ''),
    ('CHAIN', 'H', 'the entry continues at the start of code page N (very long straight-line code is cut up)'),
]

OPS = [d[0] for d in OPDEF]
OP = {n: i for i, n in enumerate(OPS)}
FMT = {d[0]: d[1] for d in OPDEF}
_SIZE = {'B': 1, 'b': 1, 'H': 2, 'h': 2, 'i': 4}
LEN = {d[0]: 1 + sum(_SIZE[c] for c in d[1]) for d in OPDEF}

# ops whose last operand is a branch offset, and their 32-bit forms (None: must be expanded)
BRANCH = {'B': 'B_W', 'BT': 'BT_W', 'BF': 'BF_W', 'PUSHENV': 'PUSHENV_W', 'POPENV': 'POPENV_W',
          'B_W': 'B_W', 'BT_W': 'BT_W', 'BF_W': 'BF_W', 'PUSHENV_W': 'PUSHENV_W', 'POPENV_W': 'POPENV_W'}
for _n in OPS:
    if _n.startswith('JC'):
        BRANCH[_n] = None
CONDS = ('LT', 'LE', 'EQ', 'NE', 'GE', 'GT')      # comparison kinds 1..6
# the table of comparison constants in the runtime (vm.c)
IMM_MIN = -256
IMM_MAX = 1023
IMM_SIZE = 16
VAR_KEY_MUL = 40503     # VAR_KEY of src/gm.h: key of a variable slot = (slot + 1) * this mod 65536

# stack effect (values popped, values pushed); None = depends on the operands
EFFECT = {
    'NOP': (0, 0), 'PUSHI8': (0, 1), 'PUSHI8_2': (0, 2), 'PUSHI16': (0, 1), 'PUSHC': (0, 1), 'PUSHS': (0, 1), 'PUSHUNDEF': (0, 1),
    'PUSHL': (0, 1), 'PUSHV': (0, 1), 'PUSHG': (0, 1), 'PUSHB': (0, 1), 'PUSHVO': (0, 1), 'PUSHBO': (0, 1),
    'PUSHV_OBJ': (0, 1), 'PUSHV_STK': (1, 1), 'PUSHV_ARR': (2, 1),
    'POPL': (1, 0), 'POPV': (1, 0), 'POPG': (1, 0), 'POPB': (1, 0), 'POPVO': (1, 0), 'POPBO': (1, 0),
    'POP_OBJ': (1, 0), 'POP_STK': (2, 0), 'POP_ARR': (3, 0),
    'PUSHA_L': (1, 1), 'PUSHA_V': (1, 1), 'PUSHA_G': (1, 1), 'PUSHA_B': (1, 1), 'PUSHA_VK': (0, 1), 'PUSHA_GK': (0, 1),
    'POPA_L': (2, 0), 'POPA_V': (2, 0), 'POPA_G': (2, 0), 'POPA_B': (2, 0), 'POPA_VK': (1, 0), 'POPA_GK': (1, 0),
    'SETI_L': (0, 0), 'SETI_V': (0, 0), 'SETI_G': (0, 0),
    'INCL': (0, 0), 'DECL': (0, 0), 'INCV': (0, 0), 'DECV': (0, 0),
    'POPZ': (1, 0), 'DUP': None, 'CONV_I': (1, 1), 'CONV_B': (1, 1),
    'ADD': (2, 1), 'SUB': (2, 1), 'MUL': (2, 1), 'DIV': (2, 1), 'REM': (2, 1), 'MOD': (2, 1),
    'AND': (2, 1), 'OR': (2, 1), 'XOR': (2, 1), 'SHL': (2, 1), 'SHR': (2, 1),
    'NEG': (1, 1), 'NOT_B': (1, 1), 'NOT_I': (1, 1),
    'ADDI': (1, 1), 'SUBI': (1, 1), 'MULI': (1, 1), 'DIVI': (1, 1),
    'CMP': (2, 1),
    'B': (0, 0), 'BT': (1, 0), 'BF': (1, 0), 'B_W': (0, 0), 'BT_W': (1, 0), 'BF_W': (1, 0),
    'JCR_V': (1, 0), 'JCR_G': (1, 0), 'JCR_L': (1, 0), 'JCR_B': (1, 0),
    'JC_S_EQ': (1, 0), 'JC_S_NE': (1, 0), 'JC_LS_EQ': (0, 0), 'JC_LS_NE': (0, 0), 'JC_S': (1, 0),
    'PUSHENV': (1, 0), 'POPENV': (0, 0), 'PUSHENV_W': (1, 0), 'POPENV_W': (0, 0), 'POPENV_X': (0, 0),
    'CALL_BI': None, 'CALL_BI_Z': None, 'CALL_SCR': None, 'CALL_SCR_Z': None,
    'RET': (1, 0), 'EXIT': (0, 0), 'CHAIN': (0, 0),
}


for _c in CONDS:
    for _s in 'VGLB':
        EFFECT['JCI_%s_%s' % (_s, _c)] = (0, 0)
    EFFECT['JCI_T_' + _c] = (1, 0)
    EFFECT['JC_TT_' + _c] = (2, 0)
assert set(EFFECT) == set(OPS), set(OPS) ^ set(EFFECT)


def signature():
    """A number that changes with the instruction set: GAME.DAT carries it and the runtime checks
    it, so data and program made from different versions of this file are told apart."""
    import zlib
    text = ';'.join('%s:%s' % (n, FMT[n]) for n in OPS) + ';%d;%d;%d;key*%d' % (IMM_MIN, IMM_MAX, IMM_SIZE, VAR_KEY_MUL)
    return zlib.crc32(text.encode()) & 0xFFFFFFFF


def gen_header(path):
    with open(path, 'w') as f:
        f.write('/* generated by conv/opcodes.py - do not edit */\n#ifndef OPCODES_H\n#define OPCODES_H\nenum {\n')
        for n in OPS:
            f.write('    OP_%s,%s\n' % (n, ('    /* %s */' % FMT[n]) if FMT[n] else ''))
        f.write('    OP_COUNT\n};\n')
        f.write('/* instruction lengths in bytes */\n#define OP_LENGTHS { %s }\n' % ', '.join(str(LEN[n]) for n in OPS))
        f.write('/* operand formats: B u8, b i8, H u16, h i16, i i32 */\n#define OP_FORMATS { %s }\n' %
                ', '.join('"%s"' % FMT[n] for n in OPS))
        f.write('#define OP_NAMES { %s }\n' % ', '.join('"%s"' % n for n in OPS))
        f.write('/* table of comparison constants: integers IMM_MIN.., one entry of IMM_SIZE bytes each */\n')
        f.write('#define IMM_MIN (%d)\n#define IMM_N %d\n#define IMM_SIZE %d\n' % (IMM_MIN, IMM_MAX - IMM_MIN + 1, IMM_SIZE))
        f.write('/* identifies this instruction set (GAME.DAT must carry the same number) */\n')
        f.write('#define OP_SIGNATURE 0x%08Xu\n' % signature())
        f.write('#endif\n')


if __name__ == '__main__':
    import sys
    gen_header(sys.argv[1])
