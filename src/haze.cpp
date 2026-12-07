// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
#include "probe.h"
#include "skin.h"
#include "layer.h"
namespace {
// ---- the haze in one pass ---------------------------------------------------------------------------------------
// The client's DrawScreenDistortion draws a heat haze as a run of steps in one frame. A step copies the frame under the
// element into the client's 256 x 256 capture target (the capture quad), then blends a six-vertex fan that samples that
// copy onto the frame. A fire is 10 to 150 steps in a row with the same quad, the same fan, matrices and states; only
// the fan's centre alpha, the step's opacity, changes. The sharing skips the captures (one shared copy stands in) and
// the fan batch draws the fans in one draw. This pass draws a whole run as three draws, all where the run ends (the
// frame still stands as it did before the run, since every one of the run's captures and fans was held back):
//   P1 capture  one quad over all of C0 (512 x 256, with its own smaller copies) through src/haze_capture.psa:
//               the frame under the element as the client's capture copies it, carried out to the box's corners, and
//               how much of each texel the fan paints (the frame's depth texture against the fan's depth)
//   P2 fold     one quad over all of R (256 x 256) through src/haze.psa, which reads C0 and, for each pixel's own start
//               colour, the frame. A texel of R is a point of the fan in the client's own fan coordinates.
//   P3 fan      the run's fan once onto the frame with the client's coordinates, sampling R
// Both shaders read the constants haze_constants (src/haze_equation.cpp) makes for the run.
// A run's first step runs in the client and is seen here as its capture quad and its fan, which enters the fan batch as
// any fan does. A later step that would repeat the first but for its opacity never runs: the hook on the client's
// function (haze_step) counts the opacity and returns. While the fan batch is to draw the run, the hook adds that
// step's fan to the batch itself (haze_copy), so the batch draws exactly the fans the steps would have put there. A run
// that reaches haze_commit_ steps goes to the pass when the pass can draw it (haze_commit): from then on its skipped
// steps are only counted, and at its end its fans leave the batch and the three draws above are made. A run ends
// wherever the batch is drawn (haze_flush), at a capture or a fan that is not the run's next step, and at the frame's
// end.

#include "haze_ps.h"
#include "haze_capture_ps.h"

int haze_on_ = 1;  // `fx haze on|off`: off takes the hook away, and every step runs
int haze_commit_ = 10;  // a run of this many steps goes to the pass; a shorter one is drawn by the fan batch
int haze_copies_ = 1;  // C0 keeps its own smaller copies (0: it has its top level only, and every read is of that)

// The pass's device objects: its two shaders, made at the first frame after the start (haze_layer_check), and C0 and R,
// made by the first run that needs them and given back after a frame no run used. A refusal is kept until the device is
// reset, so it is not asked for again every frame (a newer DXVK refuses ps_3_0 for a Direct3D 8 game: there the pass is
// unavailable).
IDirect3DDevice8* haze_device_ = nullptr;  // the device the shaders belong to
DWORD haze_pixel_shader_ = 0;  // P2's (src/haze.psa)
DWORD haze_capture_pixel_shader_ = 0;  // P1's (src/haze_capture.psa)
bool haze_failed_ = false;
// C0: the capture
IDirect3DTexture8* haze_c0_texture_ = nullptr;
IDirect3DSurface8* haze_c0_surface_ = nullptr;
// R: the folded haze the fan samples
IDirect3DTexture8* haze_r_texture_ = nullptr;
IDirect3DSurface8* haze_r_surface_ = nullptr;
bool haze_used_ = false;  // the pass took a run this frame: C0 and R are in use

volatile LONG haze_layer_answer_ = kHazeLayerNotAsked;

// What a step's capture quad and fan are made from besides the device's own state, read as the client's function reads
// it (kHazeCode): two calls with the same values copy the same part of the frame and draw the same fan but for its
// opacity.
struct HazeInputs {
    float matrix[kMatrixFloats];  // the element's matrix (+0xa0) after its CalcMatrix
    float shift;  // the fan's shift (+0x194)
    float view[kMatrixFloats];  // the effect world's view matrix (+0xb10)
    float half[2];  // half its viewport (+0xdc0, +0xdc4)
    int target[2];  // the current target's width and height (its slot's +8, +0xc)
    DWORD rgb;  // the element's colour without its alpha
};

// how the client's capture samples the frame: the four stage states kept of it, at these positions
enum HazeSample {
    kHazeSampleAddressU = 0,
    kHazeSampleAddressV = 1,
    kHazeSampleMinFilter = 2,
    kHazeSampleMagFilter = 3,
    kHazeSampleStates = 4
};
// The run being followed. There is one at a time; C0 and R serve the next run once it has ended.
struct HazeState {
    bool open;  // the run takes steps
    bool next;  // the capture just skipped is the run's, so the fan that follows is its next step
    bool taken;  // the pass draws the run (haze_commit)
    bool declined;  // the pass was asked and cannot draw it: the fan batch does
    bool first;  // the first step has just been taken; the hook has yet to keep what it was made from
    bool skip;  // the run's later steps need not run in the client: `inputs` holds the first step's
    HazeInputs inputs;
    void* element;  // the element of the last call the hook saw (run or no run)
    int fans;  // the run's steps that ran in the client, and
    int copies;  // its skipped steps whose fans the hook added: together they are the fan batch's tail
    std::size_t batch_start;  // the fan of the batch they begin at
    CaptureFanVertex pass_fan[kFanVertices];  // P3's fan
    // the capture quad and the first fan as the client locked them, to compare the steps with
    std::uint8_t quad[kQuadLockBytes];
    std::uint8_t fan[kFanLockBytes];
    CaptureBatchState first_fan_states;  // the states the first fan was drawn under
    DWORD sample[kHazeSampleStates];  // see HazeSample
    DWORD zbias;  // the depth bias the first fan was drawn under
    IDirect3DSurface8* frame;  // the client's target the first fan was drawn on (compared, not held)
    IDirect3DSurface8* target;  // that target and its depth surface, held from haze_commit until the run ends
    IDirect3DSurface8* depth_stencil;
    HazeRun run;
};
HazeState haze_;

// a texture and its level given back and forgotten
void haze_free(IDirect3DTexture8*& texture, IDirect3DSurface8*& surface) {
    if (surface) {
        surface->Release();
    }
    if (texture) {
        texture->Release();
    }
    surface = nullptr;
    texture = nullptr;
}

// C0 and R given back
void haze_targets_free() {
    haze_free(haze_c0_texture_, haze_c0_surface_);
    haze_free(haze_r_texture_, haze_r_surface_);
}

// the pass's targets: C0 512 x 256 (P2 reads its left 256), R 256 x 256
constexpr UINT kHazeTargetHeight = 256;
constexpr UINT kHazeCaptureWidth = 512;
constexpr UINT kHazeFoldWidth = 256;
// the shaders' own constants that repeat these and the equation's, checked against them (generated with the shaders)
#include "haze_ps_agrees.h"
#include "haze_capture_ps_agrees.h"
// A render-target texture (the pass's and the sharing's copies) and its top level; on failure both are null. Levels 0
// with D3DUSAGE_AUTOGENMIPMAP (0x400, a Direct3D 9 usage the layer hands through) makes a texture that keeps its own
// smaller copies.
bool haze_target(
    IDirect3DDevice8* device,
    UINT width,
    UINT height,
    UINT levels,
    DWORD usage,
    IDirect3DTexture8*& texture,
    IDirect3DSurface8*& surface) {
    if (
        SUCCEEDED(device->CreateTexture(width, height, levels, usage, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture))
            && texture
            && SUCCEEDED(texture->GetSurfaceLevel(0, &surface))
            && surface) {
        return true;
    }
    haze_free(texture, surface);
    return false;
}

// the pass's two shaders given back
void haze_shaders_free() {
    if (haze_pixel_shader_ && haze_device_) {
        haze_device_->DeletePixelShader(haze_pixel_shader_);
    }
    if (haze_capture_pixel_shader_ && haze_device_) {
        haze_device_->DeletePixelShader(haze_capture_pixel_shader_);
    }
    haze_pixel_shader_ = haze_capture_pixel_shader_ = 0;
}

// The pass's two pixel shaders, made once. False when the device refused them, now or before.
bool haze_shaders(IDirect3DDevice8* device) {
    if (haze_pixel_shader_) {
        return true;
    }
    if (haze_failed_) {
        return false;
    }
    haze_device_ = device;
    if (
        FAILED(device->CreatePixelShader(kHazePs, &haze_pixel_shader_))
            || !haze_pixel_shader_
            || FAILED(device->CreatePixelShader(kHazeCapturePs, &haze_capture_pixel_shader_))
            || !haze_capture_pixel_shader_) {
        haze_shaders_free();
        haze_failed_ = true;
        engine_failure(kFailureGraphics, "haze shaders");
        return false;
    }
    return true;
}

// Once a load: whether the Direct3D layer makes the pass's two shaders and a depth texture of the effects layer's
// format (share.h says which layers refuse); the answer is kept for the Lua.
void haze_layer_check(IDirect3DDevice8* device) {
    if (haze_layer_answer_ != kHazeLayerNotAsked) {
        return;
    }
    const bool supported = haze_shaders(device) && depth_format_accepted(device);
    InterlockedExchange(&haze_layer_answer_, supported ? kHazeLayerSupported : kHazeLayerRefused);
}

// The pass's shaders and its two targets, made by the first run that needs them. False when the device refused any
// of them, now or before.
bool haze_resources(IDirect3DDevice8* device) {
    if (haze_failed_ || !haze_shaders(device)) {
        return false;
    }
    if (haze_r_texture_) {
        return true;
    }
    const DWORD kAutoMipmap = 0x400;
    constexpr UINT kHazeEveryLevel = 0;  // levels 0: the texture keeps every smaller copy
    constexpr UINT kHazeTopLevel = 1;
    if (
        !haze_target(
            device,
            kHazeCaptureWidth,
            kHazeTargetHeight,
            haze_copies_ ? kHazeEveryLevel : kHazeTopLevel,
            D3DUSAGE_RENDERTARGET | (haze_copies_ ? kAutoMipmap : 0),
            haze_c0_texture_,
            haze_c0_surface_)
            || !haze_target(
                device,
                kHazeFoldWidth,
                kHazeTargetHeight,
                kHazeTopLevel,
                D3DUSAGE_RENDERTARGET,
                haze_r_texture_,
                haze_r_surface_)) {
        haze_targets_free();
        haze_failed_ = true;
        engine_failure(kFailureGraphics, "haze targets");
        return false;
    }
    LAGB_DEBUG_ONLY(debug_haze_made());
    return true;
}

// the run's hold on the frame's surfaces given up
void haze_drop() {
    if (haze_.target) {
        haze_.target->Release();
    }
    if (haze_.depth_stencil) {
        haze_.depth_stencil->Release();
    }
    haze_.target = nullptr;
    haze_.depth_stencil = nullptr;
}

// Two capture quads (four 28-byte vertices: x, y, z, rhw, colour, u, v) are the same capture when every vertex has the
// same position and coordinates. The client never writes the colour field, so it is left out.
constexpr std::size_t kHazePairBytes = 2 * sizeof(float);  // a vertex's x and y, or its u and v, side by side
bool haze_same_quad(const std::uint8_t* first, const std::uint8_t* second) {
    for (int corner = 0; corner < kCaptureQuadVertices; ++corner) {
        const std::uint8_t* first_vertex = first + corner * kQuadVertexBytes;
        const std::uint8_t* second_vertex = second + corner * kQuadVertexBytes;
        if (
            std::memcmp(first_vertex, second_vertex, kQuadVertexColour)
                || std::memcmp(first_vertex + kQuadVertexU, second_vertex + kQuadVertexU, kHazePairBytes)) {
            return false;
        }
    }
    return true;
}

// Two fans (six 24-byte vertices: x, y, z, colour, u, v) are the same step but for the centre's alpha, byte 15 (a
// colour is stored B, G, R, A): the step's opacity.
bool haze_same_fan(const std::uint8_t* first, const std::uint8_t* second) {
    return !std::memcmp(first, second, kFanCentreAlphaByte)
        && !std::memcmp(
            first + kFanCentreAlphaByte + 1, second + kFanCentreAlphaByte + 1, kFanLockBytes - kFanCentreAlphaByte - 1);
}

// A transform as the device holds it: the cache when it knows it, the device otherwise.
void haze_matrix(IDirect3DDevice8* device, D3DTRANSFORMSTATETYPE type, float* matrix) {
    if (cache_.transform_known[type]) {
        std::memcpy(matrix, cache_.transforms[type], sizeof(D3DMATRIX));
    } else {
        LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(device, type, reinterpret_cast<D3DMATRIX*>(matrix));
    }
}

// one of the first fan's render states (kept in kCaptureRenderStates order)
DWORD haze_fan_render_state(D3DRENDERSTATETYPE type) {
    for (int state = 0; state < kCaptureRenderStateCount; ++state) {
        if (kCaptureRenderStates[state] == type) {
            return haze_.first_fan_states.render_states[state];
        }
    }
    return 0;
}

// The run's capture quad read as a map from capture position to frame coordinates (capture_quad_fit).
bool haze_map() {
    HazeRun& run = haze_.run;
    return capture_quad_fit(
        haze_.quad, &run.capture_u_scale, &run.capture_u_offset, &run.capture_v_scale, &run.capture_v_offset);
}

// The capture quad just skipped opens a run when the pass is on, the fans will be batched, and the capture is of a
// region of the frame (a whole-frame capture belongs to another effect), drawn in the client's capture vertex format.
// Nothing is drawn or made: the quad, and how the client's capture samples the frame, are kept.
void haze_open(IDirect3DDevice8* device) {
    if (!haze_on_ || !lagb_capshare || !lagb_capshare_batch) {
        return;
    }
    if (
        capture_quad_whole_
            || !capture_frame_target_
            || !cache_.vertex_shader_known
            || cache_.vertex_shader != kQuadVertexFormat) {
        return;
    }
    static const D3DTEXTURESTAGESTATETYPE kSampleStates[kHazeSampleStates] = {
        D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MINFILTER, D3DTSS_MAGFILTER
    };
    for (int state = 0; state < kHazeSampleStates; ++state) {
        haze_.sample[state] = capture_stage_state_now(device, 0, kSampleStates[state]);
    }
    std::memcpy(haze_.quad, capture_quad_bytes_, kQuadLockBytes);
    haze_.open = true;
    haze_.next = true;
    haze_.taken = haze_.declined = haze_.first = haze_.skip = false;
    haze_.fans = haze_.copies = 0;
    HazeRun& run = haze_.run;
    run.steps = 0;
    run.opacity_sum =
        run.opacity_square_sum = run.opacity_cube_sum = run.opacity_fourth_power_sum = run.clamped_opacity_sum = 0;
    run.opacity_max = 0;
}

// The viewport and the view and projection matrices as the device holds them.
void haze_view_now(IDirect3DDevice8* device, D3DVIEWPORT8& viewport, float* view, float* projection) {
    viewport = {};
    LAGB_ORIGINAL(GetViewportFn, kDeviceSlotGetViewport)(device, &viewport);
    haze_matrix(device, D3DTS_VIEW, view);
    haze_matrix(device, D3DTS_PROJECTION, projection);
}

// The run's first step: its fan, and the states, matrices, viewport and target it was drawn under, become the run's.
void haze_first_step(IDirect3DDevice8* device, const CaptureBatchState& state) {
    HazeRun& run = haze_.run;
    std::memcpy(haze_.fan, capture_fan_bytes_, kFanLockBytes);
    // capture_fan_take has checked that the cache knows it
    std::memcpy(run.world, cache_.transforms[D3DTS_WORLD], sizeof(D3DMATRIX));
    haze_view_now(device, run.viewport, run.view, run.projection);
    haze_.first_fan_states = state;
    haze_.zbias = render_state_now(device, D3DRS_ZBIAS);
    haze_.frame = layer_client_target();
    haze_.batch_start = capture_batch_.count();
    haze_.first = true;
}

// The device as the run's first fan was drawn on it: the frame untouched since, and the same target, states, viewport
// and matrices.
bool haze_same_device(IDirect3DDevice8* device, const CaptureBatchState& state) {
    const HazeRun& run = haze_.run;
    D3DVIEWPORT8 viewport;
    float view[kMatrixFloats];
    float projection[kMatrixFloats];
    haze_view_now(device, viewport, view, projection);
    return capture_valid_
        && layer_client_target() == haze_.frame
        && cache_.transform_known[D3DTS_WORLD]
        && !std::memcmp(&state, &haze_.first_fan_states, sizeof(state))
        && !std::memcmp(cache_.transforms[D3DTS_WORLD], run.world, sizeof(D3DMATRIX))
        && !std::memcmp(view, run.view, sizeof(D3DMATRIX))
        && !std::memcmp(projection, run.projection, sizeof(D3DMATRIX))
        && !std::memcmp(&viewport, &run.viewport, sizeof(viewport));
}

// a step's opacity from its centre alpha A: op = 4 x (128 / 255) x (A / 255) (HazeRun's sums, src/haze_equation.cpp)
constexpr float kHazeStepOpacityGain = 4.0f * (128.0f / 255.0f);
constexpr float kHazeAlphaMax = 255.0f;
constexpr DWORD kColourRgbMask = 0x00FFFFFF;  // a colour without its alpha
constexpr unsigned kColourAlphaShift = 24;
// A step joins the run: its opacity, from the fan centre's alpha, goes into the run's sums.
void haze_count(std::uint8_t alpha) {
    HazeRun& run = haze_.run;
    const float opacity = kHazeStepOpacityGain * (static_cast<float>(alpha) / kHazeAlphaMax);
    run.clamped_opacity_sum += opacity < 1.0f ? opacity : 1.0f;
    ++run.steps;
    run.opacity_sum += opacity;
    run.opacity_square_sum += opacity * opacity;
    run.opacity_cube_sum += opacity * opacity * opacity;
    run.opacity_fourth_power_sum += opacity * opacity * opacity * opacity;
    if (opacity > run.opacity_max) {
        run.opacity_max = opacity;
    }
}

constexpr float kHazeCameraPlaneEpsilon = 1e-6f;  // a clip w under this: behind the camera
constexpr DWORD kHazePassFanColour = 0xFFFFFFFF;  // P3's vertices are white and opaque: R alone colours the fan
// P3's fan: the run's fan with the client's own coordinates (a texel of R is a point of the fan). Each vertex is also
// projected onto the frame (its matrices and viewport): the run keeps where it lands, for the constants. False when a
// vertex lies behind the camera or the frame is unknown.
bool haze_fan_coordinates(CaptureFanVertex* fan) {
    HazeRun& run = haze_.run;
    if (!run.frame_width || !run.frame_height) {
        return false;
    }
    float world_view[kMatrixFloats];
    float world_view_projection[kMatrixFloats];
    skin_matrix_multiply(run.world, run.view, world_view);
    skin_matrix_multiply(world_view, run.projection, world_view_projection);
    for (int vertex = 0; vertex < kFanVertices; ++vertex) {
        const float* position = run.fan_positions[vertex];
        // the position (x, y, z, 1) through the matrix: clip x, y, z and w are its four columns
        const float clip_x = position[0] * world_view_projection[0 * kMatrixSide + 0]
            + position[1] * world_view_projection[1 * kMatrixSide + 0]
            + position[2] * world_view_projection[2 * kMatrixSide + 0]
            + world_view_projection[3 * kMatrixSide + 0];
        const float clip_y = position[0] * world_view_projection[0 * kMatrixSide + 1]
            + position[1] * world_view_projection[1 * kMatrixSide + 1]
            + position[2] * world_view_projection[2 * kMatrixSide + 1]
            + world_view_projection[3 * kMatrixSide + 1];
        const float clip_z = position[0] * world_view_projection[0 * kMatrixSide + 2]
            + position[1] * world_view_projection[1 * kMatrixSide + 2]
            + position[2] * world_view_projection[2 * kMatrixSide + 2]
            + world_view_projection[3 * kMatrixSide + 2];
        const float clip_w = position[0] * world_view_projection[0 * kMatrixSide + 3]
            + position[1] * world_view_projection[1 * kMatrixSide + 3]
            + position[2] * world_view_projection[2 * kMatrixSide + 3]
            + world_view_projection[3 * kMatrixSide + 3];
        if (clip_w < kHazeCameraPlaneEpsilon) {
            return false;
        }
        // clip space's -1 to 1 onto the viewport, y downwards
        const float screen_x = static_cast<float>(run.viewport.X)
            + (1.0f + clip_x / clip_w) * 0.5f * static_cast<float>(run.viewport.Width);
        const float screen_y = static_cast<float>(run.viewport.Y)
            + (1.0f - clip_y / clip_w) * 0.5f * static_cast<float>(run.viewport.Height);
        run.fan_screen[vertex][0] = screen_x;
        run.fan_screen[vertex][1] = screen_y;
        run.fan_screen[vertex][2] = run.viewport.MinZ + (clip_z / clip_w) * (run.viewport.MaxZ - run.viewport.MinZ);
        fan[vertex] = {
            position[0], position[1], position[2], kHazePassFanColour, run.fan_uv[vertex][0], run.fan_uv[vertex][1]
        };
    }
    return true;
}

constexpr DWORD kHazeConstantRegister = 20;  // c20: the first of haze_constants' rows, which both shaders read
// a stage state the pass sets, from its tables
struct HazeStageState {
    DWORD stage;
    D3DTEXTURESTAGESTATETYPE type;
    DWORD value;
};

// P1: the capture over all of C0, with no depth buffer bound so that the frame's depth texture can be read
void haze_capture_pass(
    IDirect3DDevice8* device, const TexturedVertex* quad, const float (*constants)[kFloatsPerConstant], int count) {
    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, haze_c0_surface_, nullptr);
    const D3DVIEWPORT8 c0_viewport = { 0, 0, kHazeCaptureWidth, kHazeTargetHeight, 0.0f, 1.0f };
    LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &c0_viewport);
    const DWORD render_states[][2] = {
        { D3DRS_ZENABLE, FALSE },
        { D3DRS_ZWRITEENABLE, FALSE },
        { D3DRS_ALPHABLENDENABLE, FALSE },
        { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_STENCILENABLE, FALSE },
        { D3DRS_CULLMODE, D3DCULL_NONE },
        { D3DRS_FOGENABLE, FALSE },
        {
            D3DRS_COLORWRITEENABLE,
            D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA
        },
        { D3DRS_WRAP0, 0 }
    };
    for (const auto& state : render_states) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, static_cast<D3DRENDERSTATETYPE>(state[0]), state[1]);
    }
    // the frame as the client's capture samples it; the frame's depth point by point
    const HazeStageState stage_states[] = {
        { 0, D3DTSS_TEXCOORDINDEX, 0 },
        { 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE },
        { 0, D3DTSS_ADDRESSU, haze_.sample[kHazeSampleAddressU] },
        { 0, D3DTSS_ADDRESSV, haze_.sample[kHazeSampleAddressV] },
        { 0, D3DTSS_MINFILTER, haze_.sample[kHazeSampleMinFilter] },
        { 0, D3DTSS_MAGFILTER, haze_.sample[kHazeSampleMagFilter] },
        { 0, D3DTSS_MIPFILTER, D3DTEXF_NONE },
        { 1, D3DTSS_MINFILTER, D3DTEXF_POINT },
        { 1, D3DTSS_MAGFILTER, D3DTEXF_POINT },
        { 1, D3DTSS_MIPFILTER, D3DTEXF_NONE },
        { 1, D3DTSS_ADDRESSU, D3DTADDRESS_MIRROR },
        { 1, D3DTSS_ADDRESSV, D3DTADDRESS_MIRROR }
    };
    for (const HazeStageState& state : stage_states) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, state.stage, state.type, state.value);
    }
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, capture_frame_texture_);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 1, layer_depth_texture());
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, D3DFVF_XYZRHW | D3DFVF_TEX1);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, haze_capture_pixel_shader_);
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(
        device, kHazeConstantRegister, constants, static_cast<DWORD>(count));
    LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
        device, D3DPT_TRIANGLESTRIP, kCaptureQuadTriangles, quad, sizeof(TexturedVertex));
}

