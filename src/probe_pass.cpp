// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the probe (probe.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "probe.h"
#include "skin.h"
namespace {
// ---- the visibility test: the deferred probe pass ---------------------------
// The client's probe draws its mask into the full-size scratch texture with the world depth bound, then switches to the
// 16 x 16 texture and samples the scratch texture to shrink it, in the middle of the world pass. Sampling a target that
// was just drawn into makes the GPU drain and flush everything in flight. Here each call is answered at once with the
// state's last known count and recorded; the recorded probes are drawn in one batch just before Present, when the
// pipeline is idle, against the frame's complete depth buffer. A batched probe's count is read from its round's copy
// (probe_pass_read); one left to the client's pass is read back through its record's ring (probe_read_back).
// `a1 <game> 53 56 8b f1 8a 98 28 08 00 00 c6 80 28 08 00 00 00 e8 <Prepare>`
const std::uint8_t kProbeTestSignature[] = {
    0xa1,0xcc,0xcc,0xcc,0xcc,0x53,0x56,0x8b,0xf1,0x8a,0x98,0x28,0x08,0x00,0x00,0xc6,0x80,0x28,0x08,0x00,0x00,0x00,0xe8
};
// The client's probe draw, stdcall, 9 args.
const std::uint8_t kDrawScreenProbeSignature[] = {
    0x8b, 0x44, 0x24, 0x04, 0x8b, 0x4c, 0x24, 0x08, 0x8b, 0xd1, 0xdb, 0x00, 0xd9, 0x1d, 0xcc, 0xcc, 0xcc, 0xcc, 0xdb,
    0x40, 0x04, 0xd9, 0x1d, 0xcc, 0xcc, 0xcc, 0xcc
};

typedef int (__attribute__((thiscall)) *TestFn)(
    ProbeState*, float*, std::uint32_t, float, float, IDirect3DTexture8*, int, int, int, int);
typedef void (__attribute__((thiscall)) *PrepareFn)(ProbeState*);
typedef void (__attribute__((stdcall)) *DrawProbeFn)(
    int*, float, float, float, float, float, IDirect3DTexture8*, int, int);

TestFn probe_test_original_ = nullptr;  // trampoline into the original
PrepareFn probe_prepare_ = nullptr;  // ScreenProbe::Prepare, from the rel32 in the prologue
DrawProbeFn probe_draw_ = nullptr;  // DrawScreenProbe
std::uint8_t** probe_game_global_ = nullptr;  // the client's game object, from the prologue's imm32
std::uint8_t* probe_test_function_ = nullptr;
std::uint8_t probe_test_saved_[kRelativeBranchBytes];
bool probe_pass_hooked_ = false;
bool probe_pass_on_ = true;  // false = the client's probe runs where it always did

// One visibility test the pass took from the client this frame: the call's arguments, then what the flush works out
// for it (kept: its state alive and something of it inside the texture; batched: drawn in a round, else in the
// fallback)
struct ProbePending {
    ProbeState* self;
    std::uint32_t birth;  // its record's: a record at the same address made since is another state's
    float rectangle[4];
    std::uint32_t depth_bits;
    float width;
    float height;
    IDirect3DTexture8* scratch;
    int argument6;
    int depth_mode;
    int clipped_rectangle[4];  // the rectangle clipped to the texture and its margin
    // the reduction quad's size
    int quad_width;
    int quad_height;
    float depth;  // the mask's depth
    bool kept;
    bool batched;
};
// a probe's clip leaves its rectangle up to 256 pixels outside the scratch texture (the client's own clip)
constexpr int kProbeClipMargin = 256;
constexpr int kProbeCellShift = 4;  // a cell of the atlas is the probe's 16 x 16: 1 << 4 pixels a side
constexpr int kProbeCountPerSample = kProbeFullyVisible / (kProbeSamplesPerSide * kProbeSamplesPerSide);
// the top bit of each colour channel, R, G and B in B8G8R8A8 memory order: what a probe's mask quad writes
constexpr std::uint32_t kProbeRedSampleBit = 0x00800000u;
constexpr std::uint32_t kProbeGreenSampleBit = 0x00008000u;
constexpr std::uint32_t kProbeBlueSampleBit = 0x00000080u;
constexpr DWORD kProbeMaskColour = 0x80ffffffu;
constexpr int kProbeDepthModeMask = 0xff;
constexpr float kProbeDepthModeZeroDepth = 0.99999988f;  // the depth of a probe whose depth mode's low byte is 0
constexpr UINT kProbeQuadTriangles = 2;  // a quad drawn as a two-triangle strip
constexpr int kProbeQuadVertices = 4;
// the client's game object: its world depth surface, and its second-view flag (cleared around the pass, as the client
// does around its probe)
constexpr int kProbeGameWorldDepthOffset = 0x1a4;
constexpr int kProbeGameSecondViewOffset = 0x828;
// The probes queued this frame: the first probe_pending_count_ elements of probe_pending_. Nothing in the client's code
// bounds a frame's probes. The memory is kept from frame to frame; the flush and a device reset (the render thread) and
// the probe pass's removal (the unload) empty the queue by setting its count to 0. `probe defer off` changes the switch
// alone: what is queued then is drawn at the frame's end.
GrowingArray<ProbePending> probe_pending_;
int probe_pending_count_ = 0;
ProbeStats probe_stats_;

// In place of the client's visibility test: answered at once with the state's last known count and queued for the
// frame's pass; the client's own test when the pass is off or the probe cannot be queued.
int __attribute__((thiscall)) probe_test_hook(
    ProbeState* self,
    float* rectangle,
    std::uint32_t depth_bits,
    float width,
    float height,
    IDirect3DTexture8* scratch,
    int argument6,
    int argument7,
    int depth_mode,
    int argument9) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kTraceProbeTest, reinterpret_cast<unsigned int>(self), reinterpret_cast<unsigned int>(scratch)));
    const bool deferring = probe_readback_deferred_
        && probe_pass_on_
        && self
        && rectangle
        && probe_draw_
        && probe_prepare_
        && device_;
    ProbeRecord* record = deferring ? probe_record_find_or_make(self) : nullptr;
    // the queue's memory takes one more element when this frame's probes have filled it
    const bool queued = record
        && (static_cast<std::size_t>(probe_pending_count_) < probe_pending_.count() || probe_pending_.push());
    // not deferred, or no record or no memory for the queue to be had: the client's own test
    if (!queued) {
        return probe_test_original_(
            self, rectangle, depth_bits, width, height, scratch, argument6, argument7, depth_mode, argument9);
    }
    ProbePending& pending = probe_pending_[probe_pending_count_++];
    pending.self = self;
    pending.birth = record->birth;
    std::memcpy(pending.rectangle, rectangle, sizeof(pending.rectangle));
    pending.depth_bits = depth_bits;
    pending.width = width;
    pending.height = height;
    pending.scratch = scratch;
    pending.argument6 = argument6;
    pending.depth_mode = depth_mode;
    // taken before the client's code below runs: a record pointer is good only until the table next changes
    const int answer = record->answer;
    probe_prepare_(self);  // the state's surface and the 16 x 16 texture, as the client does first
    return answer;
}

