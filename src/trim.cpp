// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the sprite cut (trim.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "trim.h"
#include "layer.h"
namespace {
// ---- sprite trim: the client's own sprite draws, cut to the part of the texture that can show ----------------------
// The client draws every effect sprite as its texture's whole rectangle. Much of what those rectangles cover maps to
// texels with alpha 0, which add nothing under the sprites' blends, and the card's time in a heavy effect frame is the
// covering of those rectangles (an alpha test saves nothing: the pixel is shaded by then; a pixel that is not covered
// costs nothing).
//
// Here the client's own draw of such sprites is made from smaller rectangles. Each quad is cut to the texels a sample
// can read with alpha above 0: the texels with alpha above 0 and one texel around them (the bilinear filter reads one
// texel past the sample; the effect textures have one level, so no coarser level is ever read). The cut is made in up
// to kTrimBands bands across the quad, so a round shape loses its corners as well as its margins. Position and texture
// coordinate stay the same function over the quad (both are affine there), so a pixel still drawn gets what it got
// before, and a pixel no longer drawn had alpha 0: nothing was added, no depth was written.
//
// Whatever cannot be shown to meet the conditions is drawn as the client drew it: a draw whose states are not the
// sprite's (trim_states), a texture that cannot be read or has no alpha 0 to lose (TrimMap::cuttable), two triangles
// that are not one flat, evenly coloured rectangle of the texture (trim_quad).

enum { kTrimBands = 8 };
// a kept rectangle's four edges, in texels, as TrimCut::rectangles holds them
enum TrimRectangleEdge {
    kTrimRectangleLeft = 0,
    kTrimRectangleTop = 1,
    kTrimRectangleRight = 2,
    kTrimRectangleBottom = 3,
    kTrimRectangleEdges = 4
};
// a texel rectangle of the texture, and what is kept of it: `count` rectangles
struct TrimCut {
    std::uint16_t x0, y0, x1, y1;
    std::uint8_t count;
    std::uint16_t rectangles[kTrimBands][kTrimRectangleEdges];
};
// A texture's map: whether anything of it can be cut and, when so, the running sums over (width + 1) * (height + 1) of
// "a sample here can have alpha above 0" and the cuts found so far. The sums and the cuts are the map's own memory
// (trim_map_free gives them back); the map itself is an entry of trim_maps_, which moves its entries.
struct TrimMap {
    UINT width, height;
    bool cuttable;
    std::uint32_t* sums;  // null unless cuttable
    GrowingArray<TrimCut> cuts;
};
// one vertex of the sprite's format (FVF 0x152)
struct TrimVertex {
    std::uint8_t bytes[kFxVertexStride];
};

// The maps by texture: an entry is made at a texture's first sprite and goes, with its memory, when the texture is
// released or written (trim_forget), and every entry at the unload (trim_release).
GrowingTable<TrimMap> trim_maps_;
// the cut vertices of the draw being made; the memory is kept from draw to draw
GrowingArray<TrimVertex> trim_vertices_;
// The texture's Release and LockRect may come from another thread than the draws: the maps are read and changed under
// this spin lock. It is not held across a call that can come back through the texture hooks wanting it: the draw's own
// calls come after it, and the only texture call under it, a map's read-only LockRect, takes no lock in its hook.
volatile LONG trim_lock_ = 0;
// the unload gave the maps back (trim_release): none is made again
bool trim_closed_ = false;
void trim_lock() {
    while (InterlockedExchange(&trim_lock_, 1)) {
        YieldProcessor();
    }
}
void trim_unlock() {
    InterlockedExchange(&trim_lock_, 0);
}
void** trim_texture_table_ = nullptr;
void* trim_texture_release_original_ = nullptr;
void* trim_texture_lock_original_ = nullptr;
constexpr int kTrimReadsPerFrame = 1;  // one, so a new effect's textures do not land in one frame
int trim_reads_left_ = kTrimReadsPerFrame;  // textures still to be read this frame

// a map's own memory given back; its entry is the table's to erase
void trim_map_free(TrimMap& map) {
    std::free(map.sums);
    map.sums = nullptr;
    map.cuts.release();
}
// The texture's map dropped, if it has one. Inlined into both texture hooks: the lock and the lookup take no call.
__attribute__((always_inline)) inline void trim_forget(IDirect3DBaseTexture8* texture) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(texture);
    trim_lock();
    if (TrimMap* map = trim_maps_.find(key)) {
        trim_map_free(*map);
        trim_maps_.erase(key);
    }
    trim_unlock();
}
// Both texture hooks hold an EntryGuard: the device's every 2D texture shares the table, and which threads release or
// lock them is not established (the release may come from another thread than the draws, above); the unload waits
// for the count.
ULONG __stdcall h_TextureRelease(IDirect3DBaseTexture8* self) {
    EntryGuard guard;
    typedef ULONG (__stdcall* ReleaseFn)(IDirect3DBaseTexture8*);
    const ULONG references_left = reinterpret_cast<ReleaseFn>(trim_texture_release_original_)(self);
    // the address may be the next texture's
    if (references_left == 0) {
        trim_forget(self);
    }
    return references_left;
}
HRESULT __stdcall h_TextureLockRect(
    IDirect3DTexture8* self, UINT level, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags) {
    EntryGuard guard;
    // its texels are about to change
    if (!(flags & D3DLOCK_READONLY)) {
        trim_forget(self);
    }
    typedef HRESULT (__stdcall* LockRectFn)(IDirect3DTexture8*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
    return reinterpret_cast<LockRectFn>(trim_texture_lock_original_)(self, level, locked, rect, flags);
}
// IDirect3DTexture8's method table, which every 2D texture of the device shares: the two methods hooked, by slot,
// and the slots whose page is made writable for the change
constexpr int kTrimTextureSlotRelease = 2;
constexpr int kTrimTextureSlotLockRect = 16;
constexpr int kTrimTextureTableSlots = 20;
void trim_hook_texture(IDirect3DTexture8* texture) {
    if (trim_texture_table_) {
        return;
    }
    void** method_table = *reinterpret_cast<void***>(texture);
    DWORD old_protection, ignored;
    if (!VirtualProtect(method_table, kTrimTextureTableSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        return;
    }
    trim_texture_release_original_ = method_table[kTrimTextureSlotRelease];
    trim_texture_lock_original_ = method_table[kTrimTextureSlotLockRect];
    method_table[kTrimTextureSlotRelease] = reinterpret_cast<void*>(&h_TextureRelease);
    method_table[kTrimTextureSlotLockRect] = reinterpret_cast<void*>(&h_TextureLockRect);
    trim_texture_table_ = method_table;
    VirtualProtect(method_table, kTrimTextureTableSlots * sizeof(void*), old_protection, &ignored);
}

// The formats trim_read_alpha reads, as Direct3D lays them out.
constexpr UINT kTrimBlockTexels = 4;  // a DXT block is 4 x 4 texels
constexpr int kTrimDxt1BlockBytes = 8;
constexpr int kTrimDxtBlockBytes = 16;  // DXT2 to DXT5: the alpha block before the colour block
constexpr int kTrimDxt1IndexBits = 2;  // a texel's colour index
constexpr std::uint32_t kTrimDxt1TransparentIndex = 3;  // also the index's mask
constexpr int kTrimDxt5IndexBits = 3;  // a texel's alpha index
constexpr unsigned long long kTrimDxt5IndexMask = 7;
constexpr int kTrimDxt5AlphaLevels = 8;  // a DXT5 block's alpha levels: two stored, six worked out from them
constexpr int kTrimDxt5StoredLevels = 2;
constexpr int kTrimDxt5EightLevelSteps = 7;  // the first stored level above the second: six between them, in sevenths
constexpr int kTrimDxt5SixLevelCount = 6;  // otherwise four between them, in fifths, then 0 and 255
constexpr int kTrimDxt5SixLevelSteps = 5;
constexpr int kTrimDxt5IndexBytes = 6;  // the sixteen 3-bit indices, after the two stored levels
constexpr int kTrimBitsPerByte = 8;
constexpr UINT kTrimDxt3TexelsPerByte = 2;  // DXT3: a 4-bit alpha a texel
constexpr int kTrimNibbleBits = 4;
constexpr int kTrimNibbleMask = 15;
constexpr int kTrimNibbleToByte = 17;  // a 4-bit alpha times 17 is the same alpha in 8 bits
constexpr int kTrimA8R8G8B8Bytes = 4;
constexpr int kTrimA8R8G8B8AlphaByte = 3;
constexpr int kTrimSixteenBitBytes = 2;  // A4R4G4B4 and A1R5G5B5: the alpha is in the high byte
constexpr int kTrimSixteenBitHighByte = 1;
constexpr std::uint8_t kTrimA1R5G5B5AlphaBit = 0x80;
constexpr std::uint8_t kTrimOpaqueAlpha = 255;
// DXT1 to DXT5 blocks: a DXT1 texel is transparent only as the fourth colour of a three-colour block
void trim_read_block_alpha(
    const std::uint8_t* bits, INT pitch, UINT width, UINT height, bool dxt1, bool dxt3, bool dxt5, std::uint8_t* alpha
) {
    for (UINT block_y = 0; block_y < (height + kTrimBlockTexels - 1) / kTrimBlockTexels; ++block_y) {
        for (UINT block_x = 0; block_x < (width + kTrimBlockTexels - 1) / kTrimBlockTexels; ++block_x) {
            const std::uint8_t* block =
                bits + block_y * pitch + block_x * (dxt1 ? kTrimDxt1BlockBytes : kTrimDxtBlockBytes);
            std::uint8_t alpha_levels[kTrimDxt5AlphaLevels] = {};
            unsigned long long alpha_indices = 0;
            std::uint32_t colour_indices = 0;
            bool punch_through = false;
            // three colours and a transparent fourth
            if (dxt1) {
                punch_through = (block[0] | (block[1] << 8)) <= (block[2] | (block[3] << 8));
                colour_indices = block[4] | (block[5] << 8) | (block[6] << 16) | (
                    static_cast<std::uint32_t>(block[7]) << 24);
            }
            if (dxt5) {
                alpha_levels[0] = block[0];
                alpha_levels[1] = block[1];
                for (int level = kTrimDxt5StoredLevels; level < kTrimDxt5AlphaLevels; ++level) {
                    alpha_levels[level] = alpha_levels[0] > alpha_levels[1] ? static_cast<std::uint8_t>(
                        ((kTrimDxt5AlphaLevels - level) * alpha_levels[0] + (level - 1) * alpha_levels[1])
                            / kTrimDxt5EightLevelSteps
                    ) : level < kTrimDxt5SixLevelCount ? static_cast<std::uint8_t>(
                        ((kTrimDxt5SixLevelCount - level) * alpha_levels[0] + (level - 1) * alpha_levels[1])
                            / kTrimDxt5SixLevelSteps
                    ) : level == kTrimDxt5SixLevelCount ? 0 : kTrimOpaqueAlpha;
                }
                for (int index_byte = 0; index_byte < kTrimDxt5IndexBytes; ++index_byte) {
                    alpha_indices |= static_cast<unsigned long long>(block[kTrimDxt5StoredLevels + index_byte]) << (
                        kTrimBitsPerByte * index_byte);
                }
            }
            for (UINT texel_y = 0; texel_y < kTrimBlockTexels; ++texel_y) {
                for (UINT texel_x = 0; texel_x < kTrimBlockTexels; ++texel_x) {
                    const UINT x = block_x * kTrimBlockTexels + texel_x;
                    const UINT y = block_y * kTrimBlockTexels + texel_y;
                    const UINT texel = texel_y * kTrimBlockTexels + texel_x;
                    if (x >= width || y >= height) {
                        continue;
                    }
                    alpha[y * width + x] = dxt1 ? (
                        (
                            punch_through
                                && (
                                    (colour_indices >> (kTrimDxt1IndexBits * texel)) & kTrimDxt1TransparentIndex
                                ) == kTrimDxt1TransparentIndex) ? 0 : kTrimOpaqueAlpha
                    ) : dxt3 ? static_cast<std::uint8_t>((
                        (
                            block[texel / kTrimDxt3TexelsPerByte] >> (
                                (texel % kTrimDxt3TexelsPerByte) * kTrimNibbleBits)
                        ) & kTrimNibbleMask
                    ) * kTrimNibbleToByte) : alpha_levels[
                        (alpha_indices >> (kTrimDxt5IndexBits * texel)) & kTrimDxt5IndexMask];
                }
            }
        }
    }
}
// A8R8G8B8, A8, A4R4G4B4 and A1R5G5B5: the alpha of each texel as it is stored
void trim_read_plain_alpha(
    const std::uint8_t* bits, INT pitch, UINT width, UINT height, D3DFORMAT format, std::uint8_t* alpha) {
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::uint8_t* row = bits + y * pitch;
            alpha[y * width + x] =
                format == D3DFMT_A8R8G8B8 ? row[x * kTrimA8R8G8B8Bytes + kTrimA8R8G8B8AlphaByte] : format == D3DFMT_A8 ?
                    row[x] : format == D3DFMT_A4R4G4B4 ? static_cast<std::uint8_t>((row[x * kTrimSixteenBitBytes +
                    kTrimSixteenBitHighByte] >> kTrimNibbleBits) * kTrimNibbleToByte) : (row[x * kTrimSixteenBitBytes +
                    kTrimSixteenBitHighByte] & kTrimA1R5G5B5AlphaBit) ? kTrimOpaqueAlpha : 0;
        }
    }
}
// whether trim_read_alpha reads the format: one with an alpha it knows the layout of
bool trim_reads_format(D3DFORMAT format) {
    return format == D3DFMT_DXT1
        || format == D3DFMT_DXT2
        || format == D3DFMT_DXT3
        || format == D3DFMT_DXT4
        || format == D3DFMT_DXT5
        || format == D3DFMT_A8R8G8B8
        || format == D3DFMT_A1R5G5B5
        || format == D3DFMT_A4R4G4B4
        || format == D3DFMT_A8;
}
// The alpha of the texture's one level, a byte a texel, into `alpha` (width x height bytes of the caller's). False when
// the level cannot be locked. The format is one trim_reads_format takes.
bool trim_read_alpha(IDirect3DTexture8* texture, const D3DSURFACE_DESC& description, std::uint8_t* alpha) {
    const UINT width = description.Width, height = description.Height;
    const D3DFORMAT format = description.Format;
    const bool dxt1 = format == D3DFMT_DXT1, dxt3 = format == D3DFMT_DXT2
        || format == D3DFMT_DXT3, dxt5 = format == D3DFMT_DXT4
        || format == D3DFMT_DXT5;
    D3DLOCKED_RECT locked = {};
    if (FAILED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY)) || !locked.pBits) {
        return false;
    }
    const std::uint8_t* bits = static_cast<const std::uint8_t*>(locked.pBits);
    std::memset(alpha, kTrimOpaqueAlpha, static_cast<std::size_t>(width) * height);
    if (dxt1 || dxt3 || dxt5) {
        trim_read_block_alpha(bits, locked.Pitch, width, height, dxt1, dxt3, dxt5, alpha);
    } else {
        trim_read_plain_alpha(bits, locked.Pitch, width, height, format, alpha);
    }
    texture->UnlockRect(0);
    return true;
}

