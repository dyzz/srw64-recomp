#define HLSL_CPU
#include "native_sprite.hpp"
#include "app/runtime.hpp"
#include "run_files.hpp"
#include "native_quads.hpp"
#include "renderer_mode.hpp"
#include "hd_texture.hpp"
#include "battle_hud.hpp"
#include "battle_spread.hpp"
#include "kill_blast.hpp"
#include "wide_map.hpp"
#include "presentation/image_mode.hpp"
#include "presentation/rgba_file.hpp"
#ifndef SRW64_GL_ONLY
#include "hle/rt64_state.h"
#include "hle/rt64_workload.h"
#include "rhi/rt64_render_hooks.h"
#endif
#include "native_gpu.hpp"
#include "game_frame.hpp"
#include "json/json.hpp"
#include "stb/stb_image.h"
#include "app/rom_import_codec.hpp"
#include "librecomp/game.hpp"
#ifdef SRW64_NATIVE_DIALOGUE
#include "localization/catalog.hpp"
#include "mod_languages.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <list>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>

uint64_t srw64_current_vi();
namespace srw64::sprites {
namespace {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

// A G_NOOP carrying this tag immediately precedes the marker primitive.
constexpr uint32_t kTagW0 = 0x0053534E;      // G_NOOP, "SSN"
constexpr uint32_t kTagW1 = 0x534E0000;      // "SN" + 16-bit draw id
constexpr uint32_t kIdBase = 0x534E0000;     // native draw ids handed to RT64
constexpr size_t kRing = 1024;
constexpr size_t kResident = 48;             // the GL renderer: pictures kept before idle ones are released
constexpr auto kIdle = std::chrono::seconds(20);
constexpr uint32_t kSlots = 0x000FFA70, kSlotSize = 0xC4, kSubBase = 0x3C, kSubSize = 0x30;
constexpr uint32_t kHandles = 0x00160340, kHandleSize = 20, kHandleCount = 200;  // 8008A11C

struct Asset {
    std::string key;
    std::filesystem::path file;              // HD frame image
    std::optional<std::filesystem::path> alpha;
    std::function<TextImage()> render;       // native text
    bool preload = false;                   // short frames that cannot wait for on-demand decoding
    bool sequence = false;                  // of a blast (Sequence): always enlarged, so no mips, and gone when idle
    // A palette effect (hit flash, a gold super mode: 80099C88 rewrites the sprite's palette
    // in place) seen on a whole HD frame: the frame recoloured from the original palette's 16
    // colours to the ones the game draws with now.
    bool recolor = false;
    std::vector<uint16_t> recolor_from, recolor_to;
    enum State { idle, queued, ready, failed } state = idle;
    uint32_t width = 0, height = 0;
    float units[2]{}, origin[2]{};
    std::vector<std::vector<uint8_t>> levels;  // premultiplied RGBA8 mips, dropped after upload
    std::unique_ptr<gpu::Texture> texture;
    std::unique_ptr<plume::RenderDescriptorSet> set;
    std::shared_ptr<const std::vector<uint8_t>> gl_pixels;   // the GL renderer's (gl_quads)
    uint32_t gl_format = 0, gl_levels = 1;                     // a prepared copy's (hd_texture.hpp)
    Clock::time_point used{};
};
struct Image {
    uint16_t scene = 0, atlas = 0, palette = 0;
    std::set<uint8_t> frames;
    int asset = -1;
    float uv[4]{0, 0, 1, 1};
    bool wrap = false;
    // Drawn with whatever palette resource the game gives it (the defence effects
    // 801C4574 colours like the attacker's first actor): matched on scene, atlas and
    // frame, recoloured from `palette`, by the entries the frame uses only (a palette can
    // hold a colour again at an entry the picture never shows).
    bool any_palette = false;
    std::vector<uint16_t> indices;
    // Language packages' pictures for this one (art/<locale>/<file>), drawn in their locale.
    std::map<std::string, int> localized;
    // Other drawings of the same frame, for the fireballs of a unit shot down (fireball()).
    std::vector<int> variants;
    // The picture reaches this many of the original's pixels past the frame's parts on every
    // side: a beam's glow (docs/design/beam-effects.md).
    float margin = 0;
    // The game's alpha at which the picture is drawn solid: a script gives its beams three
    // quarters (190 of 255) for all their life, which on a light's white core shows the sky
    // through it. Below it the beam fades as the game has it.
    float solid = 1;
    // The frame drawn again for each step of the palette animation the game plays on it (the
    // cones of light, whose colours run along them): used while the live palette has these
    // colours, in place of a recoloured copy.
    struct Step { std::vector<std::pair<uint16_t, uint16_t>> colors; int asset = -1; std::vector<uint16_t> ahead; };
    std::vector<Step> steps;
    // The scenes an attack is set up with that lead to this frame: read as soon as one of them
    // is in a running script (watch_attack).
    std::vector<uint16_t> ahead;
};
// A unit's big blast as whole pictures (srw64-battle-sequences.json, battle-animation-rendering.md
// §6.4), in place of the two layers the game enlarges. Times are ticks of the blast, k in
// kill_blast.hpp, for a unit of the scale the art was made for (kill_blast::art_tick).
struct Sequence {
    struct Layer { uint16_t scene = 0, atlas = 0, palette = 0; };
    struct Picture { int k = 0, ticks = 1, asset = -1; float span = 0, grow = 1; };   // span: its width in the world's units
    struct Light { int k = 0; float rgb[3]{1, 1, 1}, strength = 0, radius = 0; };
    std::string name;
    Layer disc, last;                       // actors 5 and 6
    int growth_end = 0, end = 0;
    std::vector<Picture> pictures;          // by k
    std::vector<Light> lights;              // by k; between two of them, in proportion
};
struct Draw {
    uint32_t id = 0;
    int asset = -1;
    bool quad = false, wrap = false, text = false;
    bool wide = false;   // drawn past the original's 320 (a repeating picture), the scissor too
    float view_left = -1;   // >= 0: the widened map view's x = 0 in the picture (wide_map.hpp): a draw
                            // placed while the map is drawn wide (the map figures) goes with the units
    TextJob::Anchor anchor = TextJob::Anchor::center;
    float rect[4]{};      // union of the parts: screen x0,y0,x1,y1 (N64 px), or model x0,top,x1,bottom (y up)
    float at[2]{};        // Anchor::origin: where the image origin goes (screen N64 px)
    float z = 0;
    struct Item { int asset = -1; float at[2]{}, tint[3]{1, 1, 1}; };
    std::vector<Item> items;  // a UI text pass: many images in one draw
    float uv[4]{0, 0, 1, 1};
    float color[4]{1, 1, 1, 1};  // tint and prim alpha
    float unscaled = 0;       // > 0: the rectangle is in the world's own units; the sprite's scale (this
                              // much on this tick) is taken out of its matrix
};

bool installed = false;
Describe describe{};
// Game thread: a picture's recoloured variants in the order they were wanted, and the asset
// last drawn for it (stand-ins while a variant is being made).
std::map<int, std::vector<int>> variants_of;
std::map<int, int> last_drawn;
std::vector<std::unique_ptr<Asset>> assets;
std::map<std::string, int> by_key;
std::vector<Image> images;
std::vector<Sequence> sequences;              // read once, before anything draws
std::mutex image_mutex;                      // images: the art pack and the ROM register on different threads
// The game's own pictures for a language (the Korean title logo, docs/design/korean.md): in
// art/language-images.json beside the program, art/<locale>/<file> each. Drawn in either
// image mode; `file` is the HD pack's name of the picture, which a language package's
// art/<locale>/ uses too.
struct OwnImage { Image image; std::string file; };
std::vector<OwnImage> own_images;
std::mutex asset_mutex;                      // assets, levels and states cross threads
std::deque<int> queue;
std::deque<int> later;   // read ahead (watch_attack): taken only when nothing in `queue` waits
std::condition_variable queue_ready;
std::condition_variable preload_ready;
std::thread worker;
bool stopping = false;
std::array<Draw, kRing> ring;
std::mutex ring_mutex;
uint32_t next_id = 1;
#ifndef SRW64_GL_ONLY
RT64::NativeMeshClassify* previous_classify{};
RT64::NativeMeshRender* previous_render{};
std::unique_ptr<gpu::Program> program;
#endif      // src/host/shaders/HdSprite{VS,PS}.hlsl
std::atomic<uint64_t> rewritten{}, rendered{}, pending{}, skipped{}, unexpected{}, decoded{}, released{}, failures{};
std::atomic<uint64_t> text_placed{}, text_waiting{};
std::mutex log_mutex;
std::mutex scene_thumb_mutex;
std::map<std::string, std::string> scene_thumbs;   // the battle viewer's scene thumbnails
std::set<std::string> logged;
std::ofstream log;
std::filesystem::path output;

uint32_t word(const uint8_t* rdram, uint32_t address) {
    uint32_t value;
    std::memcpy(&value, rdram + (address & 0x1FFFFFFF), 4);
    return value;
}
void put(uint8_t* rdram, uint32_t address, uint32_t value) { std::memcpy(rdram + (address & 0x1FFFFFFF), &value, 4); }
// RDRAM holds big-endian words byte-swapped within each 32-bit word.
uint16_t half(const uint8_t* rdram, uint32_t address) {
    uint16_t value;
    std::memcpy(&value, rdram + ((address & 0x1FFFFFFF) ^ 2), 2);
    return value;
}
uint8_t byte(const uint8_t* rdram, uint32_t address) { return rdram[(address & 0x1FFFFFFF) ^ 3]; }

std::mutex palette_sources_mutex;
std::map<uint16_t, uint16_t> palette_sources;   // set_palette_sources

bool hd_enabled() { return !presentation::image_mode.enabled() || presentation::image_mode.current() == 1; }
// The game's own picture of this sprite in the reading language, unless a language package
// gives one (drawn by the HD pack's picture in HD image mode): the picture and its asset.
std::pair<const Image*, int> own_picture(const SceneId& id) {
#ifdef SRW64_NATIVE_DIALOGUE
    const auto locale = localization::snapshot()->locale;
    std::lock_guard lock(image_mutex);
    for (const auto& own : own_images) {
        const auto& image = own.image;
        if (image.scene != id.scene || image.atlas != id.atlas || image.palette != id.palette || !image.frames.count(id.frame)) continue;
        const auto at = image.localized.find(locale);
        if (at == image.localized.end()) return {};
        if (hd_enabled() && !mod_languages::art(locale, own.file).empty()) return {};
        return {&image, at->second};
    }
#else
    (void)id;
#endif
    return {};
}

void note(const std::string& key, json fields) {
    std::lock_guard lock(log_mutex);
    if (!log.is_open() || logged.size() > 4096 || !logged.insert(key).second) return;
    fields["vi"] = srw64_current_vi();
    log << fields.dump() << '\n';
    log.flush();
}

// A resource handle (sprite sub-record +0xA/+0xC/+0xE) -> (ROM resource, data address).
bool resource(const uint8_t* rdram, int16_t handle, uint16_t& id, uint32_t& data) {
    if (handle < 0 || uint32_t(handle) >= kHandleCount) return false;
    const uint32_t record = kHandles + uint32_t(handle) * kHandleSize;
    if (half(rdram, record) != 1) return false;
    id = half(rdram, record + 2);
    data = word(rdram, record + 0x10) & 0x1FFFFFFF;
    return data != 0 && data < 0x800000;
}

// Box-filtered mips of premultiplied RGBA8, any size, after the full image in levels[0].
void add_mips(std::vector<std::vector<uint8_t>>& levels, uint32_t w, uint32_t h) {
    while (w > 1 || h > 1) {
        const auto& src = levels.back();
        const uint32_t dw = std::max(1u, w / 2), dh = std::max(1u, h / 2);
        std::vector<uint8_t> next(size_t(dw) * dh * 4);
        for (uint32_t y = 0; y < dh; ++y)
            for (uint32_t x = 0; x < dw; ++x)
                for (int c = 0; c < 4; ++c) {
                    const auto at = [&](uint32_t xx, uint32_t yy) {
                        return uint32_t(src[(size_t(std::min(yy, h - 1)) * w + std::min(xx, w - 1)) * 4 + c]);
                    };
                    next[(size_t(y) * dw + x) * 4 + c] = uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) +
                                                                  at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                }
        levels.push_back(std::move(next));
        w = dw; h = dh;
    }
}

// RGBA5551 -> 8-bit RGB.
std::array<float, 3> rgb5551(uint16_t v) {
    return {float((v >> 11) & 31) * 255.f / 31.f, float((v >> 6) & 31) * 255.f / 31.f, float((v >> 1) & 31) * 255.f / 31.f};
}
// The HD picture through the palette change: each pixel takes the new colours of the four
// original palette colours nearest it (weighted by closeness), plus its own offset from them
// scaled by the brightness ratio, as tools/hd_ai/unit_extra_derive.py palette_swap does
// offline. Transparent palette entries (alpha bit clear) take no part.
//
// Which four are nearest depends only on the picture and its own palette, so a picture's
// map is found once (by the pixel's colour at 6 bits a channel) and kept for the palette
// animations that make a new colour set every frame: the title demo's units fade up from a
// black silhouette over some twenty frames, and each step would otherwise decode the file
// and search the palette again, so none was ready before the fade ended and the original's
// parts stood in. Worker thread only.
constexpr size_t kNearest = 4;
struct RecolorMap {
    std::string key;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;                      // straight alpha, as the file holds it
    std::vector<uint16_t> distinct;                 // each opaque original colour once, first entry first
    std::vector<std::array<float, 3>> src;          // their RGB
    std::vector<std::array<uint8_t, kNearest>> nearest;   // per pixel: indices into src (255: none)
};

std::shared_ptr<RecolorMap> recolor_map(const std::filesystem::path& file,
                                        const std::optional<std::filesystem::path>& alpha,
                                        const std::vector<uint16_t>& from) {
    static std::list<std::shared_ptr<RecolorMap>> cache;   // a few pictures, most recent first
    std::string key = file.string();
    if (alpha) key += "|" + alpha->string();
    for (const uint16_t c : from) { key += ','; key += std::to_string(c); }
    for (auto it = cache.begin(); it != cache.end(); ++it)
        if ((*it)->key == key) { auto map = *it; cache.erase(it); cache.push_front(map); return map; }
    auto map = std::make_shared<RecolorMap>();
    map->key = key;
    auto image = presentation::load_rgba(file, alpha);
    map->width = uint32_t(image.width); map->height = uint32_t(image.height);
    map->rgba = std::move(image.pixels);
    for (const uint16_t c : from)
        if ((c & 1) && std::find(map->distinct.begin(), map->distinct.end(), c) == map->distinct.end()) {
            map->distinct.push_back(c); map->src.push_back(rgb5551(c));
        }
    const auto& src = map->src;
    const size_t pixels = size_t(map->width) * map->height;
    map->nearest.assign(pixels, {255, 255, 255, 255});
    if (src.empty()) { cache.push_front(map); return map; }
    const size_t k = std::min(kNearest, src.size());
    // The nearest colours of each 6-bit colour cell, found when a pixel first falls in it.
    std::vector<int32_t> cell(1u << 18, -1);
    std::vector<std::array<uint8_t, kNearest>> cells;
    std::vector<std::pair<float, size_t>> order(src.size());
    for (size_t p = 0; p < pixels; ++p) {
        const uint8_t* px = &map->rgba[p * 4];
        if (!px[3]) continue;
        const uint32_t q = uint32_t(px[0] >> 2) << 12 | uint32_t(px[1] >> 2) << 6 | uint32_t(px[2] >> 2);
        if (cell[q] < 0) {
            const float c[3] = {float(px[0] & ~3) + 1.5f, float(px[1] & ~3) + 1.5f, float(px[2] & ~3) + 1.5f};
            for (size_t i = 0; i < src.size(); ++i) {
                const float d0 = c[0] - src[i][0], d1 = c[1] - src[i][1], d2 = c[2] - src[i][2];
                order[i] = {d0 * d0 + d1 * d1 + d2 * d2, i};
            }
            std::partial_sort(order.begin(), order.begin() + k, order.end());
            std::array<uint8_t, kNearest> chosen{255, 255, 255, 255};
            for (size_t n = 0; n < k; ++n) chosen[n] = uint8_t(order[n].second);
            cell[q] = int32_t(cells.size());
            cells.push_back(chosen);
        }
        map->nearest[p] = cells[size_t(cell[q])];
    }
    cache.push_front(map);
    while (cache.size() > 3) cache.pop_back();
    return map;
}

// The picture in the colours `to` gives its palette `from` (straight alpha).
std::vector<uint8_t> recolor_pixels(const RecolorMap& map, const std::vector<uint16_t>& from, const std::vector<uint16_t>& to) {
    std::vector<uint8_t> pixels = map.rgba;
    const auto& src = map.src;
    if (src.empty()) return pixels;
    std::vector<std::array<float, 3>> dst(src.size());
    for (size_t j = 0; j < src.size(); ++j) {
        dst[j] = src[j];
        for (size_t i = 0; i < from.size() && i < to.size(); ++i)
            if (from[i] == map.distinct[j]) { dst[j] = rgb5551(to[i]); break; }
    }
    // A pixel's own shading follows the brightness ratio; towards black it goes too, so a
    // palette written all black (the demo's silhouette, 801C9EA8) is a plain silhouette and
    // not the picture's highlights in dark grey.
    std::vector<float> gain(src.size());
    bool flat = true;
    for (size_t i = 0; i < src.size(); ++i) {
        const float d = (dst[i][0] + dst[i][1] + dst[i][2]) / 3, s = (src[i][0] + src[i][1] + src[i][2]) / 3;
        gain[i] = std::clamp((d + 8) / (s + 8), 0.f, 2.f) * std::min(1.f, d / 8);
        flat = flat && dst[i] == dst[0];
    }
    if (flat && gain[0] == 0) {   // one colour for every opaque pixel
        for (size_t p = 0; p + 3 < pixels.size(); p += 4)
            if (pixels[p + 3]) for (int ch = 0; ch < 3; ++ch) pixels[p + ch] = uint8_t(dst[0][ch] + 0.5f);
        return pixels;
    }
    for (size_t p = 0; p + 3 < pixels.size(); p += 4) {
        if (!pixels[p + 3]) continue;
        const auto& closest = map.nearest[p / 4];
        const float c[3] = {float(pixels[p]), float(pixels[p + 1]), float(pixels[p + 2])};
        float out[3]{}, total = 0;
        for (size_t n = 0; n < kNearest && closest[n] != 255; ++n) {
            const size_t i = closest[n];
            const float d0 = c[0] - src[i][0], d1 = c[1] - src[i][1], d2 = c[2] - src[i][2];
            const float w = 1.f / (d0 * d0 + d1 * d1 + d2 * d2 + 25.f);
            total += w;
            out[0] += w * (dst[i][0] + d0 * gain[i]); out[1] += w * (dst[i][1] + d1 * gain[i]); out[2] += w * (dst[i][2] + d2 * gain[i]);
        }
        if (total > 0) for (int ch = 0; ch < 3; ++ch) pixels[p + ch] = uint8_t(std::clamp(out[ch] / total + 0.5f, 0.f, 255.f));
    }
    return pixels;
}
// A palette resource's colours as the ROM holds them (rom_import resource table; header
// u16 type, u16 bytes, 4 more, then RGBA5551), at most 256.
const std::vector<uint16_t>* original_colors(uint16_t palette) {
    static std::mutex mutex;
    static std::map<uint16_t, std::unique_ptr<std::vector<uint16_t>>> cache;
    std::lock_guard lock(mutex);
    auto& slot = cache[palette];
    if (!slot) {
        slot = std::make_unique<std::vector<uint16_t>>();
        try {
            if (!recomp::is_rom_loaded()) return nullptr;
            const auto bytes = srw64::app::rom_import::resource(recomp::get_rom(), 0x00A20BD0, palette).bytes;
            const size_t count = bytes.size() >= 8 ? std::min<size_t>({256, size_t(bytes[2] << 8 | bytes[3]) / 2, (bytes.size() - 8) / 2}) : 0;
            for (size_t i = 0; i < count; ++i) slot->push_back(uint16_t(bytes[8 + 2 * i] << 8 | bytes[9 + 2 * i]));
        } catch (const std::exception&) { slot->clear(); }
    }
    return slot->empty() ? nullptr : slot.get();
}

// Worker thread: decode HD frames and draw text off the game thread.
void work() {
    for (;;) {
        int index;
        std::string file_key;
        std::filesystem::path file;
        std::optional<std::filesystem::path> alpha;
        std::function<TextImage()> render;
        bool recolor = false, sequence = false;
        std::vector<uint16_t> from, to;
        {
            std::unique_lock lock(asset_mutex);
            queue_ready.wait(lock, [] { return stopping || !queue.empty() || !later.empty(); });
            if (stopping) return;
            auto& next = queue.empty() ? later : queue;
            index = next.front(); next.pop_front();
            file = assets[size_t(index)]->file;
            alpha = assets[size_t(index)]->alpha;
            file_key = assets[size_t(index)]->key;
            render = assets[size_t(index)]->render;
            recolor = assets[size_t(index)]->recolor;
            sequence = assets[size_t(index)]->sequence;
            from = assets[size_t(index)]->recolor_from; to = assets[size_t(index)]->recolor_to;
        }
        std::vector<uint8_t> pixels;
        uint32_t w = 0, h = 0;
        float units[2]{}, origin[2]{};
        bool ok = false;
        hd_texture::Compressed prepared;
        try {
            if (!render && !recolor && hd_texture::load(file, prepared)) {
                // The Switch's copy, already premultiplied with its mips (hd_texture.hpp); a
                // recoloured frame still starts from the picture.
                w = prepared.width; h = prepared.height;
                ok = true;
            } else if (render) {
                auto image = render();
                w = image.width; h = image.height; units[0] = image.units[0]; units[1] = image.units[1];
                origin[0] = image.origin[0]; origin[1] = image.origin[1];
                pixels = std::move(image.rgba);
                ok = w && h && pixels.size() == size_t(w) * h * 4;
            } else {
                if (recolor) {
                    const auto started = Clock::now();
                    const auto map = recolor_map(file, alpha, from);
                    const auto mapped = Clock::now();
                    w = map->width; h = map->height;
                    pixels = recolor_pixels(*map, from, to);
                    note("recolor:" + file_key, {{"kind", "recolor"}, {"file", file.filename().string()},
                         {"map_ms", std::chrono::duration<double, std::milli>(mapped - started).count()},
                         {"recolor_ms", std::chrono::duration<double, std::milli>(Clock::now() - mapped).count()}});
                } else {
                    // PNG, or the released pack's JPEG with its alpha beside it (compress_hd.py).
                    auto image = presentation::load_rgba(file, alpha);
                    w = uint32_t(image.width); h = uint32_t(image.height);
                    pixels = std::move(image.pixels);
                }
                for (size_t i = 0; i < pixels.size(); i += 4)
                    for (int c = 0; c < 3; ++c) pixels[i + c] = uint8_t((pixels[i + c] * pixels[i + 3] + 127) / 255);
                ok = w && h && pixels.size() == size_t(w) * h * 4;
            }
        } catch (const presentation::ImageError& error) {
            if (alpha) hd_texture::left_out(error.what());
            else fprintf(stderr, "SRW64_SCENE_SPRITE_FAILED %s\n", error.what());
        } catch (const std::exception& error) {
            fprintf(stderr, "SRW64_SCENE_SPRITE_FAILED %s\n", error.what());
        }
        // The mips before the lock: the game thread takes it for every sprite and text item,
        // RT64's workload thread for every native draw, and a full HD frame's mips take milliseconds.
        std::vector<std::vector<uint8_t>> levels;
        if (ok && !prepared.data) { levels.push_back(std::move(pixels)); if (!sequence) add_mips(levels, w, h); }
        std::lock_guard lock(asset_mutex);
        Asset& asset = *assets[size_t(index)];
        if (!ok) {
            asset.state = Asset::failed;
            ++failures;
            if (asset.preload) preload_ready.notify_all();
            continue;
        }
        asset.width = w; asset.height = h;
        asset.gl_pixels = prepared.data; asset.gl_format = prepared.format; asset.gl_levels = prepared.data ? prepared.levels : 1;
#ifdef SRW64_GL_RENDERER
        if (renderer_mode::gl()) {
        // The GL renderer has no upload step to release at: pictures idle long enough beyond
        // kResident go here, and are made again when next drawn.
        const auto now = Clock::now();
        // Text made here (a glyph, a label) is small and slow to make again on the Switch:
        // it stays, or a battle's digits went blank for a few frames each time they returned.
        constexpr size_t kSmallText = 256 << 10;
        const auto evictable = [](const Asset& a) {
            if (a.preload || (!a.gl_pixels && a.levels.empty())) return false;
            return !a.render || (a.gl_pixels ? a.gl_pixels->size() : a.levels.front().size()) > kSmallText;
        };
        size_t resident = 0;
        for (const auto& other : assets) resident += evictable(*other);
        if (resident >= kResident)
            for (auto& other : assets)
                if (other->state == Asset::ready && evictable(*other) && now - other->used > kIdle) {
                    other->gl_pixels.reset(); other->levels.clear(); other->state = Asset::idle; ++released;
                }
        // (A blast's go once idle, however few others there are.)
        for (auto& other : assets)
            if (other->sequence && other->state == Asset::ready && now - other->used > kIdle) {
                other->gl_pixels.reset(); other->levels.clear(); other->state = Asset::idle; ++released;
            }
        asset.used = now;
        }
#endif
        asset.units[0] = units[0]; asset.units[1] = units[1];
        asset.origin[0] = origin[0]; asset.origin[1] = origin[1];
        asset.levels = std::move(levels);
        asset.used = Clock::now();   // one read ahead is not stale before its first draw
        asset.state = Asset::ready;
        ++decoded;
        if (asset.preload) preload_ready.notify_all();
    }
}

#ifndef SRW64_GL_ONLY
void trim_layer() {
    std::lock_guard lock(asset_mutex);
    for (auto& asset : assets) {
        // Preloads are made once for frames that cannot wait; a decode under way finishes.
        if (asset->preload || asset->state != Asset::ready) continue;
        if (asset->set || asset->texture) {
            struct Held { std::unique_ptr<gpu::Texture> texture; std::unique_ptr<plume::RenderDescriptorSet> set; };
            gpu::retire(std::make_shared<Held>(Held{std::move(asset->texture), std::move(asset->set)}));
        }
        asset->levels.clear(); asset->levels.shrink_to_fit();
        asset->gl_pixels.reset();
        asset->state = Asset::idle;
    }
}
#endif

// Any thread: drawable now, without queueing it.
bool is_ready(int index) {
    std::lock_guard lock(asset_mutex);
    return assets[size_t(index)]->state == Asset::ready;
}
// Game thread. Ready: drawable now. Otherwise queue it once; `ahead`, behind everything a
// draw is waiting for, until a draw wants it too.
bool ready(int index, bool ahead = false) {
    std::lock_guard lock(asset_mutex);
    Asset& asset = *assets[size_t(index)];
    if (asset.state == Asset::ready) { asset.used = Clock::now(); return true; }   // not released before its draw
    if (asset.state == Asset::idle) {
        asset.state = Asset::queued;
        (ahead ? later : queue).push_back(index);
        queue_ready.notify_one();
    } else if (asset.state == Asset::queued && !ahead) {
        if (const auto at = std::find(later.begin(), later.end(), index); at != later.end()) { later.erase(at); queue.push_back(index); }
    }
    return false;
}

int text_asset(const TextJob& job) {
    std::lock_guard lock(asset_mutex);
    if (const auto found = by_key.find(job.key); found != by_key.end()) return found->second;
    auto asset = std::make_unique<Asset>();
    asset->key = job.key;
    asset->render = job.render;
    assets.push_back(std::move(asset));
    return by_key[job.key] = int(assets.size() - 1);
}

#ifndef SRW64_GL_ONLY  // RT64's hooks
uint32_t classify(RT64::State* state, const RT64::DisplayList* dl) {
    const RT64::DisplayList& tag = dl[-1];
    if (tag.w0 == kTagW0 && (tag.w1 & 0xFFFF0000u) == kTagW1) return kIdBase | (tag.w1 & 0xFFFF);
    return previous_classify ? previous_classify(state, dl) : 0;
}

// Workload thread (gpu::on_idle_check). Idle this long, no recorded work can still read them
// (gpu::Texture also waits before freeing).
void release_idle() {
    std::lock_guard lock(asset_mutex);
    const auto now = Clock::now();
    uint64_t held = 0;
    std::vector<Asset*> idle;
    const auto release = [](Asset& asset) {
        asset.set.reset(); asset.texture.reset(); ++released;
        // A released text or frame is drawn again from its source when needed.
        asset.state = Asset::idle;
    };
    for (auto& asset : assets) {
        if (asset->preload) continue;
        const bool stale = now - asset->used > gpu::kIdle;
        // Pictures decoded and never drawn go as well: a blast's when the fight is broken off,
        // the ends of a beam that did not happen (a barrier, a miss).
        if (!asset->set && asset->state == Asset::ready && stale) {
            asset->levels = {}; asset->state = Asset::idle; ++released;
        }
        if (!asset->set) continue;
        if (asset->sequence || asset->texture->bytes() >= gpu::kLargePicture) { if (stale) release(*asset); continue; }
        held += asset->texture->bytes();
        if (stale) idle.push_back(asset.get());
    }
    if (held <= gpu::kSmallPictures) return;
    std::sort(idle.begin(), idle.end(), [](const Asset* a, const Asset* b) { return a->used < b->used; });
    for (auto* asset : idle) {
        held -= asset->texture->bytes();
        release(*asset);
        if (held <= gpu::kSmallPictures) break;
    }
}

// Workload thread: upload on first use.
plume::RenderDescriptorSet* texture_for(Asset& asset, plume::RenderCommandList* list) {
    const auto now = Clock::now();
    if (!asset.set) {
        if (asset.state != Asset::ready || asset.levels.empty()) return nullptr;
        asset.texture = std::make_unique<gpu::Texture>(asset.width, asset.height, plume::RenderFormat::R8G8B8A8_UNORM,
                                                       std::move(asset.levels));
        asset.levels.clear();
        asset.levels.shrink_to_fit();
        if (!asset.texture->upload(list)) { asset.texture.reset(); asset.state = Asset::idle; return nullptr; }
        asset.set = program->bind({asset.texture.get()});
    }
    asset.used = now;
    return asset.set.get();
}

// HdSpriteVS/PS data; the transform and viewport only matter for quads.
struct Uniforms {
    float mvp[16], viewportScale[4], viewportTranslate[4], resolution[4], screen[4];
    float rect[4], uv[4], color[4], z[4];
};

// Blended with the game's depth test, no culling (the chapter card turns its back while it
// flips). Where the game's draw also writes depth (a unit in a battle), a second pass writes
// the picture's depth, its opaque pixels only, and no colour: drawn later, a model behind the
// unit (the night bridge's deck, player report 2026-10-11) stays behind it, as with the
// original's parts.
bool draw_sprite(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const RT64::NativeMeshDraw& call,
                 plume::RenderDescriptorSet* set, const Uniforms& u, bool quad, bool wrap) {
    gpu::State state;
    state.blend = gpu::Blend::premultiplied;
    state.depth_test = call.depthCompare;
    const uint32_t flags = (wrap ? 1u : 0u) | (quad ? 2u : 0u);
    if (!program->begin(list, framebuffer, call, state, set, gpu::push_data(&u, sizeof(u)), flags))
        return false;
    list->drawInstanced(4, 1, 0, 0);
    if (!call.depthWrite) return true;
    state.depth_write = true;
    if (!program->begin(list, framebuffer, call, state, set, gpu::push_data(&u, sizeof(u)), flags | 4u))
        return false;
    list->drawInstanced(4, 1, 0, 0);
    return true;
}

// A UI text pass: every item at its label position (screen N64 px).
bool render_items(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const RT64::NativeMeshDraw& call, const Draw& draw) {
    struct Ready { plume::RenderDescriptorSet* set; float units[2], origin[2]; };
    std::vector<std::pair<const Draw::Item*, Ready>> drawable;
    {
        std::lock_guard lock(asset_mutex);
        for (const auto& item : draw.items) {
            if (item.asset < 0) continue;
            Asset& asset = *assets[size_t(item.asset)];
            if (auto* set = texture_for(asset, list))
                drawable.push_back({&item, {set, {asset.units[0], asset.units[1]}, {asset.origin[0], asset.origin[1]}}});
        }
    }
    if (drawable.empty()) { ++skipped; return true; }
    for (const auto& [item, image] : drawable) {
        Uniforms u{};
        u.rect[0] = item->at[0] - image.origin[0]; u.rect[1] = item->at[1] - image.origin[1];
        u.rect[2] = u.rect[0] + image.units[0]; u.rect[3] = u.rect[1] + image.units[1];
        u.uv[2] = u.uv[3] = 1;
        u.color[0] = item->tint[0]; u.color[1] = item->tint[1]; u.color[2] = item->tint[2]; u.color[3] = 1;
        gpu::frame_resolution(call, u.resolution);
        if (draw.view_left >= 0) u.resolution[3] = draw.view_left;   // in the widened map view (wide_map.hpp)
        if (!draw_sprite(list, framebuffer, call, image.set, u, false, false)) { ++skipped; return true; }
    }
    rendered += drawable.size();
    return true;
}

bool render(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const RT64::NativeMeshDraw& call) {
    if ((call.id & 0xFFFF0000u) != kIdBase) return previous_render ? previous_render(list, framebuffer, call) : false;
    Draw draw;
    {
        std::lock_guard lock(ring_mutex);
        draw = ring[call.id % kRing];
    }
    // The original parts are gone either way: a stale id or a texture not ready draws nothing.
    if (draw.id != (call.id & 0xFFFF) || draw.asset < 0 || !program || (draw.quad && !call.workload)) { ++skipped; return true; }
    if (!draw.items.empty()) return render_items(list, framebuffer, call, draw);
    plume::RenderDescriptorSet* set;
    float units[2], origin[2];
    {
        std::lock_guard lock(asset_mutex);
        Asset& asset = *assets[size_t(draw.asset)];
        set = texture_for(asset, list);
        units[0] = asset.units[0]; units[1] = asset.units[1];
        origin[0] = asset.origin[0]; origin[1] = asset.origin[1];
    }
    if (!set) { ++skipped; return true; }
    Uniforms u{};
    float rect[4] = {draw.rect[0], draw.rect[1], draw.rect[2], draw.rect[3]};
    if (draw.text && draw.anchor == TextJob::Anchor::origin) {
        // UI text: the image origin on the label's own position.
        rect[0] = draw.at[0] - origin[0]; rect[1] = draw.at[1] - origin[1];
        rect[2] = rect[0] + units[0]; rect[3] = rect[1] + units[1];
    } else if (draw.text) {
        // Text keeps its own size, centred on the original frame or hung from its top.
        const float cx = (rect[0] + rect[2]) / 2, w = units[0], h = units[1];
        rect[0] = cx - w / 2; rect[2] = cx + w / 2;
        const float sign = draw.quad ? -1.f : 1.f;   // quads are y up
        const float top = draw.anchor == TextJob::Anchor::top ? rect[1] : (rect[1] + rect[3]) / 2 - sign * h / 2;
        rect[1] = top; rect[3] = top + sign * h;
    }
    std::memcpy(u.rect, rect, sizeof(rect));
    std::memcpy(u.uv, draw.uv, sizeof(u.uv));
    std::memcpy(u.color, draw.color, sizeof(u.color));
    u.z[0] = draw.z;
    gpu::frame_resolution(call, u.resolution);
    if (draw.view_left >= 0) u.resolution[3] = draw.view_left;   // in the widened map view (wide_map.hpp)
    u.screen[0] = call.screenScale[0]; u.screen[1] = call.screenScale[1];
    u.screen[2] = call.screenOffset[0]; u.screen[3] = call.screenOffset[1];
    if (draw.quad) {
        const auto& d = call.workload->drawData;
        const auto worldIndex = d.worldIndices.at(call.vertexIndex);
        const auto& world = d.lerpWorldTransforms.empty() ? d.worldTransforms.at(worldIndex) : d.lerpWorldTransforms.at(worldIndex);
        const auto& vp = d.modViewProjTransforms.empty() ? d.viewProjTransforms.at(call.viewProjIndex) : d.modViewProjTransforms.at(call.viewProjIndex);
        if (draw.unscaled > 0) {
            // After RT64's interpolation: the sprite's scale of this very picture.
            float m[16];
            hlslpp::store(world, m);
            for (int row = 0; row < 3; ++row) {
                const float length = std::sqrt(m[row * 4] * m[row * 4] + m[row * 4 + 1] * m[row * 4 + 1] + m[row * 4 + 2] * m[row * 4 + 2]);
                if (length > 1e-6f) for (int c = 0; c < 3; ++c) m[row * 4 + c] /= length;
            }
            hlslpp::float4x4 placed;
            hlslpp::load(placed, m);
            hlslpp::store(hlslpp::mul(placed, vp), u.mvp);
        } else hlslpp::store(hlslpp::mul(world, vp), u.mvp);
        const auto& viewport = d.rspViewports.at(call.viewProjIndex);
        hlslpp::store(viewport.scale, u.viewportScale); hlslpp::store(viewport.translate, u.viewportTranslate);
    }
    // A picture drawn past the original's 320 is clipped to the whole picture instead.
    RT64::NativeMeshDraw wide = call;
    if (draw.wide) wide.scissor = {0, 0, int32_t(call.viewport.width), int32_t(call.viewport.height)};
    if (!draw_sprite(list, framebuffer, wide, set, u, draw.quad, draw.wrap)) { ++skipped; return true; }
    ++rendered;
    return true;
}

#endif

// The GL renderer's view of a tag (native_quads.hpp): the same pictures and places as render(),
// from the CPU pixels, which that renderer never hands to Plume.
std::shared_ptr<const std::vector<uint8_t>> pixels_of(Asset& asset) {
    if (asset.state != Asset::ready) return nullptr;
    if (!asset.gl_pixels && !asset.levels.empty()) {
        asset.gl_pixels = std::make_shared<const std::vector<uint8_t>>(std::move(asset.levels[0]));
        asset.gl_format = 0; asset.gl_levels = 1;
        asset.levels.clear();
    }
    asset.used = Clock::now();
    return asset.gl_pixels;
}
bool gl_quads(uint32_t id, std::vector<native_quads::Quad>& out) {
    if ((id & 0xFFFF0000u) != kIdBase) return false;
    Draw draw;
    {
        std::lock_guard lock(ring_mutex);
        draw = ring[id % kRing];
    }
    if (draw.id != (id & 0xFFFF) || draw.asset < 0) return true;
    std::lock_guard lock(asset_mutex);
    if (!draw.items.empty()) {
        for (const auto& item : draw.items) {
            if (item.asset < 0) continue;
            Asset& asset = *assets[size_t(item.asset)];
            native_quads::Quad q;
            if (!(q.pixels = pixels_of(asset))) continue;
            q.width = asset.width; q.height = asset.height; q.format = asset.gl_format; q.levels = asset.gl_levels;
            q.rect[0] = item.at[0] - asset.origin[0]; q.rect[1] = item.at[1] - asset.origin[1];
            q.rect[2] = q.rect[0] + asset.units[0]; q.rect[3] = q.rect[1] + asset.units[1];
            q.color[0] = item.tint[0]; q.color[1] = item.tint[1]; q.color[2] = item.tint[2];
            q.left = draw.view_left;
            q.label = asset.key;
            out.push_back(std::move(q));
        }
        return true;
    }
    Asset& asset = *assets[size_t(draw.asset)];
    native_quads::Quad q;
    if (!(q.pixels = pixels_of(asset))) return true;
    q.width = asset.width; q.height = asset.height; q.format = asset.gl_format; q.levels = asset.gl_levels;
    float rect[4] = {draw.rect[0], draw.rect[1], draw.rect[2], draw.rect[3]};
    if (draw.text && draw.anchor == TextJob::Anchor::origin) {
        rect[0] = draw.at[0] - asset.origin[0]; rect[1] = draw.at[1] - asset.origin[1];
        rect[2] = rect[0] + asset.units[0]; rect[3] = rect[1] + asset.units[1];
    } else if (draw.text) {
        const float cx = (rect[0] + rect[2]) / 2, w = asset.units[0], h = asset.units[1];
        rect[0] = cx - w / 2; rect[2] = cx + w / 2;
        const float sign = draw.quad ? -1.f : 1.f;
        const float top = draw.anchor == TextJob::Anchor::top ? rect[1] : (rect[1] + rect[3]) / 2 - sign * h / 2;
        rect[1] = top; rect[3] = top + sign * h;
    }
    if (draw.unscaled > 0) for (float& edge : rect) edge /= draw.unscaled;
    std::copy(rect, rect + 4, q.rect);
    std::copy(draw.uv, draw.uv + 4, q.uv);
    std::copy(draw.color, draw.color + 4, q.color);
    q.model = draw.quad;
    q.z = draw.z;
    q.wrap = draw.wrap;
    q.whole = draw.wide;
    q.left = draw.view_left;
    q.label = asset.key;
    out.push_back(std::move(q));
    return true;
}

bool identify(const uint8_t* rdram, const SceneDraw& draw, SceneId& id) {
    if (draw.slot >= 300 || draw.sub >= 4) return false;
    const uint32_t sub = kSlots + draw.slot * kSlotSize + kSubBase + draw.sub * kSubSize;
    uint32_t scene_data, atlas_data, palette_data;
    if (!resource(rdram, int16_t(half(rdram, sub + 0xA)), id.scene, scene_data) ||
        !resource(rdram, int16_t(half(rdram, sub + 0xC)), id.atlas, atlas_data) ||
        !resource(rdram, int16_t(half(rdram, sub + 0xE)), id.palette, palette_data)) return false;
    // Scene data: step count, vertex mode, then (frame, ticks) per step (80096CD8).
    const uint8_t step = byte(rdram, sub + 0x11);
    if (step >= byte(rdram, scene_data)) return false;
    id.frame = byte(rdram, scene_data + 2 + 2u * step);
    if (id.frame == 0xFF) return false;
    for (int i = 0; i < 16; ++i) id.colors[i] = half(rdram, palette_data + 8 + 2u * i);
    id.palette_data = palette_data;
    id.atlas_data = atlas_data;
    id.scene_data = scene_data;
    id.slot = draw.slot; id.sub = draw.sub;
    return true;
}

// The atlas (header: u16 kind, 5 and 14 are 4-bit, the others 8-bit; u16 width, u16 height;
// then the texels, row by row, a 4-bit texel's high nibble first).
struct Atlas { uint32_t width = 0, height = 0, texels = 0; bool ci4 = false; };
bool atlas_header(const uint8_t* rdram, const SceneId& id, Atlas& atlas) {
    const uint32_t kind = half(rdram, id.atlas_data);
    atlas.width = half(rdram, id.atlas_data + 2); atlas.height = half(rdram, id.atlas_data + 4);
    atlas.ci4 = kind == 5 || kind == 14;
    const uint32_t texels = atlas.width * atlas.height, bytes = atlas.ci4 ? (texels + 1) / 2 : texels;
    if (!texels || atlas.width > 2048 || atlas.height > 2048 || id.atlas_data + 8 + bytes > 0x800000) return false;
    atlas.texels = texels;
    return true;
}
uint8_t texel(const uint8_t* rdram, const SceneId& id, const Atlas& atlas, uint32_t i) {
    if (!atlas.ci4) return byte(rdram, id.atlas_data + 8 + i);
    const uint8_t v = byte(rdram, id.atlas_data + 8 + i / 2);
    return i & 1 ? v & 15 : v >> 4;
}
// The palette entries the frame's parts show, found once per (scene, frame): the frame's
// parts (16 bytes each: flags, s, t, w, h, x, y, vertex offset; 0x8000 ends them) are
// rectangles of the atlas. A palette holds more than a picture shows: the demo's silhouette
// writes only the first 64 of a 128-entry palette black (801C9EA8) and the grey and yellow
// ramps behind them, used by the atlas's other frames, stay, so a recolouring from every
// entry would take the picture's highlights to those. Game thread.
const std::vector<uint16_t>& frame_indices(const uint8_t* rdram, const SceneId& id) {
    static std::map<std::pair<uint16_t, uint8_t>, std::vector<uint16_t>> cache;
    const auto key = std::make_pair(id.scene, id.frame);
    const auto found = cache.find(key);
    if (found != cache.end()) return found->second;
    auto& used = cache[key];   // left empty when the data is not as expected: every entry then
    Atlas atlas;
    if (!atlas_header(rdram, id, atlas)) return used;
    const uint32_t count = byte(rdram, id.scene_data), table = id.scene_data + 2 + count * 2 + 2;
    const uint32_t first = half(rdram, table), frames = first > count * 2 + 4 ? (first - (count * 2 + 4)) / 2 : 0;
    if (id.frame >= frames || id.scene_data + first >= 0x800000) return used;
    uint32_t part = id.scene_data + half(rdram, table + 2u * id.frame);
    std::array<bool, 256> seen{};
    for (int n = 0; n < 128 && part + 16 <= 0x800000; ++n, part += 16) {
        if (half(rdram, part) & 0x8000) break;
        const uint32_t s = half(rdram, part + 2), t = half(rdram, part + 4), w = byte(rdram, part + 6), h = byte(rdram, part + 7);
        for (uint32_t y = t; y < std::min(t + h, atlas.height); ++y)
            for (uint32_t x = s; x < std::min(s + w, atlas.width); ++x) seen[texel(rdram, id, atlas, y * atlas.width + x)] = true;
    }
    for (size_t i = 0; i < seen.size(); ++i) if (seen[i]) used.push_back(uint16_t(i));
    return used;
}

// The kill under way (kill_blast.hpp). Game thread.
struct Kill {
    uint64_t since = 0;                   // the VI its state was first seen
    bool script = false;
    int sequence = -1;                    // the one for it, or none
    int decided = -1;                     // its pictures (1) or the game's two layers (0), once for the whole blast
    std::vector<int> wanted;              // pictures kept ready until it is over
    std::vector<int> fireballs[3];        // set a and its variants, every frame
    int drawing[5] = {-1, -1, -1, -1, -1};   // each fireball's set, once it is drawn
};
std::unique_ptr<Kill> kill;
std::atomic<int> lit_sequence{-1};        // drawn now, for blast_light

// The pack's sequences; without the list, or without all of one's pictures, the game's own two
// layers are drawn as before.
void load_sequences(const std::filesystem::path& art_directory) {
    const auto list = art_directory / "srw64-battle-sequences.json";
    if (!sequences.empty() || art_directory.empty() || !std::filesystem::exists(list)) return;
    try {
        const json spec = json::parse(app::read_text(list, 1u << 20));
        if (spec.at("schema") != "srw64.battle-sequences.v1") throw std::runtime_error("unsupported schema");
        std::vector<Sequence> read;
        for (const auto& row : spec.at("sequences")) {
            Sequence s;
            s.name = row.at("name").get<std::string>();
            for (const auto& layer : row.at("layers")) {
                const int actor = layer.at("actor");
                if (actor != kill_blast::kDisc && actor != kill_blast::kLast) throw std::runtime_error(s.name + ": actor");
                Sequence::Layer& to = actor == kill_blast::kDisc ? s.disc : s.last;
                to.scene = layer.at("scene"); to.atlas = layer.at("atlas"); to.palette = layer.at("palette");
            }
            s.growth_end = row.at("growth_end"); s.end = row.at("end");
            const float span = row.at("span");
            for (const auto& light : row.value("light", json::array())) {
                Sequence::Light l;
                l.k = light.at("k"); l.strength = light.at("strength"); l.radius = light.at("radius");
                for (int i = 0; i < 3; ++i) l.rgb[i] = light.at("rgb").at(i);
                s.lights.push_back(l);
            }
            std::vector<std::pair<std::filesystem::path, std::filesystem::path>> files;   // each with its transparency, if apart
            for (const auto& picture : row.at("pictures")) {
                s.pictures.push_back({picture.at("k"), picture.value("ticks", 1), -1, picture.value("span", span), picture.value("grow", 1.f)});
                files.push_back({art_directory / picture.at("file").get<std::string>(),
                                 picture.contains("alpha") ? art_directory / picture["alpha"].get<std::string>() : std::filesystem::path()});
            }
            const auto ordered = [](const auto& rows) {
                return std::adjacent_find(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.k >= b.k; }) == rows.end();
            };
            const bool sized = std::all_of(s.pictures.begin(), s.pictures.end(), [](const auto& p) { return p.span > 0 && p.grow > 0; });
            if (!s.disc.scene || !s.last.scene || s.pictures.empty() || s.growth_end < 1 || s.end < s.growth_end || !sized ||
                !ordered(s.pictures) || !ordered(s.lights)) throw std::runtime_error(s.name + ": incomplete");
            if (!std::all_of(files.begin(), files.end(), [](const auto& file) { return hd_texture::present(file.first, file.second); })) continue;
            std::lock_guard lock(asset_mutex);
            for (size_t i = 0; i < files.size(); ++i) {
                auto asset = std::make_unique<Asset>();
                asset->file = files[i].first;
                asset->alpha = files[i].second;
                asset->key = "sequence:" + s.name + ":" + files[i].first.filename().string();
                asset->sequence = true;
                s.pictures[i].asset = int(assets.size());
                assets.push_back(std::move(asset));
            }
            read.push_back(std::move(s));
        }
        sequences = std::move(read);
        std::fprintf(stderr, "SRW64_SCENE_IMAGES loaded %zu battle sequence(s)\n", sequences.size());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SRW64_BATTLE_SEQUENCES left out: %s\n", error.what());
    }
}

