// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the core's vs_1_1 shader assembler: the token encoding and one function per instruction. Its functions are
// inline, so the parts that build shaders with it (the skinning, the effects layer) include it where they build them.
#ifndef LAGB_SHADER_ASM_H
#define LAGB_SHADER_ASM_H
#include "core.h"
namespace {
namespace shader_assembly {
// the vs_1_1 instruction limit: the builders drop lights until their program fits (skin_draw.cpp, layer_shaders.cpp)
const int kMaxInstructions = 128;
// A parameter token's fields. Every one this assembler makes has bit 31 set. By d3d8types.h: the register type's three
// bits from D3DSP_REGTYPE_SHIFT; a destination's write mask from bit 16 (D3DSP_WRITEMASK_0); a source's swizzle from
// D3DVS_SWIZZLE_SHIFT, two bits a component; its negate modifier D3DSPSM_NEG; relative addressing
// D3DVS_ADDRMODE_RELATIVE. A register type's bits above its low three go where Direct3D 9's header has them
// (d3d9types.h: D3DSP_REGTYPE_SHIFT2, D3DSP_REGTYPE_MASK2); the register types below are all under 8 and set none.
constexpr DWORD kParameterToken = 0x80000000u;
constexpr int kRegisterTypeLowMask = 7;
constexpr int kRegisterTypeLowShift = D3DSP_REGTYPE_SHIFT;
constexpr int kRegisterTypeHighMask = 0x18;
constexpr int kRegisterTypeHighShift = 8;
constexpr int kWriteMaskShift = 16;
constexpr int kSwizzleShift = D3DVS_SWIZZLE_SHIFT;
constexpr int kSwizzleBitsPerComponent = 2;
constexpr int kComponents = 4;  // x, y, z and w
constexpr DWORD kNegateBit = D3DSPSM_NEG;
constexpr DWORD kRelativeAddressBit = D3DVS_ADDRMODE_RELATIVE;
// the register types, by the letters the shaders are written in: r temporary, v input, c constant, a address, o the
// rasterizer's (oPos = O 0, oFog = O 1), oD colour out, oT texture coordinate out
enum { R = 0, V = 1, C = 2, A = 3, O = 4, OD = 5, OT = 6 };
// a destination's write mask
enum { X = 1, Y = 2, Z = 4, W = 8, XYZ = 7, XYZW = 15 };
// the register type's bits of a parameter token
inline DWORD register_type_bits(int register_type) {
    return ((register_type & kRegisterTypeLowMask) << kRegisterTypeLowShift)
        | ((register_type & kRegisterTypeHighMask) << kRegisterTypeHighShift);
}
// a destination: the register and the components written (all four by default)
inline DWORD destination_register(int register_type, int register_number, unsigned mask = XYZW) {
    return kParameterToken
        | register_type_bits(register_type)
        | (mask << kWriteMaskShift)
        | static_cast<DWORD>(register_number);
}
// A source: the register, its swizzle as letters ("xyzw"; a shorter one repeats its last letter), negated or not, and
// whether it is addressed relative to a0 (the skinning shader's bone registers are).
inline DWORD source_register(
    int register_type,
    int register_number,
    const char* swizzle = "xyzw",
    bool negate = false,
    bool relative = false) {
    int swizzle_length = 0;
    while (swizzle[swizzle_length] && swizzle_length < kComponents) {
        ++swizzle_length;
    }
    DWORD token = kParameterToken | register_type_bits(register_type) | static_cast<DWORD>(register_number);
    for (int component = 0; component < kComponents; ++component) {
        char letter = component < swizzle_length ? swizzle[component] : swizzle[swizzle_length - 1];
        DWORD source_component = letter == 'x' ? 0 : letter == 'y' ? 1 : letter == 'z' ? 2 : 3;
        token |= source_component << (kSwizzleShift + kSwizzleBitsPerComponent * component);
    }
    if (negate) {
        token |= kNegateBit;
    }
    if (relative) {
        token |= kRelativeAddressBit;
    }
    return token;
}
// A program being assembled: its tokens and a method an instruction, each taking the destination and then the sources.
constexpr int kMaxTokens = 1024;
struct ShaderProgram {
    DWORD tokens[kMaxTokens];
    int token_count = 0;
    int instruction_count = 0;
    // one instruction of `parameter_count` parameters (a destination and one to three sources)
    void op(DWORD code, DWORD destination, DWORD first, DWORD second, DWORD third, int parameter_count) {
        tokens[token_count++] = code;
        tokens[token_count++] = destination;
        tokens[token_count++] = first;
        if (parameter_count > 2) {
            tokens[token_count++] = second;
        }
        if (parameter_count > 3) {
            tokens[token_count++] = third;
        }
        ++instruction_count;
    }
    void mov(DWORD destination, DWORD first) {
        op(D3DSIO_MOV, destination, first, 0, 0, 2);
    }
    void add(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_ADD, destination, first, second, 0, 3);
    }
    // sub is not in the Direct3D 8 vertex shader instruction set: the same as add with the second source negated, the
    // negate bit toggled so an already negated source stays right
    void sub(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_ADD, destination, first, second ^ kNegateBit, 0, 3);
    }
    void mad(DWORD destination, DWORD first, DWORD second, DWORD third) {
        op(D3DSIO_MAD, destination, first, second, third, 4);
    }
    void mul(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_MUL, destination, first, second, 0, 3);
    }
    void rcp(DWORD destination, DWORD first) {
        op(D3DSIO_RCP, destination, first, 0, 0, 2);
    }
    void rsq(DWORD destination, DWORD first) {
        op(D3DSIO_RSQ, destination, first, 0, 0, 2);
    }
    void dp3(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_DP3, destination, first, second, 0, 3);
    }
    void dp4(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_DP4, destination, first, second, 0, 3);
    }
    void min_(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_MIN, destination, first, second, 0, 3);
    }
    void max_(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_MAX, destination, first, second, 0, 3);
    }
    void sge(DWORD destination, DWORD first, DWORD second) {
        op(D3DSIO_SGE, destination, first, second, 0, 3);
    }
};
}  // namespace shader_assembly
}  // namespace
#endif
