// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// The depth-tested effects layer's vertex declaration (the shaders are assembled at run time).
#pragma once
#include <windows.h>
static const DWORD kFxDecl[] = {
    0x20000000, 0x40020000, 0x40020001, 0x40040002, 0x40010003, 0xFFFFFFFF
};
static const unsigned kFxVertexStride = 36;   // FVF 0x152: float3 position, float3 normal, D3DCOLOR diffuse, float2 uv
