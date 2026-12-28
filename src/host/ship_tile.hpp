#pragma once
// Where a world-map ship's supersampled tile goes (native_marker.cpp): plain arithmetic, with
// no renderer in it (tests/native_ship_tile.cpp). Used where the scene has one sample.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace srw64::ship_tile {
inline constexpr int kSamples = 4;       // per scene pixel along each axis
inline constexpr int kMaxSide = 1024;    // of a tile, in its own pixels
inline constexpr int kGrain = 128;       // the steps of a tile's texture size
inline constexpr uint32_t kSlack = 4;    // times the area a tile needs, at most, for its texture

struct Rect {
    int32_t left = 0, top = 0, right = 0, bottom = 0;   // scene pixels
    int32_t width() const { return right - left; }
    int32_t height() const { return bottom - top; }
};
struct View { float x = 0, y = 0, width = 0, height = 0; };   // the scene's viewport

// The fields of native_marker.cpp's Uniforms that place a vertex (MarkerClip, NativeMarker.hlsli).
struct Place { const float *mvp, *scale, *translate, *resolution, *screen; };

// The scene pixels a model's box covers, with one more on each side, inside `clip`. None when
// it is out of the picture or a corner is not in front of the eye.
inline std::optional<Rect> bounds(const Place& p, const std::array<float, 3>& low, const std::array<float, 3>& high,
                                  const View& view, const Rect& clip) {
    float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (int corner = 0; corner < 8; ++corner) {
        const float at[3] = {corner & 1 ? high[0] : low[0], corner & 2 ? high[1] : low[1], corner & 4 ? high[2] : low[2]};
        float h[4];
        for (int k = 0; k < 4; ++k) h[k] = at[0] * p.mvp[k] + at[1] * p.mvp[4 + k] + at[2] * p.mvp[8 + k] + p.mvp[12 + k];
        if (!(h[3] > 1e-3f)) return std::nullopt;
        const float window[2] = {h[0] / h[3] * p.scale[0] + p.translate[0], -h[1] / h[3] * p.scale[1] + p.translate[1]};
        const float cx = (window[0] / p.resolution[0] * 2 - 1) * p.screen[0] + p.screen[2];
        const float cy = (1 - window[1] / p.resolution[1] * 2) * p.screen[1] + p.screen[3];
        const float x = view.x + (cx + 1) / 2 * view.width, y = view.y + (1 - cy) / 2 * view.height;
        if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    const auto within = [](float value, int32_t low, int32_t high) { return int32_t(std::clamp(value, float(low), float(high))); };
    if (clip.right <= clip.left || clip.bottom <= clip.top) return std::nullopt;
    const Rect r{within(std::floor(x0) - 1, clip.left, clip.right), within(std::floor(y0) - 1, clip.top, clip.bottom),
                 within(std::ceil(x1) + 1, clip.left, clip.right), within(std::ceil(y1) + 1, clip.top, clip.bottom)};
    if (r.width() <= 0 || r.height() <= 0) return std::nullopt;
    return r;
}

// Samples per scene pixel along each axis; 1 is no gain: too large for a tile.
inline int samples(const Rect& r) {
    const int side = std::max(r.width(), r.height());
    return std::clamp(kMaxSide / std::max(side, 1), 1, kSamples);
}

inline uint32_t texture_side(int pixels) { return uint32_t((pixels + kGrain - 1) / kGrain * kGrain); }

// Whether a texture may hold a tile of this size: a phone's GPU loads and stores all of it for
// each ship, so one much larger than needed does not.
inline bool suits(uint32_t texture_width, uint32_t texture_height, int width, int height) {
    return texture_width >= uint32_t(width) && texture_height >= uint32_t(height) &&
           texture_width * texture_height <= kSlack * texture_side(width) * texture_side(height);
}

// The screen scale and offset (Uniforms::screen) that spread the rectangle over the whole tile.
inline std::array<float, 4> screen(const float* scene, const View& view, const Rect& r) {
    const float sx = view.width / r.width(), sy = view.height / r.height();
    const float ox = (2 * (view.x - r.left) + view.width) / r.width() - 1;
    const float oy = 1 - (2 * (view.y - r.top) + view.height) / r.height();
    return {scene[0] * sx, scene[1] * sy, scene[2] * sx + ox, scene[3] * sy + oy};
}

// The rectangle in the scene's clip space: left, top, right, bottom.
inline std::array<float, 4> quad(const View& view, const Rect& r) {
    return {(r.left - view.x) / view.width * 2 - 1, 1 - (r.top - view.y) / view.height * 2,
            (r.right - view.x) / view.width * 2 - 1, 1 - (r.bottom - view.y) / view.height * 2};
}
}