// The client's own clip of a probe, with the world-texture size the caller passed in place of the current viewport
// record.
bool probe_clip(const ProbePending& pending, int* clipped, int& quad_width, int& quad_height) {
    int width = static_cast<int>(pending.width);
    int height = static_cast<int>(pending.height);
    int left = static_cast<int>(pending.rectangle[0]);
    int top = static_cast<int>(pending.rectangle[1]);
    int right = static_cast<int>(pending.rectangle[2]);
    int bottom = static_cast<int>(pending.rectangle[3]);
    if (left > right) {
        int swapped = left;
        left = right;
        right = swapped;
    }
    if (top > bottom) {
        int swapped = top;
        top = bottom;
        bottom = swapped;
    }
    clipped[0] = left;
    clipped[1] = top;
    clipped[2] = right;
    clipped[3] = bottom;
    if (left < -kProbeClipMargin) {
        clipped[0] = -kProbeClipMargin;
    }
    if (top < -kProbeClipMargin) {
        clipped[1] = -kProbeClipMargin;
    }
    if (clipped[2] >= width + kProbeClipMargin) {
        clipped[2] = width + kProbeClipMargin;
    }
    if (clipped[3] >= height + kProbeClipMargin) {
        clipped[3] = height + kProbeClipMargin;
    }
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right >= width) {
        right = width;
    }
    if (bottom >= height) {
        bottom = height;
    }
    right -= left;
    bottom -= top;
    if (right <= 0 || bottom <= 0) {
        return false;
    }
    int clipped_width = clipped[2] - clipped[0];
    int clipped_height = clipped[3] - clipped[1];
    if (clipped_width <= 0 || clipped_height <= 0) {
        return false;
    }
    quad_width = (right << kProbeCellShift) / clipped_width;
    quad_height = (bottom << kProbeCellShift) / clipped_height;
    return true;
}

// ---- the batched pass ---------------------------------------------------------
// Instead of one scratch pass, one 16 x 16 pass and one copy per probe, the
// frame's probes are drawn in a few rounds. The masks of a round go into the
// scratch texture in one pass, each probe in its own colour channel (the write
// mask keeps the others), with probes whose rectangles overlap kept apart; the
// reductions of the round go into one 256 x 256 atlas, a 16 x 16 cell each;
// one copy per round takes the atlas to a system-memory surface that is read
// probe_lag_ flushes later. Everything the pass needs is set on the device
// directly, and what it changes is saved before and put back by hand afterwards
// (device_state_save, device_state_restore).
const int kProbePassRounds = 4;
const int kProbePassChannels = 3;  // R, G and B
const int kProbePassCells = 256;  // the atlas's cells: the most probes a round holds
// the atlas is 256 square: the size does not change what a copy costs, so it stays at the capacity of 256 probes a
// round
constexpr int kProbeAtlasPixels = 256;
int atlas_pixels_ = kProbeAtlasPixels;
int atlas_columns_ = kProbeAtlasPixels / kProbeTextureSize;
struct ProbeCell {
    ProbeState* self;
    std::uint32_t birth;  // the state's record when the cell was drawn (ProbePending::birth)
    int channel;
};
struct ProbeFlushSet {
    ProbeCell cells[kProbePassRounds][kProbePassCells];
    int used[kProbePassRounds];
    int rounds;
    bool valid;  // drawn and not read yet
    bool copy_pending;  // its rounds are still to be copied out to system memory
};
ProbeFlushSet probe_sets_[kProbePassSets];
IDirect3DSurface8* probe_staging_[kProbePassSets][kProbePassRounds] = {};
// one render target per set and round, so a round's pixels can be copied out a flush later
IDirect3DTexture8* probe_atlas_[kProbePassSets][kProbePassRounds] = {};
IDirect3DSurface8* probe_atlas_surface_[kProbePassSets][kProbePassRounds] = {};
// Which read-back the layer wants: -1 decides at the atlas's creation. Microsoft's d3d8.dll waits at a copy to system
// memory queued behind the frame and not at a lock of a lockable render target; d8vk copies asynchronously and waits
// at such a lock. Any other layer takes the copy path.
int probe_lockable_auto() {
    // Wine: d8vk or wined3d
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll && GetProcAddress(ntdll, "wine_get_version")) {
        return 0;
    }
    HMODULE d3d8 = GetModuleHandleA("d3d8.dll");
    if (!d3d8) {
        return 0;
    }
    char path[MAX_PATH] = {};
    char system_directory[MAX_PATH] = {};
    if (!GetModuleFileNameA(d3d8, path, MAX_PATH) || !GetSystemDirectoryA(system_directory, MAX_PATH)) {
        return 0;
    }
    for (char* character = path; *character; ++character) {
        *character = static_cast<char>(tolower(static_cast<unsigned char>(*character)));
    }
    for (char* character = system_directory; *character; ++character) {
        *character = static_cast<char>(tolower(static_cast<unsigned char>(*character)));
    }
    // Microsoft's own d3d8.dll: lockable; a replacement in the game folder: copy
    return std::strncmp(path, system_directory, std::strlen(system_directory)) == 0 ? 1 : 0;
}
// the atlas is a lockable render target: the pass renders into it and the read locks it probe_lag_ flushes later, with
// no copy to system memory at all (a copy is a GPU command queued behind the frame's work; a lock of a surface the GPU
// finished long ago can return at once); 0: the copy path
extern "C" {
int lagb_probe_lockable = -1;
}
// A set's copies to system memory are due: they run at the next frame's first BeginScene (probe_scene_begin), when the
// GPU has drained the previous frame during the game's own logic, and not right after the pass, where native d3d8
// waits for the GPU at the copy. Only the rows of 16 x 16 cells a round used are copied out, not the whole atlas
// (probe_copy_pending).
bool probe_copy_due_ = false;
bool probe_pass_failed_ = false;
int probe_set_index_ = 0;
// flushes between a copy and its read. At 2 the read's lock is where the frame waits for the card under d8vk, which
// submits a frame in pieces whose ends move with timing, so the frames come out uneven. At 3 the copy is finished when
// it is read, the lock never waits, and d8vk's own wait in Present paces the frames evenly
int probe_lag_ = 3;
ProbePassStats probe_pass_stats_;