// The palette a sequence replaces the layer with, as the ROM has it: a flash or a package's
// colours would be lost in the pictures.
bool palette_changed(const uint8_t* rdram, const SceneId& id) {
    const auto* colors = original_colors(id.palette);
    if (!colors) return false;
    for (const uint16_t i : frame_indices(rdram, id))
        if (i < colors->size() && half(rdram, id.palette_data + 8 + 2u * i) != (*colors)[i]) return true;
    return false;
}

// Whether the blast's two layers (those on the screen, or `both` while they wait for their
// ticks) are the ones the sequence was made for, in the ROM's colours. Always asked of the
// two together: with one replaced and the other not, the disc would be missing.
bool layers_match(const uint8_t* rdram, const kill_blast::Script& script, const Sequence& sequence, bool both) {
    for (const int actor : {kill_blast::kDisc, kill_blast::kLast}) {
        if (!both && !script.active[actor]) continue;
        const auto& layer = actor == kill_blast::kDisc ? sequence.disc : sequence.last;
        SceneId id;
        if (script.slots[actor] < 0 || !identify(rdram, {0, 0, uint32_t(script.slots[actor]), 0, true}, id) || id.scene != layer.scene ||
            id.atlas != layer.atlas || id.palette != layer.palette || palette_changed(rdram, id)) return false;
    }
    return true;
}

