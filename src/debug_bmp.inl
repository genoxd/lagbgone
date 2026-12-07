// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- a picture written as a file, for the test commands that write one (`fx dump`, `fx frame`, `zonebatch dump`) ----
namespace {
// 24-bit BMP of a locked A8R8G8B8 rectangle; alpha: the alpha channel as grey
void write_bitmap(const char* path, const D3DLOCKED_RECT& lr, UINT width, UINT height, bool alpha = false) {
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return;
    }
    unsigned int row = (width * 3 + 3) & ~3u, size = 54 + row * height;
    std::uint8_t hdr[54] = { 'B', 'M' };
    auto put32 = [&](int at, unsigned int v) {
        hdr[at] = v & 255;
        hdr[at + 1] = (v >> 8) & 255;
        hdr[at + 2] = (v >> 16) & 255;
        hdr[at + 3] = (v >> 24) & 255;
    };
    put32(2, size);
    put32(10, 54);
    put32(14, 40);
    put32(18, width);
    put32(22, height);
    hdr[26] = 1;
    hdr[28] = 24;
    put32(34, row * height);
    DWORD wr = 0;
    WriteFile(f, hdr, 54, &wr, nullptr);
    std::uint8_t* line = static_cast<std::uint8_t*>(std::malloc(row));
    if (line) {
        std::memset(line, 0, row);
        for (int y = static_cast<int>(height) - 1; y >= 0; --y) {
            const std::uint32_t* p = reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch);
            for (UINT x = 0; x < width; ++x) {
                if (alpha) {
                    line[x * 3] = line[x * 3 + 1] = line[x * 3 + 2] = p[x] >> 24;
                } else {
                    line[x * 3] = p[x] & 255;
                    line[x * 3 + 1] = (p[x] >> 8) & 255;
                    line[x * 3 + 2] = (p[x] >> 16) & 255;
                }
            }
            WriteFile(f, line, row, &wr, nullptr);
        }
        std::free(line);
    }
    CloseHandle(f);
}
}  // namespace
