#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Genoxd
"""ps_3_0 token assembler: turns a pixel shader written as Direct3D 9 assembly text into a C header.

    python3 tools/psasm.py src/haze.psa src/haze_ps.h kHazePs

The text is one statement per line; `;` starts a comment. What it knows:
    ps_3_0
    def c0, 1.0, 0.5, 0, 255            a float constant written into the shader
    defi i0, 80, 0, 0, 0                an integer constant (a loop count)
    dcl_texcoord0 v0.xy                 an input: texture coordinate set 0..7
    dcl_2d s0                           a sampler
    add r0.xy, r1, -c2.xxyy             op[_sat] destination[.mask], sources with an optional minus and swizzle
    texldl r0, r1, s0                   a read at the mip level in r1.w
    rep i0 / endrep                     a loop of at most i0.x passes
    if_lt r0.x, c0.x / else / endif     comparisons: gt eq ge lt ne le
    break / break_ge r0.x, c1.y         leaves the loop
    ; agrees: c1.y 1.0f / kWidth        a comment the assembler also reads: the constant's value is the C++ expression's
                                        (which may name the shader's own cN.x and iN.x). Every such line becomes a
                                        static_assert in <out>_agrees.h, which the engine includes beside the C++
                                        constants; the shader's tokens and <out> do not change.
Registers: r (temporaries), v (inputs), c (float constants), i (integer constants), s (samplers), oC0 (the color written).
"""
import re, struct, sys

OPS = {'nop': 0, 'mov': 1, 'add': 2, 'sub': 3, 'mad': 4, 'mul': 5, 'rcp': 6, 'rsq': 7, 'dp3': 8, 'dp4': 9, 'min': 10, 'max': 11,
       'slt': 12, 'sge': 13, 'exp': 14, 'log': 15, 'lrp': 18, 'frc': 19, 'pow': 32, 'abs': 35, 'texld': 66, 'cmp': 88, 'texldl': 95}
FLOW = {'rep': 38, 'endrep': 39, 'else': 42, 'endif': 43, 'break': 44}  # an `if` is always a comparison (if_gt ...)
COMPARE = {'gt': 1, 'eq': 2, 'ge': 3, 'lt': 4, 'ne': 5, 'le': 6}
TYPES = {'r': 0, 'v': 1, 'c': 2, 'i': 7, 'oC': 8, 's': 10}
AXIS = {'x': 0, 'y': 1, 'z': 2, 'w': 3, 'r': 0, 'g': 1, 'b': 2, 'a': 3}


def register(text):
    """(type bits, number) of r3, c12, oC0, ..."""
    m = re.fullmatch(r'(oC|[rvcis])(\d+)', text)
    if not m: raise SyntaxError('not a register: ' + text)
    t = TYPES[m.group(1)]
    return ((t & 7) << 28) | ((t & 0x18) << 8), int(m.group(2))


def destination(text, saturate=False):
    name, _, mask = text.partition('.')
    bits, number = register(name)
    write = sum(1 << AXIS[a] for a in mask) if mask else 0xF
    return 0x80000000 | bits | number | (write << 16) | ((1 << 20) if saturate else 0)


def source(text):
    negate = text.startswith('-')
    name, _, swizzle = text.lstrip('-').partition('.')
    bits, number = register(name)
    axes = [AXIS[a] for a in swizzle] if swizzle else [0, 1, 2, 3]
    axes += [axes[-1]] * (4 - len(axes))   # .x is .xxxx, .xy is .xyyy
    return 0x80000000 | bits | number | (sum(a << (16 + 2 * k) for k, a in enumerate(axes))) | ((1 << 24) if negate else 0)


def float_literal(value):
    """a C++ float literal that reads back as exactly this single-precision value"""
    text = '%.9g' % value
    return text + ('f' if ('.' in text or 'e' in text) else '.0f')


def assemble(text, values=None):
    """the tokens; `values` gets every def and defi register's four values"""
    tokens = []
    values = {} if values is None else values
    for raw in text.split('\n'):
        line = raw.split(';')[0].strip()
        if not line: continue
        head, _, rest = line.partition(' ')
        args = [a.strip() for a in rest.split(',')] if rest.strip() else []
        if head == 'ps_3_0': tokens.append(0xFFFF0300)
        elif head == 'def':
            tokens += [0x05000051, destination(args[0])] + [struct.unpack('<I', struct.pack('<f', float(a)))[0] for a in args[1:5]]
            values[args[0]] = [float_literal(struct.unpack('<f', struct.pack('<f', float(a)))[0]) for a in args[1:5]]
        elif head == 'defi':
            tokens += [0x05000030, destination(args[0])] + [int(a) & 0xFFFFFFFF for a in args[1:5]]
            values[args[0]] = ['%d' % int(a) for a in args[1:5]]
        elif head.startswith('dcl_texcoord'):
            tokens += [0x0200001F, 0x80000005 | (int(head[12:] or 0) << 16), destination(args[0])]
        elif head == 'dcl_2d':
            tokens += [0x0200001F, 0x90000000, destination(args[0])]
        else:
            name, _, suffix = head.partition('_')
            if name in ('if', 'break') and suffix:   # a comparison of two values
                tokens += [(45 if name == 'break' else 41) | (COMPARE[suffix] << 16) | (2 << 24), source(args[0]), source(args[1])]
            elif name in FLOW:
                tokens += [FLOW[name] | (len(args) << 24)] + [source(a) for a in args]
            elif name in OPS:
                tokens += [OPS[name] | (len(args) << 24), destination(args[0], suffix == 'sat')] + [source(a) for a in args[1:]]
            else: raise SyntaxError('unknown statement: ' + line)
    return tokens + [0x0000FFFF]


def agreements(text, values):
    """one static_assert for each `; agrees: <register>.<axis> <C++ expression>` line"""
    shader_value = lambda m: values[m.group(1)][AXIS[m.group(2)]]
    asserts = []
    for raw in text.split('\n'):
        m = re.fullmatch(r'\s*;\s*agrees:\s*([ci]\d+)\.([xyzw])\s+(.+?)\s*', raw)
        if m:
            expression = re.sub(r'\b([ci]\d+)\.([xyzw])\b', shader_value, m.group(3))
            asserts.append('static_assert(%s == (%s), "%s.%s is %s");'
                           % (values[m.group(1)][AXIS[m.group(2)]], expression, m.group(1), m.group(2), m.group(3)))
    return asserts


if __name__ == '__main__':
    src, out, name = sys.argv[1:4]
    text = open(src).read()
    values = {}
    tokens = assemble(text, values)
    rows = [', '.join('0x%08X' % t for t in tokens[i:i + 8]) for i in range(0, len(tokens), 8)]
    open(out, 'w').write('// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 Genoxd\n// generated by tools/psasm.py from %s: a ps_3_0 pixel shader\n#pragma once\n#include <windows.h>\nstatic const DWORD %s[] = {\n    %s\n};\n'
                         % (src, name, ',\n    '.join(rows)))
    print('%s: %d tokens' % (out, len(tokens)))
    asserts = agreements(text, values)
    if asserts:
        agrees = out[:-2] + '_agrees.h'
        open(agrees, 'w').write('// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 Genoxd\n// generated by tools/psasm.py from %s: its constants that repeat the engine\'s\n#pragma once\n%s\n'
                                % (src, '\n'.join(asserts)))
        print('%s: %d agreements' % (agrees, len(asserts)))