// the lock for a scope
struct TrimLock {
    TrimLock() {
        trim_lock();
    }
    ~TrimLock() {
        trim_unlock();
    }
};

// Which texels can show: those with alpha above 0 and one texel around each, across the texture's edges too (a wrapped
// sample reads the far side). `shown` is width x height bytes of the caller's.
void trim_mark_shown(const std::uint8_t* alpha, std::uint8_t* shown, UINT width, UINT height) {
    std::memset(shown, 0, static_cast<std::size_t>(width) * height);
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            if (alpha[y * width + x]) {
                for (int delta_y = -1; delta_y <= 1; ++delta_y) {
                    for (int delta_x = -1; delta_x <= 1; ++delta_x) {
                        shown[((y + height + delta_y) % height) * width + (x + width + delta_x) % width] = 1;
                    }
                }
            }
        }
    }
}
// The running sums of `shown` into `sums`, (width + 1) * (height + 1) of them; returns how many texels can show.
std::size_t trim_sum_shown(const std::uint8_t* shown, std::uint32_t* sums, UINT width, UINT height) {
    const UINT sum_width = width + 1;
    std::memset(sums, 0, sizeof(std::uint32_t) * sum_width * (height + 1));
    std::size_t count = 0;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            count += shown[y * width + x];
            sums[(y + 1) * sum_width + x + 1] =
                shown[y * width + x] + sums[y * sum_width + x + 1] + sums[(y + 1) * sum_width + x] - sums[y * sum_width
                    + x];
        }
    }
    return count;
}
// Whether the cut reads this texture: one level (no coarser one a sample could read), not a render target or another
// special use, of a format with alpha and a size worth the read. Its description is handed back.
constexpr UINT kTrimLargestTextureRead = 2048;
bool trim_reads_texture(IDirect3DTexture8* texture, D3DSURFACE_DESC* description) {
    return texture->GetLevelCount() == 1
        && SUCCEEDED(texture->GetLevelDesc(0, description))
        && description->Usage == 0
        && description->Width
        && description->Height
        && description->Width <= kTrimLargestTextureRead
        && description->Height <= kTrimLargestTextureRead
        && trim_reads_format(description->Format);
}
// The texture read into its new map: cuttable, with its sums, when some texel cannot show. The map stays not cuttable
// for a texture the cut does not read, one whose every texel can show (nothing to lose), and when the memory for the
// read cannot be had: its sprites are then the client's, whole.
void trim_map_read(IDirect3DTexture8* texture, TrimMap& map) {
    D3DSURFACE_DESC description = {};
    if (!trim_reads_texture(texture, &description)) {
        return;
    }
    const UINT width = description.Width, height = description.Height;
    const std::size_t texels = static_cast<std::size_t>(width) * height;
    // one block for the read: the texels' alpha, then whether each can show
    std::uint8_t* alpha = static_cast<std::uint8_t*>(std::malloc(2 * texels));
    std::uint32_t* sums = static_cast<std::uint32_t*>( std::malloc(sizeof(std::uint32_t) * (width + 1) * (height + 1)));
    if (alpha && sums && trim_read_alpha(texture, description, alpha)) {
        std::uint8_t* shown = alpha + texels;
        trim_mark_shown(alpha, shown, width, height);
        map.width = width;
        map.height = height;
        if (trim_sum_shown(shown, sums, width, height) < texels) {
            map.cuttable = true;
            map.sums = sums;
            sums = nullptr;
        }
    }
    std::free(sums);
    std::free(alpha);
}

