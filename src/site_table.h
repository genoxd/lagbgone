// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Every call site of the client's frame-step hand-out that truncates the step, by function, with the site's offset
// inside the function and its class:
//   L  the integer is a loop count: one tick every frame above 60 fps
//   S  the integer feeds a counter or countdown: the 60 Hz tick stream
//   N  the float is spent once per sample rather than once per frame: the native 30 fps step (2 ticks, or the real
//      step below 30 fps)
//   P  the pulse stream: 2 ticks on frames carrying the 30 Hz pulse, 0 on the others (the real step below 30 fps),
//      for integer arithmetic on the step whose truncation differs between one tick and two
// Sites that use the step as a float are not listed and get the fraction. A function is found by its signature, which
// must match once in the running client, and each listed offset must hold a call instruction there (a site that does
// not falls back to the fraction).
// A function's name is what a failure's report says of it: "step" and its address in the build the table was made
// from, with the site's offset where one site alone did not match.
// Two float-loop sites are classed by hand: the knockback and forced-move loops run ceil(step) iterations, so the
// fraction moves the actor one whole step a frame; the stream gives them one iteration per tick. Two float sites are
// classed N by hand: the after-image fade delay and the second fishing form's stamina move, made once per stick push.
// One float site is classed A by hand: the 3-D scripted walk's arrival test, a step of at least 3 ticks.
// 77 functions, 124 sites.