// P2: the fold over all of R, reading C0 and its smaller copies
void haze_fold_pass(IDirect3DDevice8* device, const TexturedVertex* quad) {
    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, haze_r_surface_, nullptr);
    const D3DVIEWPORT8 r_viewport = { 0, 0, kHazeFoldWidth, kHazeTargetHeight, 0.0f, 1.0f };
    LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &r_viewport);
    // C0 with its smaller copies; the frame as the client's capture samples it
    const HazeStageState stage_states[] = {
        { 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP },
        { 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP },
        { 0, D3DTSS_MINFILTER, D3DTEXF_LINEAR },
        { 0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR },
        { 0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR },
        { 1, D3DTSS_ADDRESSU, haze_.sample[kHazeSampleAddressU] },
        { 1, D3DTSS_ADDRESSV, haze_.sample[kHazeSampleAddressV] },
        { 1, D3DTSS_MINFILTER, haze_.sample[kHazeSampleMinFilter] },
        { 1, D3DTSS_MAGFILTER, haze_.sample[kHazeSampleMagFilter] }
    };
    for (const HazeStageState& state : stage_states) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, state.stage, state.type, state.value);
    }
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, haze_c0_texture_);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 1, capture_frame_texture_);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, haze_pixel_shader_);
    // the viewport keeps the left 256 texels of the quad
    LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
        device, D3DPT_TRIANGLESTRIP, kCaptureQuadTriangles, quad, sizeof(TexturedVertex));
}

