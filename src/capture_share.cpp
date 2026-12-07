// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
#include "probe.h"
#include "skin.h"
#include "layer.h"
namespace {
// ---- frame-copy sharing: what the client's last vertex locks held (the lock hooks keep it), then the shared copy ----
// The client's two locks the sharing keeps: a capture quad's four 28-byte vertices (x, y, z, rhw, colour, u, v) and a
// screen-distortion fan's six 24-byte vertices (x, y, z, colour, u, v; FVF 0x142)
constexpr int kCaptureQuadVertices = 4;
constexpr int kQuadVertexBytes = 28;
constexpr UINT kQuadLockBytes = kCaptureQuadVertices * kQuadVertexBytes;
constexpr int kQuadVertexY = 4;
constexpr int kQuadVertexColour = 16;  // after x, y, z, rhw
constexpr int kQuadVertexU = 0x14;
constexpr int kQuadVertexV = 0x18;
constexpr int kFanVertices = 6;
constexpr int kFanVertexBytes = 24;
constexpr int kFanVertexColour = 12;  // a fan vertex's colour, after its x, y, z
constexpr int kFanVertexUv = 16;  // and its u, v
// the centre's alpha: byte 15 of the fan (a colour is stored B, G, R, A), the step's opacity
constexpr int kFanCentreAlphaByte = kFanVertexColour + 3;
constexpr UINT kFanLockBytes = kFanVertices * kFanVertexBytes;
constexpr DWORD kFanVertexFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr UINT kFanTriangles = 4;  // the client's fan: a centre and five rim vertices, four triangles
constexpr DWORD kQuadVertexFormat = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;  // FVF 0x144: the capture quad
// The two capture quads (CaptureWorldTexture's whole-viewport copy and the screen-distortion element's copy of the area
// under it, both into the one 256 x 256 texture) are four 28-byte vertices locked just before the target switch; their
// texture coordinates tell them apart, u and v from 0 to 1 for the whole viewport: the unlock reads them, and the part
// of the frame they span is the one the copy stands in for (capture_region_from_quad)
bool capture_quad_whole_ = false;  // the last capture quad covers the whole viewport (u and v from 0 to 1)
void* capture_lock_pointer_ = nullptr;  // the last lock: its pointer until the unlock
UINT capture_lock_size_ = 0;  // the last lock's size
// the u, v range of the last capture quad's four vertices, at these positions
enum CaptureQuadRange { kQuadRangeUMin = 0, kQuadRangeUMax = 1, kQuadRangeVMin = 2, kQuadRangeVMax = 3 };
float capture_lock_uv_[4] = {};
// the quad's v falls as its y rises: the whole-frame capture (CaptureWorldTexture) writes its 256 x 256 copy upside
// down and rewrites the vertices to match; the region capture (DrawScreenDistortion) does not
bool capture_lock_flipped_ = false;
// the last 144-byte lock: a screen-distortion fan's six vertices, for the batch
std::uint8_t capture_fan_bytes_[kFanLockBytes];
bool capture_fan_kept_ = false;
// the last 112-byte lock: a capture quad's four vertices, for the haze pass (src/haze.cpp)
std::uint8_t capture_quad_bytes_[kQuadLockBytes];
// a vertex buffer's lock (h_VertexBufferLock): its pointer (null when the lock failed) and size
void capture_lock_note(void* pointer, UINT size) {
    capture_lock_pointer_ = pointer;
    capture_lock_size_ = size;
}
// a lock the unlock has not taken yet
inline bool capture_lock_open() {
    return capture_lock_pointer_ != nullptr;
}
constexpr float kBoundStart = 1e9f;  // a range starts empty: its minimum above and its maximum below any coordinate
constexpr float kWholeViewportTolerance = 0.002f;  // u and v within this of 0 and 1: the quad covers the whole viewport
// the unlock (h_VertexBufferUnlock): what the lock wrote is kept when it is a fan or a capture quad, with the quad's u,
// v range. Nothing past the lock's own bytes is read: a lock of another size can be shorter than a quad's four
// vertices.
void capture_unlock_note() {
    LAGB_DEBUG_ONLY(debug_lock(capture_lock_pointer_, capture_lock_size_));
    if (!capture_lock_pointer_) {
        return;
    }
    if (capture_lock_size_ == kFanLockBytes) {
        // a screen-distortion fan's six vertices, for the batch
        std::memcpy(capture_fan_bytes_, capture_lock_pointer_, kFanLockBytes);
        capture_fan_kept_ = true;
    } else if (capture_lock_size_ == kQuadLockBytes) {
        // a capture quad's four vertices, for the haze pass, and their range read from that copy
        std::memcpy(capture_quad_bytes_, capture_lock_pointer_, kQuadLockBytes);
        const std::uint8_t* vertices = capture_quad_bytes_;
        float u_min = kBoundStart;
        float u_max = -kBoundStart;
        float v_min = kBoundStart;
        float v_max = -kBoundStart;
        float y_min = kBoundStart;
        float y_max = -kBoundStart;
        float v_at_y_min = 0;
        float v_at_y_max = 0;
        for (int corner = 0; corner < kCaptureQuadVertices; ++corner) {
            float u;
            float v;
            float y;
            std::memcpy(&u, vertices + corner * kQuadVertexBytes + kQuadVertexU, sizeof(u));
            std::memcpy(&v, vertices + corner * kQuadVertexBytes + kQuadVertexV, sizeof(v));
            std::memcpy(&y, vertices + corner * kQuadVertexBytes + kQuadVertexY, sizeof(y));
            u_min = u < u_min ? u : u_min;
            u_max = u > u_max ? u : u_max;
            v_min = v < v_min ? v : v_min;
            v_max = v > v_max ? v : v_max;
            if (y < y_min) {
                y_min = y;
                v_at_y_min = v;
            }
            if (y > y_max) {
                y_max = y;
                v_at_y_max = v;
            }
        }
        capture_lock_flipped_ = y_max > y_min && v_at_y_max < v_at_y_min;
        capture_lock_uv_[kQuadRangeUMin] = u_min;
        capture_lock_uv_[kQuadRangeUMax] = u_max;
        capture_lock_uv_[kQuadRangeVMin] = v_min;
        capture_lock_uv_[kQuadRangeVMax] = v_max;
        capture_quad_whole_ = fabsf(u_min) < kWholeViewportTolerance
            && fabsf(u_max - 1.0f) < kWholeViewportTolerance
            && fabsf(v_min) < kWholeViewportTolerance
            && fabsf(v_max - 1.0f) < kWholeViewportTolerance;
    } else {
        // the last lock is no capture quad (a debug build's debug_quad reads these two before capture_quad_draw's size
        // test)
        capture_lock_flipped_ = false;
        capture_quad_whole_ = false;
    }
    capture_lock_pointer_ = nullptr;
}
constexpr float kQuadMean = 0.25f;  // one over the quad's four corners
constexpr float kMapSlopeEpsilon = 1e-9f;  // a map's slope at or under this: no map
// A capture quad (four 28-byte vertices: x, y, z, rhw, colour, u, v) read as a map from capture position to frame
// coordinates: u = u_scale x + u_offset, v = v_scale y + v_offset, each a line fitted to the four corners (least
// squares, exact for the client's quads). False when the capture is not a pixel across.
bool capture_quad_fit(const std::uint8_t* quad, float* u_scale, float* u_offset, float* v_scale, float* v_offset) {
    // a corner as the fit reads it: x and y, then u and v, each pair two floats side by side in the vertex
    enum { kFitX = 0, kFitY = 1, kFitU = 2, kFitV = 3, kFitValues = 4 };
    constexpr std::size_t kPairBytes = 2 * sizeof(float);
    float corners[kCaptureQuadVertices][kFitValues];
    float mean_x = 0;
    float mean_y = 0;
    float mean_u = 0;
    float mean_v = 0;
    for (int corner = 0; corner < kCaptureQuadVertices; ++corner) {
        std::memcpy(&corners[corner][kFitX], quad + corner * kQuadVertexBytes, kPairBytes);
        std::memcpy(&corners[corner][kFitU], quad + corner * kQuadVertexBytes + kQuadVertexU, kPairBytes);
        mean_x += corners[corner][kFitX];
        mean_y += corners[corner][kFitY];
        mean_u += corners[corner][kFitU];
        mean_v += corners[corner][kFitV];
    }
    mean_x *= kQuadMean;
    mean_y *= kQuadMean;
    mean_u *= kQuadMean;
    mean_v *= kQuadMean;
    float sum_xx = 0;
    float sum_xu = 0;
    float sum_yy = 0;
    float sum_yv = 0;
    for (int corner = 0; corner < kCaptureQuadVertices; ++corner) {
        const float offset_x = corners[corner][kFitX] - mean_x;
        const float offset_y = corners[corner][kFitY] - mean_y;
        sum_xx += offset_x * offset_x;
        sum_xu += offset_x * (corners[corner][kFitU] - mean_u);
        sum_yy += offset_y * offset_y;
        sum_yv += offset_y * (corners[corner][kFitV] - mean_v);
    }
    if (sum_xx < 1.0f || sum_yy < 1.0f) {
        return false;
    }
    *u_scale = sum_xu / sum_xx;
    *u_offset = mean_u - *u_scale * mean_x;
    *v_scale = sum_yv / sum_yy;
    *v_offset = mean_v - *v_scale * mean_y;
    return std::fabs(*u_scale) > kMapSlopeEpsilon && std::fabs(*v_scale) > kMapSlopeEpsilon;
}
// ---- one frame capture for the distortion bands of a run ----------------------------------------------------------
// Every distortion element (the ring, the copied model and the vertex-morph model share CaptureWorldTexture) copies the
// whole frame, scaled to 256 x 256, into the client's one capture texture before it paints: a switch to that texture,
// a two-triangle quad from the frame, a switch back, two render-pass breaks per element. Here the first capture after
// any other draw to the frame makes the engine's copy of the frame, and the quads of the captures that follow while
// nothing but distortion bands has touched the frame are skipped (capture_quad_draw; the client's switch, viewports
// and switch back go through), their bands sampling the copy already made. What changes in the picture: a band does
// not see the paint of the bands before it in the same run. The pieces of a whole-frame capture are the exception
// (capture_whole_frame_): the client copies the frame again before every ring, model and morph haze and their pieces
// build up on one another, so after such a piece is drawn the next capture makes the copy again. The capture target
// is the one the client's capture holder names (capture_resolve), and a capture is the first draw inside a round trip
// to it that samples the client's frame texture on stage 0, after a 112-byte lock (capture_quad_draw).
extern "C" {
int lagb_capshare = 0;  // `fx share on|off`
unsigned int lagb_capshare_stats[kCaptureStats] = {};  // see CaptureStat
}
// lagb_capshare_stats' positions, which share.h describes; capture_retire takes the two retire positions as its cause
enum CaptureStat {
    kCaptureCopiesMade = 0,
    kCapturesShared = 1,
    kCaptureRetiredByDraw = 2,
    kCaptureRetiredByClearOrCopy = 3,
    kCaptureBandsRedirected = 4,
    kCaptureFramesShared = 5,
    kCaptureQuadsNotShared = 6,
    kCaptureRegionQuads = 7,
    kCaptureFansBatched = 8,
    kCaptureBatchDraws = 9,
    kCaptureModelPasses = 10,
    kCaptureBandsTransformComposed = 11
};
// the client's pointer to its effect capture holder (+4 the 256 x 256 texture, +0xc its depth), from the first
// instruction of BeginEffectOffscreenPass (capture_holder_install)
std::uint8_t** capture_holder_global_ = nullptr;
// BeginEffectOffscreenPass: mov eax,[the capture holder]; sub esp,0x70; mov ecx,[eax+4]; push esi; xor esi,esi
const std::uint8_t kOffscreenSignature[] = {
    0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x83, 0xec, 0x70, 0x8b, 0x48, 0x04, 0x56, 0x33, 0xf6
};
// the capture holder's pointer read from BeginEffectOffscreenPass (shadow_mask_pointer_install, at the engine's start)
bool capture_holder_install() {
    constexpr int kMatchesKept = 4;  // the signature must match once; more are only counted
    constexpr int kHolderOperandOffset = 1;  // the address in `mov eax, [the capture holder]`
    std::uint8_t* matches[kMatchesKept];
    int match_count = find_wildcard_pattern(kOffscreenSignature, sizeof(kOffscreenSignature), matches, kMatchesKept);
    if (match_count != 1) {
        engine_failure(kFailureMatch, "effect offscreen pass");
        return false;
    }
    std::uint32_t holder_address;
    std::memcpy(&holder_address, matches[0] + kHolderOperandOffset, sizeof(holder_address));
    capture_holder_global_ = reinterpret_cast<std::uint8_t**>(holder_address);
    return true;
}
IDirect3DSurface8* capture_surface_ = nullptr;
IDirect3DBaseTexture8* capture_texture_ = nullptr;
IDirect3DSurface8* capture_frame_target_ = nullptr;  // the target the client left for the capture
// the addon's own copy of the frame, the frame's size over lagb_capshare_div
IDirect3DTexture8* capture_copy_texture_ = nullptr;
IDirect3DSurface8* capture_copy_surface_ = nullptr;
UINT capture_copy_width_ = 0;
UINT capture_copy_height_ = 0;
bool capture_copy_failed_ = false;
IDirect3DBaseTexture8* capture_frame_texture_ = nullptr;
// the shared capture's region in frame units (u0, v0, width, height): the element's coordinates map through it
enum CaptureRegion { kRegionU = 0, kRegionV = 1, kRegionWidth = 2, kRegionHeight = 3 };
float capture_region_[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
bool capture_redirect_ = false;  // the band draws that follow sample the copy through that region
IDirect3DTexture8* capture_small_texture_ = nullptr;
IDirect3DSurface8* capture_small_surface_ = nullptr;
bool capture_region_wide_ = false;
// The screen-distortion fans of a run batched: their cost is the draw count. Each fan is six 24-byte vertices (FVF
// 0x142) the client writes through a 144-byte lock just before its draw, in the element's space under the world matrix
// it sets for the draw. The draw is swallowed; the vertices go to world space on the CPU, the region into their texture
// coordinates, and the four triangles into a batch drawn in one call (or as few as the device's limit takes), under
// the state the first fan was drawn with, before anything that must find the fans on the frame.
extern "C" {
int lagb_capshare_batch = 1;  // `fx share batch on|off`
}
struct CaptureFanVertex {
    float x, y, z;
    DWORD colour;
    float u, v;
};
constexpr int kFanBatchVertices = 12;  // a fan's four triangles, three vertices each
// One fan in the batch: its four triangles. The constructor does nothing, so the batch's push leaves a new fan as it
// finds it (value-initialization would clear it first); every push writes all twelve vertices.
struct CaptureBatchFan {
    CaptureBatchFan() {}
    CaptureFanVertex vertices[kFanBatchVertices];
};
// The fans batched for one draw, emptied where the batch is drawn (capture_batch_draw). Nothing in the game's code
// bounds the fans of a frame: the batch grows. Its memory is kept from batch to batch and given back at the end of the
// first frame that batches no fan (haze_frame_end), at a device reset and at the unload (capture_release).
GrowingArray<CaptureBatchFan> capture_batch_;
bool capture_batch_used_ = false;  // a fan has gone into the batch this frame
bool capture_batch_held_ = false;  // the batch holds memory: a frame since its last release batched a fan
constexpr int kCaptureRenderStateCount = 16;  // kCaptureRenderStates
constexpr int kCaptureStage0StateCount = 16;  // kCaptureStage0States
constexpr int kCaptureStage1StateCount = 4;  // kCaptureStage1States
struct CaptureBatchState {
    DWORD render_states[kCaptureRenderStateCount];
    DWORD stage0_states[kCaptureStage0StateCount];
    DWORD stage1_states[kCaptureStage1StateCount];
    IDirect3DBaseTexture8* texture;
} capture_batch_state_;
static const D3DRENDERSTATETYPE kCaptureRenderStates[kCaptureRenderStateCount] = {
    D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_ALPHABLENDENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE,
    D3DRS_ZFUNC, D3DRS_ALPHATESTENABLE, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC, D3DRS_TEXTUREFACTOR, D3DRS_LIGHTING,
    D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_STENCILENABLE, D3DRS_COLORWRITEENABLE
};
// the last two slots repeat a harmless state
static const D3DTEXTURESTAGESTATETYPE kCaptureStage0States[kCaptureStage0StateCount] = {
    D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
    D3DTSS_TEXCOORDINDEX, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_MIPFILTER,
    D3DTSS_BORDERCOLOR, D3DTSS_RESULTARG, D3DTSS_COLOROP, D3DTSS_COLOROP
};
static const D3DTEXTURESTAGESTATETYPE kCaptureStage1States[kCaptureStage1StateCount] = {
    D3DTSS_COLOROP, D3DTSS_ALPHAOP, D3DTSS_COLORARG1, D3DTSS_ALPHAARG1
};
extern "C" {
int lagb_capshare_div = 2;  // `fx share div N`
}
// a size asked from Lua (`fx share div N`, or the saved setting at load, login and logout): taken at the frame's end
// (capture_resize_apply), where nothing samples the copy; 0: nothing asked
volatile LONG capture_divisor_wanted_ = 0;
// the haze pass has drawn onto the frame since the copy was made: the copy is made again before anything is drawn from
// it (capture_fresh)
bool capture_stale_ = false;
// the capture the bands now sample is a whole-frame one (the client's CaptureWorldTexture: ring, model and morph hazes)
bool capture_whole_frame_ = false;
bool capture_valid_ = false;  // the copy holds the frame as it stands
bool capture_round_trip_open_ = false;  // inside the client's capture round trip
bool capture_quad_seen_ = false;  // and its quad has been seen
bool capture_frame_shared_ = false;  // this frame shared a capture
// between capture_switch_begin and capture_switch_end of the client's switch to its capture target
bool capture_switching_ = false;
// h_SetRenderTarget, before the effects layer's close: the client's switch to its capture target goes through, and the
// quad that follows decides whether the copy stands for this capture (capture_quad_draw). Whether it is that switch is
// decided here and applied after the layer's close (capture_switch_end): closing the layer re-enters h_SetRenderTarget
// with its switch back to the frame, which would clear it. Meanwhile the layer's own composite is the switch's
// (capture_switching_, capture_own_draw).
bool capture_switch_begin(IDirect3DDevice8* device, IDirect3DSurface8* target) {
    bool to_capture = false;
    if (target && target == capture_surface_ && !layer_internal_ && !probe_pass_drawing_) {
        to_capture = true;
        capture_frame_target_ = layer_client_target();
        haze_switch(device);  // a haze run this capture cannot continue ends here, with the frame still bound
        // the batched fans go onto the frame first when this capture reads it: the client's own, or a shared one whose
        // copy is to be made now; a shared one with a copy standing samples that copy, and a sprite copy reads nothing
        // of the frame
        if (
            capture_batch_.count()
                && (
                    !capture_valid_ || !(lagb_capshare && capture_lock_size_ == kQuadLockBytes && !capture_copy_failed_)
                )) {
            capture_batch_flush(device);
        }
    } else {
        // the client leaving the frame: the batched fans go onto it first (the layer's own binds do not count: its
        // composite flushes them). A switch by itself leaves the frame as it is (the minuet's screen-distortion round
        // trips, the layer's and the glow's own targets): only a draw, clear or copy onto the frame retires the copy.
        capture_round_trip_open_ = false;
        if (
            capture_batch_.count()
                && !layer_internal_
                && !probe_pass_drawing_
                && layer_client_target() == capture_frame_target_) {
            capture_batch_flush(device);
        }
    }
    capture_switching_ = to_capture;
    return to_capture;
}
// h_SetRenderTarget, after the effects layer's close: a switch to the capture target opens the round trip
void capture_switch_end(bool to_capture) {
    capture_switching_ = false;
    if (to_capture) {
        capture_round_trip_open_ = true;
        capture_quad_seen_ = false;
        capture_redirect_ = false;
    }
}
// h_Clear: a colour clear of the frame retires the copy, after the batched fans go onto it
void capture_clear(IDirect3DDevice8* device, DWORD flags) {
    if (layer_client_target() == capture_frame_target_) {
        if (capture_batch_.count() && (flags & D3DCLEAR_TARGET)) {
            capture_batch_flush(device);
        }
        if (capture_valid_ && (flags & D3DCLEAR_TARGET)) {
            capture_retire(kCaptureRetiredByClearOrCopy);
        }
    }
}
// h_CopyRects: a copy from or onto the frame: the batched fans go onto it first; a copy onto it retires the copy
void capture_copy_rects(IDirect3DDevice8* device, IDirect3DSurface8* source, IDirect3DSurface8* destination) {
    if (capture_batch_.count() && (destination == capture_frame_target_ || source == capture_frame_target_)) {
        capture_batch_flush(device);
    }
    if (capture_valid_ && destination == capture_frame_target_) {
        capture_retire(kCaptureRetiredByClearOrCopy);
    }
}
// h_DrawPrimitiveUP: the effects layer's or the haze pass's own draw onto the frame retires the copy, unless it is the
// layer's composite inside the client's switch to its capture target
void capture_own_draw() {
    if (layer_client_target() == capture_frame_target_ && !capture_switching_) {
        capture_retire(kCaptureRetiredByDraw);
    }
}
constexpr std::size_t kHolderTextureOffset = 4;  // the capture holder's 256 x 256 texture
constexpr std::size_t kGameFrameTextureOffset = 0x194;  // the game object's (the renderer's) frame texture
// the capture target and the frame texture by the client's own pointers, each frame: the holder is created at start-up
// and released at teardown, the frame texture at start-up; nothing re-creates either, and a changed pointer would be
// followed here
void capture_resolve() {
    std::uint8_t* holder = capture_holder_global_ ? *capture_holder_global_ : nullptr;
    IDirect3DBaseTexture8* texture = holder ? *reinterpret_cast<IDirect3DBaseTexture8**>(
        holder + kHolderTextureOffset) : nullptr;
    if (texture != capture_texture_) {
        capture_texture_ = texture;
        capture_surface_ = texture_level0(texture);
    }
    std::uint8_t* game = probe_game_global_ ? *probe_game_global_ : nullptr;
    capture_frame_texture_ = game ? *reinterpret_cast<IDirect3DBaseTexture8**>(
        game + kGameFrameTextureOffset) : nullptr;
}
// Present: a frame that shared a capture is counted, the copy no longer holds the frame, and the capture target and
// the frame texture are looked up again.
void capture_frame_begin() {
    if (capture_frame_shared_) {
        ++lagb_capshare_stats[kCaptureFramesShared];
        capture_frame_shared_ = false;
    }
    capture_valid_ = false;
    capture_round_trip_open_ = false;
    capture_quad_seen_ = false;
    capture_resolve();
}
// the copy no longer holds the frame; `why`: the position of lagb_capshare_stats that counts the cause
void capture_retire(int why) {
    if (capture_valid_) {
        capture_valid_ = false;
        ++lagb_capshare_stats[why];
    }
}
// whether the client's capture texture is bound on stage 0 or 1, as the state cache knows it
bool capture_texture_bound() {
    return capture_texture_
        && (
            (cache_.texture_known[0] && cache_.textures[0] == capture_texture_)
                || (cache_.texture_known[1] && cache_.textures[1] == capture_texture_));
}
// the pointer only, for identity: the level object lives as long as its texture
IDirect3DSurface8* texture_level0(IDirect3DBaseTexture8* texture) {
    if (!texture || texture->GetType() != D3DRTYPE_TEXTURE) {
        return nullptr;
    }
    IDirect3DSurface8* surface = nullptr;
    if (FAILED(static_cast<IDirect3DTexture8*>(texture)->GetSurfaceLevel(0, &surface)) || !surface) {
        return nullptr;
    }
    surface->Release();
    return surface;
}
void haze_release();
// a texture and its level given back and forgotten; a render-target texture and its level made (haze.cpp)
void haze_free(IDirect3DTexture8*& texture, IDirect3DSurface8*& surface);
bool haze_target(
    IDirect3DDevice8* device,
    UINT width,
    UINT height,
    UINT levels,
    DWORD usage,
    IDirect3DTexture8*& texture,
    IDirect3DSurface8*& surface);
// a draw the device is about to make on the current target
void capture_note_draw(IDirect3DDevice8* device) {
    LAGB_DEBUG_ONLY(debug_frame_draw(device));
    // a distortion band sampling the copy (one sampling the client's own texture, a sprite's consumer, is paint on the
    // frame like any other draw)
    if (capture_texture_bound() && capture_redirect_) {
        bool copy_again = capture_whole_frame_;
        LAGB_DEBUG_ONLY(if (debug_one_copy()) copy_again = false);
        // a piece of a whole-frame capture: the next capture copies the frame again, with this piece on it; the piece
        // itself is still drawn from the copy made for it
        if (copy_again) {
            capture_retire(kCaptureRetiredByDraw);
        }
        return;  // a piece of a region capture (a haze fan) leaves the copy as its run needs it
    }
    capture_fan_kept_ = false;
    // anything else drawn on the frame: the batched fans go first, and what the copy holds is stale after it; draws on
    // other targets change neither
    if (layer_client_target() == capture_frame_target_) {
        if (capture_batch_.count()) {
            capture_batch_flush(device);
        }
        capture_retire(kCaptureRetiredByDraw);
    }
}
// the haze pass's objects, the copies and the fan batch's memory given up (a device reset, the unload)
void capture_release() {
    haze_release();
    haze_free(capture_copy_texture_, capture_copy_surface_);
    haze_free(capture_small_texture_, capture_small_surface_);
    capture_copy_width_ = capture_copy_height_ = 0;
    capture_copy_failed_ = false;
    capture_frame_texture_ = nullptr;
    capture_surface_ = nullptr;
    capture_texture_ = nullptr;
    capture_redirect_ = false;
    capture_batch_.release();
    capture_batch_used_ = capture_batch_held_ = false;
    capture_frame_begin();
}
// Present, after the frame's last draw: a size asked for (capture_divisor_wanted_) is taken; the copy is given back
// and the next capture makes it at the new size.
void capture_resize_apply() {
    if (!capture_divisor_wanted_) {
        return;
    }
    const int divisor = static_cast<int>(InterlockedExchange(&capture_divisor_wanted_, 0));
    if (divisor == lagb_capshare_div) {
        return;
    }
    lagb_capshare_div = divisor;
    haze_free(capture_copy_texture_, capture_copy_surface_);
    capture_copy_width_ = capture_copy_height_ = 0;
    capture_copy_failed_ = false;
    capture_valid_ = false;
}
constexpr UINT kCaptureCopyMinimumSize = 64;  // texels: a smaller copy is not made
constexpr UINT kCaptureCopyLevels = 1;  // the copies are sampled at their top level only
constexpr UINT kCaptureSmallSize = 256;  // the client's own capture target: 256 x 256
constexpr float kCaptureHalfPixel = 0.5f;  // a screen-space quad starts half a pixel up and left
constexpr UINT kCaptureQuadTriangles = 2;  // a quad drawn as a triangle strip
// the alpha the client's captures write, 0x80, in every channel of the factor
constexpr DWORD kCaptureAlphaFactor = 0x80808080;
// the small copy's far edge: 256 less half a pixel
constexpr float kCaptureSmallEdge = static_cast<float>(kCaptureSmallSize) - kCaptureHalfPixel;
// The addon's copy of the frame, the frame's size over lagb_capshare_div. False: the frame's size could not be read,
// or the copy could not be made (then the sharing makes no copy until capture_release or capture_resize_apply).
bool capture_make_copy(IDirect3DDevice8* device) {
    D3DSURFACE_DESC frame;
    if (FAILED(capture_frame_target_->GetDesc(&frame))) {
        return false;
    }
    int divisor = lagb_capshare_div < 1 ? 1 : lagb_capshare_div;
    capture_copy_width_ = frame.Width / divisor;
    capture_copy_height_ = frame.Height / divisor;
    if (
        capture_copy_width_ < kCaptureCopyMinimumSize
            || capture_copy_height_ < kCaptureCopyMinimumSize
            || !haze_target(
                device,
                capture_copy_width_,
                capture_copy_height_,
                kCaptureCopyLevels,
                D3DUSAGE_RENDERTARGET,
                capture_copy_texture_,
                capture_copy_surface_)) {
        capture_copy_failed_ = true;
        engine_failure(kFailureGraphics, "frame copy texture");
        return false;
    }
    return true;
}
// The 256 x 256 copy, for the elements that capture the whole viewport. False: it could not be made (then the sharing
// makes no copy until capture_release or capture_resize_apply).
bool capture_make_small_copy(IDirect3DDevice8* device) {
    if (
        !haze_target(
            device,
            kCaptureSmallSize,
            kCaptureSmallSize,
            kCaptureCopyLevels,
            D3DUSAGE_RENDERTARGET,
            capture_small_texture_,
            capture_small_surface_)) {
        capture_copy_failed_ = true;
        engine_failure(kFailureGraphics, "small frame copy texture");
        return false;
    }
    return true;
}
// The copy's states: the client's frame texture sampled as it is, no blending, no depth, no fog, no texture
// transform, no shaders, and the alpha the client's captures write
void capture_copy_states(IDirect3DDevice8* device) {
    const DWORD render_states[][2] = {
        { D3DRS_STENCILENABLE, FALSE },
        { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_ALPHABLENDENABLE, FALSE },
        { D3DRS_ZENABLE, FALSE },
        { D3DRS_ZWRITEENABLE, FALSE },
        { D3DRS_LIGHTING, FALSE },
        { D3DRS_CULLMODE, D3DCULL_NONE },
        { D3DRS_FOGENABLE, FALSE },
        {
            D3DRS_COLORWRITEENABLE,
            D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA
        }
    };
    for (const auto& state : render_states) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, static_cast<D3DRENDERSTATETYPE>(state[0]), state[1]);
    }
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_WRAP0, 0);
    device->SetTexture(0, capture_frame_texture_);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetPixelShader(0);
    // the copies hold the alpha the client's own captures write (0x80 in every texel, from its capture state tables):
    // the distortion bands scale their strength by the capture's alpha
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_TEXTUREFACTOR, kCaptureAlphaFactor);
}
// the frame as it stands into the addon's copy, once per run of captures; what the layer holds goes onto the frame
// first, as it does before a capture of the client's own
bool capture_copy(IDirect3DDevice8* device) {
    if (!capture_frame_texture_ || !capture_frame_target_ || capture_copy_failed_) {
        return false;
    }
    if (!capture_copy_texture_ && !capture_make_copy(device)) {
        return false;
    }
    if (!capture_small_texture_ && !capture_make_small_copy(device)) {
        return false;
    }
    // made at the client's copy quad, with its capture target current: the switch hook put the batched fans and the
    // layer's content onto the frame before the client left it
    capture_stale_ = false;
    IDirect3DSurface8* target = nullptr;
    IDirect3DSurface8* depth = nullptr;
    device->GetRenderTarget(&target);
    device->GetDepthStencilSurface(&depth);
    SkinPassKeep kept;
    skin_pass_keep(kept);
    DeviceState saved;
    device_state_save(saved);
    layer_internal_ = true;
    device->SetRenderTarget(capture_copy_surface_, nullptr);
    capture_copy_states(device);
    D3DVIEWPORT8 viewport = { 0, 0, capture_copy_width_, capture_copy_height_, 0.0f, 1.0f };
    device->SetViewport(&viewport);
    float width = static_cast<float>(capture_copy_width_);
    float height = static_cast<float>(capture_copy_height_);
    TexturedVertex vertices[kCaptureQuadVertices] = {
        { -kCaptureHalfPixel, -kCaptureHalfPixel, 0.0f, 1.0f, 0.0f, 0.0f },
        { width - kCaptureHalfPixel, -kCaptureHalfPixel, 0.0f, 1.0f, 1.0f, 0.0f },
        { -kCaptureHalfPixel, height - kCaptureHalfPixel, 0.0f, 1.0f, 0.0f, 1.0f },
        { width - kCaptureHalfPixel, height - kCaptureHalfPixel, 0.0f, 1.0f, 1.0f, 1.0f }
    };
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kCaptureQuadTriangles, vertices, sizeof(TexturedVertex));
    device->SetRenderTarget(capture_small_surface_, nullptr);
    D3DVIEWPORT8 small_viewport = { 0, 0, kCaptureSmallSize, kCaptureSmallSize, 0.0f, 1.0f };
    device->SetViewport(&small_viewport);
    TexturedVertex small_vertices[kCaptureQuadVertices] = {
        { -kCaptureHalfPixel, -kCaptureHalfPixel, 0.0f, 1.0f, 0.0f, 0.0f },
        { kCaptureSmallEdge, -kCaptureHalfPixel, 0.0f, 1.0f, 1.0f, 0.0f },
        { -kCaptureHalfPixel, kCaptureSmallEdge, 0.0f, 1.0f, 0.0f, 1.0f },
        { kCaptureSmallEdge, kCaptureSmallEdge, 0.0f, 1.0f, 1.0f, 1.0f }
    };
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kCaptureQuadTriangles, small_vertices, sizeof(TexturedVertex));
    device->SetRenderTarget(target, depth);
    if (target) {
        target->Release();
    }
    if (depth) {
        depth->Release();
    }
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
        device, D3DRS_TEXTUREFACTOR, render_state_now(device, D3DRS_TEXTUREFACTOR));
    device_state_restore(saved);
    skin_pass_put_back(kept);
    layer_internal_ = false;
    ++lagb_capshare_stats[kCaptureCopiesMade];
    return true;
}
constexpr int kCaptureBandStages = 2;  // a band binds the capture texture on stage 0 or 1
// the stage the client bound its capture texture on, for a band drawn now
int capture_redirect_stage() {
    if (!capture_redirect_ || !capture_texture_ || !capture_copy_texture_) {
        return -1;
    }
    for (int stage = 0; stage < kCaptureBandStages; ++stage) {
        if (cache_.texture_known[stage] && cache_.textures[stage] == capture_texture_) {
            return stage;
        }
    }
    return -1;
}
// a stage state as the client has it: from the state cache, or from the device where the cache does not know it
DWORD capture_stage_state_now(IDirect3DDevice8* device, DWORD stage, D3DTEXTURESTAGESTATETYPE type) {
    if (
        stage < kStateCacheStages
            && static_cast<unsigned>(type) < kStateCacheStageStates
            && cache_.stage_state_known[stage][type]) {
        return cache_.stage_states[stage][type];
    }
    DWORD value = 0;
    LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(device, stage, type, &value);
    return value;
}

