#define HLSL_CPU
#include "native_background.hpp"
#include "app/runtime.hpp"
#include "presentation/image_mode.hpp"
#ifndef SRW64_GL_ONLY
#include "hle/rt64_state.h"
#include "rhi/rt64_render_hooks.h"
#endif
#include "native_gpu.hpp"
#include "native_quads.hpp"
#include "renderer_mode.hpp"
#include "hd_texture.hpp"
#include "rom_art.hpp"
#include "game_frame.hpp"
#include "wide_map.hpp"
#include "json/json.hpp"
#include "presentation/rgba_file.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace srw64::backgrounds {
namespace {
using json = nlohmann::json;

// A G_NOOP carrying this tag immediately precedes the marker rectangle.
constexpr uint32_t kTagW0 = 0x00534247;      // G_NOOP, "SBG"
constexpr uint32_t kTagW1 = 0x42470000;      // "BG" + 16-bit draw id
constexpr uint32_t kIdBase = 0x42470000;     // native draw ids handed to RT64
constexpr size_t kRing = 64;
constexpr size_t kMaxRects = 128;            // 80 tiles of 32x32 for a 320x240 picture
constexpr uint32_t kSlots = 0x000FFA70, kSlotSize = 0xC4, kSubBase = 0x3C, kSubSize = 0x30;
constexpr uint32_t kHandles = 0x00160340, kHandleSize = 20, kHandleCount = 200;  // 8008A11C

struct Asset {
    uint16_t image = 0, palette = 0;
    bool rom = false;                          // the original picture, decoded from the ROM (rom_art)
    bool opaque = false;                       // ... with entry 0 in its colour (a sky's first layer)
    std::filesystem::path file;
    std::filesystem::path alpha;
    int width = 0, height = 0;                 // the picture's pixels
    // The original's pixels the picture covers: 0, 0, 320, 240, or wider for a picture
    // drawn out to 16:9 (tools/hd_ai/background_wide.py; docs/design/deck-16x10.md).
    float extent[4]{};
    std::vector<std::vector<uint8_t>> levels;  // premultiplied RGBA8 mip chain, dropped after upload
    std::vector<std::pair<int, int>> sizes;
    std::unique_ptr<gpu::Texture> texture;
    std::unique_ptr<plume::RenderDescriptorSet> textures;
    std::chrono::steady_clock::time_point used{};
    bool failed = false;                       // a bad HD file, shared by preload and draw
    bool loading = false;                      // a thread is decoding it without the lock
    // The GL renderer's (gl_quads): the picture as it uploads it, compressed or RGBA8.
    std::shared_ptr<const std::vector<uint8_t>> gl_pixels;
    uint32_t gl_format = 0, gl_levels = 1;
};

struct Quad { float rect[4], uv[4]; };        // N64 screen pixels; normalised picture coordinates
// The world-map starfield (5582) fills a picture wider than 4:3 with its own edges
// mirrored beyond the original's 320 (docs/design/deck-16x10.md); stars hide the seam.
constexpr uint16_t kStarfield = 5582;
struct Draw {
    uint32_t id = 0;
    int asset = -1;
    int under = -1;                           // drawn first with the same quads: the original, opaque
    bool wide = false;                        // side quads beyond the original's 320 (the scissor too)
    float prim[4]{1, 1, 1, 1};                // the combiner is TEXEL0 * PRIM (fades)
    float sample_extent[4]{};                 // source coordinates used to sample the HD image
    std::vector<Quad> quads;
};

int width = 0, height = 0, source_width = 0, source_height = 0;
std::vector<Asset> assets;
std::map<std::pair<uint16_t, uint16_t>, int> by_ids;
// Original battle skies drawn whole like the HD ones (no HD pack, or the original images),
// and the opaque originals under the HD first layers: added while playing, into capacity
// reserved once so the render thread's references hold.
std::map<std::tuple<uint16_t, uint16_t, bool>, int> rom_ids;
constexpr size_t kAssetCapacity = 1024;
bool hooks_set = false;
std::mutex asset_mutex;
std::condition_variable asset_loaded;
std::array<Draw, kRing> ring;
std::mutex ring_mutex;
uint32_t next_id = 1;
#ifndef SRW64_GL_ONLY
RT64::NativeMeshClassify *previous_classify{};
RT64::NativeMeshRender *previous_render{};
std::unique_ptr<gpu::Program> program;      // src/host/shaders/HdBackground{VS,PS}.hlsl
#endif
std::atomic<uint64_t> rewritten{}, rendered{}, skipped{}, unexpected{}, decoded{};
std::ofstream dump;          // SRW64_BG_DUMP: the first draw of each picture without HD, for new layouts
std::set<std::pair<uint16_t, uint16_t>> dumped;
std::filesystem::path output;

uint32_t word(const uint8_t* rdram, uint32_t address) {
    uint32_t value; std::memcpy(&value, rdram + (address & 0x1FFFFFFF), 4); return value;
}
void put(uint8_t* rdram, uint32_t address, uint32_t value) {
    std::memcpy(rdram + (address & 0x1FFFFFFF), &value, 4);
}
uint16_t half(const uint8_t* rdram, uint32_t address) {
    uint16_t value; std::memcpy(&value, rdram + ((address & 0x1FFFFFFF) ^ 2), 2); return value;
}
// A resource handle (sprite sub-record +0xC/+0xE) -> ROM resource id.
bool resource(const uint8_t* rdram, int16_t handle, uint16_t& id) {
    if (handle < 0 || uint32_t(handle) >= kHandleCount) return false;
    const uint32_t record = kHandles + uint32_t(handle) * kHandleSize;
    if (half(rdram, record) != 1) return false;
    id = half(rdram, record + 2);
    return true;
}

bool hd_enabled() {
    return !presentation::image_mode.enabled() || presentation::image_mode.current() == 1;
}
// The slot's layer kind (+1, the table at 800C5960): 2, 3 and 9 place it by the pitch,
// 10 and 11 keep it still; 4-7 drift up or down on their own and wrap by design.
uint8_t layer_kind(const uint8_t* rdram, uint32_t slot) {
    return rdram[((kSlots + slot * kSlotSize + 1) & 0x1FFFFFFF) ^ 3];
}
bool pitch_kind(uint8_t kind) { return kind == 2 || kind == 3 || kind == 9; }
// A battle sky drawn whole across the screen in one draw, so no seam shows where the side
// copies would meet the picture: only without the bands (automatic aspect,
// battle_hud.cpp); at 4:3 the top band hides the wrapped rows as in the original, and the
// sky is drawn as the game draws it.
// The sky layers are slots 0-4, the ones 80085740 moves by their kind; other slots drawn
// by 80095974 (the battle's scrolling effect layer, slot 0x19) are no sky, whatever that
// byte holds.
bool pitch_layer(const uint8_t* rdram, uint32_t slot) {
    if (slot > 4) return false;
    const uint8_t kind = layer_kind(rdram, slot);
    return (pitch_kind(kind) || kind == 10 || kind == 11) && frame::wide && wide_map::battle_shown();
}
// A sky layer that drifts up or down on its own (kinds 4-7, the space and other-world
// starfields) or stands still (kind 8, 80085328 zeroes both speeds: the vortex 6107 and
// the streaks 6097): wider than 4:3 the game draws it a period to each side
// (game_hooks.cpp), in the original's art. In HD only its own draw was replaced, so the
// sides kept the original and a seam showed at the 4:3 edges (a player's recording,
// 2026-10-19). With an HD picture it is drawn whole like a pitch-placed sky, repeating
// every 320 by 240 as the game wraps it. A still one is drawn whole without one too, from
// the ROM: a period to each side would break the Earth 6068's curved horizon at the 4:3
// edges (a player's picture, 2026-11-05).
bool drift_layer(const uint8_t* rdram, uint32_t slot) {
    if (slot > 4) return false;
    const uint8_t kind = layer_kind(rdram, slot);
    return kind >= 4 && kind <= 8 && frame::wide && wide_map::battle_shown();
}
// A battle sky's first layer (slots 0-2; the second is 3/4, the scrolling effects 0x19).
// The game draws it with entry 0 opaque in its colour, the lit windows of the ruins'
// towers (6075): drawn see-through, they showed whatever the frame held there before
// (a unit, a beam) as specks (player report, 2026-10-11).
bool first_layer(uint32_t slot) { return slot <= 2 && wide_map::battle_shown(); }
// The picture's (image, palette) asset, or -1.
int asset_of(const uint8_t* rdram, uint32_t slot, uint32_t sub) {
    if (slot >= 300 || sub >= 4) return -1;
    const uint32_t record = kSlots + slot * kSlotSize + kSubBase + sub * kSubSize;
    uint16_t image = 0, palette = 0;
    if (!resource(rdram, int16_t(half(rdram, record + 0xC)), image) || !resource(rdram, int16_t(half(rdram, record + 0xE)), palette)) return -1;
    const auto found = by_ids.find({image, palette});
    return found == by_ids.end() ? -1 : found->second;
}
// The original picture as an asset of its own, made on first use; -1 without the ROM.
int rom_asset(uint16_t image, uint16_t palette, bool opaque) {
    std::lock_guard lock(asset_mutex);
    if (const auto found = rom_ids.find({image, palette, opaque}); found != rom_ids.end()) return found->second;
    if (!rom_art::ready() || assets.size() >= assets.capacity()) return -1;
    if (rom_art::picture_ci4(image, palette).width != source_width) { rom_ids[{image, palette, opaque}] = -1; return -1; }
    Asset asset;
    asset.image = image; asset.palette = palette; asset.rom = true; asset.opaque = opaque;
    asset.width = source_width; asset.height = source_height;
    asset.extent[2] = float(source_width); asset.extent[3] = float(source_height);
    assets.push_back(std::move(asset));
    return rom_ids[{image, palette, opaque}] = int(assets.size() - 1);
}

// Premultiplied RGBA with a box-filtered mip chain (any size; odd edges clamp).
void decode(Asset& asset) {
    int w = 0, h = 0, n = 0;
    std::vector<uint8_t> level;
    if (asset.rom) {
        auto picture = rom_art::picture_ci4(asset.image, asset.palette, asset.opaque);
        if (picture.width != asset.width || picture.height != asset.height)
            throw std::runtime_error("Cannot decode the original picture " + std::to_string(asset.image));
        w = picture.width; h = picture.height; level = std::move(picture.rgba);
    } else {
        // PNG, or the released pack's JPEG with its alpha beside it (compress_hd.py).
        auto picture = presentation::load_rgba(asset.file, asset.alpha);
        if (picture.width != asset.width || picture.height != asset.height)
            throw presentation::ImageError("HD background size differs from the manifest: " + asset.file.string());
        w = picture.width; h = picture.height; level = std::move(picture.pixels);
    }
    for (size_t i = 0; i < level.size(); i += 4)
        for (int c = 0; c < 3; ++c) level[i + c] = uint8_t((level[i + c] * level[i + 3] + 127) / 255);
    asset.levels.clear(); asset.sizes.clear();
    asset.levels.push_back(std::move(level)); asset.sizes.push_back({w, h});
    while (w > 1 || h > 1) {
        const auto& src = asset.levels.back();
        const int dw = std::max(1, w / 2), dh = std::max(1, h / 2);
        std::vector<uint8_t> next(size_t(dw) * dh * 4);
        for (int y = 0; y < dh; ++y)
            for (int x = 0; x < dw; ++x)
                for (int c = 0; c < 4; ++c) {
                    const auto at = [&](int xx, int yy) { return src[(size_t(std::min(yy, h - 1)) * w + std::min(xx, w - 1)) * 4 + c]; };
                    next[(size_t(y) * dw + x) * 4 + c] = uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                }
        asset.levels.push_back(std::move(next)); asset.sizes.push_back({dw, dh});
        w = dw; h = dh;
    }
    ++decoded;
}

#ifdef SRW64_GL_RENDERER
// The GL renderer's picture: the prepared, compressed copy where there is one (the Switch,
// hd_texture.hpp), else the decoded level 0 (the original pictures from the ROM too).
void gl_prepare(Asset& asset) {
    hd_texture::Compressed c;
    if (!asset.rom && hd_texture::load(asset.file, c) && int(c.width) == asset.width && int(c.height) == asset.height) {
        asset.gl_pixels = c.data; asset.gl_format = c.format; asset.gl_levels = c.levels;
        ++decoded;
        return;
    }
    decode(asset);
    asset.gl_pixels = std::make_shared<const std::vector<uint8_t>>(std::move(asset.levels.front()));
    asset.gl_format = 0; asset.gl_levels = 1;
    asset.levels.clear(); asset.sizes.clear();
}

#endif
// Decoded for the running renderer, if it is not. The work is done without the lock (a sky
// takes a phone some 200 ms, and the renderer looks up other pictures meanwhile); a thread
// that finds another at it waits.
bool ensure(Asset& asset) {
    std::unique_lock lock(asset_mutex);
    asset_loaded.wait(lock, [&] { return !asset.loading; });
    if (asset.failed) return false;
    asset.used = std::chrono::steady_clock::now();
#ifdef SRW64_GL_RENDERER
    const bool gl = renderer_mode::gl();
    if (gl ? asset.gl_pixels != nullptr : asset.textures || !asset.levels.empty()) return true;
#else
    if (asset.textures || !asset.levels.empty()) return true;
#endif
    Asset work;
    work.image = asset.image; work.palette = asset.palette; work.rom = asset.rom; work.opaque = asset.opaque;
    work.file = asset.file; work.alpha = asset.alpha; work.width = asset.width; work.height = asset.height;
    asset.loading = true;
    lock.unlock();
    // Publish the result before waking waiters, even for unexpected exceptions.
    auto finish = [&](bool failed) {
        asset.loading = false;
        asset.failed = failed;
        asset.used = std::chrono::steady_clock::now();
        lock.unlock();
        asset_loaded.notify_all();
    };
    try {
#ifdef SRW64_GL_RENDERER
        if (gl) gl_prepare(work);
        else
#endif
        decode(work);
    } catch (const presentation::ImageError& error) {
        lock.lock();
        finish(true);
        hd_texture::left_out(error.what());
        return false;
    } catch (...) {
        lock.lock();
        finish(false);
        throw;
    }
    lock.lock();
#ifdef SRW64_GL_RENDERER
    if (gl) { asset.gl_pixels = std::move(work.gl_pixels); asset.gl_format = work.gl_format; asset.gl_levels = work.gl_levels; }
    else
#endif
    { asset.levels = std::move(work.levels); asset.sizes = std::move(work.sizes); }
    finish(false);
    return true;
}

#ifdef SRW64_GL_RENDERER
// What render() draws, as the GL renderer's quads: the opaque original first (its UVs in
// the 4:3 picture), then the HD picture, PRIM as the tint.
bool gl_quads(uint32_t id, std::vector<native_quads::Quad>& out) {
    if ((id & 0xFFFF0000u) != kIdBase) return false;
    Draw draw;
    {
        std::lock_guard lock(ring_mutex);
        draw = ring[id % kRing];
    }
    if (draw.id != (id & 0xFFFF) || draw.asset < 0 || draw.quads.empty()) return true;
    std::lock_guard lock(asset_mutex);
    const auto emit = [&](const Asset& asset, bool under) {
        if (!asset.gl_pixels) return;
        for (const auto& quad : draw.quads) {
            native_quads::Quad q;
            q.pixels = asset.gl_pixels;
            q.width = uint32_t(asset.width); q.height = uint32_t(asset.height);
            q.format = asset.gl_format; q.levels = asset.gl_levels;
            std::copy(quad.rect, quad.rect + 4, q.rect);
            std::copy(quad.uv, quad.uv + 4, q.uv);
            if (under) {
                const auto& e = draw.sample_extent;
                for (int c : {0, 2}) q.uv[c] = (e[0] + q.uv[c] * (e[2] - e[0])) / source_width;
                for (int c : {1, 3}) q.uv[c] = (e[1] + q.uv[c] * (e[3] - e[1])) / source_height;
            }
            std::copy(draw.prim, draw.prim + 4, q.color);
            q.whole = draw.wide;
            q.label = under ? "background-under" : "background";
            out.push_back(std::move(q));
        }
    };
    if (draw.under >= 0) emit(assets[size_t(draw.under)], true);
    emit(assets[size_t(draw.asset)], false);
    ++rendered;
    return true;
}
#endif
#ifndef SRW64_GL_ONLY
uint32_t classify(RT64::State* state, const RT64::DisplayList* dl) {
    const RT64::DisplayList& tag = dl[-1];
    if (tag.w0 == kTagW0 && (tag.w1 & 0xFFFF0000u) == kTagW1) return kIdBase | (tag.w1 & 0xFFFF);
    return previous_classify ? previous_classify(state, dl) : 0;
}

// Workload thread (gpu::on_idle_check). One picture shows at a time, but a battle's sky holds
// 25 MB and there are over a hundred: only the last two stay once idle, so that going back and
// forth between two pages decodes nothing. The small originals from the ROM stay.
void release_idle() {
    std::lock_guard lock(asset_mutex);
    const auto now = std::chrono::steady_clock::now();
    std::vector<Asset*> large;
    for (auto& asset : assets)
        if (asset.textures && asset.texture->bytes() >= gpu::kLargePicture) large.push_back(&asset);
    // Read ahead for a battle that did not come, or left undrawn.
    for (auto& asset : assets)
        if (!asset.textures && !asset.levels.empty() && now - asset.used > gpu::kIdle) { asset.levels = {}; asset.sizes.clear(); }
    std::sort(large.begin(), large.end(), [](const Asset* a, const Asset* b) { return a->used > b->used; });
    for (size_t i = 2; i < large.size(); ++i)
        if (now - large[i]->used > gpu::kIdle) { large[i]->textures.reset(); large[i]->texture.reset(); }
}

// Workload thread: upload on first use.
plume::RenderDescriptorSet* textures_for(Asset& asset, plume::RenderCommandList* list) {
    std::lock_guard lock(asset_mutex);
    if (asset.textures) return asset.textures.get();
    if (asset.levels.empty()) return nullptr;
    asset.texture = std::make_unique<gpu::Texture>(uint32_t(asset.width), uint32_t(asset.height), plume::RenderFormat::R8G8B8A8_UNORM,
                                                   std::move(asset.levels));
    asset.levels.clear(); asset.sizes.clear();
    if (!asset.texture->upload(list)) return nullptr;
    gpu::Texture* const textures[] = {asset.texture.get()};
    asset.textures = program->bind_textures(textures);
    return asset.textures.get();
}

void trim_layer() {
    std::lock_guard lock(asset_mutex);
    for (auto& asset : assets) {
        if (asset.textures || asset.texture) {
            struct Held { std::unique_ptr<gpu::Texture> texture; std::unique_ptr<plume::RenderDescriptorSet> set; };
            gpu::retire(std::make_shared<Held>(Held{std::move(asset.texture), std::move(asset.textures)}));
        }
        asset.levels.clear(); asset.levels.shrink_to_fit(); asset.sizes.clear();
    }
}

bool render(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const RT64::NativeMeshDraw& call) {
    if ((call.id & 0xFFFF0000u) != kIdBase) return previous_render ? previous_render(list, framebuffer, call) : false;
    Draw draw;
    {
        std::lock_guard lock(ring_mutex);
        draw = ring[call.id % kRing];
    }
    if (draw.id != (call.id & 0xFFFF) || draw.asset < 0 || !program || draw.quads.empty()) { ++skipped; return true; }
    auto* textures = textures_for(assets[size_t(draw.asset)], list);
    auto* under = draw.under >= 0 ? textures_for(assets[size_t(draw.under)], list) : nullptr;
    if (!textures) { ++skipped; return true; }
    // HdBackgroundVS/PS data: resolution, PRIM, then rect and uv per quad.
    std::vector<float> data(8 + draw.quads.size() * 8);
    gpu::frame_resolution(call, &data[0]);
    std::memcpy(&data[4], draw.prim, sizeof(draw.prim));
    std::memcpy(&data[8], draw.quads.data(), draw.quads.size() * sizeof(Quad));
    gpu::State state;
    state.blend = gpu::Blend::premultiplied;
    // The side quads lie outside the original's scissor (the whole picture instead).
    RT64::NativeMeshDraw wide = call;
    if (draw.wide) wide.scissor = {0, 0, int32_t(call.viewport.width), int32_t(call.viewport.height)};
    for (auto* set : {under, textures}) {
        if (!set) continue;
        // The opaque ROM underlay has 4:3 UVs even when its HD overlay is wider.
        // Only transparent pixels reveal it; the outpainted margins are opaque.
        std::memcpy(&data[8], draw.quads.data(), draw.quads.size() * sizeof(Quad));
        if (set == under) {
            const auto& e = draw.sample_extent;
            for (size_t q = 0; q < draw.quads.size(); ++q) {
                for (int c : {4, 6}) data[8 + q * 8 + c] = (e[0] + data[8 + q * 8 + c] * (e[2] - e[0])) / source_width;
                for (int c : {5, 7}) data[8 + q * 8 + c] = (e[1] + data[8 + q * 8 + c] * (e[3] - e[1])) / source_height;
            }
        }
        if (!program->begin(list, framebuffer, wide, state, set, gpu::push_data(data.data(), data.size() * sizeof(float)))) {
            ++skipped;
            return true;
        }
        list->drawInstanced(4, uint32_t(draw.quads.size()), 0, 0);
    }
    ++rendered;
    return true;
}
#endif
}