// The texture's map, read at its first sprite (one texture a frame; nullptr until then, and the draw is the client's).
// The caller holds the lock for as long as it uses the map.
TrimMap* trim_map(IDirect3DBaseTexture8* texture) {
    if (!texture) {
        return nullptr;
    }
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(texture);
    TrimMap* map = trim_maps_.find(key);
    if (map || trim_reads_left_ <= 0 || trim_closed_) {
        return map;
    }
    // An entry only for a 2D texture whose method table carries the release hook (put in at the first 2D texture
    // seen): its entry goes when it does, so no entry outlives its texture and none is found by the next texture at
    // the same address. Any other texture is drawn whole.
    if (texture->GetType() != D3DRTYPE_TEXTURE) {
        return nullptr;
    }
    IDirect3DTexture8* texture_2d = static_cast<IDirect3DTexture8*>(texture);
    trim_hook_texture(texture_2d);
    if (*reinterpret_cast<void***>(texture_2d) != trim_texture_table_) {
        return nullptr;
    }
    --trim_reads_left_;
    // not cuttable until the read shows otherwise; without memory for the entry the texture has no map
    map = trim_maps_.insert(key);
    if (!map) {
        return nullptr;
    }
    LAGB_DEBUG_ONLY(debug_trim_read(true));
    trim_map_read(texture_2d, *map);
    LAGB_DEBUG_ONLY(debug_trim_read(false));
    return map;
}