// FVF 0x44: XYZRHW | DIFFUSE
struct ProbeColouredVertex {
    float x, y, z, rhw;
    DWORD colour;
};

// one lockable surface a set, every round a band of it: one lock a frame
// (a refused one switches the read-back to the copy path, the lockable surfaces made so far given up)
void batch_lockable_atlases() {
    for (int set = 0; set < kProbePassSets && lagb_probe_lockable; ++set) {
        if (probe_atlas_surface_[set][0]) {
            continue;
        }
        if (
            FAILED(
                device_->CreateRenderTarget(
                    atlas_pixels_,
                    atlas_pixels_,
                    probe_format_,
                    D3DMULTISAMPLE_NONE,
                    TRUE,
                    &probe_atlas_surface_[set][0]))
                || !probe_atlas_surface_[set][0]) {
            probe_atlas_surface_[set][0] = nullptr;
            lagb_probe_lockable = 0;
            engine_failure(kFailureNote, "lockable probe target");  // the probe atlas is copied out instead
            for (int other_set = 0; other_set < kProbePassSets; ++other_set) {
                if (probe_atlas_surface_[other_set][0]) {
                    probe_atlas_surface_[other_set][0]->Release();
                }
                for (int other_round = 0; other_round < kProbePassRounds; ++other_round) {
                    probe_atlas_surface_[other_set][other_round] = nullptr;
                }
            }
            break;
        }
        for (int round = 1; round < kProbePassRounds; ++round) {
            probe_atlas_surface_[set][round] = probe_atlas_surface_[set][0];
        }
    }
}
// The copy path's atlases: a render-target texture per set and round; false when one could not be made (the batch
// fails).
bool probe_pass_render_atlases() {
    for (int set = 0; set < kProbePassSets && !lagb_probe_lockable; ++set) {
        for (int round = 0; round < kProbePassRounds; ++round) {
            if (probe_atlas_surface_[set][round]) {
                continue;
            }
            if (
                FAILED(
                    device_->CreateTexture(
                        atlas_pixels_,
                        atlas_pixels_,
                        1,
                        D3DUSAGE_RENDERTARGET,
                        probe_format_,
                        D3DPOOL_DEFAULT,
                        &probe_atlas_[set][round]))
                    || !probe_atlas_[set][round]) {
                probe_atlas_[set][round] = nullptr;
                probe_pass_failed_ = true;
                engine_failure(kFailureGraphics, "probe atlas texture");  // the client's pass runs per probe
                return false;
            }
            if (
                FAILED(probe_atlas_[set][round]->GetSurfaceLevel(0, &probe_atlas_surface_[set][round]))
                    || !probe_atlas_surface_[set][round]) {
                probe_atlas_surface_[set][round] = nullptr;
                probe_atlas_[set][round]->Release();
                probe_atlas_[set][round] = nullptr;
                probe_pass_failed_ = true;
                engine_failure(kFailureGraphics, "probe atlas surface");
                return false;
            }
        }
    }
    return true;
}
// The system-memory surfaces the atlases are copied out to; false when one could not be made (the batch fails).
bool probe_pass_staging() {
    for (int set = 0; set < kProbePassSets; ++set) {
        for (int round = 0; round < kProbePassRounds; ++round) {
            if (probe_staging_[set][round]) {
                continue;
            }
            if (
                FAILED(
                    device_->CreateImageSurface(
                        atlas_pixels_, atlas_pixels_, probe_format_, &probe_staging_[set][round]))
                    || !probe_staging_[set][round]) {
                probe_staging_[set][round] = nullptr;
                probe_pass_failed_ = true;
                engine_failure(kFailureGraphics, "probe staging surface");  // the client's pass runs per probe
                return false;
            }
        }
    }
    return true;
}
// What the batched pass draws into and reads from, made at its first use: the atlases (lockable, or with their
// system-memory copies); false when the batch cannot be had, and the client's pass then runs per probe.
bool probe_pass_resources() {
    if (probe_pass_failed_) {
        return false;
    }
    if (probe_atlas_surface_[kProbePassSets - 1][kProbePassRounds - 1]) {
        return true;
    }
    if (lagb_probe_lockable < 0) {
        lagb_probe_lockable = probe_lockable_auto();
    }
    if (!device_ || (probe_format_ != D3DFMT_A8R8G8B8 && probe_format_ != D3DFMT_X8R8G8B8)) {
        probe_pass_failed_ = true;
        // the batching needs a 32-bit probe format: the client's pass runs per probe
        engine_failure(kFailureGraphics, "probe format");
        return false;
    }
    batch_lockable_atlases();
    if (!probe_pass_render_atlases()) {
        return false;
    }
    if (!probe_pass_staging()) {
        return false;
    }
    for (int set = 0; set < kProbePassSets; ++set) {
        probe_sets_[set].valid = false;
        probe_sets_[set].copy_pending = false;
    }
    return true;
}