// P3: the fan once onto the frame, under its own matrices, viewport, depth test and depth bias, R blended over the
// frame by R's alpha. Stage 0 keeps the fold's coordinate set, transform flags, linear filtering and clamped
// addressing.
void haze_fan_pass(IDirect3DDevice8* device, const CaptureFanVertex* fan) {
    const HazeRun& run = haze_.run;
    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, haze_.target, haze_.depth_stencil);
    LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &run.viewport);
    const DWORD render_states[][2] = {
        { D3DRS_ALPHABLENDENABLE, TRUE },
        { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA },
        { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA },
        { D3DRS_BLENDOP, D3DBLENDOP_ADD },
        { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_ZWRITEENABLE, FALSE },
        { D3DRS_LIGHTING, FALSE },
        { D3DRS_FOGENABLE, FALSE },
        { D3DRS_ZENABLE, run.zenable },
        { D3DRS_ZFUNC, run.zfunc },
        { D3DRS_CULLMODE, haze_fan_render_state(D3DRS_CULLMODE) },
        { D3DRS_STENCILENABLE, haze_fan_render_state(D3DRS_STENCILENABLE) },
        { D3DRS_COLORWRITEENABLE, haze_fan_render_state(D3DRS_COLORWRITEENABLE) },
        { D3DRS_ZBIAS, haze_.zbias }
    };
    for (const auto& state : render_states) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, static_cast<D3DRENDERSTATETYPE>(state[0]), state[1]);
    }
    const HazeStageState stage_states[] = {
        { 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 },
        { 0, D3DTSS_COLORARG1, D3DTA_TEXTURE },
        { 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 },
        { 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE },
        { 0, D3DTSS_RESULTARG, D3DTA_CURRENT },
        { 0, D3DTSS_MIPFILTER, D3DTEXF_NONE },
        { 1, D3DTSS_COLOROP, D3DTOP_DISABLE },
        { 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE }
    };
    for (const HazeStageState& state : stage_states) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, state.stage, state.type, state.value);
    }
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, haze_r_texture_);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 1, nullptr);
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, D3DTS_WORLD, reinterpret_cast<const D3DMATRIX*>(run.world));
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(run.view));
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(run.projection));
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, kFanVertexFormat);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, 0);
    LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
        device, D3DPT_TRIANGLEFAN, kFanTriangles, fan, sizeof(CaptureFanVertex));
}