struct SiteEntry { std::uint32_t offset; char cls; };
struct SiteFunction { const char* name; const char* pattern; std::uint32_t size; const SiteEntry* sites; int count; };
const SiteEntry sites_10005a40[] = { { 0x10, 'S' } };
const SiteEntry sites_10007b10[] = { { 0xa6, 'S' } };
const SiteEntry sites_10007cd0[] = { { 0xa4, 'S' } };
const SiteEntry sites_10018780[] = { { 0x1c0, 'S' } };
const SiteEntry sites_10018c30[] = { { 0xe, 'S' } };
const SiteEntry sites_1001c190[] = { { 0x34f, 'N' } };
const SiteEntry sites_1001ed90[] = { { 0x9e, 'S' }, { 0x742, 'L' }, { 0x80b, 'L' }, { 0x8b1, 'L' }, { 0xbd8, 'L' }, { 0x101c, 'L' }, { 0x12e8, 'L' } };
const SiteEntry sites_10021040[] = { { 0x75, 'L' }, { 0xb1, 'L' }, { 0xf7, 'L' }, { 0x133, 'L' } };
const SiteEntry sites_10021830[] = { { 0xa0, 'S' } };
const SiteEntry sites_10038d40[] = { { 0x556, 'S' } };
const SiteEntry sites_100873b0[] = { { 0x15, 'S' } };
const SiteEntry sites_10087db0[] = { { 0x19, 'S' } };
const SiteEntry sites_10088310[] = { { 0xec, 'S' }, { 0x115, 'S' }, { 0x1d1, 'S' }, { 0x2d3, 'S' } };
const SiteEntry sites_10088b00[] = { { 0xd7, 'S' }, { 0x104, 'P' }, { 0x129, 'S' }, { 0x293, 'S' }, { 0x2ff, 'S' }, { 0x491, 'S' } };
const SiteEntry sites_10089030[] = { { 0xff, 'S' }, { 0x128, 'S' }, { 0x1e7, 'S' }, { 0x2cb, 'S' } };
const SiteEntry sites_10089780[] = { { 0xa5, 'S' }, { 0xe3, 'N' }, { 0x108, 'S' }, { 0x2ab, 'S' }, { 0x317, 'S' } };
const SiteEntry sites_1008ab10[] = { { 0x1f1, 'S' }, { 0x259, 'S' } };
const SiteEntry sites_1008ccc0[] = { { 0x5bb, 'L' }, { 0x62e, 'S' }, { 0x8e1, 'S' } };
const SiteEntry sites_1008d930[] = { { 0xab, 'S' } };
const SiteEntry sites_1008e8d0[] = { { 0x81, 'S' }, { 0x3c6, 'S' } };
const SiteEntry sites_1008f670[] = { { 0x2393, 'S' } };
const SiteEntry sites_10096570[] = { { 0xcd, 'S' } };
const SiteEntry sites_10096bc0[] = { { 0x5e1, 'S' }, { 0x60c, 'S' } };
const SiteEntry sites_10098320[] = { { 0xe5, 'P' }, { 0x106, 'N' } };
const SiteEntry sites_1009f3e0[] = { { 0x1a1, 'S' } };
const SiteEntry sites_100a2760[] = { { 0x3, 'S' } };
const SiteEntry sites_100aaa90[] = { { 0x8, 'S' } };
const SiteEntry sites_100aad10[] = { { 0x5, 'S' } };
const SiteEntry sites_100ac400[] = { { 0x7d, 'S' } };
const SiteEntry sites_100aebe0[] = { { 0x0, 'S' } };
const SiteEntry sites_100b0270[] = { { 0xd, 'S' } };
const SiteEntry sites_100b3110[] = { { 0xb8, 'A' } };
const SiteEntry sites_100b5550[] = { { 0x15b, 'S' } };
const SiteEntry sites_100b7550[] = { { 0x74, 'S' }, { 0xf5, 'S' } };
const SiteEntry sites_100c3340[] = { { 0xe8, 'S' }, { 0x169, 'S' } };
const SiteEntry sites_101173c0[] = { { 0xb5, 'S' }, { 0x246, 'S' }, { 0x25b, 'S' }, { 0x282, 'S' } };
const SiteEntry sites_101193f0[] = { { 0x11c, 'S' }, { 0x1bc, 'S' } };
const SiteEntry sites_10119dc0[] = { { 0x11, 'S' } };
const SiteEntry sites_10124740[] = { { 0x3c, 'S' } };
const SiteEntry sites_10124a60[] = { { 0x187, 'S' } };
const SiteEntry sites_10124ee0[] = { { 0x70, 'S' } };
const SiteEntry sites_10125010[] = { { 0x8e, 'S' } };
const SiteEntry sites_10125200[] = { { 0xd0, 'S' }, { 0x8a0, 'S' } };
const SiteEntry sites_10126740[] = { { 0x9, 'S' } };
const SiteEntry sites_1012b350[] = { { 0x34a, 'S' } };
const SiteEntry sites_1012c500[] = { { 0xd4, 'S' } };
const SiteEntry sites_1012e720[] = { { 0x6c, 'S' } };
const SiteEntry sites_10133920[] = { { 0x3e, 'S' } };
const SiteEntry sites_10137480[] = { { 0xd, 'S' } };
const SiteEntry sites_10139ed0[] = { { 0x3, 'S' } };
const SiteEntry sites_1013a450[] = { { 0x66, 'S' } };
const SiteEntry sites_1014ca20[] = { { 0xb, 'S' } };
const SiteEntry sites_1014ff40[] = { { 0x5b, 'S' } };
const SiteEntry sites_101598d0[] = { { 0x4c, 'S' } };
const SiteEntry sites_1015dc20[] = { { 0x9b, 'S' } };
const SiteEntry sites_1015f890[] = { { 0x50a, 'S' } };
const SiteEntry sites_10162570[] = { { 0x205, 'S' }, { 0x233, 'S' }, { 0x276, 'S' } };
const SiteEntry sites_1018c100[] = { { 0x3, 'S' } };
const SiteEntry sites_1018c120[] = { { 0x3, 'S' } };
const SiteEntry sites_1019e600[] = { { 0x22, 'S' } };
const SiteEntry sites_101ce430[] = { { 0x1b, 'S' } };
const SiteEntry sites_101d3af0[] = { { 0x48, 'S' } };
const SiteEntry sites_101d4f40[] = { { 0xaa, 'S' }, { 0x120, 'S' } };
const SiteEntry sites_101d75f0[] = { { 0x10, 'S' } };
const SiteEntry sites_101e1380[] = { { 0x2b, 'S' } };
const SiteEntry sites_101eeac0[] = { { 0x4a, 'P' }, { 0x78, 'P' }, { 0xd7, 'P' } };
const SiteEntry sites_101fb4f0[] = { { 0x1c, 'S' }, { 0x43, 'S' } };
const SiteEntry sites_10201020[] = { { 0x6, 'S' } };
const SiteEntry sites_10215bd0[] = { { 0x3, 'S' } };
const SiteEntry sites_10215ff0[] = { { 0x3, 'S' } };
const SiteEntry sites_1021ed20[] = { { 0x23, 'S' }, { 0x80, 'S' } };
const SiteEntry sites_1021fe30[] = { { 0x14, 'S' } };
const SiteEntry sites_1021fe90[] = { { 0x5e8, 'S' }, { 0x764, 'S' } };
const SiteEntry sites_10220970[] = { { 0x12, 'S' } };
const SiteEntry sites_10220ec0[] = { { 0x48, 'S' }, { 0xb2, 'S' } };
const SiteEntry sites_1024bce0[] = { { 0x6, 'S' } };
const SiteEntry sites_1024e130[] = { { 0x15e, 'L' }, { 0x3ed, 'S' } };
const SiteFunction site_table_[] = {
    { "step 10005a40", "81 ec 90 01 00 00 53 55 56 8b f1 57 89 74 24 34 e8 ?? ?? ?? ?? e8 ?? ?? ?? ??", 7664, sites_10005a40, 1 },
    { "step 10007b10", "a1 ?? ?? ?? ?? 83 ec 44 53 33 db 56 3b c3 8b f1 75 08 5e 33 c0 5b 83 c4 44", 448, sites_10007b10, 1 },
    { "step 10007cd0", "51 a0 ?? ?? ?? ?? 53 33 db 56 3a c3 8b f1 0f 84 ?? ?? ?? ?? 89 1d ?? ?? ?? ??", 336, sites_10007cd0, 1 },
    { "step 10018780", "81 ec 04 01 00 00 56 8b f1 57 bf 03 00 00 00 8b 86 08 01 00 00 3b c7 0f 87 ?? ?? ?? ??", 512, sites_10018780, 1 },
    { "step 10018c30", "51 56 8b f1 83 7e 34 06 0f 8d ?? ?? ?? ?? e8 ?? ?? ?? ?? da 46 38 e8 ?? ?? ?? ??", 334, sites_10018c30, 1 },
    { "step 1001c190", "83 ec 2c 53 55 56 8b f1 57 8b 9e a8 14 00 00 4b 79 03 83 c3 50 8b 86 ac 14 00 00", 1568, sites_1001c190, 1 },
    { "step 1001ed90", "81 ec e0 01 00 00 a0 ?? ?? ?? ?? 56 57 8b f9 84 c0 89 7c 24 10 0f 84 ?? ?? ?? ??", 7488, sites_1001ed90, 7 },
    { "step 10021040", "a0 ?? ?? ?? ?? 83 ec 24 84 c0 53 8b d9 0f 84 ?? ?? ?? ?? 8b 54 24 2c 56", 368, sites_10021040, 4 },
    { "step 10021830", "83 ec 10 53 56 8b f1 33 db 38 9e 88 00 00 00 74 2e d9 86 8c 00 00 00 d9 5c 24 0c", 480, sites_10021830, 1 },
    { "step 10038d40", "81 ec a8 00 00 00 53 57 8b d9 68 c8 00 00 00 89 5c 24 20 e8 ?? ?? ?? ??", 1520, sites_10038d40, 1 },
    { "step 100873b0", "83 ec 0c 53 56 57 e8 ?? ?? ?? ?? 8b f0 85 f6 0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ??", 320, sites_100873b0, 1 },
    { "step 10087db0", "56 8b f1 f7 86 28 01 00 00 00 00 02 00 74 61 66 83 be 4e 01 00 00 00 74 55", 128, sites_10087db0, 1 },
    { "step 10088310", "51 53 56 8b f1 57 8b 86 d0 01 00 00 f6 c4 02 0f 84 ?? ?? ?? ?? 68 ff 00 00 00 e8 ?? ?? ?? ?? 84 c0 0f 85 ?? ?? ?? ?? 8b 86 70 01 00 00 48 83 f8 31 0f 87 ?? ?? ?? ?? 33 c9 8a 88 ?? ?? ?? ??", 1856, sites_10088310, 4 },
    { "step 10088b00", "51 a1 ?? ?? ?? ?? 53 56 8b f1 8b 48 04 33 db 3b cb 75 06 5e 33 c0 5b 59", 1328, sites_10088b00, 6 },
    { "step 10089030", "51 53 56 8b f1 57 8b 86 d0 01 00 00 f6 c4 02 0f 84 ?? ?? ?? ?? 68 ff 00 00 00 e8 ?? ?? ?? ?? 84 c0 0f 85 ?? ?? ?? ?? 8b 86 70 01 00 00 33 db 32 c9 48 83 f8 3d 0f 87 ?? ?? ?? ?? 33 d2", 1872, sites_10089030, 4 },
    { "step 10089780", "a1 ?? ?? ?? ?? 83 ec 08 53 56 8b f1 8b 48 04 33 db 3b cb 75 0e 6a 01 8b ce", 1520, sites_10089780, 5 },
    { "step 1008ab10", "53 55 56 57 e8 ?? ?? ?? ?? 8b f8 a1 ?? ?? ?? ?? 33 db 8b af a0 00 00 00", 736, sites_1008ab10, 2 },
    { "step 1008ccc0", "83 ec 3c 53 55 56 8b f1 bd 00 02 00 00 57 8b 96 2c 01 00 00 8b 86 20 01 00 00", 2944, sites_1008ccc0, 3 },
    { "step 1008d930", "51 56 8b f1 8b 96 20 01 00 00 f6 c6 20 0f 85 ?? ?? ?? ?? f7 46 78 00 00 00 ff", 320, sites_1008d930, 1 },
    { "step 1008e8d0", "56 8b f1 e8 ?? ?? ?? ?? 8b 46 78 85 c0 0f 84 ?? ?? ?? ?? 8b 96 2c 01 00 00", 1024, sites_1008e8d0, 2 },
    { "step 1008f670", "83 ec 34 53 55 56 57 68 ff 00 00 00 8b f1 e8 ?? ?? ?? ?? 84 c0 74 21 8b ce", 12160, sites_1008f670, 1 },
    { "step 10096570", "83 ec 08 55 56 57 e8 ?? ?? ?? ?? a8 01 0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ??", 1616, sites_10096570, 1 },
    { "step 10096bc0", "53 55 8b 6c 24 0c 33 db 56 3b eb 57 0f 84 ?? ?? ?? ?? 8b cd e8 ?? ?? ?? ??", 1760, sites_10096bc0, 2 },
    { "step 10098320", "83 ec 20 55 56 57 8b f9 8b 87 70 01 00 00 83 f8 1c 0f 84 ?? ?? ?? ?? 83 f8 1f", 544, sites_10098320, 2 },
    { "step 1009f3e0", "51 56 8b f1 57 bf 00 02 00 00 85 be 20 01 00 00 0f 84 ?? ?? ?? ?? 8a 86 bc 01 00 00", 768, sites_1009f3e0, 1 },
    { "step 100a2760", "56 8b f1 e8 ?? ?? ?? ?? da 46 34 e8 ?? ?? ?? ?? 8b 4e 3c 89 46 34 3b c8", 160, sites_100a2760, 1 },
    { "step 100aaa90", "83 ec 10 53 56 57 8b f1 e8 ?? ?? ?? ?? d9 86 44 01 00 00 8b 86 44 01 00 00", 464, sites_100aaa90, 1 },
    { "step 100aad10", "51 56 57 8b f9 e8 ?? ?? ?? ?? d9 87 18 01 00 00 d8 e1 d9 54 24 08 d9 97 18 01 00 00", 240, sites_100aad10, 1 },
    { "step 100ac400", "53 56 8b f1 e8 ?? ?? ?? ?? 8a d8 8b 86 d4 00 00 00 89 86 c4 05 00 00 8b 8e d8 00 00 00", 192, sites_100ac400, 1 },
    { "step 100aebe0", "e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 0d ?? ?? ?? ?? 2b c8 89 0d ?? ?? ?? ?? 79 05 e9 ?? ?? ?? ?? c3", 32, sites_100aebe0, 1 },
    { "step 100b0270", "56 57 6a 01 8b f1 e8 ?? ?? ?? ?? 8b f8 e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 03 f8", 48, sites_100b0270, 1 },
    { "step 100b3110", "83 ec 18 33 c0 33 d2 56 8b f1 66 8b 86 56 02 00 00 8b 4e 20 8a 54 01 01 8b c2 83 e8 00 0f 84 ?? ?? ?? ?? 48 0f 85 ?? ?? ?? ?? a1 ?? ?? ?? ?? 33 c9 66 8b 8e 58 02 00 00 8b 90 ac 01 00 00 8b 86 60 02 00 00 c1 e1 05 d9 80 40 01 00 00 03 ce d8 69 28 85 d2 d9 5c 24 04 d9 80 44 01 00 00", 720, sites_100b3110, 1 },
    { "step 100b5550", "83 ec 18 33 c0 33 d2 56 8b f1 66 8b 86 56 02 00 00 8b 4e 20 8a 54 01 01 8b c2 83 e8 00 0f 84 ?? ?? ?? ?? 48 0f 85 ?? ?? ?? ?? 33 c0 66 8b 86 58 02 00 00 c1 e0 05 8d 0c 30 8b 86 60 02 00 00", 992, sites_100b5550, 1 },
    { "step 100b7550", "83 ec 0c 8d 44 24 00 53 55 56 8b f1 57 8d 4c 24 18 50 bb 01 00 00 00 51", 544, sites_100b7550, 2 },
    { "step 100c3340", "8b 15 ?? ?? ?? ?? 81 ec 20 06 00 00 42 53 56 8b f1 89 15 ?? ?? ?? ?? 33 db", 1024, sites_100c3340, 2 },
    { "step 101173c0", "83 ec 08 56 8b f1 8d 4e 14 e8 ?? ?? ?? ?? 85 c0 89 44 24 04 0f 84 ?? ?? ?? ??", 688, sites_101173c0, 4 },
    { "step 101193f0", "83 ec 28 53 55 56 8b f1 33 ed 57 8b 46 30 3b c5 0f 84 ?? ?? ?? ?? 8b 4e 04", 800, sites_101193f0, 2 },
    { "step 10119dc0", "56 8b f1 8a 46 30 84 c0 74 4c 8b 46 04 85 c0 74 45 e8 ?? ?? ?? ?? e8 ?? ?? ?? ??", 96, sites_10119dc0, 1 },
    { "step 10124740", "51 56 57 8b f1 33 ff b9 ?? ?? ?? ?? 89 7e 5c 89 7e 60 89 7e 64 e8 ?? ?? ?? ??", 144, sites_10124740, 1 },
    { "step 10124a60", "83 ec 20 33 c0 56 8b f1 8a 4e 4e 89 86 94 00 00 00 84 c9 89 86 98 00 00 00", 752, sites_10124a60, 1 },
    { "step 10124ee0", "51 53 56 8b f1 57 8a 46 4d 84 c0 76 16 3c 02 76 20 3c 04 75 0e 8a 86 88 00 00 00", 304, sites_10124ee0, 1 },
    { "step 10125010", "51 53 56 8b f1 57 8a 46 4d 84 c0 0f 86 ?? ?? ?? ?? 3c 02 76 21 3c 05 0f 85 ?? ?? ?? ??", 336, sites_10125010, 1 },
    { "step 10125200", "83 ec 1c 53 56 8b f1 57 b9 ?? ?? ?? ?? e8 ?? ?? ?? ?? 84 c0 8b ce 74 12", 3088, sites_10125200, 2 },
    { "step 10126740", "56 8b f1 f6 46 20 02 74 35 e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 4e 28 99 2b c8", 80, sites_10126740, 1 },
    { "step 1012b350", "a1 ?? ?? ?? ?? 83 ec 08 53 56 57 bf 01 00 00 00 66 39 78 68 8b f1 75 16", 976, sites_1012b350, 1 },
    { "step 1012c500", "83 ec 4c 56 8b f1 e8 ?? ?? ?? ?? 85 c0 0f 84 ?? ?? ?? ?? 0f bf 44 24 56", 400, sites_1012c500, 1 },
    { "step 1012e720", "56 8b f1 57 8b 4e 08 85 c9 74 57 66 8b 79 4c 66 8b 86 f0 01 00 00 66 3b f8", 704, sites_1012e720, 1 },
    { "step 10133920", "81 ec 8c 00 00 00 53 55 56 57 6a 00 8b e9 e8 ?? ?? ?? ?? 83 c4 04 85 c0", 752, sites_10133920, 1 },
    { "step 10137480", "56 8b f1 8b 86 40 01 00 00 85 c0 7e 38 e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 8e 40 01 00 00", 80, sites_10137480, 1 },
    { "step 10139ed0", "56 8b f1 e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 4e 14 0f bf c0 03 c8 8b c1 89 4e 14", 48, sites_10139ed0, 1 },
    { "step 1013a450", "53 56 57 6a ff bb 01 00 00 00 6a 04 53 6a 3e 8b f1 e8 ?? ?? ?? ?? 83 c4 10", 272, sites_1013a450, 1 },
    { "step 1014ca20", "53 56 8b f1 8b 46 1c 85 c0 7e 0d e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 29 46 1c", 512, sites_1014ca20, 1 },
    { "step 1014ff40", "53 56 8b f1 33 db 57 38 5e 65 0f 85 ?? ?? ?? ?? 8b 0d ?? ?? ?? ?? 3b cb", 272, sites_1014ff40, 1 },
    { "step 101598d0", "83 ec 0c 56 8b f1 57 8a 46 22 84 c0 75 3e e8 ?? ?? ?? ?? 8b f8 85 ff 74 33", 240, sites_101598d0, 1 },
    { "step 1015dc20", "a1 ?? ?? ?? ?? 83 ec 08 85 c0 56 8b f1 74 0e 8b 48 04 89 4c 24 04 8b 50 08", 192, sites_1015dc20, 1 },
    { "step 1015f890", "83 ec 14 53 55 56 57 6a ff 6a 04 68 8b 00 00 00 6a 3e 8b e9 e8 ?? ?? ?? ??", 2000, sites_1015f890, 1 },
    { "step 10162570", "a1 ?? ?? ?? ?? 83 ec 24 55 56 8b f1 8a 48 08 84 c9 0f 84 ?? ?? ?? ?? 8b 16", 1504, sites_10162570, 3 },
    { "step 1018c100", "56 8b f1 e8 ?? ?? ?? ?? d8 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 0e 03 c8 89 0e 5e c3", 32, sites_1018c100, 1 },
    { "step 1018c120", "56 8b f1 e8 ?? ?? ?? ?? d8 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 0e 03 c8 89 0e 5e 0f 98 c0 c3", 32, sites_1018c120, 1 },
    { "step 1019e600", "51 56 8b f1 d9 46 48 d8 1d ?? ?? ?? ?? df e0 f6 c4 05 0f 8b ?? ?? ?? ??", 224, sites_1019e600, 1 },
    { "step 101ce430", "56 8b f1 66 83 7e 28 00 0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ?? 85 c0 0f 84 ?? ?? ?? ??", 224, sites_101ce430, 1 },
    { "step 101d3af0", "51 56 8b f1 8b 4c 24 0c 85 c9 0f 84 ?? ?? ?? ?? 8d 44 24 0c 8d 54 24 04", 192, sites_101d3af0, 1 },
    { "step 101d4f40", "83 ec 08 53 56 8b f1 e8 ?? ?? ?? ?? 8a d8 8b ce 88 5c 24 0b e8 ?? ?? ?? ??", 353, sites_101d4f40, 2 },
    { "step 101d75f0", "a0 ?? ?? ?? ?? 83 ec 54 84 c0 0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ?? e8 ?? ?? ?? ??", 256, sites_101d75f0, 1 },
    { "step 101e1380", "83 ec 54 56 8b f1 57 66 83 7e 14 00 7d 1d 8b 3d ?? ?? ?? ?? 6a 01 b9 ?? ?? ?? ??", 336, sites_101e1380, 1 },
    { "step 101eeac0", "51 56 8b 74 24 0c 85 f6 0f 84 ?? ?? ?? ?? 33 c0 8a 46 05 89 44 24 0c 66 8b 06", 259, sites_101eeac0, 3 },
    { "step 101fb4f0", "56 8b f1 8a 46 64 84 c0 74 0b e8 ?? ?? ?? ?? 66 c7 46 60 01 00 8a 46 65", 144, sites_101fb4f0, 2 },
    { "step 10201020", "56 57 8b f1 33 ff e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 4e 18 03 c8 8b 46 14", 224, sites_10201020, 1 },
    { "step 10215bd0", "51 56 57 e8 ?? ?? ?? ?? d8 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b f8 33 f6 85 ff 7e 18 e8 ?? ?? ?? ?? 85 c0 89 44 24 08 75 11", 416, sites_10215bd0, 1 },
    { "step 10215ff0", "51 56 57 e8 ?? ?? ?? ?? d8 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b f8 33 f6 85 ff 7e 12 e8 ?? ?? ?? ?? 85 c0 75 0d 46 3b f7 7c f2", 64, sites_10215ff0, 1 },
    { "step 1021ed20", "51 56 8b f1 33 c0 8a 46 0d 48 0f 84 ?? ?? ?? ?? 48 74 66 83 e8 02 0f 85 ?? ?? ?? ??", 288, sites_1021ed20, 2 },
    { "step 1021fe30", "51 56 8b f1 0f be 46 10 89 44 24 04 db 44 24 04 d9 5c 24 04 e8 ?? ?? ?? ??", 96, sites_1021fe30, 1 },
    { "step 1021fe90", "81 ec 9c 00 00 00 53 55 56 8b d9 57 89 5c 24 40 e8 ?? ?? ?? ?? 8b cb e8 ?? ?? ?? ??", 2160, sites_1021fe90, 2 },
    { "step 10220970", "51 56 8b f1 8b 46 04 85 c0 74 45 db 46 0c d9 5c 24 04 e8 ?? ?? ?? ?? d8 6c 24 04", 96, sites_10220970, 1 },
    { "step 10220ec0", "51 53 56 8b f1 8b 46 64 85 c0 74 0a e8 ?? ?? ?? ?? e9 ?? ?? ?? ?? 33 c0", 240, sites_10220ec0, 2 },
    { "step 1024bce0", "83 ec 0c 56 8b f1 e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 8b 4e 14 2b c8 89 4e 14", 192, sites_1024bce0, 1 },
    { "step 1024e130", "81 ec e8 00 00 00 8d 84 24 b4 00 00 00 56 50 e8 ?? ?? ?? ?? 8b 84 24 bc 00 00 00", 2273, sites_1024e130, 2 },
};