// The device state a draw of the engine's own on the frame changes (the fan batch, the haze pass), as the client has
// it: kept from the state cache before the draw and put back past the hooks after it, so the cache stays true.
// capture_unkeep expects the draw to have left the fans' vertex format (0x142) bound and no pixel shader.
struct CaptureKeptState {
    DWORD render_states[kCaptureRenderStateCount];
    DWORD stage0_states[kCaptureStage0StateCount];
    DWORD stage1_states[kCaptureStage1StateCount];
    DWORD stage0_transform_flags;
    DWORD pixel_shader;
    DWORD vertex_shader;
    IDirect3DBaseTexture8* texture0;
    IDirect3DBaseTexture8* texture1;
};

// the identity matrix, made at its first use
const D3DMATRIX* capture_identity() {
    static D3DMATRIX identity;
    static bool made = false;
    if (!made) {
        std::memset(&identity, 0, sizeof(identity));
        identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
        made = true;
    }
    return &identity;
}

// A user-pointer draw unbinds stream 0: the client's buffer goes back, and the skinning path binds its own again.
void capture_stream_back(IDirect3DDevice8* device) {
    if (cache_.stream_known[0]) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
            device, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
    } else {
        cache_.stream_known[0] = false;
    }
    skin_unbound();
}

// the client's values of the state the engine's draw changes, before the draw
void capture_keep(IDirect3DDevice8* device, CaptureKeptState& kept) {
    for (int state = 0; state < kCaptureRenderStateCount; ++state) {
        kept.render_states[state] = render_state_now(device, kCaptureRenderStates[state]);
    }
    for (int state = 0; state < kCaptureStage0StateCount; ++state) {
        kept.stage0_states[state] = capture_stage_state_now(device, 0, kCaptureStage0States[state]);
    }
    for (int state = 0; state < kCaptureStage1StateCount; ++state) {
        kept.stage1_states[state] = capture_stage_state_now(device, 1, kCaptureStage1States[state]);
    }
    kept.stage0_transform_flags = capture_stage_state_now(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS);
    kept.texture0 = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
    kept.texture1 = cache_.texture_known[1] ? cache_.textures[1] : nullptr;
    kept.pixel_shader = 0;
    LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetPixelShader)(device, &kept.pixel_shader);
    kept.vertex_shader = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    if (!cache_.vertex_shader_known) {
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &kept.vertex_shader);
    }
}