// What is kept of the texel rectangle (x0, y0)-(x1, y1): found once for a texture's rectangle, then looked up (a
// sprite's frames use the same few rectangles every draw). Null when the memory to keep a new one cannot be had.
const TrimCut* trim_cut(TrimMap& map, UINT x0, UINT y0, UINT x1, UINT y1) {
    for (std::size_t index = 0; index < map.cuts.count(); ++index) {
        const TrimCut& known = map.cuts[index];
        if (known.x0 == x0 && known.y0 == y0 && known.x1 == x1 && known.y1 == y1) {
            return &known;
        }
    }
    const UINT sum_width = map.width + 1;
    auto shown = [&](UINT left, UINT top, UINT right, UINT bottom) {
        return map.sums[bottom * sum_width + right] - map.sums[top * sum_width + right] - map.sums[bottom * sum_width +
            left] + map.sums[top * sum_width + left];
    };
    TrimCut cut = {};
    cut.x0 = static_cast<std::uint16_t>(x0);
    cut.y0 = static_cast<std::uint16_t>(y0);
    cut.x1 = static_cast<std::uint16_t>(x1);
    cut.y1 = static_cast<std::uint16_t>(y1);
    UINT top = y0;
    UINT bottom = y1;
    while (top < bottom && !shown(x0, top, x1, top + 1)) {
        ++top;
    }
    while (bottom > top && !shown(x0, bottom - 1, x1, bottom)) {
        --bottom;
    }
    const UINT rows = bottom - top;
    const UINT bands = rows < kTrimBands ? rows : static_cast<UINT>(kTrimBands);
    for (UINT band = 0; band < bands; ++band) {
        const UINT band_top = top + rows * band / bands;
        const UINT band_bottom = top + rows * (band + 1) / bands;
        UINT left = x0;
        UINT right = x1;
        while (left < right && !shown(left, band_top, left + 1, band_bottom)) {
            ++left;
        }
        while (right > left && !shown(right - 1, band_top, right, band_bottom)) {
            --right;
        }
        if (left == right) {
            continue;
        }
        // the same span as the band above: one rectangle
        if (
            cut.count
                && cut.rectangles[cut.count - 1][kTrimRectangleLeft] == left
                && cut.rectangles[cut.count - 1][kTrimRectangleRight] == right
                && cut.rectangles[cut.count - 1][kTrimRectangleBottom] == band_top) {
            cut.rectangles[cut.count - 1][kTrimRectangleBottom] = static_cast<std::uint16_t>(band_bottom);
            continue;
        }
        cut.rectangles[cut.count][kTrimRectangleLeft] = static_cast<std::uint16_t>(left);
        cut.rectangles[cut.count][kTrimRectangleTop] = static_cast<std::uint16_t>(band_top);
        cut.rectangles[cut.count][kTrimRectangleRight] = static_cast<std::uint16_t>(right);
        cut.rectangles[cut.count][kTrimRectangleBottom] = static_cast<std::uint16_t>(band_bottom);
        ++cut.count;
    }
    TrimCut* kept = map.cuts.push();
    if (!kept) {
        return nullptr;
    }
    *kept = cut;
    return kept;
}