// Once a tick while a unit is shot down: the fireballs' pictures from the moment its state
// begins, a few ticks before the first, and the big blast's from the start of the script, 50
// ticks before it; each asked for again, so that none is released before its draw.
void watch_kill(const uint8_t* rdram) {
    static uint64_t seen = ~0ull;
    const uint64_t vi = srw64_current_vi();
    if (vi == seen) return;
    seen = vi;
    // (Outside a battle that memory is something else's.)
    if (!wide_map::battle_shown() || !kill_blast::battle_killing(rdram)) {
        if (kill) { kill.reset(); lit_sequence = -1; }
        return;
    }
    if (!hd_enabled()) return;
    const auto add = [](int asset) {
        if (asset >= 0 && std::find(kill->wanted.begin(), kill->wanted.end(), asset) == kill->wanted.end()) kill->wanted.push_back(asset);
    };
    if (!kill) {
        kill = std::make_unique<Kill>();
        kill->since = vi;
        std::lock_guard lock(image_mutex);
        for (const auto& image : images)
            if (image.scene == 4813) {
                kill->fireballs[0].push_back(image.asset);
                for (size_t i = 0; i < 2 && i < image.variants.size(); ++i) kill->fireballs[1 + i].push_back(image.variants[i]);
            }
        for (size_t frame = 0; frame < kill->fireballs[0].size(); ++frame)
            for (const auto& set : kill->fireballs) if (frame < set.size()) add(set[frame]);
    }
    kill_blast::Script script;
    if (!kill->script && kill_blast::script(rdram, script)) {
        kill->script = true;
        const uint16_t last = script.boss ? 4859 : 4860;
        std::lock_guard lock(image_mutex);
        for (size_t i = 0; i < sequences.size() && kill->sequence < 0; ++i)
            if (sequences[i].last.scene == last) kill->sequence = int(i);
        // A package's picture of a layer goes before the pack's sequence.
        if (kill->sequence >= 0) {
            const auto& s = sequences[size_t(kill->sequence)];
            std::lock_guard assets_lock(asset_mutex);
            for (const auto& image : images)
                for (const auto& layer : {s.disc, s.last})
                    if (image.scene == layer.scene && image.atlas == layer.atlas && image.palette == layer.palette && image.asset >= 0 &&
                        assets[size_t(image.asset)]->render) kill->sequence = -1;
        }
        if (kill->sequence >= 0 && !layers_match(rdram, script, sequences[size_t(kill->sequence)], true)) {
            note("sequence-other:" + std::to_string(kill->since), {{"kind", "sequence not for these layers"}, {"name", sequences[size_t(kill->sequence)].name}});
            kill->sequence = -1;
        }
        if (kill->sequence >= 0) for (const auto& picture : sequences[size_t(kill->sequence)].pictures) add(picture.asset);
        // Without one, the two layers' frames: each showed the original for a tick when it first came.
        else for (const auto& image : images) if (image.scene == 4817 || image.scene == last) add(image.asset);
    }
    size_t there = 0;
    for (const int asset : kill->wanted) there += ready(asset);
    if (kill->script && there == kill->wanted.size())
        note("kill-ready:" + std::to_string(kill->since), {{"kind", "kill pictures ready"}, {"pictures", there}, {"after_vi", vi - kill->since}});
}