// and put back after it, past the hooks
void capture_unkeep(IDirect3DDevice8* device, const CaptureKeptState& kept) {
    if (kept.pixel_shader) {
        LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, kept.pixel_shader);
    }
    if (kept.vertex_shader != kFanVertexFormat) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, kept.vertex_shader);
    }
    capture_stream_back(device);
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device,
        D3DTS_WORLD,
        cache_.transform_known[D3DTS_WORLD] ? reinterpret_cast<const D3DMATRIX*>(
            cache_.transforms[D3DTS_WORLD]) : capture_identity());
    for (int state = 0; state < kCaptureRenderStateCount; ++state) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, kCaptureRenderStates[state], kept.render_states[state]);
    }
    for (int state = 0; state < kCaptureStage0StateCount; ++state) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, 0, kCaptureStage0States[state], kept.stage0_states[state]);
    }
    for (int state = 0; state < kCaptureStage1StateCount; ++state) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, 1, kCaptureStage1States[state], kept.stage1_states[state]);
    }
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
        device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, kept.stage0_transform_flags);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, kept.texture0);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 1, kept.texture1);
}

// the states a fan drawn now would be drawn under, and the copy it would sample
CaptureBatchState capture_batch_state_now(IDirect3DDevice8* device) {
    CaptureBatchState state;
    for (int index = 0; index < kCaptureRenderStateCount; ++index) {
        state.render_states[index] = render_state_now(device, kCaptureRenderStates[index]);
    }
    for (int index = 0; index < kCaptureStage0StateCount; ++index) {
        state.stage0_states[index] = capture_stage_state_now(device, 0, kCaptureStage0States[index]);
    }
    for (int index = 0; index < kCaptureStage1StateCount; ++index) {
        state.stage1_states[index] = capture_stage_state_now(device, 1, kCaptureStage1States[index]);
    }
    state.texture = capture_region_wide_ ? capture_small_texture_ : capture_copy_texture_;
    return state;
}
}  // namespace