// Why a draw is left whole: trim_states' answer, then trim_draw's and trim_build's, as the debug report counts them
// (debug_command.inl)
enum TrimRefusal {
    kTrimStatesHold = 0,
    kTrimNotSpriteBlend = 1,  // not a sprite blend or site
    kTrimNotSpriteFormat = 2,
    kTrimLightingOrVertexFog = 3,
    kTrimCulling = 4,
    kTrimAlphaNotFromTexture = 5,
    kTrimTextureCoordinates = 6,
    kTrimFilter = 7,
    kTrimLaterStage = 8,
    kTrimTextureNotRead = 9,  // not read yet
    kTrimTextureNothingToLose = 10,
    kTrimNoVertices = 11,
    kTrimNothingCut = 12,
    kTrimNotFlatRectangle = 13  // trim_build's
};
// The states under which a texel with alpha 0 is a pixel that changes nothing, and a cut rectangle draws what the whole
// one drew: the sprite's blend (layer_takes_blend: source alpha onto ONE or INVSRCALPHA, the add operation, no depth
// write), its vertex format, nothing worked out per vertex from more than the quad's own function (no lighting; fog
// only as table fog, which the card works out per pixel from the depth: a smaller rectangle changes nothing there,
// where vertex fog is clamped at each corner and so is not one function over the quad), no culling (the cut does not
// keep the winding), the texture's alpha multiplied into the stage's alpha and nothing after it that could raise it
// again, plain texture coordinates, a filter that reads the sample's own texels only.
int trim_states(IDirect3DDevice8* device) {  // 0: they hold; else which one does not
    constexpr DWORD kSpriteVertexFormat = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;  // 0x152
    if (!layer_caller_is_effect() || !layer_takes_blend(device)) {
        return kTrimNotSpriteBlend;
    }
    if (!cache_.vertex_shader_known || cache_.vertex_shader != kSpriteVertexFormat) {
        return kTrimNotSpriteFormat;
    }
    if (
        render_state_now(device, D3DRS_LIGHTING)
            || (
                render_state_now(device, D3DRS_FOGENABLE) && render_state_now(device, D3DRS_FOGTABLEMODE) == D3DFOG_NONE
            )) {
        return kTrimLightingOrVertexFog;
    }
    if (render_state_now(device, D3DRS_CULLMODE) != D3DCULL_NONE) {
        return kTrimCulling;
    }
    // a stage state as the cache knows it, or asked of the device and then kept
    auto stage_state = [&](DWORD stage, D3DTEXTURESTAGESTATETYPE state) -> DWORD {
        if (cache_.stage_state_known[stage][state]) {
            return cache_.stage_states[stage][state];
        }
        DWORD value = 0;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(device, stage, state, &value))
        ) {
            cache_set_stage_state(stage, state, value);
        }
        return value;
    };
    auto multiplies = [](DWORD operation) {
        return operation == D3DTOP_MODULATE || operation == D3DTOP_MODULATE2X || operation == D3DTOP_MODULATE4X;
    };
    const DWORD alpha_op = stage_state(0, D3DTSS_ALPHAOP);
    const DWORD alpha_arg1 = stage_state(0, D3DTSS_ALPHAARG1);
    const DWORD alpha_arg2 = stage_state(0, D3DTSS_ALPHAARG2);
    // alpha = texture alpha times the other argument (no complement, no replicate on the texture)
    if (!multiplies(alpha_op) || !(alpha_arg1 == D3DTA_TEXTURE || alpha_arg2 == D3DTA_TEXTURE)) {
        return kTrimAlphaNotFromTexture;
    }
    if (
        stage_state(0, D3DTSS_TEXCOORDINDEX) != 0
            || (stage_state(0, D3DTSS_TEXTURETRANSFORMFLAGS) & kTransformCountMask) != 0) {
        return kTrimTextureCoordinates;
    }
    const DWORD mag_filter = stage_state(0, D3DTSS_MAGFILTER);
    const DWORD min_filter = stage_state(0, D3DTSS_MINFILTER);
    if (
        (mag_filter != D3DTEXF_POINT && mag_filter != D3DTEXF_LINEAR)
            || (min_filter != D3DTEXF_POINT && min_filter != D3DTEXF_LINEAR)) {
        return kTrimFilter;
    }
    // a second stage: it must multiply the alpha on, or pass it
    if (stage_state(1, D3DTSS_COLOROP) != D3DTOP_DISABLE) {
        const DWORD stage1_alpha_op = stage_state(1, D3DTSS_ALPHAOP);
        const DWORD stage1_alpha_arg1 = stage_state(1, D3DTSS_ALPHAARG1);
        const DWORD stage1_alpha_arg2 = stage_state(1, D3DTSS_ALPHAARG2);
        if (
            !(
                (
                    multiplies(stage1_alpha_op)
                        && (stage1_alpha_arg1 == D3DTA_CURRENT || stage1_alpha_arg2 == D3DTA_CURRENT))
                    || (stage1_alpha_op == D3DTOP_SELECTARG1 && stage1_alpha_arg1 == D3DTA_CURRENT)
                    || (stage1_alpha_op == D3DTOP_SELECTARG2 && stage1_alpha_arg2 == D3DTA_CURRENT))) {
            return kTrimLaterStage;
        }
        if (stage_state(2, D3DTSS_COLOROP) != D3DTOP_DISABLE) {
            return kTrimLaterStage;
        }
    }
    return kTrimStatesHold;
}