// Once a tick in a battle: the pictures of the beams the running scripts are set up with (an
// attack's actors are all there from its first tick, its beam often seconds from showing), its
// later scenes and palette steps too, asked for until the script is over. Each frame is a
// picture of its own, and one not read yet shows the original's for a tick. A hit's script has
// everything it is set up with read (its explosions, which come one after another).
void watch_attack(const uint8_t* rdram) {
    static uint64_t seen = ~0ull;
    const uint64_t vi = srw64_current_vi();
    if (vi == seen) return;
    seen = vi;
    if (!wide_map::battle_shown() || !hd_enabled()) return;
    // battle_scenes, the registrations' (scene, atlas, palette) (src/srw64_native/battle_graphics.py).
    constexpr uint32_t kRegistrations = 0x11E3D0, kRegistrationCount = 1053;
    static std::map<std::pair<uint16_t, bool>, std::vector<int>> pictures;   // by registration: `images` is complete before a battle
    const auto wanted = [](uint16_t registration, bool all) -> const std::vector<int>& {
        const auto [at, fresh] = pictures.try_emplace({registration, all});
        const auto rom = recomp::get_rom();
        if (!fresh || registration >= kRegistrationCount || rom.size() < kRegistrations + (registration + 1) * 6u) return at->second;
        const uint8_t* row = rom.data() + kRegistrations + registration * 6u;
        const auto field = [&](int i) { return uint16_t(row[2 * i] << 8 | row[2 * i + 1]); };
        std::lock_guard lock(image_mutex);
        for (const auto& image : images) {
            if (image.atlas != field(1) || image.palette != field(2)) continue;
            if (!(all && image.scene == field(0)) && std::find(image.ahead.begin(), image.ahead.end(), field(0)) == image.ahead.end()) continue;
            at->second.push_back(image.asset);
            for (const auto& step : image.steps)   // a strip two weapons colour each its own way names the one a step is for
                if (step.ahead.empty() || std::find(step.ahead.begin(), step.ahead.end(), field(0)) != step.ahead.end()) at->second.push_back(step.asset);
        }
        return at->second;
    };
    const auto script = [&](uint32_t block, bool all) {
        const uint32_t count = std::min<uint32_t>(byte(rdram, block + 0x26), battle_spread::kActorCount);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t actor = block + battle_spread::kActors + i * battle_spread::kActorSize;
            if (!byte(rdram, actor + 0x36)) continue;
            const auto& list = wanted(half(rdram, actor + 4), all);
            size_t there = 0;
            for (const int asset : list) there += ready(asset, true);
            if (!list.empty() && there == list.size())
                note("attack-ready:" + std::to_string(half(rdram, actor + 4)), {{"kind", "beam pictures ready"}, {"registration", half(rdram, actor + 4)}, {"pictures", there}});
        }
    };
    for (uint32_t side = 0; side < 2; ++side)
        for (const uint32_t block : battle_spread::kBlocks) script(battle_spread::kSides + side * battle_spread::kSideSize + block, false);
    script(battle_spread::kHitBlock, true);
}