void initialize(const std::filesystem::path& directory) {
    if (hooks_set) return;
    hooks_set = true;
    output = directory;
    assets.reserve(kAssetCapacity);
    if (!source_width) { source_width = int(frame::kWidth); source_height = int(frame::kHeight); }
    // Both where the host has both renderers (renderer_mode.hpp): only the running one asks.
#ifdef SRW64_GL_RENDERER
    native_quads::add(gl_quads);
#endif
#ifndef SRW64_GL_ONLY
    previous_classify = RT64::GetNativeMeshClassify();
    previous_render = RT64::GetNativeMeshRender();
    RT64::SetNativeMeshHooks(classify, render);
#endif
}

void configure(const std::filesystem::path& art_directory, const std::filesystem::path& directory) {
    initialize(directory);
    output = directory;
    if (std::getenv("SRW64_BG_DUMP")) dump.open(directory / "background-draws.jsonl");
    const auto spec_path = art_directory / "srw64-backgrounds-hd.json";
    if (!std::filesystem::exists(spec_path)) return;
    const json spec = json::parse(app::read_text(spec_path, 64u << 20));
    if (spec.at("schema") != "srw64.background-images.v1") throw std::runtime_error("Unsupported HD background specification");
    width = spec.at("size")[0]; height = spec.at("size")[1];
    source_width = spec.at("source_size")[0]; source_height = spec.at("source_size")[1];
    if (width < source_width || height < source_height || width > 8192 || height > 8192)
        throw std::runtime_error("Unsupported HD background size");
    for (const auto& row : spec.at("images")) {
        Asset asset;
        asset.image = row.at("image").get<uint16_t>();
        asset.palette = row.at("palette").get<uint16_t>();
        asset.file = art_directory / row.at("file").get<std::string>();
        asset.width = row.contains("size") ? row["size"][0].get<int>() : width;
        asset.height = row.contains("size") ? row["size"][1].get<int>() : height;
        const auto extent = row.value("extent", json::array({0, 0, source_width, source_height}));
        for (int i = 0; i < 4; ++i) asset.extent[i] = extent.at(i).get<float>();
        if (asset.width <= 0 || asset.height <= 0 || asset.width > 8192 || asset.height > 8192 ||
            asset.extent[0] > 0 || asset.extent[1] > 0 || asset.extent[2] < source_width || asset.extent[3] < source_height)
            throw std::runtime_error("Unsupported HD background size or extent: " + asset.file.string());
        asset.alpha = row.contains("alpha") ? art_directory / row["alpha"].get<std::string>() : std::filesystem::path();
        if (!hd_texture::present(asset.file, asset.alpha)) continue;
        if (!by_ids.emplace(std::make_pair(asset.image, asset.palette), int(assets.size())).second)
            throw std::runtime_error("Duplicate HD background identity");
        if (assets.size() >= assets.capacity()) throw std::runtime_error("Too many HD backgrounds");
        assets.push_back(std::move(asset));
    }
    fprintf(stderr, "SRW64_HD_BACKGROUNDS loaded %zu background(s) at %dx%d\n", assets.size(), width, height);
}