// The queue's memory and every surface and texture of the pass given back.
void probe_pass_release() {
    probe_pending_.release();
    for (int set = 0; set < kProbePassSets; ++set) {
        probe_sets_[set].valid = false;
        probe_sets_[set].copy_pending = false;
        IDirect3DSurface8* shared_surface = probe_atlas_surface_[set][0];
        for (int round = 0; round < kProbePassRounds; ++round) {
            if (probe_staging_[set][round]) {
                probe_staging_[set][round]->Release();
                probe_staging_[set][round] = nullptr;
            }
            if (probe_atlas_surface_[set][round]) {
                if (round == 0 || probe_atlas_surface_[set][round] != shared_surface) {
                    probe_atlas_surface_[set][round]->Release();
                }
                probe_atlas_surface_[set][round] = nullptr;
            }
            if (probe_atlas_[set][round]) {
                probe_atlas_[set][round]->Release();
                probe_atlas_[set][round] = nullptr;
            }
        }
    }
}

// Reads the set copied probe_lag_ flushes ago: each cell's channel is sampled
// the way the client samples its 16 x 16 (every second row and pixel, 64
// samples, 4 per set sample, 0 to 256).
void probe_pass_read(int set) {
    ProbeFlushSet& flush_set = probe_sets_[set];
    if (!flush_set.valid) {
        return;
    }
    flush_set.valid = false;
    IDirect3DSurface8* locked = nullptr;
    D3DLOCKED_RECT locked_rect;
    for (int round = 0; round < flush_set.rounds; ++round) {
        IDirect3DSurface8* source = lagb_probe_lockable ? probe_atlas_surface_[set][0] : probe_staging_[set][round];
        if (!flush_set.used[round] || !source) {
            continue;
        }
        if (source != locked) {
            if (locked) {
                locked->UnlockRect();
            }
            locked = nullptr;
            if (FAILED(source->LockRect(&locked_rect, nullptr, D3DLOCK_READONLY)) || !locked_rect.pBits) {
                ++probe_pass_stats_.read_failures;
                continue;
            }
            locked = source;
        }
        const std::uint8_t* base = static_cast<const std::uint8_t*>(locked_rect.pBits);
        int band_y = lagb_probe_lockable ? round * (atlas_pixels_ / kProbePassRounds) : 0;
        for (int cell_index = 0; cell_index < flush_set.used[round]; ++cell_index) {
            const ProbeCell& cell = flush_set.cells[round][cell_index];
            // R, G, B in B8G8R8A8 memory order
            std::uint32_t mask =
                cell.channel == 0 ? kProbeRedSampleBit : cell.channel == 1 ? kProbeGreenSampleBit : kProbeBlueSampleBit;
            int cell_x = (cell_index % atlas_columns_) * kProbeTextureSize;
            int cell_y = band_y + (cell_index / atlas_columns_) * kProbeTextureSize;
            int samples = 0;
            for (int y = 0; y < kProbeSamplesPerSide; ++y) {
                const std::uint32_t* pixels = reinterpret_cast<const std::uint32_t*>(
                    base + static_cast<std::ptrdiff_t>(cell_y + y * kProbeSampleStep) * locked_rect.Pitch) + cell_x;
                for (int x = 0; x < kProbeSamplesPerSide; ++x) {
                    if (pixels[x * kProbeSampleStep] & mask) {
                        ++samples;
                    }
                }
            }
            // drawn flushes ago: its state may have been destroyed since, and another made at its address
            ProbeRecord* record = probe_record_of(cell.self, cell.birth);
            if (record) {
                record->answer = samples * kProbeCountPerSample;
            }
        }
        if (!lagb_probe_lockable) {
            source->UnlockRect();
            locked = nullptr;
        }
    }
    if (locked) {
        locked->UnlockRect();
    }
}

// every colour channel written (a round's masks then narrow it to one channel a probe)
constexpr DWORD kProbeWriteEveryChannel =
    D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA;
// The client's first state block for a probe, plus a pixel shader of 0 and an explicit depth function, so nothing of
// the frame leaks in.
void probe_mask_states() {
    device_->SetPixelShader(0);
    device_->SetRenderState(D3DRS_STENCILENABLE, 0);
    device_->SetRenderState(D3DRS_ALPHATESTENABLE, 0);
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE, 0);
    device_->SetRenderState(D3DRS_ZENABLE, 0);
    device_->SetRenderState(D3DRS_ZWRITEENABLE, 0);
    device_->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device_->SetRenderState(D3DRS_LIGHTING, 0);
    device_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device_->SetRenderState(D3DRS_FOGENABLE, 0);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, kProbeWriteEveryChannel);
    device_->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device_->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device_->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device_->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device_->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device_->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device_->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device_->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device_->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device_->SetTexture(0, nullptr);
}
// The client's second state block for a probe: point sampling, colour and alpha from the texture, no depth.
void probe_reduce_states() {
    device_->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    device_->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    device_->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device_->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device_->SetRenderState(D3DRS_ZENABLE, 0);
    device_->SetRenderState(D3DRS_ZWRITEENABLE, 0);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, kProbeWriteEveryChannel);
}
// A rectangle (left, top, right, bottom) as a two-triangle strip at one depth and in one colour.
inline void probe_quad_coloured(ProbeColouredVertex* vertices, const int* rectangle, float depth, DWORD colour) {
    float left = static_cast<float>(rectangle[0]);
    float top = static_cast<float>(rectangle[1]);
    float right = static_cast<float>(rectangle[2]);
    float bottom = static_cast<float>(rectangle[3]);
    vertices[0] = { left, top, depth, 1.0f, colour };
    vertices[1] = { right, top, depth, 1.0f, colour };
    vertices[2] = { left, bottom, depth, 1.0f, colour };
    vertices[3] = { right, bottom, depth, 1.0f, colour };
}
// A probe's reduction quad at its atlas cell, quad_width x quad_height pixels, sampling the probe's rectangle of the
// scratch texture (width x height) as the client's reduction does.
inline void probe_quad_textured(
    TexturedVertex* vertices,
    float cell_x,
    float cell_y,
    const int* rectangle,
    int quad_width,
    int quad_height,
    float width,
    float height) {
    float u_left = static_cast<float>(rectangle[0] + 1) * (1.0f / width);
    float v_top = static_cast<float>(rectangle[1] + 1) * (1.0f / height);
    float u_right = static_cast<float>(rectangle[2]) * (1.0f / width);
    float v_bottom = static_cast<float>(rectangle[3]) * (1.0f / height);
    float extent_x = static_cast<float>(quad_width);
    float extent_y = static_cast<float>(quad_height);
    vertices[0] = { cell_x, cell_y, 0.0f, 1.0f, u_left, v_top };
    vertices[1] = { cell_x + extent_x, cell_y, 0.0f, 1.0f, u_right, v_top };
    vertices[2] = { cell_x, cell_y + extent_y, 0.0f, 1.0f, u_left, v_bottom };
    vertices[3] = { cell_x + extent_x, cell_y + extent_y, 0.0f, 1.0f, u_right, v_bottom };
}