constexpr int kTrimPositionAxes = 3;  // x, y, z
// a texture coordinate's two numbers, and the two ends of a quad along each
enum { kTrimAxisU = 0, kTrimAxisV = 1, kTrimCoordinateAxes = 2 };
enum { kTrimLow = 0, kTrimHigh = 1, kTrimEnds = 2 };
// A flat rectangle of the texture: its corner at (u0, v0) and its position as one function of the texture
// coordinate: origin + share_u * along_u + share_v * along_v, for shares from 0 to 1 across the rectangle.
struct TrimQuad {
    const std::uint8_t* first_corner;
    float origin[kTrimPositionAxes], along_u[kTrimPositionAxes], along_v[kTrimPositionAxes], u0, v0, u1, v1;
};

// the sprite vertex (kSpriteVertexFormat, kFxVertexStride bytes): its position (core.h's kVertexPositionBytes), normal,
// colour, texture coordinate
constexpr int kTrimVertexNormalOffset = 12;
constexpr int kTrimVertexNormalAndColourBytes = 16;  // bytes 12..27
constexpr int kTrimVertexCoordinateOffset = 28;
constexpr int kTrimVertexCoordinateBytes = 8;
constexpr int kTrimQuadVertices = 6;  // two triangles
constexpr int kTrimQuadCorners = 4;
constexpr float kTrimCoordinateBound = 1e30f;  // beyond any texture coordinate: the start of a minimum and a maximum
constexpr float kTrimInsideTolerance = 1e-4f;  // a coordinate this far outside 0..1 still counts as inside
constexpr float kTrimParallelogramTolerance = 1e-4f;  // of the corners' extent
// Two triangles as one flat rectangle of the texture: four corners at the four corners of their texture rectangle,
// positions a parallelogram (so position is one affine function of the texture coordinate), one normal and one colour.
bool trim_quad(const std::uint8_t* const vertices[kTrimQuadVertices], TrimQuad* quad) {
    const std::uint8_t* corners[kTrimQuadCorners];
    int corner_count = 0;
    for (int vertex = 0; vertex < kTrimQuadVertices; ++vertex) {
        bool seen = false;
        for (int known = 0; known < corner_count; ++known) {
            if (!std::memcmp(corners[known], vertices[vertex], kFxVertexStride)) {
                seen = true;
            }
        }
        if (!seen) {
            if (corner_count == kTrimQuadCorners) {
                return false;
            }
            corners[corner_count++] = vertices[vertex];
        }
    }
    if (corner_count != kTrimQuadCorners) {
        return false;
    }
    float coordinates[kTrimQuadCorners][kTrimCoordinateAxes];
    float u0 = kTrimCoordinateBound;
    float v0 = kTrimCoordinateBound;
    float u1 = -kTrimCoordinateBound;
    float v1 = -kTrimCoordinateBound;
    for (int corner = 0; corner < kTrimQuadCorners; ++corner) {
        std::memcpy(coordinates[corner], corners[corner] + kTrimVertexCoordinateOffset, kTrimVertexCoordinateBytes);
        // one normal and one colour for the four
        if (
            std::memcmp(
                corners[corner] + kTrimVertexNormalOffset,
                corners[0] + kTrimVertexNormalOffset,
                kTrimVertexNormalAndColourBytes)
        ) {
            return false;
        }
        u0 = coordinates[corner][kTrimAxisU] < u0 ? coordinates[corner][kTrimAxisU] : u0;
        u1 = coordinates[corner][kTrimAxisU] > u1 ? coordinates[corner][kTrimAxisU] : u1;
        v0 = coordinates[corner][kTrimAxisV] < v0 ? coordinates[corner][kTrimAxisV] : v0;
        v1 = coordinates[corner][kTrimAxisV] > v1 ? coordinates[corner][kTrimAxisV] : v1;
    }
    // a rectangle inside the texture (a repeated texture is not cut)
    if (
        !(u1 > u0 && v1 > v0)
            || u0 < -kTrimInsideTolerance
            || v0 < -kTrimInsideTolerance
            || u1 > 1.0f + kTrimInsideTolerance
            || v1 > 1.0f + kTrimInsideTolerance) {
        return false;
    }
    // each corner by the end of the rectangle it sits at along u and along v: one corner at each of the four
    const std::uint8_t* corner_at[kTrimEnds][kTrimEnds] = {};
    for (int corner = 0; corner < kTrimQuadCorners; ++corner) {
        const bool high_u = coordinates[corner][kTrimAxisU] == u1;
        const bool high_v = coordinates[corner][kTrimAxisV] == v1;
        if (
            (!high_u && coordinates[corner][kTrimAxisU] != u0)
                || (!high_v && coordinates[corner][kTrimAxisV] != v0)
                || corner_at[high_u][high_v]) {
            return false;
        }
        corner_at[high_u][high_v] = corners[corner];
    }
    // the corners' positions: at the low u and v, at the high u, at the high v, at both high
    float origin_corner[kTrimPositionAxes];
    float high_u_corner[kTrimPositionAxes];
    float high_v_corner[kTrimPositionAxes];
    float far_corner[kTrimPositionAxes];
    std::memcpy(origin_corner, corner_at[kTrimLow][kTrimLow], kVertexPositionBytes);
    std::memcpy(high_u_corner, corner_at[kTrimHigh][kTrimLow], kVertexPositionBytes);
    std::memcpy(high_v_corner, corner_at[kTrimLow][kTrimHigh], kVertexPositionBytes);
    std::memcpy(far_corner, corner_at[kTrimHigh][kTrimHigh], kVertexPositionBytes);
    // a parallelogram: the far corner where the two edges from the origin put it, within a share of their length
    float extent = 0;
    float deviation = 0;
    for (int axis = 0; axis < kTrimPositionAxes; ++axis) {
        quad->origin[axis] = origin_corner[axis];
        quad->along_u[axis] = high_u_corner[axis] - origin_corner[axis];
        quad->along_v[axis] = high_v_corner[axis] - origin_corner[axis];
        extent += std::fabs(quad->along_u[axis]) + std::fabs(quad->along_v[axis]);
        deviation += std::fabs(far_corner[axis] - (high_u_corner[axis] + high_v_corner[axis] - origin_corner[axis]));
    }
    if (deviation > extent * kTrimParallelogramTolerance) {
        return false;
    }
    quad->first_corner = corner_at[kTrimLow][kTrimLow];
    quad->u0 = u0;
    quad->v0 = v0;
    quad->u1 = u1;
    quad->v1 = v1;
    return true;
}