bool battle_sky(const uint8_t* rdram, uint32_t slot, uint32_t sub) {
    const bool drift = drift_layer(rdram, slot);
    if (!drift && !pitch_layer(rdram, slot)) return false;
    // Decide before suppressing the game's wrapped strips. A bad drifting
    // picture needs the same original draw as a missing one.
    if (hd_enabled()) {
        const int index = asset_of(rdram, slot, sub);
        if (index >= 0 && ensure(assets[size_t(index)])) return true;
    }
    if (drift && layer_kind(rdram, slot) != 8) return false;
    if (slot >= 300 || sub >= 4) return false;
    const uint32_t record = kSlots + slot * kSlotSize + kSubBase + sub * kSubSize;
    uint16_t image = 0, palette = 0;
    return resource(rdram, int16_t(half(rdram, record + 0xC)), image) && resource(rdram, int16_t(half(rdram, record + 0xE)), palette) &&
           rom_asset(image, palette, first_layer(slot)) >= 0;
}

namespace {
// A sky the camera's pitch places: the whole picture from its origin (where its texel 0,0
// lands, from any tile: screen minus texel, wrapped back near the screen's top-left),
// enlarged by kSkyZoom about its bottom edge and repeated across the screen at the
// enlarged period; below a sky the pitch lifted, its last rows again, as the original's
// rows would wrap there otherwise (game_hooks.cpp's wrapper does the same without HD).
// The game keeps a sky's horizontal place modulo 320; at the enlarged period a wrap would
// jump. Each slot's place is followed frame to frame without wrapping.
float unwrapped_x(uint32_t slot, float x) {
    static std::array<float, 300> last{}, total{};
    static std::array<uint64_t, 300> seen{};
    static uint64_t frame_count = 0;
    ++frame_count;
    if (frame_count - seen[slot] > 30) total[slot] = x;         // a new battle or a new sky (calls, a few per frame)
    else {
        float d = x - last[slot];
        if (d > 160) d -= 320;
        if (d < -160) d += 320;
        total[slot] += d;
    }
    last[slot] = x; seen[slot] = frame_count;
    return total[slot];
}
// `below` says the picture tiles down as well (the rock wall 6078, its HD picture): under its
// bottom edge comes its top, where the last rows again would cut the rock in a straight line.
constexpr uint16_t kRockWall = 6078;
void sky_quads(Draw& record, float origin_x, float origin_y, float zoom, bool below) {
    const float side = frame::wide ? (float(frame::picture_width) - frame::kWidth) / 2 : 0;
    const float period = source_width * zoom, bottom = origin_y + source_height, top = bottom - source_height * zoom;
    const float gap = frame::kHeight - bottom;            // rows below the picture's bottom edge
    const float share = gap / (source_height * zoom), v0 = below ? 0 : 1 - share, v1 = below ? share : 1;
    float x = origin_x - period * std::ceil((origin_x + side) / period);
    record.quads.clear();
    for (; x < frame::kWidth + side; x += period) {
        record.quads.push_back({{x, top, x + period, bottom}, {0, 0, 1, 1}});
        if (gap > 0.25f) record.quads.push_back({{x, bottom, x + period, frame::kHeight}, {0, v0, 1, v1}});
    }
    record.wide = true;
}
// A drifting sky: the picture repeated across the screen and down it from its origin, every
// 320 by 240, as the game's drawer wraps it.
void wrap_quads(Draw& record, float origin_x, float origin_y) {
    const float side = frame::wide ? (float(frame::picture_width) - frame::kWidth) / 2 : 0;
    const float w = source_width, h = source_height;
    record.quads.clear();
    for (float y = origin_y - h * std::ceil(origin_y / h); y < frame::kHeight; y += h)
        for (float x = origin_x - w * std::ceil((origin_x + side) / w); x < frame::kWidth + side; x += w)
            record.quads.push_back({{x, y, x + w, y + h}, {0, 0, 1, 1}});
    record.wide = true;
}
}  // namespace