static const D3DRENDERSTATETYPE kPassRenderStates[kPassStateCount] = {
    D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC,
    D3DRS_LIGHTING, D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_COLORWRITEENABLE, D3DRS_WRAP0, D3DRS_BLENDOP
};
static const DWORD kPassStageStateStages[kPassStateCount] = { 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0 };
static const D3DTEXTURESTAGESTATETYPE kPassStageStates[kPassStateCount] = {
    D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_TEXCOORDINDEX, D3DTSS_ADDRESSU,
    D3DTSS_ADDRESSV, D3DTSS_COLOROP, D3DTSS_ALPHAOP, D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_TEXTURETRANSFORMFLAGS
};
// What the pass changes on the device, as the device holds it now: the render and stage states listed above, the
// shaders, texture 0, the viewport and stream 0 (device_state_restore puts them back and gives the references up).
void device_state_save(DeviceState& saved) {
    for (int state = 0; state < kPassStateCount; ++state) {
        saved.render_states[state] = 0;
        device_->GetRenderState(kPassRenderStates[state], &saved.render_states[state]);
    }
    for (int state = 0; state < kPassStateCount; ++state) {
        saved.stage_states[state] = 0;
        device_->GetTextureStageState(
            kPassStageStateStages[state], kPassStageStates[state], &saved.stage_states[state]);
    }
    saved.pixel_shader = 0;
    device_->GetPixelShader(&saved.pixel_shader);
    saved.vertex_shader = 0;
    device_->GetVertexShader(&saved.vertex_shader);
    saved.texture0 = nullptr;
    device_->GetTexture(0, &saved.texture0);
    std::memset(&saved.viewport, 0, sizeof(saved.viewport));
    device_->GetViewport(&saved.viewport);
    saved.stream0_buffer = nullptr;
    saved.stride0 = 0;
    device_->GetStreamSource(0, &saved.stream0_buffer, &saved.stride0);
}
// the batched probe pass is drawing: its scene bracket and its quads are the addon's own, not the client's frame
bool probe_pass_drawing_ = false;
void device_state_restore(DeviceState& saved) {
    // through the hook, as the pass set them: the cache then holds the client's values again (restored raw, the cache
    // would keep the pass's and drop the client's next identical call)
    for (int state = 0; state < kPassStateCount; ++state) {
        device_->SetRenderState(kPassRenderStates[state], saved.render_states[state]);
    }
    for (int state = 0; state < kPassStateCount; ++state) {
        device_->SetTextureStageState(kPassStageStateStages[state], kPassStageStates[state], saved.stage_states[state]);
    }
    device_->SetPixelShader(saved.pixel_shader);
    device_->SetVertexShader(saved.vertex_shader);
    device_->SetTexture(0, saved.texture0);
    if (saved.texture0) {
        saved.texture0->Release();
    }
    device_->SetViewport(&saved.viewport);
    device_->SetStreamSource(0, saved.stream0_buffer, saved.stride0);
    if (saved.stream0_buffer) {
        saved.stream0_buffer->Release();
    }
    // the shader path rebinds at its next draw
    skin_unbound();
}
// The rounds whose pass ran at an earlier flush, copied out to system memory.
void probe_copy_pending() {
    if (!device_) {
        return;
    }
    for (int set = 0; set < kProbePassSets; ++set) {
        ProbeFlushSet& flush_set = probe_sets_[set];
        if (!flush_set.copy_pending) {
            continue;
        }
        flush_set.copy_pending = false;
        for (int round = 0; round < flush_set.rounds; ++round) {
            if (flush_set.used[round] && probe_atlas_surface_[set][round] && probe_staging_[set][round]) {
                RECT rectangle = {
                    0,
                    0,
                    atlas_pixels_,
                    ((flush_set.used[round] + atlas_columns_ - 1) / atlas_columns_) * kProbeTextureSize
                };
                POINT origin = { 0, 0 };
                LAGB_DEBUG_ONLY(const unsigned long long copy_start = time_stamp_counter());
                HRESULT copy_result = device_->CopyRects(
                    probe_atlas_surface_[set][round], &rectangle, 1, probe_staging_[set][round], &origin);
                LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuProbeCopies] += time_stamp_counter() - copy_start);
                if (FAILED(copy_result)) {
                    ++probe_readback_stats_.copy_failures;
                    flush_set.used[round] = 0;
                }
            }
        }
    }
}
// a device reset (h_Reset): the queue emptied, the pass's surfaces given back and a failed batch allowed again
void probe_device_reset() {
    probe_pending_count_ = 0;
    probe_pass_release();
    probe_pass_failed_ = false;
}
// a frame's first BeginScene: the copies the last pass left due (probe_copy_due_)
void probe_scene_begin() {
    if (probe_copy_due_) {
        probe_copy_due_ = false;
        LAGB_DEBUG_ONLY(const unsigned long long copy_start = time_stamp_counter());
        probe_copy_pending();
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuProbeCopiesAtBeginScene] += time_stamp_counter() - copy_start);
    }
}
// Clip; the probes with nothing inside the texture answer 0 at once, and those whose state was destroyed since they
// were queued are dropped; the others are kept. Returns how many are kept; scratch: the scratch texture of the first.
int probe_pass_clip(int count, IDirect3DTexture8*& scratch) {
    int kept = 0;
    for (int index = 0; index < count; ++index) {
        ProbePending& pending = probe_pending_[index];
        pending.kept = false;
        pending.batched = false;
        ProbeRecord* record = probe_record_of(pending.self, pending.birth);
        if (!record) {
            continue;
        }
        if (!probe_clip(pending, pending.clipped_rectangle, pending.quad_width, pending.quad_height)) {
            record->answer = 0;
            continue;
        }
        if (!scratch) {
            scratch = pending.scratch;
        }
        std::memcpy(&pending.depth, &pending.depth_bits, sizeof(pending.depth));
        if ((pending.depth_mode & kProbeDepthModeMask) == 0) {
            pending.depth = kProbeDepthModeZeroDepth;
        }
        pending.kept = true;
        ++kept;
    }
    return kept;
}
// Group: a kept probe joins the first round and channel whose members its rectangle does not touch; past
// kProbePassRounds, or from another scratch texture, it is left to the client's pass. Returns the number of rounds;
// fallback_count: the probes left to the client's pass.
int probe_pass_group(
    int count,
    bool can_batch,
    IDirect3DTexture8* scratch,
    int (*members)[kProbePassChannels][kProbePassCells],
    int (*member_counts)[kProbePassChannels],
    int& fallback_count) {
    int rounds = 0;
    for (int index = 0; index < count; ++index) {
        ProbePending& pending = probe_pending_[index];
        if (!pending.kept) {
            continue;
        }
        bool placed = false;
        if (can_batch && pending.scratch == scratch) {
            for (int round = 0; round < kProbePassRounds && !placed; ++round) {
                if (round == rounds) {
                    ++rounds;
                }
                int cells = 0;
                for (int channel = 0; channel < kProbePassChannels; ++channel) {
                    cells += member_counts[round][channel];
                }
                if (
                    cells >= (
                        lagb_probe_lockable ? atlas_columns_ * (
                            atlas_pixels_ / kProbePassRounds / kProbeTextureSize) : atlas_columns_ * atlas_columns_)) {
                    continue;
                }
                for (int channel = 0; channel < kProbePassChannels && !placed; ++channel) {
                    bool clash = false;
                    for (int member = 0; member < member_counts[round][channel] && !clash; ++member) {
                        const ProbePending& other = probe_pending_[members[round][channel][member]];
                        clash = pending.clipped_rectangle[0] < other.clipped_rectangle[2]
                            && other.clipped_rectangle[0] < pending.clipped_rectangle[2]
                            && pending.clipped_rectangle[1] < other.clipped_rectangle[3]
                            && other.clipped_rectangle[1] < pending.clipped_rectangle[3];
                    }
                    if (!clash) {
                        members[round][channel][member_counts[round][channel]++] = index;
                        placed = true;
                    }
                }
            }
        }
        pending.batched = placed;
        if (!placed) {
            ++fallback_count;
        }
    }
    return rounds;
}
// A round's masks into the scratch texture against the world's depth, each probe in its own colour channel: its
// rectangle cleared to 0, then drawn depth-tested at the probe's depth.
void probe_pass_masks(
    int round,
    const int (*members)[kProbePassChannels][kProbePassCells],
    const int (*member_counts)[kProbePassChannels],
    IDirect3DSurface8* scratch_surface,
    IDirect3DSurface8* world_depth,
    const D3DSURFACE_DESC& scratch_description) {
    probe_mask_states();
    device_->SetRenderTarget(scratch_surface, world_depth);
    D3DVIEWPORT8 viewport = { 0, 0, scratch_description.Width, scratch_description.Height, 0.0f, 1.0f };
    device_->SetViewport(&viewport);
    device_->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    for (int channel = 0; channel < kProbePassChannels; ++channel) {
        if (!member_counts[round][channel]) {
            continue;
        }
        device_->SetRenderState(D3DRS_COLORWRITEENABLE, 1u << channel);
        device_->SetRenderState(D3DRS_ZENABLE, 0);
        for (int member = 0; member < member_counts[round][channel]; ++member) {
            const ProbePending& pending = probe_pending_[members[round][channel][member]];
            ProbeColouredVertex vertices[kProbeQuadVertices];
            probe_quad_coloured(vertices, pending.clipped_rectangle, 0.0f, 0);
            device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kProbeQuadTriangles, vertices, sizeof(ProbeColouredVertex));
        }
        device_->SetRenderState(D3DRS_ZENABLE, 1);
        for (int member = 0; member < member_counts[round][channel]; ++member) {
            const ProbePending& pending = probe_pending_[members[round][channel][member]];
            ProbeColouredVertex vertices[kProbeQuadVertices];
            probe_quad_coloured(vertices, pending.clipped_rectangle, pending.depth, kProbeMaskColour);
            device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kProbeQuadTriangles, vertices, sizeof(ProbeColouredVertex));
        }
    }
}
// The reductions of the round into the atlas, one cell each.
// Returns the number of cells the round used.
int probe_pass_reductions(
    int round,
    const int (*members)[kProbePassChannels][kProbePassCells],
    const int (*member_counts)[kProbePassChannels],
    IDirect3DTexture8* scratch,
    ProbeFlushSet* flush_set) {
    device_->SetRenderTarget(probe_atlas_surface_[probe_set_index_][round], nullptr);
    D3DVIEWPORT8 atlas_viewport = {
        0, 0, static_cast<DWORD>(atlas_pixels_), static_cast<DWORD>(atlas_pixels_), 0.0f, 1.0f
    };
    device_->SetViewport(&atlas_viewport);
    int band_y = lagb_probe_lockable ? round * (atlas_pixels_ / kProbePassRounds) : 0;
    if (lagb_probe_lockable) {
        D3DRECT band = { 0, band_y, atlas_pixels_, band_y + atlas_pixels_ / kProbePassRounds };
        device_->Clear(1, &band, D3DCLEAR_TARGET, 0, 1.0f, 0);
    } else {
        device_->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    }
    device_->SetTexture(0, scratch);
    probe_reduce_states();
    device_->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    int cell_index = 0;
    for (int channel = 0; channel < kProbePassChannels; ++channel) {
        for (int member = 0; member < member_counts[round][channel]; ++member) {
            const ProbePending& pending = probe_pending_[members[round][channel][member]];
            TexturedVertex vertices[kProbeQuadVertices];
            probe_quad_textured(
                vertices,
                static_cast<float>((cell_index % atlas_columns_) * kProbeTextureSize),
                static_cast<float>(band_y + (cell_index / atlas_columns_) * kProbeTextureSize),
                pending.clipped_rectangle,
                pending.quad_width,
                pending.quad_height,
                pending.width,
                pending.height);
            device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kProbeQuadTriangles, vertices, sizeof(TexturedVertex));
            flush_set->cells[round][cell_index].self = pending.self;
            flush_set->cells[round][cell_index].birth = pending.birth;
            flush_set->cells[round][cell_index].channel = channel;
            ++cell_index;
        }
    }
    flush_set->used[round] = cell_index;
    device_->SetTexture(0, nullptr);
    return cell_index;
}
// Whatever was kept and did not fit a round: the client's own pass, one probe at a time.
void probe_pass_fallback(int count) {
    for (int index = 0; index < count && probe_draw_; ++index) {
        const ProbePending& pending = probe_pending_[index];
        if (!pending.kept || pending.batched) {
            continue;
        }
        int rectangle[4] = {
            pending.clipped_rectangle[0],
            pending.clipped_rectangle[1],
            pending.clipped_rectangle[2],
            pending.clipped_rectangle[3]
        };
        probe_draw_(
            rectangle,
            pending.depth,
            static_cast<float>(pending.quad_width),
            static_cast<float>(pending.quad_height),
            pending.width,
            pending.height,
            pending.scratch,
            pending.argument6,
            0);
        // read back only through the state's own record: none is made for a state destroyed since it was queued
        ProbeRecord* record = probe_record_of(pending.self, pending.birth);
        if (record) {
            record->answer = probe_read_back(pending.self, probe_readback_deferred_ ? record : nullptr);
        }
        device_->SetRenderState(D3DRS_ZENABLE, 1);
        device_->SetRenderState(D3DRS_ZWRITEENABLE, 1);
        ++probe_pass_stats_.last_fallback;
    }
}
// The frame's pass, just before Present: the set drawn probe_lag_ flushes ago read into its states' answers, then the
// frame's queued probes clipped, grouped into rounds and drawn (masks, reductions), and those that fit no round left
// to the client's own pass. The device is put back as it was.
void probe_pass_flush() {
    int count = probe_pending_count_;
    probe_pending_count_ = 0;
    LAGB_DEBUG_ONLY(trace(kTraceFlushProbesBegin, static_cast<unsigned int>(count)));
    LAGB_DEBUG_ONLY(debug_probe_tests_flushed(static_cast<unsigned>(count)));
    probe_stats_.last_frame = static_cast<std::uint32_t>(count);
    probe_pass_stats_.last_rounds = 0;
    probe_pass_stats_.last_batched = 0;
    probe_pass_stats_.last_fallback = 0;
    if (!device_) {
        return;
    }
    // the records' table doubled here, outside the frame's draws, before a call has to do it
    probe_records_.grow_ahead();
    bool batch = probe_pass_resources();
    // whatever is still pending (normally copied at this frame's first BeginScene), before the read below, which may be
    // of that very set at lag 1
    if (batch) {
        probe_copy_pending();
    }
    // the lock of the staging surface from probe_lag_ frames ago
    if (batch) {
        LAGB_DEBUG_ONLY(const unsigned long long read_start = time_stamp_counter());
        probe_pass_read((probe_set_index_ - probe_lag_ + kProbePassSets) % kProbePassSets);
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuProbeRead] += time_stamp_counter() - read_start);
    }
    ProbeFlushSet* flush_set = batch ? &probe_sets_[probe_set_index_] : nullptr;
    if (flush_set) {
        flush_set->valid = false;
        flush_set->copy_pending = false;
        flush_set->rounds = 0;
        for (int round = 0; round < kProbePassRounds; ++round) {
            flush_set->used[round] = 0;
        }
    }
    if (count) {
        DeviceState saved_state;
        device_state_save(saved_state);
        LAGB_DEBUG_ONLY(trace(kTraceFlushProbesCaptureStateBlock));
        IDirect3DSurface8* client_target = nullptr;
        IDirect3DSurface8* client_depth_stencil = nullptr;
        device_->GetRenderTarget(&client_target);
        device_->GetDepthStencilSurface(&client_depth_stencil);
        probe_pass_drawing_ = true;
        device_->BeginScene();
        std::uint8_t* game = probe_game_global_ ? *probe_game_global_ : nullptr;
        std::uint8_t second_view = 0;
        // no second-view doubling, as the client does around its probe
        if (game) {
            second_view = game[kProbeGameSecondViewOffset];
            game[kProbeGameSecondViewOffset] = 0;
        }

        IDirect3DTexture8* scratch = nullptr;
        int kept = probe_pass_clip(count, scratch);
        // a round holds at most kProbePassCells probes, its atlas's cells, and so a channel of it: the atlas's
        // geometry, ours
        static int members[kProbePassRounds][kProbePassChannels][kProbePassCells];
        int member_counts[kProbePassRounds][kProbePassChannels] = {};
        int fallback_count = 0;
        IDirect3DSurface8* world_depth = game ? *reinterpret_cast<IDirect3DSurface8**>(
            game + kProbeGameWorldDepthOffset) : nullptr;
        IDirect3DSurface8* scratch_surface = nullptr;
        D3DSURFACE_DESC scratch_description = {};
        bool can_batch = batch
            && flush_set
            && scratch
            && world_depth
            && SUCCEEDED(scratch->GetSurfaceLevel(0, &scratch_surface))
            && scratch_surface
            && SUCCEEDED(scratch_surface->GetDesc(&scratch_description));
        int rounds = kept ? probe_pass_group(count, can_batch, scratch, members, member_counts, fallback_count) : 0;
        LAGB_DEBUG_ONLY(
            trace(kTraceFlushProbesClipped, static_cast<unsigned int>(kept), static_cast<unsigned int>(rounds)));
        LAGB_DEBUG_ONLY(
            trace(
                kTraceFlushProbesScratch,
                reinterpret_cast<unsigned int>(scratch),
                reinterpret_cast<unsigned int>(world_depth)));
        // Draw the rounds.
        if (can_batch && rounds) {
            for (int round = 0; round < rounds; ++round) {
                probe_pass_masks(round, members, member_counts, scratch_surface, world_depth, scratch_description);
                int cells = probe_pass_reductions(round, members, member_counts, scratch, flush_set);
                probe_pass_stats_.last_batched += static_cast<std::uint32_t>(cells);
            }
            flush_set->rounds = rounds;
            flush_set->valid = true;
            flush_set->copy_pending = !lagb_probe_lockable && rounds > 0;
            if (flush_set->copy_pending) {
                probe_copy_due_ = true;
            }
            probe_pass_stats_.last_rounds = static_cast<std::uint32_t>(rounds);
        }
        LAGB_DEBUG_ONLY(
            trace(
                223, reinterpret_cast<unsigned int>(client_target), reinterpret_cast<unsigned int>(client_depth_stencil)
            ));
        device_->SetRenderTarget(client_target, client_depth_stencil);
        LAGB_DEBUG_ONLY(trace(kTraceFlushProbesFallback, static_cast<unsigned int>(fallback_count)));
        probe_pass_fallback(count);
        if (game) {
            game[kProbeGameSecondViewOffset] = second_view;
        }
        if (scratch_surface) {
            scratch_surface->Release();
        }
        if (client_target) {
            client_target->Release();
        }
        if (client_depth_stencil) {
            client_depth_stencil->Release();
        }
        LAGB_DEBUG_ONLY(trace(kTraceFlushProbesEndScene));
        device_->EndScene();
        probe_pass_drawing_ = false;
        LAGB_DEBUG_ONLY(trace(kTraceFlushProbesApplyStateBlock));
        device_state_restore(saved_state);
        LAGB_DEBUG_ONLY(trace(kTraceFlushProbesDone));
    }
    if (batch) {
        probe_set_index_ = (probe_set_index_ + 1) % kProbePassSets;
    }
}