// P1, P2 and P3. Every state they set goes to the device past the hooks and is put back after them: the fan batch's
// states by capture_keep and capture_unkeep, and here the rest (stage 1's sampling, texture wrapping, the view and
// projection, the target and viewport), so the state cache stays true. The fold's constants (c20 on) are not put back:
// nothing else reads a pixel shader register above c7.
void haze_draw(
    IDirect3DDevice8* device, const CaptureFanVertex* fan, const float (*constants)[kFloatsPerConstant], int count) {
    constexpr int kStage1StateCount = 5;  // stage 1's sampling, which capture_keep does not keep
    static const D3DTEXTURESTAGESTATETYPE kStage1States[kStage1StateCount] = {
        D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_MIPFILTER, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV
    };
    layer_close(device);  // the effects layer's target off: the device holds the client's target and states
    CaptureKeptState kept;
    capture_keep(device, kept);
    DWORD kept_stage1[kStage1StateCount];
    for (int state = 0; state < kStage1StateCount; ++state) {
        kept_stage1[state] = capture_stage_state_now(device, 1, kStage1States[state]);
    }
    const DWORD kept_wrap0 = render_state_now(device, D3DRS_WRAP0);
    const DWORD kept_zbias = render_state_now(device, D3DRS_ZBIAS);
    float kept_view[kMatrixFloats];
    float kept_projection[kMatrixFloats];
    haze_matrix(device, D3DTS_VIEW, kept_view);
    haze_matrix(device, D3DTS_PROJECTION, kept_projection);
    IDirect3DSurface8* target = nullptr;
    IDirect3DSurface8* depth = nullptr;
    device->GetRenderTarget(&target);
    device->GetDepthStencilSurface(&depth);
    D3DVIEWPORT8 kept_viewport = {};
    LAGB_ORIGINAL(GetViewportFn, kDeviceSlotGetViewport)(device, &kept_viewport);

    // each texel's centre gets its own position as its coordinates (a quad over all of C0, from half a texel before
    // its first texel's centre to half a texel before its far edge); P2 draws the left 256 of it
    constexpr float kQuadStart = -0.5f;
    constexpr float kQuadRight = static_cast<float>(kHazeCaptureWidth) - 0.5f;
    constexpr float kQuadBottom = static_cast<float>(kHazeTargetHeight) - 0.5f;
    const TexturedVertex quad[kCaptureQuadVertices] = {
        { kQuadStart, kQuadStart, 0.0f, 1.0f, kQuadStart, kQuadStart },
        { kQuadRight, kQuadStart, 0.0f, 1.0f, kQuadRight, kQuadStart },
        { kQuadStart, kQuadBottom, 0.0f, 1.0f, kQuadStart, kQuadBottom },
        { kQuadRight, kQuadBottom, 0.0f, 1.0f, kQuadRight, kQuadBottom }
    };
    haze_capture_pass(device, quad, constants, count);
    haze_fold_pass(device, quad);
    haze_fan_pass(device, fan);
    // the client's target, viewport and states back
    if (target != haze_.target || depth != haze_.depth_stencil) {
        LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, target, depth);
    }
    LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &kept_viewport);
    if (target) {
        target->Release();
    }
    if (depth) {
        depth->Release();
    }
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(kept_view));
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(kept_projection));
    for (int state = 0; state < kStage1StateCount; ++state) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, 1, kStage1States[state], kept_stage1[state]);
    }
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_WRAP0, kept_wrap0);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_ZBIAS, kept_zbias);
    capture_unkeep(device, kept);
}

