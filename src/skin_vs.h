// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// The GPU-skinning vertex declaration and constant layout. The program itself is assembled at run time, per light
// configuration (skin_vertex_shader_build in src/skin_shader.cpp).
#pragma once
#include <windows.h>
static const DWORD kSkinDecl[] = {
    0x20000000, 0x40030000, 0x40030001, 0x40020002, 0x40020003, 0x40010004, 0x20000002, 0x40010005, 0xFFFFFFFF
};
static const unsigned kSkinVertexStride = 64;   // v0 float4, v1 float4, v2 float3, v3 float3, v4 float2
static const unsigned kSkinBoneBase = 54, kSkinMaxBones = 67;   // c22..c53 hold up to eight lights; 67 bones fill 256 constant registers; the run-time cap follows the device