// One of the big blast's two layers with the pack's sequence: what `record` paints (nothing
// for the disc once the other layer is on, which is drawn after it). False: as without one.
bool sequence_draw(const uint8_t* rdram, const SceneId& id, Draw& record) {
    if (!kill || kill->sequence < 0 || !kill->decided || !hd_enabled()) return false;
    kill_blast::Blast blast;
    if (!kill_blast::blast(rdram, blast)) return false;
    const auto& sequence = sequences[size_t(kill->sequence)];
    const int actor = int(id.slot) == blast.script.slots[kill_blast::kLast] ? kill_blast::kLast
                    : int(id.slot) == blast.script.slots[kill_blast::kDisc] ? kill_blast::kDisc : -1;
    if (actor < 0 || !blast.script.active[actor]) return false;
    if (kill->decided < 0)
        kill->decided = std::all_of(sequence.pictures.begin(), sequence.pictures.end(), [](const auto& p) { return is_ready(p.asset); });
    const int k = kill_blast::art_tick(blast.k, kill_blast::growth_end(blast.script.boss, blast.script.unit_scale), sequence.growth_end);
    const Sequence::Picture* picture = nullptr;
    for (const auto& p : sequence.pictures) if (!picture || p.k <= k) picture = &p;
    // Its pictures let go meanwhile (Android's background), or a layer changed: the game's to the end.
    if (!kill->decided || !layers_match(rdram, blast.script, sequence, false) || !ready(picture->asset)) {
        kill->decided = 0;
        lit_sequence = -1;
        note("sequence-out:" + std::to_string(kill->since), {{"kind", "sequence left out"}, {"name", sequence.name}, {"k", blast.k}});
        return false;
    }
    lit_sequence = kill->sequence;
    record.asset = -1;
    if (actor != blast.actor || k > sequence.end) return true;
    record.asset = picture->asset;
    record.unscaled = blast.scale;
    kill_blast::Half size;
    {
        std::lock_guard lock(asset_mutex);
        const Asset& asset = *assets[size_t(picture->asset)];
        size = kill_blast::picture_size(picture->span, picture->grow, k - picture->k, asset.width, asset.height);
    }
    record.rect[0] = -size.x; record.rect[1] = size.y; record.rect[2] = size.x; record.rect[3] = -size.y;
    note("sequence:" + std::to_string(kill->since) + ":" + std::to_string(blast.k),
         {{"kind", "sequence"}, {"name", sequence.name}, {"k", blast.k}, {"art_k", k}, {"picture", picture->k}, {"actor", actor},
          {"unit_scale", blast.script.unit_scale}, {"scale", blast.scale}, {"half", {size.x, size.y}}, {"at", {blast.at[0], blast.at[1], blast.at[2]}},
          {"since", kill->since}});
    return true;
}

// The drawing of a small fireball's frame: by which of the kill's five it is, so that no two
// that overlap are alike, set a, b, c, then a and b the other way round. One's set is settled
// when it is first drawn.
int fireball(const uint8_t* rdram, const SceneId& id, const Image& image, bool& mirrored) {
    kill_blast::Script script;
    if (!kill || !kill_blast::script(rdram, script)) return image.asset;
    for (int i = 0; i < 5; ++i) {
        if (int(id.slot) != script.slots[i] || !script.active[i]) continue;
        mirrored = i > 2;
        size_t set = size_t(i % 3);
        int& chosen = kill->drawing[i];
        if (chosen < 0) {
            const auto& frames = kill->fireballs[set];
            const bool whole = frames.size() == kill->fireballs[0].size() && std::all_of(frames.begin(), frames.end(), is_ready);
            chosen = whole ? int(set) : 0;
        }
        return chosen && size_t(chosen) <= image.variants.size() ? image.variants[size_t(chosen) - 1] : image.asset;
    }
    return image.asset;
}
}

BlastLight blast_light(const uint8_t* rdram) {
    BlastLight light;
    const int index = lit_sequence;
    kill_blast::Blast blast;
    if (index < 0 || !kill_blast::blast(rdram, blast)) return light;
    const auto& sequence = sequences[size_t(index)];
    const auto& rows = sequence.lights;
    const int k = kill_blast::art_tick(blast.k, kill_blast::growth_end(blast.script.boss, blast.script.unit_scale), sequence.growth_end);
    if (rows.empty() || k < rows.front().k || k > sequence.end) return light;
    size_t next = 0;
    while (next < rows.size() && rows[next].k <= k) ++next;
    const auto& from = rows[next - 1];
    const auto& to = rows[std::min(next, rows.size() - 1)];
    const float t = to.k > from.k ? float(k - from.k) / float(to.k - from.k) : 0.f;
    const auto between = [t](float a, float b) { return a + (b - a) * t; };
    light.strength = between(from.strength, to.strength);
    light.radius = between(from.radius, to.radius);
    for (int i = 0; i < 3; ++i) light.rgb[i] = between(from.rgb[i], to.rgb[i]);
    if (!(light.radius > 0)) light.strength = 0;
    // The place in the view, as guLookAt has it (battle-animation-rendering.md §3.3).
    float eye[3], back[3], up[3], right[3];
    for (uint32_t i = 0; i < 3; ++i) {
        light.at[i] = blast.at[i];
        eye[i] = kill_blast::real(rdram, battle_spread::kEye + 4 * i);
        back[i] = eye[i] - kill_blast::real(rdram, battle_spread::kAt + 4 * i);
        up[i] = kill_blast::real(rdram, battle_spread::kUp + 4 * i);
    }
    const auto cross = [](const float* a, const float* b, float* out) {
        for (int i = 0; i < 3; ++i) out[i] = a[(i + 1) % 3] * b[(i + 2) % 3] - a[(i + 2) % 3] * b[(i + 1) % 3];
    };
    const auto unit = [](float* v) {
        const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int i = 0; i < 3; ++i) v[i] /= std::max(length, 1e-6f);
    };
    unit(back);
    cross(up, back, right); unit(right);
    cross(back, right, up);
    const float* axes[3] = {right, up, back};
    for (int i = 0; i < 3; ++i) {
        light.viewed[i] = 0;
        for (int j = 0; j < 3; ++j) light.viewed[i] += axes[i][j] * (light.at[j] - eye[j]);
    }
    for (const float v : {light.at[0], light.at[1], light.at[2], light.viewed[0], light.viewed[1], light.viewed[2]})
        if (!std::isfinite(v)) light.strength = 0;
    return light;
}

