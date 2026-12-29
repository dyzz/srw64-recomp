// The arithmetic of the ships' supersampled tiles (src/host/ship_tile.hpp).
#include "ship_tile.hpp"
#include <cassert>
#include <cstdio>
using namespace srw64::ship_tile;

namespace {
// A camera at the origin looking along -z in a 320 x 240 frame, widened to `aspect`.
struct Scene {
    float mvp[16] = {1.5f, 0, 0, 0,  0, 2, 0, 0,  0, 0, -1, -1,  0, 0, 0, 0};
    float scale[4] = {160, 120, .5f, 0}, translate[4] = {160, 120, .5f, 0};
    float resolution[4] = {320, 240}, screen[4] = {.75f, 1, .01f, -.02f};
    Place place() const { return {mvp, scale, translate, resolution, screen}; }
};
// A point's pixel as the vertex shader and a viewport place it.
std::array<float, 2> pixel(const Scene& s, const float* screen, const View& view, float x, float y, float z) {
    float h[4];
    for (int k = 0; k < 4; ++k) h[k] = x * s.mvp[k] + y * s.mvp[4 + k] + z * s.mvp[8 + k] + s.mvp[12 + k];
    const float wx = h[0] / h[3] * 160 + 160, wy = -h[1] / h[3] * 120 + 120;
    const float cx = (wx - 160) / 160 * screen[0] + screen[2], cy = (wy - 120) / -120 * screen[1] + screen[3];
    return {view.x + (cx + 1) / 2 * view.width, view.y + (1 - cy) / 2 * view.height};
}
}

int main() {
    const Scene s;
    const View view{0, 0, 853, 480};
    const Rect all{0, 0, 853, 480};
    const std::array<float, 3> low{-3, -1, -52}, high{4, 2, -48};
    const auto r = bounds(s.place(), low, high, view, all);
    assert(r && r->width() > 20 && r->height() > 10);
    // Every point of the box is inside, and in the tile it lands on the same place, `n` times as large.
    const int n = samples(*r);
    assert(n == 4);
    const auto own = screen(s.screen, view, *r);
    const View tile{0, 0, float(r->width() * n), float(r->height() * n)};
    for (float x : {-3.f, .5f, 4.f}) for (float y : {-1.f, .3f, 2.f}) for (float z : {-52.f, -50.f, -48.f}) {
        const auto p = pixel(s, s.screen, view, x, y, z), q = pixel(s, own.data(), tile, x, y, z);
        assert(p[0] >= r->left && p[0] <= r->right && p[1] >= r->top && p[1] <= r->bottom);
        assert(std::fabs(q[0] - (p[0] - r->left) * n) < .05f && std::fabs(q[1] - (p[1] - r->top) * n) < .05f);
    }
    // The quad covers exactly the rectangle's pixels.
    const auto c = quad(view, *r);
    assert(std::fabs((c[0] + 1) / 2 * view.width - r->left) < .01f && std::fabs((c[2] + 1) / 2 * view.width - r->right) < .01f);
    assert(std::fabs((1 - c[1]) / 2 * view.height - r->top) < .01f && std::fabs((1 - c[3]) / 2 * view.height - r->bottom) < .01f);
    // Cut by the scissor; none out of it, across the eye's plane or behind it.
    const Rect half{0, 0, (r->left + r->right) / 2, 480};
    const auto cut = bounds(s.place(), low, high, view, half);
    assert(cut && cut->left == r->left && cut->right == half.right);
    assert(!bounds(s.place(), low, high, view, {0, 0, 50, 50}));
    assert(!bounds(s.place(), low, high, view, {10, 10, 10, 10}));
    assert(!bounds(s.place(), {-3, -1, -5}, {4, 2, 5}, view, all));
    assert(!bounds(s.place(), {-3, -1, 5}, {4, 2, 9}, view, all));
    // Larger ships get fewer samples; a tile never passes the limit.
    assert(samples({0, 0, 256, 100}) == 4 && samples({0, 0, 257, 100}) == 3 && samples({0, 0, 100, 342}) == 2);
    assert(samples({0, 0, 512, 10}) == 2 && samples({0, 0, 513, 10}) == 1);
    for (int side = 1; side <= 512; ++side) {
        const int pixels = side * samples({0, 0, side, side});
        assert(pixels <= kMaxSide && int(texture_side(pixels)) >= pixels && texture_side(pixels) <= uint32_t(kMaxSide));
    }
    // A texture holds a tile that fits, unless it is far too large for it.
    assert(suits(512, 256, 432, 152) && suits(128, 128, 1, 1) && suits(256, 256, 100, 100));
    assert(!suits(384, 256, 432, 152) && !suits(512, 128, 432, 152));
    assert(!suits(384, 256, 100, 100) && !suits(1024, 1024, 432, 152));
    for (int side = 1; side <= kMaxSide; ++side) assert(suits(texture_side(side), texture_side(kMaxSide / side), side, kMaxSide / side));
    std::puts("ship tile ok");
}