// The run has reached haze_commit_ steps: the pass takes it when it can draw it (the effects layer's depth texture, the
// pass's shaders and targets, a capture with a map, a fan the equation covers). Asked once for a run, while the device
// stands as the run's first fan was drawn on it. The frame's surfaces are held for P3 from here.
bool haze_commit(IDirect3DDevice8* device) {
    haze_.declined = true;
    HazeRun& run = haze_.run;
    for (int corner = 0; corner < kCaptureQuadVertices; ++corner) {
        const std::uint8_t* vertex = haze_.quad + corner * kQuadVertexBytes;
        std::memcpy(&run.quad[corner][0], vertex, kHazePairBytes);  // x, y
        std::memcpy(&run.quad[corner][2], vertex + kQuadVertexU, kHazePairBytes);  // u, v
    }
    // the effects layer's depth texture, asked for only while the pass can still run: on a layer that refused its
    // shaders or the texture's format, or after its targets failed, it would be made for a pass that cannot draw, or
    // layer_depth_texture_make would fail and set its error
    if (!haze_failed_ && haze_layer_answer_ == kHazeLayerSupported) {
        layer_depth_texture_request();
    }
    if (
        lagb_layer_mode != kLayerModeDepthTested
            || !layer_depth_texture()
            || !haze_map()
            || !haze_resources(device)) {
        return false;
    }
    for (int fan_vertex = 0; fan_vertex < kFanVertices; ++fan_vertex) {
        const std::uint8_t* vertex = haze_.fan + fan_vertex * kFanVertexBytes;
        std::memcpy(run.fan_positions[fan_vertex], vertex, sizeof(run.fan_positions[fan_vertex]));
        std::memcpy(&run.fan_color[fan_vertex], vertex + kFanVertexColour, sizeof(run.fan_color[fan_vertex]));
        std::memcpy(run.fan_uv[fan_vertex], vertex + kFanVertexUv, sizeof(run.fan_uv[fan_vertex]));
    }
    run.zenable = haze_fan_render_state(D3DRS_ZENABLE);
    run.zfunc = haze_fan_render_state(D3DRS_ZFUNC);
    run.alphablendenable = haze_fan_render_state(D3DRS_ALPHABLENDENABLE);
    run.srcblend = haze_fan_render_state(D3DRS_SRCBLEND);
    run.destblend = haze_fan_render_state(D3DRS_DESTBLEND);
    run.blendop = haze_fan_render_state(D3DRS_BLENDOP);
    layer_close(device);  // the effects layer's target off: the device holds the client's target
    device->GetRenderTarget(&haze_.target);
    device->GetDepthStencilSurface(&haze_.depth_stencil);
    D3DSURFACE_DESC frame = {};
    if (haze_.target) {
        haze_.target->GetDesc(&frame);
    }
    run.frame_width = frame.Width;
    run.frame_height = frame.Height;
    float constants[kHazeConstantRows][kFloatsPerConstant];
    int count = 0;
    if (
        haze_.target != haze_.frame
            || !haze_fan_coordinates(haze_.pass_fan)
            || !haze_constants(run, constants, &count)
            || count < 0
            || count > kHazeConstantRows) {
        haze_drop();
        return false;
    }
    haze_.declined = false;
    haze_.taken = true;
    haze_used_ = true;
    return true;
}