// A vertex added to the draw's array. False when the array's memory could not grow: the array is as it was.
bool trim_emit(const std::uint8_t* vertex) {
    TrimVertex* place = trim_vertices_.push();
    if (!place) {
        return false;
    }
    std::memcpy(place->bytes, vertex, kFxVertexStride);
    return true;
}
// the quad's point at the shares (share_u, share_v) of its width and height: the first corner's normal and colour,
// position and coordinate from the quad's function
bool trim_emit(const TrimQuad& quad, float share_u, float share_v) {
    std::uint8_t vertex[kFxVertexStride];
    std::memcpy(vertex, quad.first_corner, kFxVertexStride);
    const float position[kTrimPositionAxes] = {
        quad.origin[0] + share_u * quad.along_u[0] + share_v * quad.along_v[0],
        quad.origin[1] + share_u * quad.along_u[1] + share_v * quad.along_v[1],
        quad.origin[2] + share_u * quad.along_u[2] + share_v * quad.along_v[2]
    };
    const float coordinate[kTrimCoordinateAxes] = {
        quad.u0 + share_u * (quad.u1 - quad.u0), quad.v0 + share_v * (quad.v1 - quad.v0)
    };
    std::memcpy(vertex, position, kVertexPositionBytes);
    std::memcpy(vertex + kTrimVertexCoordinateOffset, coordinate, kTrimVertexCoordinateBytes);
    return trim_emit(vertex);
}

// whether the array holds more triangles than one draw call of the device takes (most_primitives, 0: any number)
bool trim_over_draw_call(UINT most_primitives) {
    return most_primitives && trim_vertices_.count() / kVerticesPerTriangle > most_primitives;
}
constexpr int kTrimQuadTriangles = 2;
constexpr float kTrimTexelTolerance = 1e-3f;  // a rectangle's edge this close to a texel's edge is on it
constexpr float kTrimWholeShare = 0.999f;  // a quad of which at least this share is kept lost nothing
// The draw's triangles as a triangle list in trim_vertices_: every flat rectangle of the texture cut to what can show,
// every other triangle as it is. True when anything was left out and the array holds the whole draw. False when
// nothing was cut, when the memory for a cut or for the array could not be had, and when the cut comes to more
// triangles than one draw call takes (most_primitives, the device's; 0: any number): the draw is then the client's.
// The build stops at the triangle or quad that passes the bound or could not be kept.
bool trim_build(
    const std::uint8_t* source,
    D3DPRIMITIVETYPE primitive_type,
    UINT primitive_count,
    TrimMap* map,
    UINT most_primitives) {
    trim_vertices_.clear();
    const UINT stride = kFxVertexStride;
    // a triangle's three corners; false: two corners at one place, it draws nothing (a strip's joins)
    auto triangle_corners = [&](UINT triangle, const std::uint8_t* corners[kVerticesPerTriangle]) {
        const UINT first_vertex = primitive_type == D3DPT_TRIANGLELIST ? triangle * kVerticesPerTriangle : triangle;
        corners[0] = source + first_vertex * stride;
        corners[1] = corners[0] + stride;
        corners[2] = corners[1] + stride;
        return std::memcmp(corners[0], corners[1], kVertexPositionBytes)
            && std::memcmp(corners[1], corners[2], kVertexPositionBytes)
            && std::memcmp(corners[0], corners[2], kVertexPositionBytes);
    };
    bool cut = false, complete = true;
    for (UINT triangle = 0; triangle < primitive_count && complete; ) {
        if (trim_over_draw_call(most_primitives)) {
            return false;
        }
        const std::uint8_t* corners[kTrimQuadVertices];
        if (!triangle_corners(triangle, corners)) {
            ++triangle;
            continue;
        }
        TrimQuad quad;
        if (
            triangle + 1 < primitive_count
                && triangle_corners(triangle + 1, corners + kVerticesPerTriangle)
                && trim_quad(corners, &quad)) {
            // the quad's rectangle in texels: as the coordinates give it, then the whole texels it touches
            const float quad_left = quad.u0 * map->width;
            const float quad_right = quad.u1 * map->width;
            const float quad_top = quad.v0 * map->height;
            const float quad_bottom = quad.v1 * map->height;
            UINT texel_left = quad_left > 0.0f ? static_cast<UINT>(quad_left + kTrimTexelTolerance) : 0;
            UINT texel_top = quad_top > 0.0f ? static_cast<UINT>(quad_top + kTrimTexelTolerance) : 0;
            UINT texel_right = static_cast<UINT>(std::ceil(quad_right - kTrimTexelTolerance));
            UINT texel_bottom = static_cast<UINT>(std::ceil(quad_bottom - kTrimTexelTolerance));
            if (texel_right > map->width) {
                texel_right = map->width;
            }
            if (texel_bottom > map->height) {
                texel_bottom = map->height;
            }
            if (texel_left < texel_right && texel_top < texel_bottom) {
                const TrimCut* found = trim_cut(*map, texel_left, texel_top, texel_right, texel_bottom);
                if (!found) {
                    return false;
                }
                const TrimCut& kept_rectangles = *found;
                // the share of the quad's area its kept rectangles cover
                float kept = 0.0f;
                for (int band = 0; band < kept_rectangles.count; ++band) {
                    // the kept rectangle, held to the quad's own edges
                    const float band_left =
                        kept_rectangles.rectangles[band][kTrimRectangleLeft] > quad_left
                            ? kept_rectangles.rectangles[band][kTrimRectangleLeft]
                            : quad_left;
                    const float band_right =
                        kept_rectangles.rectangles[band][kTrimRectangleRight] < quad_right
                            ? kept_rectangles.rectangles[band][kTrimRectangleRight]
                            : quad_right;
                    const float band_top =
                        kept_rectangles.rectangles[band][kTrimRectangleTop] > quad_top
                            ? kept_rectangles.rectangles[band][kTrimRectangleTop]
                            : quad_top;
                    const float band_bottom =
                        kept_rectangles.rectangles[band][kTrimRectangleBottom] < quad_bottom
                            ? kept_rectangles.rectangles[band][kTrimRectangleBottom]
                            : quad_bottom;
                    if (!(band_right > band_left && band_bottom > band_top)) {
                        continue;
                    }
                    // its edges as shares of the quad's width and height, and its two triangles
                    const float u_from = (band_left - quad_left) / (quad_right - quad_left);
                    const float u_to = (band_right - quad_left) / (quad_right - quad_left);
                    const float v_from = (band_top - quad_top) / (quad_bottom - quad_top);
                    const float v_to = (band_bottom - quad_top) / (quad_bottom - quad_top);
                    kept += (u_to - u_from) * (v_to - v_from);
                    complete &= trim_emit(quad, u_from, v_from);
                    complete &= trim_emit(quad, u_to, v_from);
                    complete &= trim_emit(quad, u_from, v_to);
                    complete &= trim_emit(quad, u_to, v_from);
                    complete &= trim_emit(quad, u_to, v_to);
                    complete &= trim_emit(quad, u_from, v_to);
                }
                LAGB_DEBUG_ONLY(debug_trim_quad(quad.origin, quad.along_u, quad.along_v, kept));
                if (kept < kTrimWholeShare) {
                    cut = true;
                }
                triangle += kTrimQuadTriangles;
                continue;
            }
        }
        // not such a rectangle: the triangle as it is
        LAGB_DEBUG_ONLY(debug_trim_whole(kTrimNotFlatRectangle));
        complete &= trim_emit(corners[0]);
        complete &= trim_emit(corners[1]);
        complete &= trim_emit(corners[2]);
        ++triangle;
    }
    return cut && complete && !trim_over_draw_call(most_primitives);
}