void warm(const TextJob& job) { ready(text_asset(job)); }

void configure(const std::filesystem::path& art_directory, const std::filesystem::path& directory) {
    output = directory;
    std::vector<int> preloaded;
    if (!art_directory.empty() && std::filesystem::exists(art_directory / "srw64-scene-images.json")) {
        const json spec = json::parse(app::read_text(art_directory / "srw64-scene-images.json", 64u << 20));
        if (spec.at("schema") != "srw64.scene-images.v1") throw std::runtime_error("Unsupported scene image specification");
        for (const auto& row : spec.at("images")) {
            Image image;
            image.scene = row.at("scene"); image.atlas = row.at("atlas"); image.palette = row.at("palette");
            for (const auto& frame : row.at("frames")) image.frames.insert(frame.get<uint8_t>());
            for (int i = 0; i < 4; ++i) image.uv[i] = row.at("uv")[i].get<float>();
            image.wrap = row.at("wrap");
            auto asset = std::make_unique<Asset>();
            asset->file = art_directory / row.at("file").get<std::string>();
            if (!hd_texture::present(asset->file)) continue;
            asset->key = "image:" + row.at("file").get<std::string>();
            {
                std::lock_guard lock(asset_mutex);
                image.asset = int(assets.size());
                assets.push_back(std::move(asset));
            }
#ifdef SRW64_NATIVE_DIALOGUE
            // Language packages' versions of the picture (docs/design/mod-language-packs.md),
            // read before the graphics start; drawn where the HD one would be.
            for (const auto& locale : mod_languages::locales()) {
                const auto file = mod_languages::art(locale, row.at("file").get<std::string>());
                if (file.empty()) continue;
                if (!hd_texture::exists(file)) continue;
                auto localized = std::make_unique<Asset>();
                localized->file = file;
                localized->key = "image:" + locale + ":" + row.at("file").get<std::string>();
                std::lock_guard lock(asset_mutex);
                image.localized[locale] = int(assets.size());
                assets.push_back(std::move(localized));
            }
#endif
            std::lock_guard lock(image_mutex);
            images.push_back(image);
        }
        fprintf(stderr, "SRW64_SCENE_IMAGES loaded %zu frame image(s)\n", images.size());
    }
    // The HD unit poses the pages show (docs/design/unit-pose-hd.md) are the same scenes the
    // battle animation draws a unit with (sprite mode 15, a quad per part): one frame, the
    // scene's bounds. They replace the unit in battle too, with the frames of its other
    // battle images derived from them, each cut to the parts it draws
    // (docs/design/battle-animation-rendering.md §12-13).
    const auto load_units = [&](const char* name, const char* schema, bool frames) {
        if (art_directory.empty() || !std::filesystem::exists(art_directory / name)) return;
        const json spec = json::parse(app::read_text(art_directory / name, 64u << 20));
        if (spec.at("schema") != schema) throw std::runtime_error(std::string("Unsupported ") + name);
        size_t count = 0;
        for (const auto& row : spec.at("images")) {
            Image image;
            image.scene = row.at("scene"); image.atlas = row.at("atlas"); image.palette = row.at("palette");
            image.frames.insert(frames ? row.at("frame").get<uint8_t>() : uint8_t(0));
            image.any_palette = row.value("any_palette", false);
            for (const auto& index : row.value("palette_indices", json::array())) image.indices.push_back(index.get<uint16_t>());
            auto asset = std::make_unique<Asset>();
            asset->preload = row.value("preload", false);
            asset->file = art_directory / row.at("file").get<std::string>();
            asset->alpha = row.contains("alpha") ? art_directory / row["alpha"].get<std::string>() : std::filesystem::path();
            if (!hd_texture::present(asset->file, *asset->alpha)) continue;
            for (const auto& name : row.value("variants", json::array())) {
                const auto file = art_directory / name.get<std::string>();
                // A released pack's JPEG has its transparency beside it (rgba_file.hpp alpha_beside).
                auto alpha = file.extension() == ".jpg" ? file : std::filesystem::path();
                if (!alpha.empty()) alpha.replace_extension(".alpha.png");
                if (!hd_texture::present(file, alpha)) { image.variants.clear(); break; }
                auto variant = std::make_unique<Asset>();
                variant->file = file; variant->alpha = alpha;
                variant->key = "unit:" + name.get<std::string>();
                std::lock_guard lock(asset_mutex);
                image.variants.push_back(int(assets.size()));
                assets.push_back(std::move(variant));
            }
            image.margin = std::clamp(row.value("margin", 0.f), 0.f, 64.f);
            image.solid = std::clamp(row.value("solid", 1.f), .25f, 1.f);
            for (const auto& scene : row.value("ahead", json::array())) image.ahead.push_back(scene.get<uint16_t>());
            for (const auto& step : row.value("steps", json::array())) {
                const auto name = step.at("file").get<std::string>();
                const auto file = art_directory / name;
                auto alpha = file.extension() == ".jpg" ? file : std::filesystem::path();
                if (!alpha.empty()) alpha.replace_extension(".alpha.png");
                if (!hd_texture::present(file, alpha)) { image.steps.clear(); break; }
                Image::Step made;
                for (const auto& [entry, color] : step.at("colors").items())
                    made.colors.emplace_back(uint16_t(std::stoul(entry)), color.get<uint16_t>());
                for (const auto& scene : step.value("ahead", json::array())) made.ahead.push_back(scene.get<uint16_t>());
                auto picture = std::make_unique<Asset>();
                picture->file = file; picture->alpha = alpha;
                picture->key = "unit:" + name;
                std::lock_guard lock(asset_mutex);
                made.asset = int(assets.size());
                assets.push_back(std::move(picture));
                image.steps.push_back(std::move(made));
            }
            // Rows can share one file (identical pictures, tools/hd_ai/cutin_hd.py share); the key
            // keeps their recoloured variants apart, each made from its own registered palette.
            asset->key = "unit:" + row.at("file").get<std::string>() + "#" + std::to_string(image.scene) + "-" +
                         std::to_string(image.atlas) + "-" + std::to_string(image.palette) + "-" + std::to_string(*image.frames.begin());
            {
                std::lock_guard lock(asset_mutex);
                image.asset = int(assets.size());
                if (asset->preload) {
                    asset->state = Asset::queued;
#ifdef __SWITCH__
                    // Before the pictures made from the ROM (add_generated_image), which take the
                    // console seconds: the start waits for these only.
                    queue.push_front(image.asset);
#else
                    queue.push_back(image.asset);
#endif
                    preloaded.push_back(image.asset);
                }
                assets.push_back(std::move(asset));
            }
            std::lock_guard lock(image_mutex);
            images.push_back(image);
            ++count;
        }
        fprintf(stderr, "SRW64_SCENE_IMAGES loaded %zu image(s) from %s\n", count, name);
    };
    load_units("srw64-units-hd.json", "srw64.unit-images.v1", false);
    load_units("srw64-unit-extras-hd.json", "srw64.unit-extra-images.v1", true);
    // Other battle sprites, ordinary actors drawn the same way: the cut-ins (tools/hd_ai/cutin_hd.py).
    load_units("srw64-battle-sprites-hd.json", "srw64.unit-extra-images.v1", true);
    if (!art_directory.empty() && std::filesystem::exists(art_directory / "srw64-battle-sprites-hd.json")) {
        const json spec = json::parse(app::read_text(art_directory / "srw64-battle-sprites-hd.json", 64u << 20));
        std::lock_guard lock(scene_thumb_mutex);
        for (const auto& row : spec.value("scenes", json::array())) {
            const auto file = art_directory / row.at("file").get<std::string>();
            if (hd_texture::present(file)) scene_thumbs[row.at("key").get<std::string>()] = file.string();
        }
    }
    load_sequences(art_directory);
    // The game's own pictures for a language, whatever the image mode. The Switch reads
    // pictures only as prepare-hd makes them, which the package does not do for these yet.
#ifndef __SWITCH__
    if (const char* dir = std::getenv("SRW64_LANGUAGE_ART"); dir && *dir) {
        const std::filesystem::path root = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(dir)));
        std::error_code error;
        if (std::filesystem::is_regular_file(root / "language-images.json", error)) {
            const json spec = json::parse(app::read_text(root / "language-images.json", 1u << 20));
            if (spec.at("schema") != "srw64.language-images.v1") throw std::runtime_error("Unsupported language image specification");
            size_t count = 0;
            std::lock_guard lock(image_mutex);
            own_images.clear();
            for (const auto& row : spec.at("images")) {
                OwnImage own;
                Image& image = own.image;
                image.scene = row.at("scene"); image.atlas = row.at("atlas"); image.palette = row.at("palette");
                for (const auto& frame : row.at("frames")) image.frames.insert(frame.get<uint8_t>());
                for (int i = 0; i < 4; ++i) image.uv[i] = row.at("uv")[i].get<float>();
                image.wrap = row.at("wrap");
                own.file = row.at("file").get<std::string>();
                for (const auto& folder : std::filesystem::directory_iterator(root, error)) {
                    const auto file = folder.path() / own.file;
                    if (!folder.is_directory(error) || !std::filesystem::is_regular_file(file, error)) continue;
                    auto asset = std::make_unique<Asset>();
                    asset->file = file;
                    asset->key = "image:own:" + folder.path().filename().string() + ":" + own.file;
                    std::lock_guard assets_lock(asset_mutex);
                    image.localized[folder.path().filename().string()] = int(assets.size());
                    assets.push_back(std::move(asset));
                    ++count;
                }
                own_images.push_back(std::move(own));
            }
            fprintf(stderr, "SRW64_LANGUAGE_IMAGES loaded %zu picture(s)\n", count);
        }
    }
#endif
    const bool first = !installed;
    if (first) {
        installed = true;
        if (!output.empty()) srw64::open_run_log(log,output / "scene-sprites.jsonl");
        worker = std::thread(work);
    }
    if (!preloaded.empty()) {
        queue_ready.notify_one();
        std::unique_lock lock(asset_mutex);
        preload_ready.wait(lock, [&] {
            return std::all_of(preloaded.begin(), preloaded.end(), [](int index) {
                return assets[index]->state == Asset::ready || assets[index]->state == Asset::failed;
            });
        });
        const auto count = std::count_if(preloaded.begin(), preloaded.end(), [](int index) {
            return assets[index]->state == Asset::ready;
        });
        fprintf(stderr, "SRW64_SCENE_IMAGES preloaded %zu/%zu frame(s)\n", size_t(count), preloaded.size());
    }
    if (!first) return;
    // Chain after marker/hdmap/portraits, which install their hooks first.
#ifndef SRW64_GL_ONLY
    previous_classify = RT64::GetNativeMeshClassify();
    previous_render = RT64::GetNativeMeshRender();
    RT64::SetNativeMeshHooks(classify, render);
#endif
    native_quads::add(gl_quads);
}

void add_generated_image(uint16_t scene, uint16_t atlas, uint16_t palette, std::vector<uint8_t> frames,
                         std::function<TextImage()> render) {
    Image image;
    image.scene = scene; image.atlas = atlas; image.palette = palette;
    image.frames.insert(frames.begin(), frames.end());
    {
        std::lock_guard lock(asset_mutex);
        auto asset = std::make_unique<Asset>();
        asset->key = "generated:" + std::to_string(scene);
        asset->render = std::move(render);
        asset->state = Asset::queued;
        image.asset = int(assets.size());
        assets.push_back(std::move(asset));
        queue.push_back(image.asset);
        queue_ready.notify_one();
    }
    std::lock_guard lock(image_mutex);
    images.insert(images.begin(), image);
}

void set_text(Describe value) { describe = value; }
void set_palette_sources(std::map<uint16_t, uint16_t> sources) {
    std::lock_guard lock(palette_sources_mutex);
    palette_sources = std::move(sources);
}