// The run's first fan once more, as capture_fan_take put it into the batch, with another step's opacity (the centre is
// the first vertex of each of the fan's four triangles).
void haze_fan_again(CaptureFanVertex* destination, std::uint8_t alpha) {
    std::memcpy(destination, capture_batch_[haze_.batch_start].vertices, kFanBatchVertices * sizeof(CaptureFanVertex));
    for (int centre = 0; centre < kFanBatchVertices; centre += kVerticesPerTriangle) {
        destination[centre].colour = (destination[centre].colour & kColourRgbMask) | (
            static_cast<DWORD>(alpha) << kColourAlphaShift);
    }
}

// A skipped step of a run the fan batch draws: its fan goes into the batch as the step would have put it there. False
// when no memory can be had for one more fan: the step then runs in the client.
bool haze_copy(std::uint8_t alpha) {
    CaptureBatchFan* fan = capture_batch_.push();
    if (!fan) {
        return false;
    }
    haze_fan_again(fan->vertices, alpha);
    capture_batch_used_ = true;
    ++haze_.copies;
    ++lagb_capshare_stats[kCaptureFansBatched];
    return true;
}

// the batch's first fans drawn and the batch emptied (capture_fans.cpp)
void capture_batch_draw(IDirect3DDevice8* device, std::size_t fans);

// The run ends. A run the pass took leaves the fan batch (its fans, the client's and the hook's, are the batch's tail)
// and is drawn here, after the fans batched before it; any other run stays in the batch, which draws it.
// A taken run whose every step was fully transparent draws nothing, as its fans would have. After the pass has drawn,
// the shared copy of the frame no longer shows the frame: it is made again before anything is drawn from it
// (capture_fresh).
void haze_end(IDirect3DDevice8* device) {
    if (!haze_.open) {
        return;
    }
    haze_.open = false;
    const HazeRun& run = haze_.run;
    float constants[kHazeConstantRows][kFloatsPerConstant] = {};
    int count = 0;
    const bool pass_draws = haze_.taken
        && capture_batch_.count() == haze_.batch_start + haze_.fans + haze_.copies
        && haze_constants(run, constants, &count);
    LAGB_DEBUG_ONLY(debug_haze_run(pass_draws, run.steps, haze_.fans));
    if (pass_draws) {
        // the run's fans leave the batch, the pass draws the run: the fans batched before it go onto the frame first
        capture_batch_draw(device, haze_.batch_start);
        LAGB_DEBUG_ONLY(debug_haze_need(run.steps, constants[8][2], constants[8][3]));
        LAGB_DEBUG_ONLY(debug_pass_time(true));
        if (run.opacity_max > 0.0f) {
            haze_draw(device, haze_.pass_fan, constants, count);
            capture_stale_ = true;
        }
        LAGB_DEBUG_ONLY(debug_haze_drawn(device, constants, count));
        LAGB_DEBUG_ONLY(debug_pass_time(false));
    }
    haze_drop();
}

// ---- the hooks: where the capture-sharing code hands the pass its moments ----
// The client's switch to its capture target, with the frame still bound: a capture that cannot be the run's next step
// (the copy no longer stands, the last lock is no quad, or it is another quad) ends the run here.
void haze_switch(IDirect3DDevice8* device) {
    if (
        haze_.open
            && !(
                capture_valid_
                    && capture_lock_size_ == kQuadLockBytes
                    && haze_same_quad(haze_.quad, capture_quad_bytes_))) {
        haze_end(device);
    }
}

// The capture quad the sharing skips (capture_quad_draw). With a run open it is that run's next capture, or another one
// whose fan then ends the run; with none, it may open a run.
void haze_quad(IDirect3DDevice8* device) {
    if (haze_.open) {
        haze_.next = haze_same_quad(haze_.quad, capture_quad_bytes_);
    } else {
        haze_open(device);
    }
}