// The visibility test hooked: its entry found by signature with the probe's draw, the client's Prepare and game
// global read from its prologue, a trampoline made of its first instruction, and a jump to the hook's thunk written
// over that instruction. False when it could not be (reported: engine_failure).
bool probe_install() {
    constexpr int kMatchesKept = 4;  // a signature must match once; more are only counted
    // the test's prologue: `mov eax, [game global]` (five bytes, position independent), and at its 23rd byte the call
    // of Prepare
    constexpr int kGameGlobalOperandOffset = 1;
    constexpr int kEntryInstructionBytes = 5;
    constexpr int kPrepareCallOffset = 22;
    constexpr SIZE_T kTrampolineBytes = 64;
    constexpr SIZE_T kTrampolineBytesFlushed = 16;  // covers the ten written
    constexpr int kTestStackArguments = 9;
    if (probe_pass_hooked_) {
        return true;
    }
    // the pass answers from records, and only the release hook takes them away
    if (!probe_release_hooked_) {
        return false;
    }
    std::uint8_t* matches[kMatchesKept];
    int match_count = find_wildcard_pattern(kProbeTestSignature, sizeof(kProbeTestSignature), matches, kMatchesKept);
    if (match_count != 1) {
        engine_failure(kFailureMatch, "visibility test");
        return false;
    }
    std::uint8_t* test_function = matches[0];
    match_count = find_wildcard_pattern(
        kDrawScreenProbeSignature, sizeof(kDrawScreenProbeSignature), matches, kMatchesKept);
    if (match_count != 1) {
        engine_failure(kFailureMatch, "probe draw");
        return false;
    }
    probe_draw_ = reinterpret_cast<DrawProbeFn>(matches[0]);
    std::int32_t prepare_displacement;
    std::memcpy(&prepare_displacement, test_function + kPrepareCallOffset + 1, kDisplacementBytes);
    probe_prepare_ = reinterpret_cast<PrepareFn>(
        test_function + kPrepareCallOffset + kRelativeBranchBytes + prepare_displacement);
    std::uint32_t game_global_address;
    std::memcpy(&game_global_address, test_function + kGameGlobalOperandOffset, sizeof(game_global_address));
    probe_game_global_ = reinterpret_cast<std::uint8_t**>(game_global_address);
    std::uint8_t* trampoline = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, kTrampolineBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!trampoline) {
        engine_failure(kFailureSetup, "visibility test");
        return false;
    }
    // the trampoline: the original `mov eax, [imm32]`, then a jump to the instruction after it
    std::memcpy(trampoline, test_function, kEntryInstructionBytes);
    trampoline[kEntryInstructionBytes] = kX86JumpRelative;
    std::int32_t back_displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(test_function + kEntryInstructionBytes)
            - reinterpret_cast<std::uintptr_t>(trampoline + kEntryInstructionBytes + kRelativeBranchBytes));
    std::memcpy(trampoline + kEntryInstructionBytes + 1, &back_displacement, kDisplacementBytes);
    FlushInstructionCache(GetCurrentProcess(), trampoline, kTrampolineBytesFlushed);
    probe_test_original_ = reinterpret_cast<TestFn>(trampoline);
    std::memcpy(probe_test_saved_, test_function, kRelativeBranchBytes);
    std::uint8_t jump[kRelativeBranchBytes];
    jump[0] = kX86JumpRelative;
    std::uint8_t* thunk = register_saving_thunk(
        reinterpret_cast<void*>(&probe_test_hook), kTestStackArguments, true);
    if (!thunk) {
        engine_failure(kFailureSetup, "visibility test");
        VirtualFree(trampoline, 0, MEM_RELEASE);
        probe_test_original_ = nullptr;
        return false;
    }
    std::int32_t thunk_displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(thunk)
            - (reinterpret_cast<std::uintptr_t>(test_function) + kRelativeBranchBytes));
    std::memcpy(jump + 1, &thunk_displacement, kDisplacementBytes);
    if (!write_code(test_function, jump, kRelativeBranchBytes)) {
        engine_failure(kFailureSetup, "visibility test");
        VirtualFree(trampoline, 0, MEM_RELEASE);
        probe_test_original_ = nullptr;
        return false;
    }
    probe_test_function_ = test_function;
    entry_patch_note(probe_test_function_, probe_test_saved_, kRelativeBranchBytes);
    probe_pass_hooked_ = true;
    return true;
}

// the probe pass's patch out (the teardown's first half; its objects go in teardown_release)
void probe_pass_remove() {
    probe_pending_count_ = 0;
    if (probe_pass_hooked_) {
        entry_unhook(probe_test_function_, probe_test_saved_, kRelativeBranchBytes);
        probe_pass_hooked_ = false;
    }
    // the trampoline stays mapped: a thread may still be inside it
}
}  // namespace