#ifndef SRW64_GL_ONLY
void gpu_init() {
    // The picture, a clamped sampler, and one that repeats across (clamped vertically).
    program = std::make_unique<gpu::Program>("HdSprite", std::vector<gpu::Slot>{{gpu::Slot::texture},
        {gpu::Slot::sampler, {.linear = true, .mipmaps = true}},
        {gpu::Slot::sampler, {.linear = true, .mipmaps = true, .repeat_u = true}}});
    gpu::on_idle_check(release_idle);
}
#endif

bool repeats_across(const uint8_t* rdram, const SceneDraw& draw) {
    SceneId id;
    if (draw.quads || draw.dl_end <= draw.dl_begin || !identify(rdram, draw, id) || id.scene != 686) return false;
    for (uint32_t p = draw.dl_begin; p + 8 <= draw.dl_end; p += 8)
        if (word(rdram, p) == kTagW0) return false;   // an HD frame drew them, already across (rewrite)
    return true;
}

// Which of its part's two vertex sets a quad was drawn from: 0 the part as the frame has
// it, 1 the mirrored set 8009761C takes for the other side (64 bytes on; scenes of vertex
// mode 0 only), -1 when the vertices belong to no part of the frame. The texture
// coordinates cannot tell: a part can be stored flipped (flag 0x10), and 134 of the 316
// unit poses are stored that way whole.
int vertex_set(const uint8_t* rdram, const SceneDraw& draw, uint8_t frame, uint32_t vertices) {
    const uint32_t sub = kSlots + draw.slot * kSlotSize + kSubBase + draw.sub * kSubSize;
    uint16_t scene;
    uint32_t data;
    if (!resource(rdram, int16_t(half(rdram, sub + 0xA)), scene, data)) return -1;
    const uint32_t table = 2 + 2u * byte(rdram, data) + 2;
    uint32_t part = data + half(rdram, data + table + 2u * frame);
    for (int n = 0; n < 64 && part + 16 <= 0x800000; ++n, part += 16) {
        if (half(rdram, part) & 0x8000) break;
        const uint32_t offset = uint32_t(half(rdram, part + 12)) << 16 | half(rdram, part + 14);
        if (vertices == data + offset) return 0;
        if (vertices == data + offset + 0x40) return 1;
    }
    return -1;
}