// A fan entering the batch (capture_fan_take, after the batch's own flush and before the fan is added). It is the run's
// next step when it follows the run's capture on the same frame with nothing changed but the centre's alpha: its
// opacity is counted. Any other fan ends the run before it is added.
void haze_fan(IDirect3DDevice8* device, const CaptureBatchState& state) {
    if (!haze_.open) {
        return;
    }
    HazeRun& run = haze_.run;
    const bool first = run.steps == 0;
    bool step = haze_.next;
    haze_.next = false;
    if (step && first) {
        step = capture_valid_ && layer_client_target() == capture_frame_target_;
    } else if (step) {
        step = haze_same_fan(haze_.fan, capture_fan_bytes_) && haze_same_device(device, state);
    }
    if (!step) {
        haze_end(device);
        return;
    }
    if (first) {
        haze_first_step(device, state);
    }
    haze_count(capture_fan_bytes_[kFanCentreAlphaByte]);  // byte 15: the centre's alpha
    ++haze_.fans;
    if (!haze_.taken && !haze_.declined && run.steps >= haze_commit_) {
        haze_commit(device);
    }
}

// The fan batch is about to be drawn (capture_batch_flush): a run with fans in it ends first. A run with none is not in
// it.
void haze_flush(IDirect3DDevice8* device) {
    if (haze_.open && haze_.run.steps) {
        haze_end(device);
    }
}

// The frame's end (h_Present, after the batch's last draw): no run crosses it. C0 and R go back at the end of the first
// frame in which the pass took no run, and the fan batch's memory at the end of the first frame that batched no fan:
// their use is over.
void haze_frame_end(IDirect3DDevice8* device) {
    haze_end(device);
    haze_.element = nullptr;
    if (!haze_used_) {
        haze_targets_free();
    }
    haze_used_ = false;
    if (capture_batch_used_) {
        capture_batch_held_ = true;
    } else if (capture_batch_held_) {
        capture_batch_.release();
        capture_batch_held_ = false;
    }
    capture_batch_used_ = false;
}

// ---- the client's haze function (YmElem::DrawScreenDistortion), hooked at its entry (sh_haze_hook, haze_hook.cpp) ---
// The function's instructions this file relies on, at their places from the function's start (?? is an address the
// client's loader fills in): they name every offset haze_inputs reads. A client whose function reads differently is not
// hooked; its hazes run every step.
struct HazeCode {
    int at;
    const char* bytes;
};
const HazeCode kHazeCode[] = {
    // half the effect world's viewport (+0xdc4, +0xdc0); CalcMatrix(element); the matrix pool; the effect world's view
    // matrix (+0xb10) and the element's matrix (+0xa0), handed to the projection of the five points
    { 0xcd, "a1 ?? ?? ?? ?? 8b 88 c4 0d 00 00 8b 90 c0 0d 00 00 89 "
        "4c 24 14 8b ce 89 54 24 10 e8 ?? ?? ?? ?? 8b 7c 24 14 "
        "8b 0d ?? ?? ?? ?? 57 8b 7c 24 14 57 8b 3d ?? ?? ?? ?? 8b 11 81 c7 10 0b 00 00 8d 86 a0 00 00 00" },
    // the current target's slot, asked of the renderer (the effect world's +0xdc8): its width (+8), its height (+0xc)
    { 0x12c, "a1 ?? ?? ?? ?? 8b 88 c8 0d 00 00 e8 ?? ?? ?? ?? db 40 08 a1 ?? ?? ?? ?? 8b 88 c8 0d 00 00 d9 5c 24 14 "
        "e8 ?? ?? ?? ?? db 40 0c" },
    // the fan's colours: 0x808080 on the five rim vertices, the element's colour on the centre
    { 0x44f, "c7 01 80 80 80 00 83 c1 18 4a 75 f4 8b 15 ?? ?? ?? ?? b9 00 00 80 bf 89 50 0c" },
    // the fan's world matrix: the element's sixteen values, the shift (+0x194) added to its x and its y position
    { 0x51e, "b9 10 00 00 00 8b fb f3 a5 d9 80 94 01 00 00 d8 43 30 d9 5b 30 d9 80 94 01 00 00 d8 43 34 d9 5b 34" },
};

// YmElem::CalcMatrix, 0x22 bytes in: the test that sends an element down the camera-facing path (its status word,
// +0x10c: bit 0 with bits 6 to 8 clear, or bits 2 and 3), which haze_calculate_safe repeats.
const HazeCode kHazeCalculate = {
    0x22,
    "8a 83 0c 01 00 00 a8 01 89 7c 24 10 74 0d 8b 83 0c 01 00 00 a9 c0 01 00 00 74 22 8b 83 0c 01 00 00 8b c8 "
        "c1 e9 02 f6 c1 01 0f 84 ?? ?? ?? ?? 8b d0 c1 ea 03 f6 c2 01 0f 84"
};

typedef void (__attribute__((thiscall))* HazeCalculateFn)(void*);  // YmElem::CalcMatrix
typedef std::uint8_t* (__attribute__((fastcall))* HazeSlotFn)(void*);  // the renderer's current target slot
struct HazeClient {
    HazeCalculateFn calculate;
    HazeSlotFn slot;
    std::uint8_t** world;  // the client's pointer to its effect world
    const DWORD* color;  // the element colour the client resolves before each call
} haze_client_;

// whether the function holds the code's bytes at the code's place (?? matches any byte)
bool haze_code_is(const std::uint8_t* function, const HazeCode& code) {
    constexpr std::size_t kCodeCapacity = 80;  // room for the longest of kHazeCode and kHazeCalculate
    std::uint8_t bytes[kCodeCapacity];
    bool mask[kCodeCapacity];
    const std::size_t length = parse_pattern(code.bytes, bytes, mask, kCodeCapacity);
    for (std::size_t index = 0; index < length; ++index) {
        if (mask[index] && function[code.at + index] != bytes[index]) {
            return false;
        }
    }
    return true;
}