void gpu_init() {
#ifndef SRW64_GL_ONLY
    // One linear, mipmapped, clamped sampler after the picture.
    program = std::make_unique<gpu::Program>("HdBackground", 1, std::vector<gpu::Sampler>{{.linear = true, .mipmaps = true}});
    gpu::on_idle_check(release_idle);
#endif
}

bool rewrite(uint8_t* rdram, const BackgroundDraw& draw) {
    if (draw.slot >= 300 || draw.sub >= 4) return false;
    const uint32_t sub = kSlots + draw.slot * kSlotSize + kSubBase + draw.sub * kSubSize;
    uint16_t image = 0, palette = 0;
    if (!resource(rdram, int16_t(half(rdram, sub + 0xC)), image) || !resource(rdram, int16_t(half(rdram, sub + 0xE)), palette)) return false;
    const auto found = by_ids.find({image, palette});
    if (found == by_ids.end() && dump.is_open() && dumped.insert({image, palette}).second) {
        json words = json::array();
        for (uint32_t p = draw.dl_begin; p + 8 <= draw.dl_end && words.size() < 400; p += 8) words.push_back({word(rdram, p), word(rdram, p + 4)});
        dump << json({{"slot", draw.slot}, {"sub", draw.sub}, {"image", image}, {"palette", palette}, {"words", words}}).dump() << '\n';
        dump.flush();
    }
    // A sky the pitch places or a still one is drawn whole in either image mode: its HD
    // picture, or the original decoded from the ROM; other pictures only in HD.
    const bool sky = pitch_layer(rdram, draw.slot), first = first_layer(draw.slot);
    int chosen = found != by_ids.end() && hd_enabled() ? found->second : -1;
    // Choose the fallback before computing UVs or touching the display list.
    if (chosen >= 0 && !ensure(assets[size_t(chosen)])) chosen = -1;
    // The HD pictures keep entry 0 transparent: a first layer's original goes under them.
    const bool still = draw.slot <= 4 && layer_kind(rdram, draw.slot) == 8;
    const bool plain = chosen >= 0 && assets[size_t(chosen)].extent[0] == 0 && assets[size_t(chosen)].extent[2] == float(source_width);
    const int under = chosen >= 0 && first && (plain || still) ? rom_asset(image, palette, true) : -1;
    if (chosen < 0 && (sky || (still && drift_layer(rdram, draw.slot)))) chosen = rom_asset(image, palette, first);
    if (chosen < 0) return false;
    // A drifting sky is drawn whole only with its HD picture, a still one with either (battle_sky).
    const bool drift = !sky && drift_layer(rdram, draw.slot);
    // The drawer sets PRIM once, then per 32x32 tile: SETTIMG (the picture), LOADTILE of
    // the tile's region (image coordinates), SETTILESIZE to (0,0)-(31,31) and TEXRECT
    // (E4, E1, F1) at the tile's screen position with S/T from the tile's origin.
    Draw record;
    record.asset = chosen;
    record.under = under;
    float extent[4];
    std::copy(std::begin(assets[size_t(record.asset)].extent), std::end(assets[size_t(record.asset)].extent), extent);
    if (!frame::wide && still && extent[0] < 0 && extent[2] > source_width) {
        // Integer outpaint canvases round the ideal 16:9 width (1708 rather than
        // 1706 2/3 at 4x). At 4:3 sample the exact original-sized centre crop.
        const auto& asset = assets[size_t(record.asset)];
        const float scale = float(asset.height) / source_height;
        const float side = (asset.width / scale - source_width) / 2;
        if (std::abs(side + extent[0]) < 0.5f && std::abs(side - extent[2] + source_width) < 0.5f) {
            extent[0] = -side; extent[2] = source_width + side;
        }
    }
    std::copy(std::begin(extent), std::end(extent), record.sample_extent);
    std::vector<uint32_t> rects;
    float load[4]{}, tile[2]{};
    float columns = 1;  // picture pixels per loaded texel: 2 when CI4 is loaded as 8-bit (starfield)
    bool loaded = false;
    int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    float origin[2]{};   // where texel (0, 0) lands, from the first tile
    for (uint32_t p = draw.dl_begin; p + 8 <= draw.dl_end; p += 8) {
        const uint32_t w0 = word(rdram, p), w1 = word(rdram, p + 4), op = w0 >> 24;
        if (op == 0xFD && ((w0 >> 19) & 3) == 1) {
            // 8-bit SETTIMG: 2 pixels a texel for a CI4 picture loaded as 8-bit (its row is
            // half its width), 1 for a CI8 one. Whole numbers: the scrolling nebula 3186 is
            // 352 wide (row 176), and 320 / 176 squeezed its HD tiles by 320/352, which
            // showed as a break at x 29 that the wide stretch took outside 4:3 (2026-11-25).
            columns = std::max(1.f, std::round(float(source_width) / float((w0 & 0xFFF) + 1)));
        } else if (op == 0xFA) {
            for (int c = 0; c < 4; ++c) record.prim[c] = float((w1 >> (24 - 8 * c)) & 0xFF) / 255.f;
        } else if (op == 0xF4) {
            load[0] = ((w0 >> 12) & 0xFFF) / 4.f * columns; load[1] = (w0 & 0xFFF) / 4.f;
            load[2] = (((w1 >> 12) & 0xFFF) / 4.f + 1) * columns; load[3] = (w1 & 0xFFF) / 4.f + 1;
            loaded = true;
        } else if (op == 0xF2 && ((w1 >> 24) & 7) == 0) {
            tile[0] = ((w0 >> 12) & 0xFFF) / 4.f; tile[1] = (w0 & 0xFFF) / 4.f;  // render tile 0 origin
        } else if (op == 0xE4 && p + 24 <= draw.dl_end) {
            if (word(rdram, p + 8) >> 24 != 0xE1 || word(rdram, p + 16) >> 24 != 0xF1 || !loaded || rects.size() >= kMaxRects) {
                ++unexpected; return false;
            }
            const uint32_t st = word(rdram, p + 12), d = word(rdram, p + 20);
            const float sx0 = ((w1 >> 12) & 0xFFF) / 4.f, sy0 = (w1 & 0xFFF) / 4.f;
            const float sx1 = ((w0 >> 12) & 0xFFF) / 4.f, sy1 = (w0 & 0xFFF) / 4.f;
            const float s = int16_t(st >> 16) / 32.f, t = int16_t(st & 0xFFFF) / 32.f;
            const float dsdx = int16_t(d >> 16) / 1024.f, dtdy = int16_t(d & 0xFFFF) / 1024.f;
            // Texel (s, t) of tile 0 is picture pixel load origin + (s, t) - tile origin.
            const float u0 = load[0] + s - tile[0], v0 = load[1] + t - tile[1];
            // Original picture pixels to the HD picture's coordinates through its extent.
            const float* e = extent;
            const auto u = [&](float x) { return (x - e[0]) / (e[2] - e[0]); };
            const auto v = [&](float y) { return (y - e[1]) / (e[3] - e[1]); };
            Quad q{{sx0, sy0, sx1, sy1}, {u(u0), v(v0), u(u0 + (sx1 - sx0) * dsdx), v(v0 + (sy1 - sy0) * dtdy)}};
            record.quads.push_back(q);
            if (rects.empty()) { origin[0] = sx0 - u0; origin[1] = sy0 - v0; }
            x0 = std::min<int32_t>(x0, (w1 >> 12) & 0xFFF); y0 = std::min<int32_t>(y0, w1 & 0xFFF);
            x1 = std::max<int32_t>(x1, (w0 >> 12) & 0xFFF); y1 = std::max<int32_t>(y1, w0 & 0xFFF);
            rects.push_back(p);
            p += 16;
        }
    }
    if (rects.empty() || x1 <= x0 || y1 <= y0) { ++unexpected; return false; }
    if (sky) {
        float ox = std::fmod(origin[0], float(source_width)), oy = std::fmod(origin[1], float(source_height));
        if (ox < 0) ox += source_width;
        if (oy > source_height / 2.f) oy -= source_height;
        if (oy <= -source_height / 2.f) oy += source_height;
        // Still skies keep their size; the ones the pitch places are enlarged (kSkyZoom).
        sky_quads(record, unwrapped_x(draw.slot, ox), oy, pitch_kind(layer_kind(rdram, draw.slot)) ? kSkyZoom : 1.f,
                  image == kRockWall && !assets[size_t(chosen)].rom);
    } else if (drift) {
        float ox = std::fmod(origin[0], float(source_width)), oy = std::fmod(origin[1], float(source_height));
        if (ox < 0) ox += source_width;
        if (oy < 0) oy += source_height;
        const float side = (float(frame::picture_width) - frame::kWidth) / 2;
        if (still && side > 0.25f) {
            // A still sky (kind 8) does not move with the camera: wider than 4:3 its picture
            // is enlarged about the screen's centre until it spans the width, and its top and
            // bottom rows are cut. No copy meets another, so no seam shows (the vortex 6107
            // and its arms 6106 do not wrap at their edges). Both layers take the same scale,
            // so they stay aligned. This needs no wider art: the HD pack's own 4:3 pictures
            // serve (2026-10-20, chosen over outpainted sides, which still showed a join);
            // a picture with a wider extent gives only its 4:3 part.
            if (ox > source_width / 2.f) ox -= source_width;
            if (oy > source_height / 2.f) oy -= source_height;
            const float zoom = (frame::kWidth + 2 * side) / frame::kWidth, cx = frame::kWidth / 2.f, cy = frame::kHeight / 2.f;
            const auto u = [&](float x) { return (x - extent[0]) / (extent[2] - extent[0]); };
            const auto v = [&](float y) { return (y - extent[1]) / (extent[3] - extent[1]); };
            record.quads.clear();
            record.quads.push_back({{cx + (ox - cx) * zoom, cy + (oy - cy) * zoom,
                                     cx + (ox + source_width - cx) * zoom, cy + (oy + source_height - cy) * zoom},
                                    {u(0), v(0), u(float(source_width)), v(float(source_height))}});
            record.wide = true;
        } else {
            wrap_quads(record, ox, oy);
        }
    }
    const float side = frame::wide ? (float(frame::picture_width) - frame::kWidth) / 2 : 0;
    const bool whole = x0 == 0 && x1 >= int32_t(frame::kWidth * 4) - 4;
    const float scroll_scale = wide_map::scrolling_effect_scale(draw.slot);
    if (scroll_scale > 1.f) {
        // Match the ROM's stretched rectangles while keeping this frame's
        // scrolled texture coordinates, including partial tiles at the wrap.
        constexpr float center = frame::kWidth / 2.f;
        for (Quad& q : record.quads)
            for (int edge : {0, 2}) q.rect[edge] = center + (q.rect[edge] - center) * scroll_scale;
        record.wide = true;
    } else if (sky || drift) {
    } else if (side > 0 && whole && -extent[0] >= side - 0.5f && extent[2] - source_width >= side - 0.5f) {
        // A picture drawn out past 4:3: its own sides fill the picture's.
        const float top = y0 / 4.f, bottom = y1 / 4.f;
        const float v0 = (top - extent[1]) / (extent[3] - extent[1]), v1 = (bottom - extent[1]) / (extent[3] - extent[1]);
        const auto u = [&](float x) { return (x - extent[0]) / (extent[2] - extent[0]); };
        record.quads.push_back({{-side, top, 0, bottom}, {u(-side), v0, u(0), v1}});
        record.quads.push_back({{frame::kWidth, top, frame::kWidth + side, bottom}, {u(frame::kWidth), v0, u(frame::kWidth + side), v1}});
        record.wide = true;
    } else if (image == kStarfield && side > 0 && whole) {
        // Mirrored edges: u runs back from each edge as far as the side reaches.
        const float reach = side / frame::kWidth;
        const float top = y0 / 4.f, bottom = y1 / 4.f, v0 = top / source_height, v1 = bottom / source_height;
        record.quads.push_back({{-side, top, 0, bottom}, {reach, v0, 0, v1}});
        record.quads.push_back({{frame::kWidth, top, frame::kWidth + side, bottom}, {1, v0, 1 - reach, v1}});
        record.wide = true;
    }
    for (const int index : {record.asset, record.under})
        if (index >= 0 && assets[size_t(index)].rom) ensure(assets[size_t(index)]);
    {
        std::lock_guard lock(ring_mutex);
        record.id = next_id;
        next_id = next_id % 0xFFFF + 1;
        ring[record.id % kRing] = record;
    }
    // The last rectangle becomes the marker covering the whole picture; the SETTILESIZE
    // before it carries the tag. The others become no-ops, except the first: when the
    // picture opens the frame (the world-map starfield), RT64 still has the frame's clear
    // pending and applies it with its next pass, wiping a native draw that came first.
    // Its own first tile starts that pass; the whole picture covers it later.
    const size_t marker = rects.size() - 1;
    for (size_t r = 0; r < rects.size(); ++r) {
        const uint32_t p = rects[r];
        if (r == 0 && marker > 0) continue;
        if (r == marker) {
            put(rdram, p, 0xE4000000 | uint32_t(x1) << 12 | uint32_t(y1));
            put(rdram, p + 4, uint32_t(x0) << 12 | uint32_t(y0));
            put(rdram, p + 8, 0xE1000000); put(rdram, p + 12, 0);
            put(rdram, p + 16, 0xF1000000); put(rdram, p + 20, 0x04000400);
            continue;
        }
        for (uint32_t k = 0; k < 24; k += 8) { put(rdram, p + k, 0); put(rdram, p + k + 4, 0); }
    }
    put(rdram, rects[marker] - 8, kTagW0); put(rdram, rects[marker] - 4, kTagW1 | record.id);
    ++rewritten;
    return record.wide;
}

void preload(uint16_t image, uint16_t palette) {
    if (!hd_enabled()) return;
    if (const auto found = by_ids.find({image, palette}); found != by_ids.end()) ensure(assets[size_t(found->second)]);
}

void trim_background() {
#ifndef SRW64_GL_ONLY
    trim_layer();
#endif
}
void shutdown() {
    if (!output.empty() && !assets.empty()) {
        size_t resident = 0;
        for (const auto& asset : assets) resident += asset.texture != nullptr;
        std::ofstream(output / "hd-background-summary.json") << json({{"schema", "srw64.hd-background-run.v1"},
            {"backgrounds", assets.size()}, {"size", {width, height}}, {"rewritten_draws", rewritten.load()},
            {"native_draws", rendered.load()}, {"skipped", skipped.load()}, {"unexpected_layout", unexpected.load()},
            {"decoded", decoded.load()}, {"resident_at_exit", resident}}).dump(2) << '\n';
    }
    for (auto& asset : assets) { asset.textures.reset(); asset.texture.reset(); asset.gl_pixels.reset(); }
#ifndef SRW64_GL_ONLY
    program.reset();
#endif
}
}