// The client's draw (primitive_type, start_vertex, primitive_count) made from cut rectangles. False: nothing was drawn,
// the draw is the client's as it is.
int trim_on_ = 1;  // `fx cut on|off`: off leaves every sprite draw of the client whole
bool trim_draw(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) {
    if (!trim_on_) {
        return false;
    }
    LAGB_DEBUG_ONLY(if (debug_trim_off()) { return false; });
    if (primitive_type != D3DPT_TRIANGLELIST && primitive_type != D3DPT_TRIANGLESTRIP) {
        return false;
    }
    if (const int refusal = trim_states(device)) {
        LAGB_DEBUG_ONLY(debug_trim_whole(refusal));
        return false;
    }
    bool cut = false;
    {
        // the map is used under the lock; the draws below go after it
        TrimLock lock;
        TrimMap* map = trim_map(cache_.texture_known[0] ? cache_.textures[0] : nullptr);
        if (!map || !map->cuttable) {
            LAGB_DEBUG_ONLY(debug_trim_whole(!map ? kTrimTextureNotRead : kTrimTextureNothingToLose));
            return false;
        }
        UINT vertex_count = 0, stride = 0;
        int refusal_cause = 0;
        const std::uint8_t* source = layer_draw_vertices(
            device, primitive_type, primitive_count, start_vertex, &vertex_count, &stride, &refusal_cause);
        if (!source || stride != kFxVertexStride) {
            LAGB_DEBUG_ONLY(debug_trim_whole(kTrimNoVertices));
            return false;
        }
        cut = trim_build(source, primitive_type, primitive_count, map, device_most_primitives(device));
    }
    const UINT primitives = static_cast<UINT>(trim_vertices_.count() / kVerticesPerTriangle);
    // nothing to lose in this draw, or more than one draw call takes
    if (!cut) {
        LAGB_DEBUG_ONLY(debug_trim_whole(kTrimNothingCut));
        return false;
    }
    if (primitives) {
        LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
            device, D3DPT_TRIANGLELIST, primitives, &trim_vertices_[0], kFxVertexStride);
    }
    // a draw from memory leaves the device without its stream 0
    if (cache_.stream_known[0]) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
            device, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
    }
    LAGB_DEBUG_ONLY(debug_trim_cut_draw());
    return true;
}

void trim_frame_end() {
    trim_reads_left_ = kTrimReadsPerFrame;
    // the maps' table doubled here, outside the frame's draws, before a texture's first sprite has to do it
    TrimLock lock;
    trim_maps_.grow_ahead();
}
void trim_unhook() {  // the unload: the texture table back
    if (trim_texture_table_) {
        DWORD old_protection, ignored;
        if (
            VirtualProtect(
                trim_texture_table_, kTrimTextureTableSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
            trim_texture_table_[kTrimTextureSlotRelease] = trim_texture_release_original_;
            trim_texture_table_[kTrimTextureSlotLockRect] = trim_texture_lock_original_;
            VirtualProtect(trim_texture_table_, kTrimTextureTableSlots * sizeof(void*), old_protection, &ignored);
        }
        trim_texture_table_ = nullptr;
    }
}
// After trim_unhook: every map's memory and the table given back, and the maps closed, under the lock. The render
// thread's teardown does not wait for a thread still inside a texture hook, which may be about to take the lock, and
// finds no map then.
void trim_release() {
    trim_lock();
    trim_maps_.walk([](std::uintptr_t, TrimMap& map) { trim_map_free(map); });
    trim_maps_.release();
    trim_closed_ = true;
    trim_unlock();
    trim_vertices_.release();
}
}  // namespace
