// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
namespace {
// lagbgone: the haze equation's numbers, included by src/lagbgone.cpp just before src/haze.cpp, which uses them. At the
// end of every haze run the pass has followed, it hands the run over and gets back the constants its two shaders read
// from c20 on (src/haze_capture.psa, src/haze.psa); a run the equation does not cover is declined and drawn
// by the fan batch. A haze run as the pass saw it: the client's capture quad, the run's first fan, and the
// opacities of all its steps.
constexpr int kHazeAxes = 2;  // x and y (or u and v): what the equation keeps per axis has one value for each
struct HazeRun {
    // the capture quad's corners: x, y on the 256 x 256 capture target, and the frame u, v each carries
    float quad[kCaptureQuadVertices][4];
    // that quad as a map: at capture position (x, y) the frame coordinates are u = au x + bu, v = av y + bv
    float capture_u_scale;
    float capture_u_offset;
    float capture_v_scale;
    float capture_v_offset;
    // the first fan's vertices in the element's space: the centre, four corners, the first corner again
    float fan_positions[kFanVertices][3];
    // their colours as the first step drew them (the centre's alpha is that step's opacity)
    DWORD fan_color[kFanVertices];
    float fan_uv[kFanVertices][kHazeAxes];  // their coordinates into the client's capture texture
    float fan_screen[kFanVertices][3];  // where they land on the frame: pixel x, y and depth
    // the fan's matrices, row by row as Direct3D holds them
    float world[kMatrixFloats];
    float view[kMatrixFloats];
    float projection[kMatrixFloats];
    D3DVIEWPORT8 viewport;  // the viewport the fan was drawn under
    // the frame target's size in pixels
    UINT frame_width;
    UINT frame_height;
    int steps;  // the run's steps
    // over the steps, the sums of op, op^2, op^3 and op^4: op = 4 x (128 / 255) x (A / 255), A the centre's alpha (a
    // step replaces min(1, op x fade) of a pixel)
    float opacity_sum;
    float opacity_square_sum;
    float opacity_cube_sum;
    float opacity_fourth_power_sum;
    float clamped_opacity_sum;  // the sum of min(1, op)
    float opacity_max;  // the largest op
    // the fan's depth test
    DWORD zenable;
    DWORD zfunc;
    // the fan's blending
    DWORD alphablendenable;
    DWORD srcblend;
    DWORD destblend;
    DWORD blendop;
};

const int kHazeConstantRows = 32;  // the rows haze_constants may write: c20 to c51

// How fast the patch a start pixel is read through widens with its distance up the line: its texels are
// (one hop's spread x sqrt(hops)) / kHazePatch capture texels wide. Set by eye against the game.
const float kHazePatch = 0.65f;

// The fan's points by vertex: its centre, then its four corners (the sixth vertex is the first corner again). Corners 1
// and 3 lie opposite each other, and corners 2 and 4 (haze_fan_shape declines a fan where they do not). The first
// corner's colour is taken as the rim's: the client's function writes one colour to the rim's vertices (kHazeCode,
// src/haze.cpp).
constexpr int kHazeFanPoints = kFanVertices - 1;
constexpr int kHazeFanCentre = 0;
constexpr int kHazeFanRim = 1;

constexpr float kHazeFanTexels = 256.0f;
constexpr float kHazeHalfTexel = 0.5f;  // a coordinate u across `size` texels or pixels is position u x size - 0.5
// A fan coordinate (HazeRun::fan_uv), 0 to 1 across the 256 texels of the client's capture texture, as a fan position:
// the texel it names, a texel's centre at a whole number. The pass's R is 256 x 256 as well and the last draw samples
// it with the same coordinates, so a fan position is a texel of R (src/haze.cpp).
float haze_fan_position(float coordinate) {
    return coordinate * kHazeFanTexels - kHazeHalfTexel;
}

// What haze_constants works out of a run on the way to its rows; beside each, the function that works it out.
struct HazeGeometry {
    // the frame target's size in pixels (haze_capture_map)
    float frame_width;
    float frame_height;
    // the capture as a map, per axis: frame pixel = capture_offset + capture_scale x capture position
    // (haze_capture_map)
    float capture_scale[kHazeAxes];
    float capture_offset[kHazeAxes];
    // the fan as a map, per axis: fan position = fan_offset + fan_scale x frame pixel (haze_fan_lines)
    float fan_scale[kHazeAxes];
    float fan_offset[kHazeAxes];
    // the fan's depth along each frame axis: depth_slope a pixel, on lines through mean_depth at mean_pixel
    // (haze_fan_lines)
    float depth_slope[kHazeAxes];
    float mean_pixel[kHazeAxes];
    float mean_depth;
    // the fan's shape, a diamond, upright or turned: its centre and its two diagonal rows (haze_fan_shape)
    float fan_centre[kHazeAxes];
    float first_diagonal_row[kHazeAxes];
    float second_diagonal_row[kHazeAxes];
    // one hop takes a capture position to shift + grow x position, per axis: grow (the two axes' mean), its log2,
    // shift, and still, the position a hop leaves in place (haze_hop)
    float grow;
    float log2_grow;
    float shift[kHazeAxes];
    float still[kHazeAxes];
    float spread;  // one hop's spread, in texels (haze_hop_spread)
    float hop_length;  // how far one hop moves at the fan's centre, in texels (haze_hop_spread)
};

// The equation covers the haze as the client blends it: over the frame by alpha, depth-tested "less or equal" or not at
// all.
bool haze_states_covered(const HazeRun& run) {
    if (
        !run.alphablendenable
            || run.srcblend != D3DBLEND_SRCALPHA
            || run.destblend != D3DBLEND_INVSRCALPHA
            || (run.blendop && run.blendop != D3DBLENDOP_ADD)) {
        return false;
    }
    if (run.zenable && run.zfunc != D3DCMP_LESSEQUAL) {
        return false;
    }
    return true;
}

// The run's capture as a map from capture position to frame pixel (HazeRun's map gives frame coordinates: a frame
// coordinate u is pixel u x width - 0.5).
void haze_capture_map(const HazeRun& run, HazeGeometry& geometry) {
    geometry.frame_width = static_cast<float>(run.frame_width);
    geometry.frame_height = static_cast<float>(run.frame_height);
    geometry.capture_scale[0] = run.capture_u_scale * geometry.frame_width;
    geometry.capture_scale[1] = run.capture_v_scale * geometry.frame_height;
    geometry.capture_offset[0] = run.capture_u_offset * geometry.frame_width - kHazeHalfTexel;
    geometry.capture_offset[1] = run.capture_v_offset * geometry.frame_height - kHazeHalfTexel;
}

constexpr float kHazeLineMinimumSpread = 1e-6f;  // the x's squared distances from their mean sum to less: no line
// The straight line y = *through_y + *slope (x - *through_x) through `count` points, by least squares. False when the
// x do not spread.
bool haze_line(const float* x, const float* y, int count, float* slope, float* through_x, float* through_y) {
    float mean_x = 0;
    float mean_y = 0;
    float sum_xx = 0;
    float sum_xy = 0;
    for (int point = 0; point < count; ++point) {
        mean_x += x[point];
        mean_y += y[point];
    }
    mean_x /= static_cast<float>(count);
    mean_y /= static_cast<float>(count);
    for (int point = 0; point < count; ++point) {
        sum_xx += (x[point] - mean_x) * (x[point] - mean_x);
        sum_xy += (x[point] - mean_x) * (y[point] - mean_y);
    }
    if (sum_xx < kHazeLineMinimumSpread) {
        return false;
    }
    *slope = sum_xy / sum_xx;
    *through_x = mean_x;
    *through_y = mean_y;
    return true;
}

// The fan's five points as lines: fan position from the frame pixel, per axis, and depth from the frame pixel. False
// when the points' pixels do not spread along an axis.
bool haze_fan_lines(const HazeRun& run, HazeGeometry& geometry) {
    float pixel_x[kHazeFanPoints];
    float pixel_y[kHazeFanPoints];
    float fan_x[kHazeFanPoints];
    float fan_y[kHazeFanPoints];
    float depth[kHazeFanPoints];
    for (int point = 0; point < kHazeFanPoints; ++point) {
        pixel_x[point] = run.fan_screen[point][0];
        pixel_y[point] = run.fan_screen[point][1];
        depth[point] = run.fan_screen[point][2];
        fan_x[point] = haze_fan_position(run.fan_uv[point][0]);
        fan_y[point] = haze_fan_position(run.fan_uv[point][1]);
    }
    float mean_fan_x;
    float mean_fan_y;
    float mean_pixel_again;  // the depth lines pass through the same pixel as the fan lines
    if (
        !haze_line(pixel_x, fan_x, kHazeFanPoints, &geometry.fan_scale[0], &geometry.mean_pixel[0], &mean_fan_x)
            || !haze_line(pixel_y, fan_y, kHazeFanPoints, &geometry.fan_scale[1], &geometry.mean_pixel[1], &mean_fan_y)
    ) {
        return false;
    }
    if (
        !haze_line(pixel_x, depth, kHazeFanPoints, &geometry.depth_slope[0], &mean_pixel_again, &geometry.mean_depth)
            || !haze_line(
                pixel_y, depth, kHazeFanPoints, &geometry.depth_slope[1], &mean_pixel_again, &geometry.mean_depth)) {
        return false;
    }
    geometry.fan_offset[0] = mean_fan_x - geometry.fan_scale[0] * geometry.mean_pixel[0];
    geometry.fan_offset[1] = mean_fan_y - geometry.fan_scale[1] * geometry.mean_pixel[1];
    return true;
}

// a corner may miss the mirror image, about the centre, of the corner opposite it by this much, per axis
constexpr float kHazeDiamondTolerance = 0.02f;
constexpr float kHazeMinimumHalfDiagonal = 1.0f;  // in texels
// the sine of the angle between the two diagonals (the determinant is the two lengths times it): under 0.5 they are
// close to one line
constexpr float kHazeMinimumDiagonalSine = 0.5f;
// The fan's shape in its own coordinates (a texel of the 256): its centre, and the two rows a and b (the first and the
// second diagonal's) that give a point's place along the diamond's two diagonals:
// fade = 1 - |a . (P - centre)| - |b . (P - centre)|. An upright fan has a = (1 / hx, 0) and b = (0, 1 / hy); a turned
// one is the same diamond turned (the client's fan coordinates follow the frame pixel axis by axis whatever the fan's
// turn, so only the diamond turns, not the hop). False when the five points are not a centred diamond (opposite corners
// opposite about the centre, to a fiftieth of a texel), when a half-diagonal is under a texel, or when the two are
// close to one line.
bool haze_fan_shape(const HazeRun& run, float* centre, float* first_diagonal_row, float* second_diagonal_row) {
    float points[kHazeFanPoints][kHazeAxes];
    for (int point = 0; point < kHazeFanPoints; ++point) {
        points[point][0] = haze_fan_position(run.fan_uv[point][0]);
        points[point][1] = haze_fan_position(run.fan_uv[point][1]);
    }
    centre[0] = points[kHazeFanCentre][0];
    centre[1] = points[kHazeFanCentre][1];
    // corners 1 and 3, and corners 2 and 4, mirror each other about the centre
    for (int axis = 0; axis < kHazeAxes; ++axis) {
        if (
            std::fabs(points[1][axis] + points[3][axis] - 2.0f * centre[axis]) > kHazeDiamondTolerance
                || std::fabs(points[2][axis] + points[4][axis] - 2.0f * centre[axis]) > kHazeDiamondTolerance) {
            return false;
        }
    }
    const float first_half_diagonal[kHazeAxes] = {
        0.5f * (points[3][0] - points[1][0]), 0.5f * (points[3][1] - points[1][1])
    };
    const float second_half_diagonal[kHazeAxes] = {
        0.5f * (points[4][0] - points[2][0]), 0.5f * (points[4][1] - points[2][1])
    };
    const float first_length = std::sqrt(
        first_half_diagonal[0] * first_half_diagonal[0] + first_half_diagonal[1] * first_half_diagonal[1]);
    const float second_length = std::sqrt(
        second_half_diagonal[0] * second_half_diagonal[0] + second_half_diagonal[1] * second_half_diagonal[1]);
    const float determinant =
        first_half_diagonal[0] * second_half_diagonal[1] - first_half_diagonal[1] * second_half_diagonal[0];
    if (
        first_length < kHazeMinimumHalfDiagonal
            || second_length < kHazeMinimumHalfDiagonal
            || std::fabs(determinant) < kHazeMinimumDiagonalSine * first_length * second_length) {
        return false;
    }
    first_diagonal_row[0] = second_half_diagonal[1] / determinant;
    first_diagonal_row[1] = -second_half_diagonal[0] / determinant;
    second_diagonal_row[0] = -first_half_diagonal[1] / determinant;
    second_diagonal_row[1] = first_half_diagonal[0] / determinant;
    return true;
}

// The hops the equation covers: the two axes growing alike, and by more than nothing (the equation divides by 1 - grow
// and by log2(grow)) up to kHazeMaximumGrow.
constexpr float kHazeGrowAxesTolerance = 1e-4f;
constexpr float kHazeMinimumGrow = 1.00001f;
constexpr float kHazeMaximumGrow = 1.1f;
// One hop: the frame pixel a capture position holds, taken as a fan position. False when the equation does not cover
// the hop.
bool haze_hop(HazeGeometry& geometry) {
    const float grow_x = geometry.fan_scale[0] * geometry.capture_scale[0];
    const float grow_y = geometry.fan_scale[1] * geometry.capture_scale[1];
    if (std::fabs(grow_x - grow_y) > kHazeGrowAxesTolerance || grow_x < kHazeMinimumGrow || grow_x > kHazeMaximumGrow) {
        return false;
    }
    geometry.grow = 0.5f * (grow_x + grow_y);
    geometry.log2_grow = std::log2(geometry.grow);
    geometry.shift[0] = geometry.fan_offset[0] + geometry.fan_scale[0] * geometry.capture_offset[0];
    geometry.shift[1] = geometry.fan_offset[1] + geometry.fan_scale[1] * geometry.capture_offset[1];
    geometry.still[0] = geometry.shift[0] / (1.0f - grow_x);
    geometry.still[1] = geometry.shift[1] / (1.0f - grow_y);
    return true;
}

constexpr float kHazeOneToOneTolerance = 1e-3f;  // the capture's scale within this of one frame pixel a texel: 1:1
constexpr float kHazeMeanWidening = 1.0f / 6.0f;  // f (1 - f) over every fraction f, on average
constexpr float kHazeMinimumSquare = 1e-6f;  // the squares are kept above 0: log2 is taken of their roots
// One hop's spread, the mean of the two axes', and one hop's length at the fan's centre. A step reads between texels
// twice, and each read widens a color by f (1 - f) for the fraction f it lands between them. The capture reads the
// frame at its own position: one fraction for a 1:1 capture, every fraction for a shrunk one (1/6 on average), in frame
// pixels squared. The fan reads the capture by every fraction over the patch: 1/6 texels squared.
void haze_hop_spread(HazeGeometry& geometry) {
    float spread_squared = 0;
    float hop_length_squared = 0;
    for (int axis = 0; axis < kHazeAxes; ++axis) {
        const float fraction = geometry.capture_offset[axis] - std::floor(geometry.capture_offset[axis]);
        const bool one_to_one = std::fabs(std::fabs(geometry.capture_scale[axis]) - 1.0f) < kHazeOneToOneTolerance;
        const float capture_widening = one_to_one ? fraction * (1.0f - fraction) : kHazeMeanWidening;
        spread_squared += 0.5f * (
            capture_widening / (geometry.capture_scale[axis] * geometry.capture_scale[axis]) + kHazeMeanWidening);
        const float centre_hop = geometry.shift[axis] + (geometry.grow - 1.0f) * geometry.fan_centre[axis];
        hop_length_squared += centre_hop * centre_hop;
    }
    geometry.spread = std::sqrt(spread_squared > kHazeMinimumSquare ? spread_squared : kHazeMinimumSquare);
    geometry.hop_length = std::sqrt(hop_length_squared > kHazeMinimumSquare ? hop_length_squared : kHazeMinimumSquare);
}

// a colour's channels, each 0 to 255: red and green from bits 16 and 8, blue the lowest
constexpr int kColourRedShift = 16;
constexpr int kColourGreenShift = 8;
constexpr int kColourBlueShift = 0;
constexpr int kColourChannelMask = 255;
constexpr float kColourChannelMax = 255.0f;
// one channel of a colour, 0 to 255
float colour_channel(DWORD colour, int shift) {
    return static_cast<float>((colour >> shift) & kColourChannelMask);
}

// A point's place along one of the fan's diagonals, from another point: row . (point - from)
float haze_along_diagonal(const float* row, const float* point, const float* from) {
    return row[0] * (point[0] - from[0]) + row[1] * (point[1] - from[1]);
}

constexpr int kHazeRows = 13;  // the rows haze_rows writes: c20 to c32
constexpr float kLog2OfE = 1.44269504f;  // log2(e)
constexpr float kHazeTintGain = 2.0f;  // a fan colour's channel tints a colour by 2 x channel / 255 a hop (c25, c26)
// c23.w, how far behind the scene the fan may lie and still be painted: under the fan's depth test, and with no depth
// test (ten times the 0 to 1 that depths span)
constexpr float kHazeDepthSlack = 1e-6f;
constexpr float kHazeUntestedDepthSlack = 10.0f;
constexpr float kHazeHalfLevel = 0.5f;  // c28.y, the rounding band: half of one of a channel's 255 levels
// c28.w: the line's end is read at least as wide as half the arrival's spread along the line (half: set by eye,
// src/haze.psa)
constexpr float kHazeArrivalSpreadDivisor = 2.0f;
constexpr float kHazeNoFadeCap = 2.0f;  // c30.z with no step's op above 1: a cap no fade reaches (a fade is at most 1)
// c30.w: the line's end is read at the level 0.5 x log2(1 + 4 V), V the width squared its hops add (src/haze.psa, "The
// end's width")
constexpr float kHazeEndLevelFactor = 4.0f;
// The rows, from the run and what was worked out of it:
//   c20  capture position -> frame pixel:      pixel = (c20.z, c20.w) + (c20.x, c20.y) x position
//   c21  1 / frame width, 1 / frame height, frame width, frame height
//   c22  frame pixel -> fan position:          fan = (c22.z, c22.w) + (c22.x, c22.y) x pixel   (a texel of the fan's
//        256)
//   c23  the fan's depth at a frame pixel:     depth = c23.x X + c23.y Y + c23.z;   c23.w: how far behind the scene it
//        may lie and still be painted
//   c24  still.x, still.y (the capture position one hop leaves in place), log2(grow), grow (a hop scales positions
//        about still by it)
//   c25  one hop's tint on the rim, per channel;   c26  what the fade adds to it at the centre
//   c27  moved(fade) = 1 - 2^-(c27.x f + c27.y f^2 + c27.z f^3 + c27.w f^4): the share of a pixel the steps moved at
//        all (the polynomial is the first four terms of -log2 of the product, over the steps, of 1 - op x f:
//        -ln(1 - x) = x + x^2 / 2 + x^3 / 3 + x^4 / 4 + ...)
//   c28  the steps' total opacity;  the rounding band at fade 1 (0.5 of a level over the largest step opacity, in 0..1
//        units);
//        the patch's level at one hop (see kHazePatch);  the level of a patch one hop long, for the arrival's spread at
//        the line's end
//   c29  1 / log2(grow);  the run's steps N;  1 / ln(grow);  the steps' total opacity squared over N
//   c30  1 / N;  1 / grow;  the cap on the fade for the hops' cost (the flat top of strong steps: sc / s1; 2, never
//        reached, when no step's op is above 1);
//        4 x one hop's spread squared (the line's end is read at the level 0.5 x log2(1 + that x (hops - 1)))
//   c31  the fan's two diagonal rows a (x, y) and b (z, w), in fan positions: fade = 1 - |a . (P - centre)| - |b . (P -
//        centre)|
//   c32  the centre along each diagonal, from still: a . (centre - still), b . (centre - still)
void haze_rows(const HazeRun& run, const HazeGeometry& geometry, float (*constants)[kFloatsPerConstant]) {
    const DWORD centre_colour = run.fan_color[kHazeFanCentre];
    const DWORD rim_colour = run.fan_color[kHazeFanRim];
    const float steps = static_cast<float>(run.steps < 1 ? 1 : run.steps);
    const float rows[kHazeRows][kFloatsPerConstant] = {
        {
            geometry.capture_scale[0], geometry.capture_scale[1], geometry.capture_offset[0], geometry.capture_offset[1]
        },
        { 1.0f / geometry.frame_width, 1.0f / geometry.frame_height, geometry.frame_width, geometry.frame_height },
        { geometry.fan_scale[0], geometry.fan_scale[1], geometry.fan_offset[0], geometry.fan_offset[1] },
        {
            geometry.depth_slope[0],
            geometry.depth_slope[1],
            geometry.mean_depth - geometry.depth_slope[0] * geometry.mean_pixel[0] - geometry.depth_slope[1] *
                geometry.mean_pixel[1],
            run.zenable ? kHazeDepthSlack : kHazeUntestedDepthSlack
        },
        { geometry.still[0], geometry.still[1], geometry.log2_grow, geometry.grow },
        {
            kHazeTintGain * colour_channel(rim_colour, kColourRedShift) / kColourChannelMax,
            kHazeTintGain * colour_channel(rim_colour, kColourGreenShift) / kColourChannelMax,
            kHazeTintGain * colour_channel(rim_colour, kColourBlueShift) / kColourChannelMax,
            0.0f
        },
        {
            kHazeTintGain * (
                colour_channel(centre_colour, kColourRedShift) - colour_channel(rim_colour, kColourRedShift)
            ) / kColourChannelMax,
            kHazeTintGain * (
                colour_channel(centre_colour, kColourGreenShift) - colour_channel(rim_colour, kColourGreenShift)
            ) / kColourChannelMax,
            kHazeTintGain * (
                colour_channel(centre_colour, kColourBlueShift) - colour_channel(rim_colour, kColourBlueShift)
            ) / kColourChannelMax,
            0.0f
        },
        {
            run.opacity_sum * kLog2OfE,
            run.opacity_square_sum * kLog2OfE / 2.0f,
            run.opacity_cube_sum * kLog2OfE / 3.0f,
            run.opacity_fourth_power_sum * kLog2OfE / 4.0f
        },
        {
            run.opacity_sum,
            run.opacity_max > 0.0f ? kHazeHalfLevel / (kColourChannelMax * run.opacity_max) : 0.0f,
            std::log2(geometry.spread / kHazePatch),
            std::log2(geometry.hop_length / (kHazeArrivalSpreadDivisor * kHazePatch))
        },
        { 1.0f / geometry.log2_grow, steps, kLog2OfE / geometry.log2_grow, run.opacity_sum * run.opacity_sum / steps },
        {
            1.0f / steps,
            1.0f / geometry.grow,
            run.clamped_opacity_sum < run.opacity_sum ? run.clamped_opacity_sum / run.opacity_sum : kHazeNoFadeCap,
            kHazeEndLevelFactor * geometry.spread * geometry.spread
        },
        {
            geometry.first_diagonal_row[0],
            geometry.first_diagonal_row[1],
            geometry.second_diagonal_row[0],
            geometry.second_diagonal_row[1]
        },
        {
            haze_along_diagonal(geometry.first_diagonal_row, geometry.fan_centre, geometry.still),
            haze_along_diagonal(geometry.second_diagonal_row, geometry.fan_centre, geometry.still),
            0.0f,
            0.0f
        },
    };
    std::memcpy(constants, rows, sizeof(rows));
}

// The shaders' constants for a run: rows constants[0], constants[1], ... go to c20, c21, ... (haze_rows says what each
// is); their number in *count. True takes the run (the pass draws it); false leaves it to the fan batch. The answer
// comes from the run's fan, capture and blending alone, never from its opacities: the pass asks at the step that brings
// the run to haze_commit_ steps (haze_commit), and again at its end for the values (haze_end).
bool haze_constants(const HazeRun& run, float (*constants)[kFloatsPerConstant], int* count) {
    *count = 0;
    if (!haze_states_covered(run)) {
        return false;
    }
    HazeGeometry geometry;
    haze_capture_map(run, geometry);
    if (
        !haze_fan_lines(run, geometry)
            || !haze_fan_shape(run, geometry.fan_centre, geometry.first_diagonal_row, geometry.second_diagonal_row)
            || !haze_hop(geometry)) {
        return false;
    }
    haze_hop_spread(geometry);
    haze_rows(run, geometry, constants);
    *count = kHazeRows;
    return true;
}
}  // namespace