void rewrite(uint8_t* rdram, const SceneDraw& draw) {
    if (!installed || draw.dl_end <= draw.dl_begin) return;
    watch_kill(rdram);
    watch_attack(rdram);
    SceneId id;
    if (!identify(rdram, draw, id)) return;
    // What goes in place of the parts: text in the reading language, else an HD frame.
    Draw record;
    TextJob job;
    int picture = -1;   // the HD picture drawn (its base asset), whatever colours it takes
    bool blast = false, mirrored = false;
    float margin = 0;   // the picture's glow past the parts
    float solid = 1;
    const bool text = describe && describe(rdram, id, job);
    if (text) {
        record.asset = text_asset(job);
        record.text = true;
        record.anchor = job.anchor;
        std::copy(std::begin(job.tint), std::end(job.tint), record.color);
    } else if (const auto [own, asset] = own_picture(id); own) {
        record.asset = asset;
        record.wrap = own->wrap;
        std::copy(std::begin(own->uv), std::end(own->uv), record.uv);
    } else if (blast = draw.quads && sequence_draw(rdram, id, record); !blast) {
        if (!hd_enabled()) return;
        std::lock_guard lock(image_mutex);
        // A package's recoloured original scene: the original's picture, recoloured below.
        uint16_t palette = id.palette;
        {
            std::lock_guard sources_lock(palette_sources_mutex);
            if (const auto at = palette_sources.find(id.palette); at != palette_sources.end()) palette = at->second;
        }
        const auto match = [&](bool any) {
            return std::find_if(images.begin(), images.end(), [&](const Image& image) {
                return image.scene == id.scene && image.atlas == id.atlas && image.frames.count(id.frame) &&
                       (any ? image.any_palette : image.palette == palette);
            });
        };
        auto found = match(false);
        if (found == images.end()) found = match(true);
        if (found == images.end()) {
            // which sprites have no HD image (once per identity)
            if (log.is_open()) note("miss:" + std::to_string(id.scene) + "/" + std::to_string(id.atlas) + "/" + std::to_string(id.palette) + "/" + std::to_string(id.frame),
                     {{"kind", "no image"}, {"scene", id.scene}, {"atlas", id.atlas}, {"palette", id.palette}, {"frame", id.frame}, {"slot", id.slot}});
            return;
        }
        int chosen = found->asset;
        if (!found->variants.empty()) chosen = fireball(rdram, id, *found, mirrored);
        picture = chosen;
#ifdef SRW64_NATIVE_DIALOGUE
        if (!found->localized.empty())
            if (const auto at = found->localized.find(localization::snapshot()->locale); at != found->localized.end()) chosen = at->second;
#endif
        record.asset = chosen;
        // The game changed the palette in place (a flash, a gold mode), or drew an
        // any-palette picture with another palette: the same frame in the colours it draws
        // with now, made once per colour set; the original sprite stands in until it is ready.
        const auto* colors = original_colors(found->palette);
        std::vector<uint16_t> live;
        // An any-palette picture can be drawn with a shorter palette than its own (header:
        // u16 type, u16 bytes, as original_colors reads it from the ROM).
        const size_t loaded = half(rdram, id.palette_data + 2) / 2u;
        const size_t count = colors ? (loaded ? std::min(colors->size(), loaded) : colors->size()) : 0;
        for (size_t i = 0; i < count; ++i) live.push_back(half(rdram, id.palette_data + 8 + 2u * uint32_t(i)));
        // The entries the picture shows: a change at any other entry is no change to it.
        std::vector<uint16_t> every;
        const std::vector<uint16_t>* used = &found->indices;
        if (used->empty()) used = &frame_indices(rdram, id);
        if (used->empty()) { for (size_t i = 0; i < live.size(); ++i) every.push_back(uint16_t(i)); used = &every; }
        bool changed = false;
        for (const uint16_t i : *used) changed = changed || (i < live.size() && live[i] != (*colors)[i]);
        if (changed)
            for (const auto& step : found->steps)
                if (std::all_of(step.colors.begin(), step.colors.end(), [&](const auto& c) { return c.first < live.size() && live[c.first] == c.second; })) {
                    record.asset = step.asset;
                    changed = false;
                    break;
                }
        if (colors && changed) {
            std::lock_guard lock(asset_mutex);
            const Asset& base = *assets[size_t(chosen)];
            if (!base.render) {
                uint64_t hash = 1469598103934665603ull;
                for (const uint16_t i : *used) hash = (hash ^ (i < live.size() ? live[i] : 0)) * 1099511628211ull;
                const std::string key = base.key + "|recolor:" + std::to_string(hash);
                // A palette animation could make a new set every frame: past 64 sets of one
                // picture the original sprite is drawn instead. Counted per picture, so the
                // any-palette ones (a set per attacker) cannot use up every other's.
                static std::map<int, unsigned> variants;
                if (const auto at = by_key.find(key); at != by_key.end()) {
                    record.asset = at->second;
                    auto& made = variants_of[chosen];   // wanted again: the newest, for the stand-in below
                    if (const auto seen = std::find(made.begin(), made.end(), record.asset); seen != made.end()) made.erase(seen);
                    made.push_back(record.asset);
                }
                else if (variants[chosen] >= 64) return;
                else {
                    ++variants[chosen];
                    auto variant = std::make_unique<Asset>();
                    variant->key = key; variant->file = base.file; variant->alpha = base.alpha; variant->recolor = true;
                    for (const uint16_t i : *used)
                        if (i < live.size()) { variant->recolor_from.push_back((*colors)[i]); variant->recolor_to.push_back(live[i]); }
                    assets.push_back(std::move(variant));
                    record.asset = by_key[key] = int(assets.size() - 1);
                    variants_of[chosen].push_back(record.asset);
                }
            }
        }
        record.wrap = found->wrap;
        std::copy(std::begin(found->uv), std::end(found->uv), record.uv);
        margin = found->margin;
        solid = found->solid;
    }
    // 80096CD8: per part F2 SETTILESIZE, then TEXRECT (E4, E1, F1).
    // 8009761C: per part G_VTX of its 4 vertices, the texture load, two F2 SETTILESIZE, G_QUAD.
    std::vector<uint32_t> parts;
    float alpha = 1;
    bool odd = false;
    int flipped = -1;   // quads: drawn from the parts' mirrored vertex sets (the unit faces the other way)
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z = 0;
    for (uint32_t p = draw.dl_begin + 8; p + 8 <= draw.dl_end; p += 8) {
        const uint32_t w0 = word(rdram, p), op = w0 >> 24;
        if (op == 0xFA) { alpha = float(word(rdram, p + 4) & 0xFF) / 255.f; continue; }
        if (!draw.quads && op == 0xE4 && p + 24 <= draw.dl_end) {
            if (word(rdram, p - 8) >> 24 != 0xF2 || word(rdram, p + 8) >> 24 != 0xE1 || word(rdram, p + 16) >> 24 != 0xF1) { odd = true; continue; }
            const uint32_t w1 = word(rdram, p + 4);
            // A flipped part or one clipped at the left edge starts past S = 0.
            if (word(rdram, p + 12) >> 16) odd = true;
            x0 = std::min(x0, ((w1 >> 12) & 0xFFF) / 4.f); y0 = std::min(y0, (w1 & 0xFFF) / 4.f);
            x1 = std::max(x1, ((w0 >> 12) & 0xFFF) / 4.f); y1 = std::max(y1, (w0 & 0xFFF) / 4.f);
            parts.push_back(p);
            p += 16;
        } else if (draw.quads && (op == 0x07 || op == 0x06)) {
            // The part's G_VTX comes before its texture load; the quad follows two SETTILESIZEs.
            uint32_t load = 0;
            for (uint32_t q = p - 8; q > draw.dl_begin && q + 12 * 8 > p; q -= 8) {
                const uint32_t c = word(rdram, q) >> 24;
                if (c == 0x07 || c == 0x06) break;
                if (word(rdram, q) == 0x01004008) { load = q; break; }
            }
            if (!load || word(rdram, p - 8) >> 24 != 0xF2) { odd = true; continue; }
            const uint32_t vertices = word(rdram, load + 4) & 0x1FFFFFFF;
            if (vertices + 64 > 0x800000) { odd = true; continue; }
            for (uint32_t v = 0; v < 4; ++v) {
                const float x = int16_t(half(rdram, vertices + v * 16)), y = int16_t(half(rdram, vertices + v * 16 + 2));
                z = int16_t(half(rdram, vertices + v * 16 + 4));
                x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
            if (flipped < 0) flipped = vertex_set(rdram, draw, id.frame, vertices);
            parts.push_back(p);
        }
    }
    const std::string identity = std::to_string(id.scene) + "/" + std::to_string(id.atlas) + "/" + std::to_string(id.palette) + "/" + std::to_string(id.frame);
    if (parts.empty() || (odd && !text)) {
        ++unexpected;
        json commands = json::array();
        for (uint32_t p = draw.dl_begin; p + 8 <= draw.dl_end && commands.size() < 48; p += 8) {
            char text[24];
            std::snprintf(text, sizeof text, "%08X %08X", word(rdram, p), word(rdram, p + 4));
            commands.push_back(text);
        }
        note("odd:" + identity, {{"kind", "left original"}, {"scene", id.scene}, {"atlas", id.atlas}, {"palette", id.palette},
             {"frame", id.frame}, {"slot", id.slot}, {"parts", parts.size()}, {"quads", draw.quads}, {"commands", commands}});
        return;
    }
    // An HD frame not decoded yet leaves the original this time; text never shows it. A
    // recoloured frame still being made (a palette animation's next step, wanted for one
    // frame only) shows the picture's newest recoloured frame that is ready instead, else the
    // picture as it was last drawn: a step or two behind, not the original's parts.
    if (blast) {
        // Its picture was found ready, or this layer draws nothing.
    } else if (!ready(record.asset)) {
        ++pending;
        if (!text) {
            const int wanted = record.asset;
            record.asset = -1;
            if (const auto made = variants_of.find(picture); made != variants_of.end())
                for (auto it = made->second.rbegin(); it != made->second.rend() && record.asset < 0; ++it)
                    if (*it != wanted && is_ready(*it)) record.asset = *it;
            if (record.asset < 0)
                if (const auto last = last_drawn.find(picture); last != last_drawn.end() && last->second != wanted && is_ready(last->second))
                    record.asset = last->second;
            if (record.asset < 0) return;
        }
    } else if (picture >= 0) last_drawn[picture] = record.asset;
    record.quad = draw.quads;
    // (A sequence never turns: of its two layers only the disc has a mirrored set.)
    if (draw.quads && (flipped == 1) != mirrored && !text && !blast) std::swap(record.uv[0], record.uv[2]);   // a unit facing the other way
    record.z = z;
    record.color[3] = blast ? 1.f : std::min(1.f, alpha / solid);   // a sequence fades in its pictures
    if (blast) {}   // sequence_draw placed it
    else if (draw.quads) { record.rect[0] = x0 - margin; record.rect[1] = y1 + margin; record.rect[2] = x1 + margin; record.rect[3] = y0 - margin; }
    else { record.rect[0] = x0 - margin; record.rect[1] = y0 - margin; record.rect[2] = x1 + margin; record.rect[3] = y1 + margin; }
    if (!draw.quads) {   // a battle window's sprite moves with the window (battle_hud.hpp)
        float dx, dy;
        battle_hud::sprite_offset(int32_t(id.slot), (x0 + x1) / 2, dx, dy);
        record.rect[0] += dx; record.rect[2] += dx; record.rect[1] += dy; record.rect[3] += dy;
    }
    // A repeating picture across the whole frame (the title's flames) repeats on across a
    // picture wider than 4:3 (docs/design/deck-16x10.md).
    const float side = frame::wide ? (float(frame::picture_width) - frame::kWidth) / 2 : 0;
    if (record.wrap && !draw.quads && side > 0 && x0 <= 0.5f && x1 >= frame::kWidth - 0.5f) {
        const float per_pixel = (record.uv[2] - record.uv[0]) / (x1 - x0);
        record.rect[0] -= side; record.rect[2] += side;
        record.uv[0] -= side * per_pixel; record.uv[2] += side * per_pixel;
        record.wide = true;
    }
    const float backdrop_scale = draw.quads ? 1.f : battle_spread::screen_backdrop_scale(id.scene, id.palette);
    if (backdrop_scale > 1.f) {
        constexpr float center = frame::kWidth / 2.f;
        for (int edge : {0, 2}) record.rect[edge] = center + (record.rect[edge] - center) * backdrop_scale;
        record.wide = true;
    }
    record.view_left = wide_map::view_offset();
    {
        std::lock_guard lock(ring_mutex);
        record.id = next_id;
        next_id = next_id % 0xFFFF + 1;
        ring[record.id % kRing] = record;
    }
    note((text ? "text:" : "image:") + identity + (text ? ":" + job.key : ""),
         {{"kind", text ? "text" : "image"}, {"scene", id.scene}, {"atlas", id.atlas}, {"palette", id.palette}, {"frame", id.frame},
          {"slot", id.slot}, {"sub", id.sub}, {"quads", draw.quads}, {"parts", parts.size()}, {"rect", {record.rect[0], record.rect[1], record.rect[2], record.rect[3]}},
          {"z", z}, {"alpha", alpha}, {"key", text ? job.key : std::string()}});
    const uint32_t marker = parts.back();
    for (const uint32_t p : parts) {
        if (p == marker) continue;
        if (draw.quads) { put(rdram, p, 0); put(rdram, p + 4, 0); }
        else for (uint32_t k = 0; k < 24; k += 8) { put(rdram, p + k, 0); put(rdram, p + k + 4, 0); }
    }
    if (!draw.quads) {
        const auto coord = [](float v) { return uint32_t(std::clamp(v * 4.f, 0.f, 4095.f)); };
        put(rdram, marker, 0xE4000000 | coord(x1) << 12 | coord(y1));
        put(rdram, marker + 4, coord(x0) << 12 | coord(y0));
        put(rdram, marker + 8, 0xE1000000); put(rdram, marker + 12, 0);
        put(rdram, marker + 16, 0xF1000000); put(rdram, marker + 20, 0x04000400);
    }
    put(rdram, marker - 8, kTagW0); put(rdram, marker - 4, kTagW1 | record.id);
    ++rewritten;
}

void rewrite_grid(uint8_t* rdram, const SceneDraw& draw) {
    if (!installed || !describe || draw.dl_end <= draw.dl_begin || draw.slot >= 300 || draw.sub >= 4) return;
    const uint32_t sub = kSlots + draw.slot * kSlotSize + kSubBase + draw.sub * kSubSize;
    SceneId id;
    uint32_t scene_data, atlas_data, palette_data;
    if (!resource(rdram, int16_t(half(rdram, sub + 0xA)), id.scene, scene_data) ||
        !resource(rdram, int16_t(half(rdram, sub + 0xC)), id.atlas, atlas_data) ||
        !resource(rdram, int16_t(half(rdram, sub + 0xE)), id.palette, palette_data)) return;
    for (int i = 0; i < 16; ++i) id.colors[i] = half(rdram, palette_data + 8 + 2u * i);
    id.palette_data = palette_data;
    id.slot = draw.slot; id.sub = draw.sub;
    TextJob job;
    if (!describe(rdram, id, job)) {
        note("grid-seen:" + std::to_string(id.scene) + "/" + std::to_string(id.palette),
             {{"kind", "grid seen"}, {"scene", id.scene}, {"atlas", id.atlas}, {"palette", id.palette}, {"slot", draw.slot}});
        return;
    }
    std::vector<uint32_t> rects;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (uint32_t p = draw.dl_begin; p + 24 <= draw.dl_end; p += 8) {
        const uint32_t w0 = word(rdram, p), op = w0 >> 24;
        if ((op != 0xE4 && op != 0xE5) || (word(rdram, p + 8) >> 24) != 0xE1 || (word(rdram, p + 16) >> 24) != 0xF1) continue;
        const uint32_t w1 = word(rdram, p + 4);
        x0 = std::min(x0, ((w1 >> 12) & 0xFFF) / 4.f); y0 = std::min(y0, (w1 & 0xFFF) / 4.f);
        x1 = std::max(x1, ((w0 >> 12) & 0xFFF) / 4.f); y1 = std::max(y1, (w0 & 0xFFF) / 4.f);
        rects.push_back(p);
        p += 16;
    }
    // The tag goes where it cannot hit a load: over a SETTILESIZE or a blanked rectangle.
    uint32_t marker = 0;
    for (size_t r = 0; r < rects.size() && !marker; ++r)
        if ((word(rdram, rects[r] - 8) >> 24) == 0xF2 || (r && rects[r - 1] + 24 == rects[r])) marker = rects[r];
    const std::string identity = std::to_string(id.scene) + "/" + std::to_string(id.atlas) + "/" + std::to_string(id.palette);
    if (!marker || x1 <= x0 || y1 <= y0) {
        ++unexpected;
        note("grid-odd:" + identity, {{"kind", "left original"}, {"scene", id.scene}, {"rects", rects.size()}});
        return;
    }
    Draw record;
    record.asset = text_asset(job);
    record.text = true;
    record.anchor = TextJob::Anchor::center;
    std::copy(std::begin(job.tint), std::end(job.tint), record.color);
    record.rect[0] = x0; record.rect[1] = y0; record.rect[2] = x1; record.rect[3] = y1;
    {   // a battle window's mark moves with the window (battle_hud.hpp)
        float dx, dy;
        battle_hud::sprite_offset(int32_t(draw.slot), (x0 + x1) / 2, dx, dy);
        record.rect[0] += dx; record.rect[2] += dx; record.rect[1] += dy; record.rect[3] += dy;
    }
    if (!ready(record.asset)) ++pending;
    record.view_left = wide_map::view_offset();
    uint32_t id_number;
    {
        std::lock_guard lock(ring_mutex);
        id_number = record.id = next_id;
        next_id = next_id % 0xFFFF + 1;
        ring[id_number % kRing] = std::move(record);
    }
    note("grid:" + identity + ":" + job.key, {{"kind", "grid text"}, {"scene", id.scene}, {"rects", rects.size()},
         {"rect", {x0, y0, x1, y1}}, {"key", job.key}});
    for (const uint32_t p : rects)
        if (p != marker) for (uint32_t k = 0; k < 24; k += 4) put(rdram, p + k, 0);
    const auto coord = [](float v) { return uint32_t(std::clamp(v * 4.f, 0.f, 4095.f)); };
    put(rdram, marker, 0xE4000000 | coord(x1) << 12 | coord(y1));
    put(rdram, marker + 4, coord(x0) << 12 | coord(y0));
    put(rdram, marker + 8, 0xE1000000); put(rdram, marker + 12, 0);
    put(rdram, marker + 16, 0xF1000000); put(rdram, marker + 20, 0x04000400);
    put(rdram, marker - 8, kTagW0); put(rdram, marker - 4, kTagW1 | id_number);
    ++rewritten;
}

bool place_texts(uint8_t* rdram, uint32_t marker, const float bounds[4], const std::vector<PlacedText>& items) {
    if (!installed || items.empty() || (word(rdram, marker) >> 24) != 0xE4 || (word(rdram, marker - 8) >> 24) != 0xF2 ||
        (word(rdram, marker + 8) >> 24) != 0xE1 || (word(rdram, marker + 16) >> 24) != 0xF1) return false;
    Draw record;
    record.text = true;
    record.anchor = TextJob::Anchor::origin;
    std::copy(bounds, bounds + 4, record.rect);
    for (const auto& item : items) {
        Draw::Item entry;
        entry.asset = text_asset(item.job);
        // In the battle the text moves with its window (battle_hud.hpp).
        float dx, dy;
        battle_hud::text_offset(item.x, item.y, dx, dy);
        entry.at[0] = item.x + dx; entry.at[1] = item.y + dy;
        std::copy(std::begin(item.job.tint), std::end(item.job.tint), entry.tint);
        // Text not drawn yet shows nothing this frame, as the story text does.
        if (!ready(entry.asset)) ++text_waiting;
        record.items.push_back(entry);
    }
    record.asset = record.items.front().asset;
    record.view_left = wide_map::view_offset();
    uint32_t id;
    {
        std::lock_guard lock(ring_mutex);
        id = record.id = next_id;
        next_id = next_id % 0xFFFF + 1;
        ring[id % kRing] = std::move(record);
    }
    const auto coord = [](float v) { return uint32_t(std::clamp(v * 4.f, 0.f, 4095.f)); };
    put(rdram, marker, 0xE4000000 | coord(bounds[2]) << 12 | coord(bounds[3]));
    put(rdram, marker + 4, coord(bounds[0]) << 12 | coord(bounds[1]));
    put(rdram, marker + 8, 0xE1000000); put(rdram, marker + 12, 0);
    put(rdram, marker + 16, 0xF1000000); put(rdram, marker + 20, 0x04000400);
    put(rdram, marker - 8, kTagW0); put(rdram, marker - 4, kTagW1 | id);
    text_placed += items.size();
    return true;
}
TextCounts text_counts() { return {text_placed.load(), text_waiting.load()}; }

void trim_background() {
#ifndef SRW64_GL_ONLY
    trim_layer();
#endif
}
void shutdown() {
    if (!installed) return;
    {
        std::lock_guard lock(asset_mutex);
        stopping = true;
    }
    queue_ready.notify_all();
    if (worker.joinable()) worker.join();
    if (!output.empty()) {
        size_t resident = 0;
        for (const auto& asset : assets) resident += asset->set != nullptr;
        std::ofstream(output / "scene-sprite-summary.json") << json({{"schema", "srw64.scene-sprite-run.v1"},
            {"frame_images", images.size()}, {"assets", assets.size()}, {"rewritten_draws", rewritten.load()},
            {"native_draws", rendered.load()}, {"waiting_for_texture", pending.load()}, {"skipped", skipped.load()},
            {"left_original", unexpected.load()}, {"decoded", decoded.load()}, {"failed", failures.load()},
            {"released", released.load()}, {"resident_at_exit", resident}}).dump(2) << '\n';
    }
    for (auto& asset : assets) { asset->set.reset(); asset->texture.reset(); }
#ifndef SRW64_GL_ONLY
    program.reset();
#endif
}
std::string viewer_scene_image(const std::string& key) {
    std::lock_guard lock(scene_thumb_mutex);
    const auto found = scene_thumbs.find(key);
    return found == scene_thumbs.end() ? std::string() : found->second;
}
std::string frame_file(uint16_t scene, uint16_t atlas, uint16_t palette, uint8_t frame) {
    int asset = -1;
    {
        std::lock_guard lock(image_mutex);
        for (const auto& image : images)
            if (image.scene == scene && image.atlas == atlas && (image.palette == palette || image.any_palette) &&
                image.frames.count(frame) && image.asset >= 0) { asset = image.asset; break; }
    }
    if (asset < 0) return {};
    std::lock_guard lock(asset_mutex);
    return asset < int(assets.size()) && !assets[size_t(asset)]->render ? assets[size_t(asset)]->file.string() : std::string();
}
}