// Checks the client's function at `function` against kHazeCode and takes what haze_inputs calls and reads from its
// instructions; then checks CalcMatrix against kHazeCalculate.
bool haze_client_read(const std::uint8_t* function) {
    for (const HazeCode& code : kHazeCode) {
        if (!haze_code_is(function, code)) {
            return false;
        }
    }
    // where kHazeCode's instructions hold what is taken: the effect world's address (four loads of it), the
    // displacements of the calls to CalcMatrix and to the target slot's getter (each counts from the end of its four
    // bytes), and the element colour's address
    constexpr int kWorldAddressUses = 4;
    constexpr int kWorldAddressAt[kWorldAddressUses] = { 0xce, 0xff, 0x12d, 0x140 };
    constexpr int kCalculateDisplacementAt = 0xe9;
    constexpr int kSlotDisplacementAt = 0x138;
    constexpr int kColourAddressAt = 0x45d;
    std::uint32_t world[kWorldAddressUses];
    std::uint32_t color;
    std::int32_t calculate_offset;
    std::int32_t slot;
    std::memcpy(&world[0], function + kWorldAddressAt[0], sizeof(world[0]));
    std::memcpy(&world[1], function + kWorldAddressAt[1], sizeof(world[1]));
    std::memcpy(&world[2], function + kWorldAddressAt[2], sizeof(world[2]));
    std::memcpy(&world[3], function + kWorldAddressAt[3], sizeof(world[3]));
    std::memcpy(&calculate_offset, function + kCalculateDisplacementAt, kDisplacementBytes);
    std::memcpy(&slot, function + kSlotDisplacementAt, kDisplacementBytes);
    std::memcpy(&color, function + kColourAddressAt, sizeof(color));
    if (world[1] != world[0] || world[2] != world[0] || world[3] != world[0]) {
        return false;
    }
    haze_client_.world = reinterpret_cast<std::uint8_t**>(world[0]);
    haze_client_.calculate = reinterpret_cast<HazeCalculateFn>(
        const_cast<std::uint8_t*>(function) + kCalculateDisplacementAt + kDisplacementBytes + calculate_offset);
    haze_client_.slot = reinterpret_cast<HazeSlotFn>(
        const_cast<std::uint8_t*>(function) + kSlotDisplacementAt + kDisplacementBytes + slot);
    haze_client_.color = reinterpret_cast<const DWORD*>(color);
    return haze_code_is(reinterpret_cast<const std::uint8_t*>(haze_client_.calculate), kHazeCalculate);
}

// the client's fields haze_inputs and haze_calculate_safe read, named by HazeInputs and kHazeCode: the element's
// matrix, shift and status word, the effect world's view matrix, half viewport and renderer, the target slot's width
// and height
constexpr std::size_t kElementMatrixOffset = 0xa0;
constexpr std::size_t kElementShiftOffset = 0x194;
constexpr std::size_t kElementStatusOffset = 0x10c;
constexpr std::size_t kWorldViewOffset = 0xb10;
constexpr std::size_t kWorldHalfViewportOffset = 0xdc0;
constexpr std::size_t kWorldRendererOffset = 0xdc8;
constexpr std::size_t kSlotSizeOffset = 8;
// the status word's bits CalcMatrix tests (kHazeCalculate)
constexpr DWORD kElementStatusBit0 = 0x1;
constexpr DWORD kElementStatusBits6To8 = 0x1c0;
constexpr DWORD kElementStatusBits2And3 = 0xc;
// The element is on CalcMatrix's camera-facing path, which builds the matrix from the element's own values each time:
// one more calculation changes nothing. (On the other path a calculation can multiply the matrix again.)
bool haze_calculate_safe(const std::uint8_t* element) {
    DWORD status;
    std::memcpy(&status, element + kElementStatusOffset, sizeof(status));
    return ((status & kElementStatusBit0) && !(status & kElementStatusBits6To8))
        || (status & kElementStatusBits2And3) == kElementStatusBits2And3;
}

// What a call for the element is, or was, made from. `calculate`: before the call, where the client's function would
// first calculate the matrix itself; after a call the element holds the matrix the call used.
bool haze_inputs(void* element, HazeInputs& inputs, bool calculate) {
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(element);
    const std::uint8_t* world = *haze_client_.world;
    void* renderer = world ? *reinterpret_cast<void* const*>(world + kWorldRendererOffset) : nullptr;
    const std::uint8_t* slot = renderer ? haze_client_.slot(renderer) : nullptr;
    if (!slot) {
        return false;
    }
    if (calculate) {
        if (!haze_calculate_safe(bytes)) {
            return false;
        }
        haze_client_.calculate(element);
    }
    std::memcpy(inputs.matrix, bytes + kElementMatrixOffset, sizeof(inputs.matrix));
    std::memcpy(&inputs.shift, bytes + kElementShiftOffset, sizeof(inputs.shift));
    std::memcpy(inputs.view, world + kWorldViewOffset, sizeof(inputs.view));
    std::memcpy(inputs.half, world + kWorldHalfViewportOffset, sizeof(inputs.half));
    std::memcpy(inputs.target, slot + kSlotSizeOffset, sizeof(inputs.target));
    inputs.rgb = *haze_client_.color & kColourRgbMask;
    return true;
}

// The client is about to run its haze function for an element. True when the call would repeat the open run's first
// step but for its opacity, on a device that stands as that step left it: the function need not run. The opacity is
// counted, and the step's fan goes into the batch unless the pass has the run. Only an element's repeat call is looked
// at (the same element as the call before): an element's first call always runs, its setup having changed the device.
bool haze_step(IDirect3DDevice8* device, void* element) {
    const bool again = element == haze_.element;
    haze_.element = element;
    if (!again || !haze_.open || !haze_.skip || !device) {
        return false;
    }
    HazeInputs inputs;
    if (!haze_inputs(element, inputs, true)) {
        return false;
    }
    const CaptureBatchState state = capture_batch_state_now(device);
    const bool same = !std::memcmp(&inputs, &haze_.inputs, sizeof(inputs)) && haze_same_device(device, state);
    LAGB_DEBUG_ONLY(debug_haze_step(device, same, &inputs, &state));
    if (!same) {
        return false;
    }
    const std::uint8_t alpha = static_cast<std::uint8_t>(*haze_client_.color >> kColourAlphaShift);
    LAGB_DEBUG_ONLY(if (debug_haze_verify(alpha)) return false);
    if (!haze_.taken && !haze_.declined && haze_.run.steps + 1 >= haze_commit_) {
        haze_commit(device);
    }
    if (!haze_.taken && !haze_copy(alpha)) {
        return false;
    }
    haze_count(alpha);
    return true;
}

// The client's function has run for an element. When that was a run's first step, what the step was made from is kept,
// and the run's later steps are skipped against it.
void haze_stepped(void* element) {
    if (!haze_.first) {
        return;
    }
    haze_.first = false;
    haze_.skip = haze_inputs(element, haze_.inputs, false);
}

// Device reset and unload (capture_release): everything the pass holds.
void haze_release() {
    haze_.open = false;
    haze_drop();
    haze_targets_free();
    haze_shaders_free();
    haze_device_ = nullptr;
    haze_failed_ = false;
}
}  // namespace
