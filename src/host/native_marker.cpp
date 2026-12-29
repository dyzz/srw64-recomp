#ifndef SRW64_GL_ONLY
#define HLSL_CPU
#endif
#include "native_marker.hpp"
#include "app/runtime.hpp"
#include "presentation/image_mode.hpp"
#ifndef SRW64_GL_ONLY
#include "hle/rt64_state.h"
#include "hle/rt64_rsp.h"
#include "hle/rt64_workload.h"
#include "rhi/rt64_render_hooks.h"
#include "native_gpu.hpp"
#endif
#ifdef SRW64_GL_RENDERER   // the GL renderer: the GL-only host, and beside RT64 (Windows' fallback)
#include "../gl/gl_api.hpp"
#include "../gl/program_cache.hpp"
#include "../gl/display_list.hpp"
#endif
#include "hd_texture.hpp"
#include "native_sprite.hpp"
#include "ship_tile.hpp"
#include "renderer_mode.hpp"
#include "json/json.hpp"
#include "stb/stb_image.h"
#include "app/rom_import_codec.hpp"
#include "app/sha256.hpp"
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
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>

#ifdef __SWITCH__
extern "C" void srw64_switch_background_thread();   // host/switch/switch_platform.cpp
#endif

namespace srw64::marker {
namespace {
using json = nlohmann::json;
std::vector<uint8_t> reference, vertices, indices;
std::filesystem::path output;
#ifndef SRW64_GL_ONLY
// src/host/shaders/Hd{Marker,Ring,Model,ShipTile,Shadow,Trail,Plate}{VS,PS}.hlsl (NativeMarker.hlsli).
std::unique_ptr<gpu::Program> markerProgram, ringProgram, modelProgram, shipTileProgram, shadowProgram, trailProgram, plateProgram, bakedProgram, waterProgram, paintedProgram, sceneryProgram;
std::unique_ptr<gpu::Buffer> vertexBuffer, indexBuffer;
std::unique_ptr<plume::RenderDescriptorSet> markerMesh;
#endif
std::atomic<uint64_t> classified{};
std::atomic<uint64_t> original_models{};
uint64_t rendered{}, suppressed{};
// 5600's dashed ring: a 28 x 28 quad at y = 4 textured with 12 yellow dashes, drawn
// by four TRI2 commands (both faces). Redrawn as smooth arcs with the same layout.
constexpr std::array<uint32_t, 4> kRingCommands{0x1a08,0x1a10,0x1a18,0x1a20};
uint64_t ringRendered{}, ringSuppressed{};

// Golden beacon (docs/native/native-ship-model.md): the marker bobs and grows in when it
// appears, the ring's dashes turn slowly over a dark backdrop, and a ripple pulses out.
// Host time drives it; the game still decides where the marker is and when it shows.
const auto beaconEpoch = std::chrono::steady_clock::now();
double beaconSeen = -1, beaconAppear = 0;
struct BeaconState { float time, age, scale, bob; };

BeaconState beacon_state() {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - beaconEpoch).count();
    if (now - beaconSeen > 0.25) beaconAppear = now;  // not drawn for a moment: it (re)appeared
    beaconSeen = now;
    const float age = float(now - beaconAppear), a = std::min(age / 0.55f, 1.0f) - 1.0f;
    const float back = 1.70158f;  // ease-out-back: a small overshoot as it lands
    const float scale = std::max(1.0f + (back + 1.0f) * a * a * a + back * a * a, 0.0f);
    return {float(now), age, scale, 1.2f * float(std::sin(now * 2 * M_PI / 2.8))};
}
std::ofstream draws;

// Vertex-coloured replacements for other original models (docs/native/native-ship-model.md).
// Each one is recognised like 5600: segment 4 points at a byte-identical copy of
// the original resource and the triangle command sits at a known offset in it.
constexpr uint32_t kModelIdBase = 0x534D0000;  // 'SM'; low bit set = suppressed original triangles
constexpr uint32_t kOverGround = 0x8000;      // in a model's id: it sails over an Earth map and throws a shadow
constexpr size_t kModelStride = 28;           // float3 position, float3 normal, uchar4 colour
// Battle backgrounds (docs/design/battle-background-hd.md §7): 'baked' meshes add a
// float2 uv and draw their lighting from an atlas; 'painted' ones a sheet of tileable
// materials (1 - its alpha: how much of a clear sky the glass mirrors) under the light in their
// vertex colours (alpha: the way the wall faces); 'water' is a plane of moving waves that
// mirror the sky and the shore.
constexpr size_t kTexturedStride = 36;
// 'scenery' is what tools/models/scenery.py builds: 16-byte vertices, grounds under a shared
// pattern, and cards and buildings from a sheet (HdSceneryVS).
constexpr size_t kSceneryStride = 16;
enum class Shading : uint8_t { colour, baked, painted, water, scenery, hidden };  // hidden: suppressed, nothing drawn
struct Model {
    uint32_t resource = 0;
    std::string name;
    Shading shading = Shading::colour;
    float alpha = 1;   // water: below 1 blends over what is under it, as the original's layer
    std::array<float, 3> tone{1, 1, 1};   // painted, water: the scene's exposure and tint
    std::array<float, 4> haze{.72f, .85f, .96f, .4f};   // scenery: what stands far off fades to it, this much
    std::array<float, 3> reach{460, 2300, 1};           // scenery: where the haze starts, how far it takes; the pattern's strength
    std::array<float, 3> glass{.20f, .46f, .83f};       // scenery: the clear sky in the windows
    std::array<std::array<float, 3>, 3> waters{{{0, .318f, .590f}, {.045f, .480f, .780f}, {.54f, .790f, .960f}}};   // deep, clear, the low sky on it
    std::array<float, 3> scale{1, 1, 1};                // scenery: of the vertices' positions and uvs
    bool solid = false;    // scenery on a layer without the depth test sorts itself (render_model)
    // Loaded when a battle first calls it and dropped some time after the last (load_scenery):
    // the pack holds hundreds.
    bool lazy = false, broken = false, resident = false, loading = false;
    std::filesystem::path verticesFile, indicesFile;
    std::vector<std::filesystem::path> pictureFiles;
    std::string referenceSha256;
    uint32_t fingerprint = 0;
    std::vector<uint32_t> records;   // sorted: the battle backgrounds this entry is for; none: all the others
    std::chrono::steady_clock::time_point used{};
    std::array<float, 3> mirror{};   // water: the z of the mirrored shore's near and far row, its height
    size_t stride = kModelStride;
    // The model's pictures: the atlas or sheet; water's swells, the shore it mirrors, its wavelets.
    struct Picture {
        std::vector<uint8_t> pixels;
        int width = 0, height = 0;
#ifndef SRW64_GL_ONLY
        std::vector<std::vector<uint8_t>> levels;   // instead of the pixels: with the mips, made off the renderer's thread
        std::unique_ptr<gpu::Texture> texture;
#endif
#ifdef SRW64_GL_RENDERER
        hd_texture::Compressed prepared;   // the Switch's BC7 copy (hd_texture.hpp)
        uint32_t gl = 0;
#endif
    };
    std::vector<std::shared_ptr<Picture>> pictures;   // shared by the models that name the same file
#ifdef SRW64_GL_RENDERER
    uint32_t glVertices = 0, glIndices = 0;   // made on first draw (native_marker GL)
    std::array<uint32_t, 8> glPlates{};
#endif
    std::vector<uint8_t> reference, vertices, indices;  // reference: taken from the ROM, see originals_ready()
    size_t referenceBytes = 0;
    std::vector<uint32_t> commands;  // sorted; the first carries the native draw
    uint32_t draw_command = 0;
#ifndef SRW64_GL_ONLY
    std::unique_ptr<gpu::Buffer> vertexBuffer, indexBuffer;
    std::unique_ptr<plume::RenderDescriptorSet> mesh;
#endif
    std::atomic<uint64_t> classified{}, original{};
    uint64_t rendered{}, suppressed{};
    // The blurred footprint a sailing ship throws on the map (none in packs before 2026-12-27).
    std::shared_ptr<Picture> shadow;
    std::array<float, 4> shadowRect{};   // x0, z0, x1, z1 of the picture, in the model's units
    float shadowHeight = 0;              // the hull's mean height over its origin
    std::array<float, 3> low{}, high{};  // colour: the mesh's box
    uint64_t shadows{};
#ifndef SRW64_GL_ONLY
    std::unique_ptr<plume::RenderDescriptorSet> shadowSet;
#endif
    // Name plate (type-5 billboard, 200 x 30 units above the origin), redrawn per locale.
    std::vector<uint32_t> plateCommands;
    uint32_t plateDraw = 0;
    // Each plate slot's picture file (empty: none; a package's is read from its .srw64mod).
    // Read when that language's plate is first drawn: holding every language's pixels and
    // mips at once kept 48 plates twice over, about 190 MB on the Seeker.
    std::array<std::filesystem::path, 8> plateFiles;
    std::array<bool, 8> plateFromPackage{};
    int plateWidth = 0, plateHeight = 0;
#ifndef SRW64_GL_ONLY
    std::array<std::unique_ptr<gpu::Texture>, 8> plateTextures;
    std::array<std::unique_ptr<plume::RenderDescriptorSet>, 8> plateSets;
#endif
    std::atomic<uint64_t> plateClassified{};
    uint64_t plateRendered{}, plateSuppressed{};
};
std::vector<std::unique_ptr<Model>> models;
// The lazy ones by the place of their first triangle command.
std::unordered_multimap<uint32_t, uint32_t> scenery;
std::mutex sceneryMutex;   // residency: the game's display lists and the preload load, the renderer drops
std::condition_variable sceneryLoaded;
std::map<std::filesystem::path, std::weak_ptr<Model::Picture>> sceneryPictures;
constexpr uint32_t kSkipTriangles = 0xFFFFFFFF;   // a replaced list's other commands: not even a draw (native_model_hook_patches.py)

// Plates follow the reading language (F7); the locale is fixed per workload when the
// display list is classified, so both render targets of a frame agree. The model pack has
// no Traditional Chinese plates: zh-Hant shows the Simplified ones. Slot 3 is Korean's and
// 4-7 language packages' (docs/design/mod-language-packs.md), each with its own plates where a
// package gives them (art/<locale>/plates/<resource>.png) and its fallback's elsewhere.
constexpr uint32_t kPlateIdBase = 0x504C0000;  // 'PL'; bits 4+ model, 1-3 slot, 0 suppressed
constexpr std::array<const char *, 3> kPlateLocales{"ja", "zh-Hans", "en"};
constexpr size_t kPlateSlots = 8;
std::array<std::string, kPlateSlots> plateSlotLocales;   // a package's locale per slot from 3
std::array<uint32_t, kPlateSlots> plateSlotFallback{};    // the built-in slot it falls back to

uint32_t built_in_plate(std::string locale) {
    if (locale == "zh-Hant" || locale == "zh-Hant-HK") locale = "zh-Hans";
    for (size_t i = 0; i < kPlateLocales.size(); ++i)
        if (locale == kPlateLocales[i]) return uint32_t(i);
    return 0;
}
uint32_t plate_locale() {
#ifdef SRW64_NATIVE_DIALOGUE
    const std::string locale = srw64::localization::snapshot()->locale;
    for (size_t i = kPlateLocales.size(); i < kPlateSlots; ++i)
        if (!plateSlotLocales[i].empty() && plateSlotLocales[i] == locale) return uint32_t(i);
    return built_in_plate(srw64::localization::style(locale));
#else
    return 0;
#endif
}
// The slot a model draws for a classified one: a package's without its own plate takes its
// fallback's.
size_t plate_slot(const Model& m, size_t slot) {
    slot = std::min(slot, kPlateSlots - 1);
    return m.plateFiles[slot].empty() && slot >= kPlateLocales.size() ? plateSlotFallback[slot] : slot;
}
// A slot's plate as RGBA8, read now; empty when it cannot be.
std::vector<uint8_t> plate_pixels(const Model& m, size_t slot) {
    const auto& file = m.plateFiles[slot];
    if (file.empty()) return {};
    int width = 0, height = 0, channels = 0;
    uint8_t *pixels = nullptr;
#ifdef SRW64_NATIVE_DIALOGUE
    if (m.plateFromPackage[slot]) {
        const auto bytes = srw64::presentation::read_file(file);
        if (bytes) pixels = stbi_load_from_memory(bytes->data(), int(bytes->size()), &width, &height, &channels, 4);
    } else
#endif
    pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 4);
    std::vector<uint8_t> out;
    if (pixels && width == m.plateWidth && height == m.plateHeight) out.assign(pixels, pixels + size_t(width) * height * 4);
    if (pixels) stbi_image_free(pixels);
    if (out.empty()) std::fprintf(stderr, "SRW64_NATIVE_PLATE_UNREADABLE %s\n", file.string().c_str());
    return out;
}

// World-map travel trail (3D33). load_000A7EC0 801C4960 emits one step per quad:
// FA prim (c, c, 255) / E7 / G_VTX 8 at 801C97C0 + 0x40*i / G_QUAD 0,1,2,3. The quads
// are axis-aligned squares on the map, so a diagonal journey reads as a staircase.
// The first quad carries one smooth ribbon through their centres, snapshotted while
// the display list is processed; the others are suppressed.
constexpr uint32_t kTrailIdBase = 0x54520000;  // 'TR'; low bit set = suppressed quad
constexpr size_t kTrailRing = 64;
struct TrailPoint { float x, y, z, c; };
struct TrailDraw { uint32_t serial = 0; float halfWidth = 0; std::vector<TrailPoint> points; };
struct Trail {
    bool enabled = false;
    uint32_t codeAddress = 0, vertexBuffer = 0, vertexBytes = 0;
    std::vector<uint8_t> code;  // RDRAM image of the builder's first instructions
    std::array<TrailDraw, kTrailRing> ring;
    std::mutex mutex;
    uint32_t serial = 0;
    std::atomic<uint64_t> classified{}, original{}, snapshots{}, points{};
    uint64_t rendered{}, suppressed{}, stale{};
} trail;

std::vector<uint8_t> read(const std::filesystem::path& path) {
    // Read whole (read_text): through a stream iterator, a byte at a time, the packs' 26 MB
    // took the Switch some 7 s.
    const std::string bytes = app::read_text(path, 256u << 20);
    return {bytes.begin(), bytes.end()};
}

// Packs carry no ROM bytes: each names an original resource and the SHA-256 of its
// decoded bytes, and the host takes it from the player's ROM (docs/native/native-ship-model.md).
constexpr size_t kResourceTable = 0x00A20BD0;

std::span<const uint8_t> player_rom() {
    if (recomp::is_rom_loaded()) return recomp::get_rom();
    // Frame probes replay display lists without loading a game.
    static std::vector<uint8_t> file;
    if (file.empty()) {
        const char *path = std::getenv("SRW64_ROM_PATH");
        if (!path || !*path) throw std::runtime_error("Native model packs need the game ROM (SRW64_ROM_PATH)");
        file = read(path);
        if (file.size() < 4 || file[0] != 0x80 || file[1] != 0x37) throw std::runtime_error("SRW64_ROM_PATH is not a .z64 ROM");
    }
    return file;
}

std::string sha256(std::span<const uint8_t> bytes) {
    srw64::app::Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

// RDRAM holds big-endian words byte-swapped on a little-endian host.
std::vector<uint8_t> rdram_image(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> image(bytes.begin(), bytes.end());
    for (size_t i = 0; i < image.size(); i += 4) std::reverse(image.begin() + i, image.begin() + std::min(i + 4, image.size()));
    return image;
}

std::vector<uint8_t> original_resource(uint32_t id, size_t bytes, const std::string& expected) {
    const auto decoded = srw64::app::rom_import::resource(player_rom(), kResourceTable, id).bytes;
    if (decoded.size() != bytes || sha256(decoded) != expected)
        throw std::runtime_error("ROM resource " + std::to_string(id) + " differs from the one the pack was made for");
    return rdram_image(decoded);
}

std::shared_ptr<Model::Picture> read_picture(const std::filesystem::path& file) {
    auto shared = std::make_shared<Model::Picture>();
    Model::Picture& picture = *shared;
#ifdef SRW64_GL_RENDERER
    if (renderer_mode::gl() && hd_texture::load(file, picture.prepared)) {
        picture.width = int(picture.prepared.width); picture.height = int(picture.prepared.height);
        return shared;
    }
#endif
    int channels = 0;
    uint8_t *pixels = stbi_load(file.string().c_str(), &picture.width, &picture.height, &channels, 4);
    if (!pixels) throw std::runtime_error("Cannot read native model picture " + file.string());
    picture.pixels.assign(pixels, pixels + size_t(picture.width) * picture.height * 4);
    stbi_image_free(pixels);
    return shared;
}

void check_mesh(const Model& m, const std::vector<uint8_t>& vertices, const std::vector<uint8_t>& indices) {
    if (vertices.empty() || vertices.size() % m.stride || indices.empty() || indices.size() % 12)
        throw std::runtime_error("Invalid native model sizes for resource " + std::to_string(m.resource));
    const size_t count = vertices.size() / m.stride;
    for (size_t i = 0; i < indices.size(); i += 4) {
        uint32_t index; std::memcpy(&index, indices.data() + i, 4);
        if (index >= count) throw std::runtime_error("Native model index out of range");
    }
    if (m.shading == Shading::scenery) return;   // whole numbers
    for (size_t v = 0; v < count; ++v)
        for (size_t k = 0; k < 6; ++k) {
            float value; std::memcpy(&value, vertices.data() + v * m.stride + k * 4, 4);
            if (!std::isfinite(value)) throw std::runtime_error("Native model non-finite vertex");
        }
}

bool markerPack = false;
struct PendingOriginal { std::vector<uint8_t> *target; uint32_t id; size_t bytes; std::string sha256; };
std::vector<PendingOriginal> pendingOriginals;
struct { size_t rom = 0, bytes = 0; std::string sha256; } pendingTrail;

// The renderer is configured before the game loads its ROM, so the originals are taken
// from it when the first display list is classified. Without them nothing is replaced.
bool originals_ready() {
    static std::once_flag once;
    static bool ready = false;
    std::call_once(once, [] {
        try {
            for (const auto& p : pendingOriginals) *p.target = original_resource(p.id, p.bytes, p.sha256);
            if (trail.enabled) {
                const auto code = srw64::app::rom_import::slice(player_rom(), pendingTrail.rom, pendingTrail.bytes);
                if (sha256(code) != pendingTrail.sha256) throw std::runtime_error("ROM trail code differs from the pack's");
                trail.code = rdram_image(code);
            }
            ready = true;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SRW64 native models disabled: %s\n", error.what());
        }
    });
    return ready;
}

// The eye in a model's own space: the point its transform (row vectors) takes to clip
// x = y = w = 0. Taken from the whole transform, as the game may keep its view matrix in
// either half of it.
std::array<float, 3> eye_of(const float *mvp) {
    double a[3][4];
    for (int row = 0; row < 3; ++row) {
        const int column = row == 2 ? 3 : row;
        for (int k = 0; k < 3; ++k) a[row][k] = mvp[k * 4 + column];
        a[row][3] = -mvp[12 + column];
    }
    const auto det = [&](int i, int j, int k) {
        return a[0][i] * (a[1][j] * a[2][k] - a[1][k] * a[2][j]) - a[0][j] * (a[1][i] * a[2][k] - a[1][k] * a[2][i])
             + a[0][k] * (a[1][i] * a[2][j] - a[1][j] * a[2][i]);
    };
    const double d = det(0, 1, 2);
    if (std::fabs(d) < 1e-12) return {0, 0, 0};
    return {float(det(3, 1, 2) / d), float(det(0, 3, 2) / d), float(det(0, 1, 3) / d)};
}

// The sailing ship is the game's object 14 (800FFA70, 196 bytes each: +1 in use, +8 its height).
// 801C37B8 puts it 5 units over the Earth's maps, which lie at 0, and at -60 in space.
constexpr uint32_t kShipObject = 0x800FFA70 + 14 * 196;
constexpr float kShipHeight = 5;

bool ship_over_ground(const uint8_t *rdram) {
    float height;
    std::memcpy(&height, rdram + ((kShipObject + 8) & 0x7FFFFF), 4);
    return rdram[((kShipObject + 1) & 0x7FFFFF) ^ 3] && height == kShipHeight;
}

// Where the shadow's quad goes, from the rows of the model's normal transform (its axes as the
// viewer sees them, 1 / its scale long): HdShadowVS's data. False while the ship has no size.
struct ShadowQuad { float rect[4], shift[2], ground, pull, colour[4]; };

bool shadow_quad(const Model& m, const float *x, const float *y, const float *z, ShadowQuad& quad) {
    constexpr float kSlant = 2;   // a lower light than the hull's: the ship reads as flying
    constexpr float key[3] = {-.5f, .8f, .7f};   // HdModelPS
    const auto towards = [&](const float *axis) { return axis[0] * key[0] + axis[1] * key[1] + axis[2] * key[2]; };
    const float inverse = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    const float up = towards(y);
    if (!std::isfinite(inverse) || inverse <= 0 || inverse > 100 || !(up > .1f * inverse)) return false;
    const float ground = -kShipHeight * inverse, fall = kSlant * std::max(m.shadowHeight - ground, 0.f) / up;
    quad = {{m.shadowRect[0], m.shadowRect[1], m.shadowRect[2], m.shadowRect[3]},
            {-towards(x) * fall, -towards(z) * fall}, ground, 2e-4f, {.02f, .03f, .07f, .42f}};
    return true;
}

float water_seconds() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
}

bool hd_mode() {
    // Standalone model probes have no image-mode controller and keep their
    // explicit model selection. Profiles couple it to the applied HD mode.
    return !presentation::image_mode.enabled() || presentation::image_mode.current()==1;
}

// A display-list command as RDRAM holds it (RT64::DisplayList's layout).
struct Words { uint32_t w0, w1; };

uint32_t classify_marker(const uint8_t *rdram, uint32_t base, uintptr_t offset) {
    if (base > 0x800000 - reference.size()) return 0;
    constexpr std::array<uint32_t, 8> commands{0x1a90,0x1a98,0x1aa0,0x1aa8,0x1b18,0x1b20,0x1b28,0x1b30};
    const bool ring = std::find(kRingCommands.begin(), kRingCommands.end(), offset) != kRingCommands.end();
    if (!ring && std::find(commands.begin(), commands.end(), offset) == commands.end()) return 0;
    if (std::memcmp(rdram + base, reference.data(), reference.size())) return 0;
    // Decide while building the workload. Original mode must retain all eight
    // guest triangles, rather than merely skipping the native GPU draw later.
    // Image-mode changes drain submitted workloads before classification resumes.
    if (!replacement_enabled()) {
        if (offset == commands.front()) ++original_models;
        return 0;
    }
    if (ring) return offset == kRingCommands.front() ? 5602 : 5603;
    ++classified;
    return offset == commands.front() ? 5600 : 5601;
}

constexpr size_t kFingerprintBytes = 256;
// FNV-1a of a resource's first bytes in ROM order: finds the candidates, the whole decides.
uint32_t fingerprint(const uint8_t *image) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < kFingerprintBytes; ++i) hash = (hash ^ image[i ^ 3]) * 16777619u;
    return hash;
}

// A scenery picture, with its mips where RT64 draws: on the loading thread, not the renderer's.
std::shared_ptr<Model::Picture> read_scenery_picture(const std::filesystem::path& file) {
    auto picture = read_picture(file);
#ifndef SRW64_GL_ONLY
    if (!renderer_mode::gl()) {
        picture->levels = gpu::rgba_mips(std::move(picture->pixels), picture->width, picture->height);
        picture->pixels = {};
    }
#endif
    return picture;
}
#ifdef SRW64_GL_ONLY
constexpr auto kPictureLaunch = std::launch::deferred;   // prepared ones, a read each
#else
constexpr auto kPictureLaunch = std::launch::async;
#endif

// Everything a scenery model needs, read at once: a scene never shows half replaced. Read
// ahead when the battle's place is known (preload_scenery), else at the first draw. The reading
// is done without the lock, held on entry and on return; who finds another at it waits.
bool load_scenery(Model& m, std::unique_lock<std::mutex>& lock) {
    sceneryLoaded.wait(lock, [&] { return !m.loading; });
    if (m.resident || m.broken) return m.resident;
    std::vector<std::shared_ptr<Model::Picture>> pictures;
    if (m.shading != Shading::hidden)
        for (const auto& file : m.pictureFiles) pictures.push_back(sceneryPictures[file].lock());
    const bool original = m.reference.empty();
    std::vector<uint8_t> reference, vertices, indices;
    m.loading = true;
    lock.unlock();
    std::string failure;
    try {
        if (original) reference = original_resource(m.resource, m.referenceBytes, m.referenceSha256);
        if (m.shading != Shading::hidden) {
            std::vector<std::future<std::shared_ptr<Model::Picture>>> loads(pictures.size());
            for (size_t i = 0; i < loads.size(); ++i)   // side by side: a sheet takes a phone some 100 ms
                if (!pictures[i]) loads[i] = std::async(kPictureLaunch, read_scenery_picture, m.pictureFiles[i]);
            vertices = read(m.verticesFile);
            const auto packed = read(m.indicesFile);   // 16-bit
            indices.resize(packed.size() * 2);
            for (size_t i = 0; i + 1 < packed.size(); i += 2) {
                uint16_t index; std::memcpy(&index, packed.data() + i, 2);
                const uint32_t wide = index;
                std::memcpy(indices.data() + i * 2, &wide, 4);
            }
            check_mesh(m, vertices, indices);
            for (size_t i = 0; i < loads.size(); ++i)
                if (loads[i].valid()) pictures[i] = loads[i].get();
        }
    } catch (const std::exception& error) { failure = error.what(); }
    lock.lock();
    m.loading = false;
    if (failure.empty()) {
        for (size_t i = 0; i < pictures.size(); ++i) {   // another model may have read the same meanwhile
            auto& shared = sceneryPictures[m.pictureFiles[i]];
            if (auto theirs = shared.lock()) pictures[i] = std::move(theirs);
            else shared = pictures[i];
        }
        if (original) m.reference = std::move(reference);
        m.vertices = std::move(vertices); m.indices = std::move(indices); m.pictures = std::move(pictures);
        m.used = std::chrono::steady_clock::now();
        m.resident = true;
    } else {
        m.broken = true;
        hd_texture::left_out(failure);
    }
    sceneryLoaded.notify_all();
    return m.resident;
}

// The game's fades and flashes behind the front layers (D_800FF9D8, 16 bytes a layer: +0 the
// node, whose +1 bit 2 hides it, +9 the colour, +C the alpha now; 8009A954 draws them). Layers
// 0 and 2 come before the water the units stand in. The original's is thin enough to show them
// through; ours is nearly opaque and takes them on itself. Bytes: the sum's r, g, b, what is left.
std::atomic<uint32_t> backdropFade{0xFF};

void read_backdrop_fade(const uint8_t *rdram) {
    const auto byte = [&](uint32_t address) { return uint32_t(rdram[(address & 0x7FFFFF) ^ 3]); };
    float colour[3]{}, left = 1;
    for (const uint32_t layer : {0x800FF9D8u, 0x800FF9F8u}) {
        const uint32_t node = byte(layer) << 24 | byte(layer + 1) << 16 | byte(layer + 2) << 8 | byte(layer + 3);
        if (node >> 23 != 0x100 || byte(node + 1) & 4) continue;
        const float alpha = byte(layer + 12) / 255.f;
        for (uint32_t i = 0; i < 3; ++i) colour[i] = colour[i] * (1 - alpha) + byte(layer + 9 + i) * alpha;
        left *= 1 - alpha;
    }
    backdropFade = uint32_t(colour[0]) << 24 | uint32_t(colour[1]) << 16 | uint32_t(colour[2]) << 8 | uint32_t(left * 255 + .5f);
}

// The light of a unit blowing up on this display list's ground (native_sprite.hpp).
std::mutex blastMutex;
sprites::BlastLight blastLight;

void read_blast_light(const uint8_t *rdram) {
    const auto light = sprites::blast_light(rdram);
    std::lock_guard lock(blastMutex);
    blastLight = light;
}

// It in a model's own space, by the model's transform (row vectors, to the game's world, or to
// the view with `viewed`): the place and the radius, the colour and the strength. All 0 with
// no blast. The models are scaled alike along every axis.
void blast_lamp(const float *m, bool viewed, float *out) {
    std::fill(out, out + 8, 0.f);
    sprites::BlastLight light;
    {
        std::lock_guard lock(blastMutex);
        light = blastLight;
    }
    if (light.strength <= 0) return;
    const float *at = viewed ? light.viewed : light.at;
    const float d[3] = {at[0] - m[12], at[1] - m[13], at[2] - m[14]};
    const float a = m[0], b = m[1], c = m[2], e = m[4], f = m[5], g = m[6], h = m[8], i = m[9], j = m[10];
    const float A = f * j - g * i, B = g * h - e * j, C = e * i - f * h, det = a * A + b * B + c * C;
    const float scale = std::cbrt(std::fabs(det));
    if (!(scale > 1e-6f) || !std::isfinite(scale)) return;
    // d times the inverse, whose columns are the cofactors of each row over the determinant
    out[0] = (d[0] * A + d[1] * B + d[2] * C) / det;
    out[1] = (d[0] * (c * i - b * j) + d[1] * (a * j - c * h) + d[2] * (b * h - a * i)) / det;
    out[2] = (d[0] * (b * g - c * f) + d[1] * (c * e - a * g) + d[2] * (a * f - b * e)) / det;
    out[3] = light.radius / scale;
    std::copy(light.rgb, light.rgb + 3, out + 4);
    out[7] = light.strength;
}

// What a front layer of water keeps of its own colour (3) and what it takes on (0..2).
std::array<float, 4> water_fade(const Model& m) {
    const uint32_t f = m.alpha < 1 ? backdropFade.load() : 0xFF;
    return {(f >> 24) / 255.f, (f >> 16 & 255) / 255.f, (f >> 8 & 255) / 255.f, (f & 255) / 255.f};
}

// The battle background on screen: 80084A78 keeps the map's environment and the terrain it was
// called with, and turns the first into a block of 101 records (D_800C5940).
uint32_t background_record(const uint8_t *rdram) {
    const auto byte = [&](uint32_t address) { return uint32_t(rdram[(address & 0x7FFFFF) ^ 3]); };
    const uint32_t environment = byte(0x8010F7B1), terrain = byte(0x8010F7B6) << 8 | byte(0x8010F7B7);
    return environment < 32 ? byte(0x800C5940 + environment) * 101 + terrain : ~0u;
}

// A model's display list runs from its first triangle to its last without another between, so
// that one is checked whole and the rest by their place.
uint32_t classify_scenery(const uint8_t *rdram, uint32_t base, uintptr_t offset) {
    static struct { bool valid = false; uint32_t base = 0; size_t index = 0; uintptr_t offset = 0; } last;
    if (last.valid && last.base == base && offset > last.offset) {
        const Model& m = *models[last.index];
        if (std::binary_search(m.commands.begin(), m.commands.end(), offset) &&
            !std::memcmp(rdram + base + offset, m.reference.data() + offset, 8)) {
            last.offset = offset;
            return kSkipTriangles;
        }
    }
    last.valid = false;
    const auto [first, end] = scenery.equal_range(uint32_t(offset));
    if (first == end || base > 0x800000 - kFingerprintBytes) return 0;
    const uint32_t print = fingerprint(rdram + base), record = background_record(rdram);
    // Entries for certain backgrounds come before their model's general one (scenery.py).
    for (auto it = first; it != end; ++it) {
        Model& m = *models[it->second];
        if (!m.records.empty() && !std::binary_search(m.records.begin(), m.records.end(), record)) continue;
        if (m.fingerprint != print || m.broken || base > 0x800000 - m.referenceBytes) continue;
        std::unique_lock lock(sceneryMutex);
        sceneryLoaded.wait(lock, [&] { return !m.loading; });
        if (m.reference.empty()) {
            try {
                m.reference = original_resource(m.resource, m.referenceBytes, m.referenceSha256);
            } catch (const std::exception& error) {
                m.broken = true;
                hd_texture::left_out(error.what());
                continue;
            }
        }
        if (std::memcmp(rdram + base, m.reference.data(), m.reference.size())) continue;
        if (!hd_mode()) { ++m.original; return 0; }
        if (!load_scenery(m, lock)) return 0;
        m.used = std::chrono::steady_clock::now();
        ++m.classified;
        last = {true, base, it->second, offset};
        if (m.shading == Shading::water && m.alpha < 1) read_backdrop_fade(rdram);
        if (m.shading == Shading::scenery || m.shading == Shading::painted) read_blast_light(rdram);
        return m.shading == Shading::hidden ? kSkipTriangles : kModelIdBase | it->second << 1;
    }
    return 0;
}

// The models a battle on this background draws (the ROM resources of its layers).
void load_battle(uint32_t record, const std::vector<uint16_t>& resources) {
    if (!hd_mode()) return;
    for (size_t i = 0; i < models.size(); ++i) {
        Model& m = *models[i];
        if (!m.lazy || std::find(resources.begin(), resources.end(), m.resource) == resources.end()) continue;
        if (!m.records.empty() && !std::binary_search(m.records.begin(), m.records.end(), record)) continue;
        // The general entry of a list that has one for this record goes unused.
        if (m.records.empty() && std::any_of(models.begin(), models.end(), [&](const auto& other) {
                return other->lazy && other->resource == m.resource && other->draw_command == m.draw_command &&
                    std::binary_search(other->records.begin(), other->records.end(), record);
            })) continue;
        std::unique_lock lock(sceneryMutex);
        load_scenery(m, lock);
        m.used = std::chrono::steady_clock::now();
    }
}

// Scenes gone for a while give their memory back, on the renderer's thread.
void drop_scenery() {
    static auto next = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::seconds(5);
    std::lock_guard lock(sceneryMutex);
    for (const auto& [offset, index] : scenery) {
        Model& m = *models[index];
        if (!m.resident || now - m.used < std::chrono::seconds(20)) continue;
#ifndef SRW64_GL_ONLY
        if (m.mesh) gpu::retire(std::shared_ptr<plume::RenderDescriptorSet>(m.mesh.release()));
        m.vertexBuffer.reset(); m.indexBuffer.reset();
#endif
#ifdef SRW64_GL_RENDERER
        if (m.glVertices) { glDeleteBuffers(1, &m.glVertices); glDeleteBuffers(1, &m.glIndices); m.glVertices = m.glIndices = 0; }
        for (auto& picture : m.pictures)
            if (picture.use_count() == 1 && picture->gl) { glDeleteTextures(1, &picture->gl); picture->gl = 0; }
#endif
        m.pictures.clear();
        m.vertices = {}; m.indices = {}; m.reference = {};
        m.resident = false;
    }
}

uint32_t classify_models(const uint8_t *rdram, uint32_t base, uintptr_t offset) {
    if (!scenery.empty())
        if (const uint32_t id = classify_scenery(rdram, base, offset)) return id;
    for (size_t i = 0; i < models.size(); ++i) {
        Model& m = *models[i];
        if (m.lazy) continue;
        const bool body = std::binary_search(m.commands.begin(), m.commands.end(), offset);
        const bool plate = !body && std::binary_search(m.plateCommands.begin(), m.plateCommands.end(), offset);
        if (!body && !plate) continue;
        if (base > 0x800000 - m.reference.size()) continue;
        if (std::memcmp(rdram + base, m.reference.data(), m.reference.size())) continue;
        if (plate) {
            // A plate is text: Original images keep the original board only in Japanese.
            const uint32_t locale = plate_locale();
            if (!hd_mode() && locale == 0) return 0;
            ++m.plateClassified;
            return kPlateIdBase | uint32_t(i) << 4 | locale << 1 | (offset == m.plateDraw ? 0 : 1);
        }
        if (!hd_mode()) {
            if (offset == m.draw_command) ++m.original;
            return 0;
        }
        ++m.classified;
        if (m.shading == Shading::water && m.alpha < 1) read_backdrop_fade(rdram);
        if (m.shading == Shading::painted && offset == m.draw_command) read_blast_light(rdram);
        const bool ground = offset == m.draw_command && m.shadow && ship_over_ground(rdram);
        return kModelIdBase | (ground ? kOverGround : 0) | uint32_t(i) << 1 | (offset == m.draw_command ? 0 : 1);
    }
    return 0;
}

int16_t guest_half(const uint8_t *rdram, uint32_t address) {
    uint16_t value;
    std::memcpy(&value, rdram + ((address & 0x7FFFFF) ^ 2), 2);
    return int16_t(value);
}

bool trail_quad(const Words *dl, uint32_t& vertices) {
    if (dl->w0 != 0x07000204 || dl->w1 != 0x00000406 || dl[-1].w0 != 0x01008010
        || dl[-2].w0 != 0xE7000000 || dl[-3].w0 != 0xFA000000) return false;
    vertices = dl[-1].w1;
    return vertices >= trail.vertexBuffer && vertices - trail.vertexBuffer + 0x80 <= trail.vertexBytes
        && (vertices - trail.vertexBuffer) % 0x40 == 0;
}

uint32_t classify_trail(const uint8_t *rdram, const Words *dl) {
    uint32_t vertices;
    if (!trail_quad(dl, vertices)) return 0;
    if (std::memcmp(rdram + (trail.codeAddress & 0x7FFFFF), trail.code.data(), trail.code.size())) return 0;
    const bool first = vertices == trail.vertexBuffer;
    if (!hd_mode()) {
        if (first) ++trail.original;
        return 0;
    }
    ++trail.classified;
    if (!first) return kTrailIdBase | 1;
    TrailDraw draw;
    for (const Words *quad = dl; trail_quad(quad, vertices); quad += 4) {
        float x = 0, y = 0, z = 0, low = 1e9f, high = -1e9f;
        for (uint32_t k = 0; k < 4; ++k) {
            const uint32_t v = vertices + 16 * k;
            const float vx = guest_half(rdram, v);
            x += vx; y += guest_half(rdram, v + 2); z += guest_half(rdram, v + 4);
            low = std::min(low, vx); high = std::max(high, vx);
        }
        draw.halfWidth = (high - low) / 2;
        draw.points.push_back({x / 4, y / 4, z / 4, float(quad[-3].w1 >> 24) / 255.0f});
    }
    // Step centres are whole map units (4 or 8 apart), so a diagonal journey jitters by
    // half a unit; a centred moving average keeps the ends and straightens the ribbon.
    const std::vector<TrailPoint> raw = draw.points;
    const int count = int(raw.size());
    for (int i = 0; i < count; ++i) {
        const int r = std::min({4, i, count - 1 - i});
        float x = 0, y = 0, z = 0;
        for (int j = i - r; j <= i + r; ++j) { x += raw[j].x; y += raw[j].y; z += raw[j].z; }
        draw.points[i].x = x / (2 * r + 1); draw.points[i].y = y / (2 * r + 1); draw.points[i].z = z / (2 * r + 1);
    }
    ++trail.snapshots; trail.points += draw.points.size();
    std::lock_guard lock(trail.mutex);
    const uint32_t serial = (++trail.serial % 0x7FFF) + 1;
    draw.serial = serial;
    trail.ring[serial % kTrailRing] = std::move(draw);
    return kTrailIdBase | serial << 1;
}

// Segment 4 is established by the game each time it calls a model. Never identify an asset
// by its incidental heap address or by its color alone. `dl` is the triangle command in RDRAM.
uint32_t classify_at(const uint8_t *rdram, const Words *dl, uint32_t base) {
    if (!originals_ready()) return 0;
    if (trail.enabled)
        if (const uint32_t id = classify_trail(rdram, dl)) return id;
    const auto pointer = reinterpret_cast<uintptr_t>(dl);
    const auto start = reinterpret_cast<uintptr_t>(rdram) + base;
    if (pointer < start) return 0;
    const uintptr_t offset = pointer - start;
    if (markerPack)
        if (const uint32_t id = classify_marker(rdram, base, offset)) return id;
    return models.empty() ? 0 : classify_models(rdram, base, offset);
}

#ifndef SRW64_GL_ONLY
uint32_t classify(RT64::State *state, const RT64::DisplayList *dl) {
    return classify_at(state->RDRAM, reinterpret_cast<const Words *>(dl), state->rsp->fromSegmentedMasked(0x04000000));
}

// All float4 fields keep the CPU/Metal uniform layout explicit. hlsl++ stores
// rows; Metal interprets these bytes as columns, matching RT64's row-vector math.
struct Uniforms {
    float mvp[16], normalView[16];
    float viewportScale[4], viewportTranslate[4], resolution[4], screen[4];
};

// Transforms come from the immutable workload that carried the marked draw.
Uniforms uniforms(const RT64::NativeMeshDraw& call, hlslpp::float4x4 *mvpOut = nullptr, uint32_t *worldIndexOut = nullptr,
                  const hlslpp::float4x4 *local = nullptr, hlslpp::float4x4 *worldOut = nullptr) {
    const auto& d = call.workload->drawData;
    const auto worldIndex = d.worldIndices.at(call.vertexIndex);
    const auto& guestWorld = d.lerpWorldTransforms.empty() ? d.worldTransforms.at(worldIndex) : d.lerpWorldTransforms.at(worldIndex);
    const hlslpp::float4x4 guest(guestWorld);
    const hlslpp::float4x4 world = local ? hlslpp::mul(*local, guest) : guest;  // row vectors: local first
    const auto& vp = d.modViewProjTransforms.empty() ? d.viewProjTransforms.at(call.viewProjIndex) : d.modViewProjTransforms.at(call.viewProjIndex);
    const auto& view = d.modViewTransforms.empty() ? d.viewTransforms.at(call.viewProjIndex) : d.modViewTransforms.at(call.viewProjIndex);
    const auto mvp = hlslpp::mul(world, vp);
    const auto normalView = hlslpp::transpose(hlslpp::inverse(hlslpp::mul(world, view)));
    const auto& viewport = d.rspViewports.at(call.viewProjIndex);
    Uniforms u{};
    hlslpp::store(mvp, u.mvp); hlslpp::store(normalView, u.normalView);
    hlslpp::store(viewport.scale, u.viewportScale); hlslpp::store(viewport.translate, u.viewportTranslate);
    u.resolution[0] = call.fbWidth; u.resolution[1] = call.fbHeight;
    u.screen[0] = call.screenScale[0]; u.screen[1] = call.screenScale[1];
    u.screen[2] = call.screenOffset[0]; u.screen[3] = call.screenOffset[1];
    if (mvpOut) *mvpOut = mvp;
    if (worldOut) *worldOut = world;
    if (worldIndexOut) *worldIndexOut = worldIndex;
    return u;
}

// Draw into the scene's own colour/depth attachments, in the original draw's place:
// the transform (NativeMarker.hlsli) then `extra` as this draw's data.
bool draw(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call,
          const gpu::Program& program, const gpu::State& state, plume::RenderDescriptorSet *set, const Uniforms& u,
          uint32_t vertices, const void *extra = nullptr, size_t extra_bytes = 0) {
    std::vector<uint8_t> data(sizeof(Uniforms) + extra_bytes);
    std::memcpy(data.data(), &u, sizeof(Uniforms));
    if (extra_bytes) std::memcpy(data.data() + sizeof(Uniforms), extra, extra_bytes);
    if (!program.begin(list, framebuffer, call, state, set, gpu::push_data(data.data(), data.size()))) return false;
    list->drawInstanced(vertices, 1, 0, 0);
    return true;
}

// Meshes as the original encoder had them: the game's depth test and write,
// counter-clockwise front faces, back faces culled.
gpu::State mesh_state(const RT64::NativeMeshDraw& call) {
    gpu::State state;
    state.depth_test = call.depthCompare;
    state.depth_write = call.depthWrite;
    state.cull = plume::RenderCullMode::BACK;
    state.counter_clockwise = true;
    state.topology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    return state;
}

// Blended overlays (ring, trail) test depth like the game but never write it.
gpu::State overlay_state(const RT64::NativeMeshDraw& call) {
    gpu::State state;
    state.blend = gpu::Blend::straight;
    state.depth_test = call.depthCompare;
    return state;
}

void log_draw(const RT64::NativeMeshDraw& call, uint64_t count, uint32_t resource, size_t triangles,
              const Uniforms& u, const hlslpp::float4x4& mvp, uint32_t worldIndex) {
    const auto& viewport = call.workload->drawData.rspViewports.at(call.viewProjIndex);
    const auto origin = hlslpp::mul(hlslpp::float4(0,0,0,1), mvp);
    const auto screen = (origin.xyz / hlslpp::float3(origin.w,-origin.w,origin.w)) * viewport.scale + viewport.translate;
    std::array<float,3> center{}; hlslpp::store(screen,center.data());
    const auto& s = call.scissor;
    json record = {{"workload",call.workload->workloadId},{"draw",count},{"resource",resource},
        {"image_mode",presentation::image_mode.current()},
        {"triangles",triangles},{"world_index",worldIndex},{"projection_index",call.viewProjIndex},
        {"center",center},{"world",std::vector<float>(u.mvp,u.mvp+16)},
        {"depth_compare",call.depthCompare},{"depth_write",call.depthWrite},{"shared_scene_depth",true},
        {"scissor",{s.left,s.top,s.right,s.bottom}}};
    draws << record.dump() << '\n'; draws.flush();
}

void upload_picture(Model::Picture& picture) {
    picture.texture = std::make_unique<gpu::Texture>(picture.width, picture.height, plume::RenderFormat::R8G8B8A8_UNORM,
        picture.levels.empty() ? gpu::rgba_mips(std::move(picture.pixels), picture.width, picture.height) : std::move(picture.levels));
    picture.pixels = {}; picture.levels = {};
}

// Before the ship: over the map drawn already, under the trail and the marker that follow.
void render_shadow(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call,
                   Model& m, const Uniforms& u) {
    ShadowQuad quad;
    if (!shadowProgram || !shadow_quad(m, u.normalView, u.normalView + 4, u.normalView + 8, quad)) return;
    if (!m.shadowSet) {
        if (!m.shadow->texture || !m.shadow->texture->upload(list)) return;
        m.shadowSet = shadowProgram->bind({m.shadow->texture.get()});
    }
    if (draw(list, framebuffer, call, *shadowProgram, overlay_state(call), m.shadowSet.get(), u, 4, &quad, sizeof(quad))) ++m.shadows;
}

// A ship drawn larger into a target of its own, then averaged over its place in the scene: where
// the scene has one sample (phones without VK_EXT_sample_locations, or MSAA off), its edges are
// smooth all the same. RT64 calls prepare_ships before each scene pass, so that pass is not
// broken; the tiles serve that pass only. The command list runs in order, with barriers in
// Tile, so one recording may fill a tile again for a later pass.
struct ShipTile {
    std::shared_ptr<gpu::Tile> tile;
    std::shared_ptr<plume::RenderDescriptorSet> set;
    const RT64::Workload *workload = nullptr;   // with `draw`, the draw it holds; none: free
    uint32_t draw = 0;
    ship_tile::Rect rect;
    int samples = 1;
    std::chrono::steady_clock::time_point used{};
};
std::vector<ShipTile> shipTiles;
std::mutex shipTileMutex;   // the idle check comes from either of RT64's drawing threads
std::atomic<bool> shipTilesFailed{false};

// The 1x picture RT64 draws for the RDRAM, on another thread, keeps the direct draw.
bool ship_tiles_wanted(const RT64::NativeMeshDraw& call) {
    return call.sampleCount == plume::RenderSampleCount::COUNT_1 && call.colorFormat != plume::RenderFormat::UNKNOWN
        && call.viewport.height > call.fbHeight * 1.01f;
}

Model *ship_of(const RT64::NativeMeshDraw& call) {
    if ((call.id & 0xFFFF0000u) != kModelIdBase || call.id & 1 || !call.workload) return nullptr;
    const size_t index = (call.id & (kOverGround - 1)) >> 1;
    if (index >= models.size()) return nullptr;
    Model& m = *models[index];
    return m.shading == Shading::colour && m.mesh ? &m : nullptr;
}

void drop_tile(ShipTile& slot) {
    gpu::retire(std::move(slot.set));
    slot.set = nullptr;
    slot.tile.reset();
}

void drop_ship_tiles(std::chrono::steady_clock::duration unused) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(shipTileMutex);
    std::erase_if(shipTiles, [&](ShipTile& slot) {
        if (now - slot.used < unused) return false;
        drop_tile(slot);
        return true;
    });
}

// Every ship is drawn directly from here on.
void ship_tiles_off(const std::exception& error) {
    shipTilesFailed = true;
    std::fprintf(stderr, "SRW64_SHIP_AA off: %s\n", error.what());
    std::lock_guard lock(shipTileMutex);
    for (auto& slot : shipTiles) slot.workload = nullptr;   // RT64 uses its workloads again
}

void prepare_ship(plume::RenderCommandList *list, const RT64::NativeMeshDraw& call, Model& m) {
    // Without both the ship's parts are not sorted as the tile's depth would tell.
    if (call.depthCompare != call.depthWrite) return;
    Uniforms u = uniforms(call);
    const ship_tile::View view{call.viewport.x, call.viewport.y, call.viewport.width, call.viewport.height};
    const ship_tile::Rect clip{std::max(call.scissor.left, int32_t(std::floor(view.x))), std::max(call.scissor.top, int32_t(std::floor(view.y))),
                               std::min(call.scissor.right, int32_t(std::ceil(view.x + view.width))),
                               std::min(call.scissor.bottom, int32_t(std::ceil(view.y + view.height)))};
    const auto rect = ship_tile::bounds({u.mvp, u.viewportScale, u.viewportTranslate, u.resolution, u.screen}, m.low, m.high, view, clip);
    if (!rect) return;
    const int samples = ship_tile::samples(*rect);
    if (samples < 2) return;
    const int width = rect->width() * samples, height = rect->height() * samples;

    std::shared_ptr<gpu::Tile> tile;
    {
        std::lock_guard lock(shipTileMutex);
        // The smallest free texture that suits, else a new one: in the place of one no ship has
        // taken for a second (a ship growing or shrinking on the way), or beside them.
        const auto now = std::chrono::steady_clock::now();
        const auto area = [](const ShipTile& slot) { return slot.tile->width() * slot.tile->height(); };
        auto place = shipTiles.end(), stale = shipTiles.end();
        for (auto slot = shipTiles.begin(); slot != shipTiles.end(); ++slot) {
            if (slot->workload) continue;
            if (slot->tile && ship_tile::suits(slot->tile->width(), slot->tile->height(), width, height)) {
                if (place == shipTiles.end() || area(*slot) < area(*place)) place = slot;
            } else if (now - slot->used > std::chrono::seconds(1)) stale = slot;
        }
        const bool fresh = place == shipTiles.end();
        if (fresh) place = stale != shipTiles.end() ? stale : shipTiles.emplace(shipTiles.end());
        ShipTile& slot = *place;
        slot.used = now;
        if (fresh) {
            drop_tile(slot);
            slot.tile = std::make_shared<gpu::Tile>(ship_tile::texture_side(width), ship_tile::texture_side(height));
            slot.set = shipTileProgram->bind({slot.tile->colour(), slot.tile->depth()});
        }
        tile = slot.tile;
    }

    const auto screen = ship_tile::screen(u.screen, view, *rect);
    std::copy(screen.begin(), screen.end(), u.screen);
    RT64::NativeMeshDraw own = call;
    own.viewport = plume::RenderViewport(0, 0, float(width), float(height));
    own.scissor = plume::RenderRect(0, 0, width, height);
    own.colorFormat = gpu::Tile::kColour;
    own.depthFormat = gpu::Tile::kDepth;
    tile->begin(list);
    const bool drawn = draw(list, tile->framebuffer(), own, *modelProgram, mesh_state(call), m.mesh.get(), u, uint32_t(m.indices.size() / 4));
    tile->end(list);
    if (!drawn) return;

    std::lock_guard lock(shipTileMutex);
    const auto held = std::find_if(shipTiles.begin(), shipTiles.end(), [&](const ShipTile& slot) { return slot.tile == tile; });
    if (held == shipTiles.end()) return;
    ShipTile& slot = *held;
    slot.workload = call.workload; slot.draw = call.drawIndex;
    slot.rect = *rect; slot.samples = samples;
    static bool logged = false;
    if (!logged) std::fprintf(stderr, "SRW64_SHIP_AA active: tile %dx%d, %dx%d samples per scene pixel\n", width, height, samples, samples);
    logged = true;
}

void prepare_ships(plume::RenderCommandList *list, const RT64::NativeMeshDraw *calls, uint32_t count) {
    if (!count || shipTilesFailed || !shipTileProgram || !ship_tiles_wanted(calls[0])) return;
    {
        std::lock_guard lock(shipTileMutex);
        for (auto& slot : shipTiles) slot.workload = nullptr;
    }
    try {
        for (uint32_t i = 0; i < count; ++i)
            if (Model *m = ship_of(calls[i])) prepare_ship(list, calls[i], *m);
    } catch (const std::exception& error) {
        ship_tiles_off(error);
    }
}

// The ship's tile in its place. False without one: the ship is drawn directly.
bool draw_ship_tile(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call) {
    if (!shipTileProgram || !ship_tiles_wanted(call)) return false;
    ShipTile slot;
    {
        std::lock_guard lock(shipTileMutex);
        const auto found = std::find_if(shipTiles.begin(), shipTiles.end(), [&](const ShipTile& s) {
            return s.workload && s.workload == call.workload && s.draw == call.drawIndex;
        });
        if (found == shipTiles.end()) return false;
        slot = *found;
    }
    const auto quad = ship_tile::quad({call.viewport.x, call.viewport.y, call.viewport.width, call.viewport.height}, slot.rect);
    float data[8] = {quad[0], quad[1], quad[2], quad[3], float(slot.rect.left), float(slot.rect.top), float(slot.samples), 0};
    gpu::State state;
    state.blend = gpu::Blend::premultiplied;
    state.depth_test = call.depthCompare;
    try {
        // The colour, then the depth on its own (HdShipTilePS).
        for (const bool depth : {false, true}) {
            if (depth && !call.depthWrite) break;
            state.depth_write = depth;
            data[7] = depth ? 1.f : 0.f;
            if (!shipTileProgram->begin(list, framebuffer, call, state, slot.set.get(), gpu::push_data(data, sizeof(data)))) return false;
            list->drawInstanced(4, 1, 0, 0);
        }
    } catch (const std::exception& error) {
        ship_tiles_off(error);
        return false;
    }
    return true;
}

bool render_model(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call) {
    const size_t index = (call.id & (kOverGround - 1)) >> 1;
    if (index >= models.size()) return false;
    Model& m = *models[index];
    if (call.id & 1) { ++m.suppressed; return true; }
    if (!call.workload) throw std::runtime_error("Native model missing immutable draw context");
    if (m.lazy) {
        if (!m.resident) return true;   // dropped with the draw still queued
    }
    hlslpp::float4x4 mvp, world; uint32_t worldIndex{};
    const Uniforms u = uniforms(call, &mvp, &worldIndex, nullptr, &world);
    const uint32_t count = uint32_t(m.indices.size() / 4);
    if (m.shading == Shading::hidden) {
        ++m.suppressed; return true;
    } else if (m.shading != Shading::colour) {
        const auto& program = m.shading == Shading::baked ? bakedProgram : m.shading == Shading::painted ? paintedProgram
                            : m.shading == Shading::scenery ? sceneryProgram : waterProgram;
        // The pictures upload on first draw, on RT64's workload command list, like the plates.
        if (!m.mesh) {
            if (!program) return false;
            for (const auto& picture : m.pictures) {
                if (!picture->texture && !(picture->pixels.empty() && picture->levels.empty())) upload_picture(*picture);
                if (!picture->texture || !picture->texture->upload(list)) return false;
            }
            if (!m.vertexBuffer) {
                m.vertexBuffer = std::make_unique<gpu::Buffer>(m.vertices);
                m.indexBuffer = std::make_unique<gpu::Buffer>(m.indices);
            }
            m.mesh = m.shading == Shading::water
                ? program->bind({m.vertexBuffer.get(), m.indexBuffer.get(), m.pictures[0]->texture.get(), m.pictures[1]->texture.get(), m.pictures[2]->texture.get()})
                : m.shading == Shading::scenery
                ? program->bind({m.vertexBuffer.get(), m.indexBuffer.get(), m.pictures[0]->texture.get(), m.pictures[1]->texture.get()})
                : program->bind({m.vertexBuffer.get(), m.indexBuffer.get(), m.pictures[0]->texture.get()});
        }
        const auto eye = eye_of(u.mvp);
        const bool scene = m.shading == Shading::scenery;
        const auto& w = m.waters;
        const auto fade = scene ? std::array<float, 4>{0, 0, 0, 1} : water_fade(m);
        float extra[32] = {eye[0], eye[1], eye[2], scene ? m.scale[0] : m.mirror[2],
            scene ? m.scale[1] : water_seconds(), scene ? m.scale[2] : m.alpha, scene ? m.alpha : m.mirror[0], m.mirror[1],
            m.tone[0] * fade[3], m.tone[1] * fade[3], m.tone[2] * fade[3], 0,
            scene ? m.haze[0] : w[0][0], scene ? m.haze[1] : w[0][1], scene ? m.haze[2] : w[0][2], scene ? m.haze[3] : fade[0],
            scene ? m.reach[0] : w[1][0], scene ? m.reach[1] : w[1][1], scene ? m.reach[2] : w[1][2], fade[1],
            scene ? m.glass[0] : w[2][0], scene ? m.glass[1] : w[2][1], scene ? m.glass[2] : w[2][2], fade[2]};
        if (scene || m.shading == Shading::painted) {
            float placed[16];
            hlslpp::store(world, placed);
            blast_lamp(placed, false, extra + 24);
        }
        gpu::State state = mesh_state(call);
        if (scene) {
            state.blend = gpu::Blend::straight;   // the cards' edges; the rest is opaque
            state.cull = plume::RenderCullMode::NONE;
            if (m.solid && !call.depthCompare) state.depth_test = state.depth_write = call.depthFormat != plume::RenderFormat::UNKNOWN;
        }
        if (m.shading == Shading::water && m.alpha < 1) state.blend = gpu::Blend::straight;
        if (!draw(list, framebuffer, call, *program, state, m.mesh.get(), u, count, extra, sizeof(extra))) return false;
        // The game draws this layer without depth: what comes after it must not meet ours.
        if (state.depth_write && !call.depthWrite) list->clearDepth();
    } else {
        if (!modelProgram || !m.mesh) throw std::runtime_error("Native model missing immutable draw context");
        if (call.id & kOverGround) render_shadow(list, framebuffer, call, m, u);
        if (!draw_ship_tile(list, framebuffer, call) &&
            !draw(list, framebuffer, call, *modelProgram, mesh_state(call), m.mesh.get(), u, count)) return false;
    }
    ++m.rendered;
    if (m.rendered == 1 || m.rendered % 60 == 0) log_draw(call, m.rendered, m.resource, m.indices.size()/12, u, mvp, worldIndex);
    return true;
}

bool render_trail(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call) {
    if (call.id & 1) { ++trail.suppressed; return true; }
    if (!trailProgram || !call.workload) throw std::runtime_error("Native trail missing draw context");
    const uint32_t serial = (call.id & 0xFFFF) >> 1;
    TrailDraw draw;
    {
        std::lock_guard lock(trail.mutex);
        const TrailDraw& slot = trail.ring[serial % kTrailRing];
        if (slot.serial != serial) { ++trail.stale; return true; }
        draw = slot;
    }
    if (draw.points.empty()) return true;
    // One draw's data holds the transform, the parameters and the points (HdTrailVS).
    const size_t limit = gpu::kMaxDrawData - sizeof(Uniforms) / 16 - 1;
    if (draw.points.size() > limit) draw.points.erase(draw.points.begin(), draw.points.end() - limit);  // keep the newest
    const Uniforms u = uniforms(call);
    std::vector<float> extra(4 + draw.points.size() * 4);
    extra[0] = draw.halfWidth; extra[1] = float(draw.points.size()); extra[2] = 1.45f; extra[3] = 2e-4f;  // halo, depth pull
    std::memcpy(&extra[4], draw.points.data(), draw.points.size() * sizeof(TrailPoint));
    if (!::srw64::marker::draw(list, framebuffer, call, *trailProgram, overlay_state(call), nullptr, u,
                               uint32_t(draw.points.size() * 2), extra.data(), extra.size() * sizeof(float))) return false;
    ++trail.rendered;
    if (trail.rendered == 1 || trail.rendered % 60 == 0) {
        const auto& s = call.scissor;
        draws << json({{"workload",call.workload->workloadId},{"draw",trail.rendered},{"trail_points",draw.points.size()},
            {"half_width",draw.halfWidth},{"first",{draw.points.front().x,draw.points.front().y,draw.points.front().z}},
            {"last",{draw.points.back().x,draw.points.back().y,draw.points.back().z}},
            {"depth_compare",call.depthCompare},{"depth_write",call.depthWrite},{"scissor",{s.left,s.top,s.right,s.bottom}}}).dump() << '\n';
        draws.flush();
    }
    return true;
}

bool render_plate(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call) {
    const size_t index = (call.id & 0xFFFF) >> 4;
    if (index >= models.size()) return false;
    Model& m = *models[index];
    if (call.id & 1) { ++m.plateSuppressed; return true; }
    if (!plateProgram || !call.workload) throw std::runtime_error("Native plate missing immutable draw context");
    const size_t locale = plate_slot(m, (call.id >> 1) & 7);
    auto& texture = m.plateTextures[locale];
    if (!texture) {
        // Another language's plate, first drawn: its picture is read here, once.
        auto pixels = plate_pixels(m, locale);
        if (pixels.empty()) return false;
        texture = std::make_unique<gpu::Texture>(m.plateWidth, m.plateHeight, plume::RenderFormat::R8G8B8A8_UNORM,
                                                 gpu::rgba_mips(std::move(pixels), m.plateWidth, m.plateHeight));
    }
    if (!m.plateSets[locale]) {
        if (!texture->upload(list)) return false;
        m.plateSets[locale] = plateProgram->bind({texture.get()});
    }
    const Uniforms u = uniforms(call);
    gpu::State state;  // opaque board, the game's depth test and write
    state.depth_test = call.depthCompare;
    state.depth_write = call.depthWrite;
    if (!draw(list, framebuffer, call, *plateProgram, state, m.plateSets[locale].get(), u, 4)) return false;
    ++m.plateRendered;
    return true;
}

bool render(plume::RenderCommandList *list, plume::RenderFramebuffer *framebuffer, const RT64::NativeMeshDraw& call) {
    if ((call.id & 0xFFFF0000u) == kPlateIdBase) return render_plate(list, framebuffer, call);
    if ((call.id & 0xFFFF0000u) == kModelIdBase) return render_model(list, framebuffer, call);
    if ((call.id & 0xFFFF0000u) == kTrailIdBase) return render_trail(list, framebuffer, call);
    if (call.id == 5601) { ++suppressed; return true; }
    if (call.id == 5603) { ++ringSuppressed; return true; }
    if (call.id == 5602) {
        if (!ringProgram || !call.workload) throw std::runtime_error("Native ring missing immutable draw context");
        const Uniforms u = uniforms(call);
        const BeaconState beacon = beacon_state();
        if (!draw(list, framebuffer, call, *ringProgram, overlay_state(call), nullptr, u, 4, &beacon, sizeof(beacon))) return false;
        ++ringRendered;
        return true;
    }
    if (call.id != 5600) return false;
    if (!markerProgram || !markerMesh || !call.workload) throw std::runtime_error("Native marker missing immutable draw context");
    hlslpp::float4x4 mvp; uint32_t worldIndex{};
    const BeaconState beacon = beacon_state();
    const float g = beacon.scale;  // grow in, then float gently above the ring
    const hlslpp::float4x4 local(g, 0, 0, 0,  0, g, 0, 0,  0, 0, g, 0,  0, beacon.bob, 0, 1);
    const Uniforms u = uniforms(call, &mvp, &worldIndex, &local);
    if (!draw(list, framebuffer, call, *markerProgram, mesh_state(call), markerMesh.get(), u, uint32_t(indices.size() / 4))) return false;
    ++rendered;
    if (rendered == 1 || rendered % 60 == 0) log_draw(call, rendered, 5600, indices.size()/12, u, mvp, worldIndex);
    return true;
}

#endif  // RT64's draws

#ifdef SRW64_GL_RENDERER
// The same draws on the GL renderer (src/gl: the Switch, and Windows' fallback): the Hd{Marker,Ring,Model,Shadow,Trail,
// Plate,Baked,Water,Painted,Scenery} shaders in GLSL. The interpreter hands a model's place over as a native
// command (n64gl::Command, from classify_gl) with the game's transform to the picture's clip
// space and its model-view; draw_gl paints it there with the game's depth test.
#ifdef SRW64_GLES
constexpr const char *kGlPreamble = "#version 100\n#extension GL_OES_standard_derivatives : enable\nprecision highp float;\n";
#else
constexpr const char *kGlPreamble = "#version 120\n";
#endif
// Row-vector matrices (n64gl::Command's) handed to GLSL as they are read column-major: the
// transpose, so `matrix * vector` there is the row vector times the matrix here.
constexpr const char *kGlMeshVS =
    "attribute vec3 a_position;\nattribute vec3 a_normal;\nattribute vec4 a_color;\nattribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\nuniform mat3 u_normal;\nuniform float u_pull;\n"
    "varying vec3 v_normal;\nvarying vec4 v_color;\nvarying vec2 v_uv;\nvarying vec3 v_model;\n"
    "void main() {\n  gl_Position = u_mvp * vec4(a_position, 1.0);\n  gl_Position.z -= u_pull * gl_Position.w;\n"
    "  v_normal = u_normal * a_normal;\n  v_color = a_color;\n  v_uv = a_uv;\n  v_model = a_position;\n}\n";
constexpr const char *kGlVaryings =
    "varying vec3 v_normal;\nvarying vec4 v_color;\nvarying vec2 v_uv;\nvarying vec3 v_model;\n";
constexpr const char *kGlModelPS =   // HdModelPS
    "uniform mat3 u_normal;\n"
    "void main() {\n  vec3 base = v_color.rgb;\n"
    "  if (v_color.a < 0.5) { gl_FragColor = vec4(clamp(base * 1.3 + 0.08, 0.0, 1.0), 1.0); return; }\n"
    "  vec3 n = normalize(v_normal), view = vec3(0.0, 0.0, 1.0);\n"
    "  vec3 key = normalize(vec3(-0.5, 0.8, 0.7)), fill = normalize(vec3(0.7, -0.1, 0.5));\n"
    "  float sky = 0.5 + 0.5 * dot(n, normalize(u_normal * vec3(0.0, 1.0, 0.0)));\n"
    "  vec3 ambient = mix(vec3(0.27, 0.26, 0.26), vec3(0.35, 0.39, 0.45), sky);\n"
    "  vec3 diffuse = max(dot(n, key), 0.0) * vec3(0.67, 0.65, 0.62);\n"
    "  float bounce = 0.13 * max(dot(n, fill), 0.0);\n"
    "  float spec = pow(max(dot(n, normalize(key + view)), 0.0), 14.0) * 0.09;\n"
    "  vec3 rim = pow(1.0 - min(abs(dot(n, view)), 1.0), 3.0) * sky * vec3(0.13, 0.17, 0.23);\n"
    "  vec3 c = base * (ambient + diffuse + bounce) + spec + rim * (0.35 + 0.65 * base);\n"
    "  c = min(c, vec3(0.75)) + 0.25 * (1.0 - exp(-max(c - 0.75, 0.0) / 0.25));\n"
    "  gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);\n}\n";
constexpr const char *kGlShadowPS =   // HdShadowPS
    "uniform sampler2D u_texture;\nuniform vec4 u_shadow;\n"
    "void main() { gl_FragColor = vec4(u_shadow.rgb, u_shadow.a * texture2D(u_texture, v_uv).r); }\n";
constexpr const char *kGlMarkerPS =   // HdMarkerPS
    "void main() {\n  vec3 n = normalize(v_normal), view = vec3(0.0, 0.0, 1.0);\n"
    "  vec3 key = normalize(vec3(-0.55, 0.8, 1.0)), fill = normalize(vec3(0.75, 0.1, 0.5));\n"
    "  vec3 r = reflect(-view, n);\n  float sky = smoothstep(-0.35, 0.85, r.y);\n"
    "  vec3 env = mix(vec3(0.55, 0.38, 0.08), vec3(1.0, 0.96, 0.80), sky);\n"
    "  env += vec3(1.0, 0.97, 0.85) * 0.5 * exp(-pow((r.y - 0.12) / 0.07, 2.0));\n"
    "  float diffuse = max(dot(n, key), 0.0);\n  float broad = pow(max(dot(n, normalize(key + view)), 0.0), 16.0);\n"
    "  float sharp = pow(max(dot(n, normalize(vec3(-0.35, 0.65, 1.5) + view)), 0.0), 70.0);\n"
    "  float rim = pow(1.0 - abs(dot(n, view)), 3.0);\n  vec3 gold = vec3(1.0, 0.82, 0.16);\n"
    "  vec3 c = gold * (0.14 + 0.36 * diffuse + 0.10 * max(dot(n, fill), 0.0)) + gold * env * 0.62;\n"
    "  c += vec3(1.0, 0.92, 0.65) * broad * 0.32 + vec3(1.0, 0.98, 0.9) * sharp * 0.7;\n"
    "  c += vec3(0.35, 0.24, 0.06) * rim;\n  gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);\n}\n";
constexpr const char *kGlRingPS =   // HdRingPS; v_uv is the ring plane's x, z
    "uniform vec4 u_beacon;\n"
    "vec4 over(vec4 dst, vec3 rgb, float a) {\n  float result = a + dst.a * (1.0 - a);\n"
    "  return result > 0.0 ? vec4((rgb * a + dst.rgb * dst.a * (1.0 - a)) / result, result) : vec4(0.0);\n}\n"
    "float band(float d, float aa) { return 1.0 - smoothstep(-aa, aa, d); }\n"
    "void main() {\n  float time = u_beacon.x, age = u_beacon.y, scale = u_beacon.z;\n"
    "  vec2 p = v_uv / max(scale, 0.01);\n  float r = length(p);\n  float aa = max(fwidth(r), 1e-3);\n"
    "  vec4 c = vec4(0.0);\n  c = over(c, vec3(0.05, 0.04, 0.0), 0.22 * band(r - 8.5, 2.0));\n"
    "  float cycle = fract(time / 2.4);\n"
    "  c = over(c, vec3(1.0, 0.9, 0.25), 0.5 * pow(1.0 - cycle, 1.5) * band(abs(r - (5.0 + 10.0 * cycle)) - 0.4, aa));\n"
    "  if (age < 0.8) {\n    float burst = age / 0.8;\n"
    "    c = over(c, vec3(1.0, 0.92, 0.35), 0.8 * (1.0 - burst) * band(abs(r - (4.0 + 12.0 * burst)) - 0.6, aa));\n  }\n"
    "  float period = 2.0 * 3.14159265 / 12.0;\n"
    "  float phase = atan(-p.y, p.x) - (20.2 + 18.0 * time) * 3.14159265 / 180.0;\n"
    "  phase -= floor(phase / period + 0.5) * period;\n"
    "  float centre = 12.8, halfWidth = 0.6, halfLength = 5.25 * 3.14159265 / 180.0 * centre;\n"
    "  float along = max(abs(phase * r) - (halfLength - halfWidth), 0.0);\n"
    "  float dist = length(vec2(along, r - centre)) - halfWidth;\n  float daa = max(fwidth(dist), 1e-3);\n"
    "  c = over(c, vec3(0.28, 0.2, 0.0), 0.45 * band(dist - 0.3, daa));\n"
    "  c = over(c, vec3(1.0, 0.9, 0.12), band(dist, daa));\n"
    "  if (c.a <= 0.0) discard;\n  gl_FragColor = c;\n}\n";
constexpr const char *kGlTrailPS =   // HdTrailPS; v_uv: across, the prim colour
    "uniform float u_halo;\n"
    "void main() {\n  float a = abs(v_uv.x);\n  float aa = max(fwidth(v_uv.x), 1e-3);\n"
    "  float core = 1.0 - smoothstep(1.0 - aa, 1.0 + aa, a);\n  float halo = (1.0 - smoothstep(1.0, u_halo, a)) * 0.3;\n"
    "  vec3 colour = vec3(v_uv.y, v_uv.y, 1.0);\n  colour = mix(colour, vec3(1.0), (1.0 - a) * (1.0 - a) * 0.22 * core);\n"
    "  gl_FragColor = vec4(colour, max(core, halo));\n}\n";
constexpr const char *kGlPlatePS =   // HdPlatePS
    "uniform sampler2D u_texture;\nvoid main() { gl_FragColor = vec4(texture2D(u_texture, v_uv).rgb, 1.0); }\n";
constexpr const char *kGlBakedPS =   // HdBakedPS
    "uniform sampler2D u_texture;\n"
    "void main() {\n  vec3 c = texture2D(u_texture, v_uv).rgb;\n"
    "  if (v_color.a < 0.9) {\n    vec3 n = normalize(v_normal), view = vec3(0.0, 0.0, 1.0);\n"
    "    vec3 key = normalize(vec3(-0.5, 0.8, 0.7));\n"
    "    float fresnel = 0.04 + 0.96 * pow(1.0 - clamp(abs(dot(n, view)), 0.0, 1.0), 5.0);\n"
    "    vec3 sky = vec3(0.72, 0.82, 0.95);\n    float spec = pow(clamp(dot(n, normalize(key + view)), 0.0, 1.0), 90.0);\n"
    "    c = mix(c, sky, clamp(fresnel * 0.8, 0.0, 1.0)) + spec * 0.35;\n  }\n"
    "  gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);\n}\n";
// HdBlastLight.hlsli; `from_eye` and the eye as each shader has them.
#define SRW64_GL_BLAST_LIGHT \
    "uniform vec4 u_lamp;\nuniform vec4 u_blast;\n" \
    "vec3 blast_light(vec3 from_eye, bool card) {\n" \
    "  vec3 n = cross(dFdx(from_eye), dFdy(from_eye));\n" \
    "  if (u_blast.w <= 0.0) return vec3(1.0);\n" \
    "  vec3 d = u_lamp.xyz - from_eye;\n" \
    "  float a = clamp(1.0 - dot(d, d) / (u_lamp.w * u_lamp.w), 0.0, 1.0);\n" \
    "  n *= inversesqrt(max(dot(n, n), 1e-20));\n" \
    "  if (dot(n, from_eye) > 0.0) n = -n;\n" \
    "  float facing = card ? 0.5 : clamp(dot(n, d * inversesqrt(max(dot(d, d), 1e-6))), 0.0, 1.0);\n" \
    "  return 1.0 + u_blast.rgb * (u_blast.w * a * a * (0.35 + 0.65 * facing));\n}\n"
constexpr const char *kGlPaintedPS =   // HdPaintedPS
    SRW64_GL_BLAST_LIGHT
    "uniform sampler2D u_texture;\n"
    "uniform vec4 u_eye;\n"
    "uniform vec3 u_tone;\n"
    "void main() {\n"
    "  vec4 s = texture2D(u_texture, v_uv, -0.6);\n"
    "  vec3 c = s.rgb * v_color.rgb * 2.0;\n"
    "  vec3 d = v_model - u_eye.xyz;\n"
    "  float far = length(d);\n"
    "  d /= far;\n"
    "  float turn = v_color.a * 6.2831853 - 3.1415927;\n"
    "  vec2 n = vec2(sin(turn), cos(turn));\n"
    "  float facing = min(dot(d.xz, n), 0.0);\n"
    "  vec2 r = d.xz - 2.0 * facing * n;\n"
    "  float up = d.y + 0.035;\n"
    "  vec3 sky = mix(vec3(0.80, 0.91, 0.98), vec3(0.36, 0.62, 0.92), smoothstep(0.0, 0.10, up));\n"
    "  sky = mix(sky, vec3(0.20, 0.46, 0.83), smoothstep(0.09, 0.19, up));\n"
    "  float sweep = r.x * 24.0 + d.y * 34.0;\n"
    "  float cloud = smoothstep(0.30, 0.52, 0.62 * sin(sweep) + 0.38 * sin(sweep * 2.7 + 1.3));\n"
    "  sky = mix(sky, vec3(0.93, 0.97, 1.0), 0.62 * cloud);\n"
    "  float graze = 1.0 + facing;\n"
    "  c = mix(c, sky, (1.0 - s.a) * (0.55 + 0.35 * graze * graze));\n"
    "  c *= blast_light(v_model - u_eye.xyz, false);\n"
    "  c = mix(c, 1.0 - 0.2 * exp(5.0 * (0.8 - c)), step(0.8, c));\n"
    "  float haze = clamp((far - 460.0) / 2300.0, 0.0, 0.40);\n"
    "  gl_FragColor = vec4(mix(c, vec3(0.72, 0.85, 0.96), haze) * u_tone, 1.0);\n"
    "}\n";
constexpr const char *kGlSceneryVS =   // HdSceneryVS
    "attribute vec3 a_position;\nattribute vec3 a_normal;\nattribute vec4 a_color;\nattribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\nuniform vec4 u_eye;\nuniform vec3 u_scale;\n"
    "varying vec3 v_normal;\nvarying vec4 v_color;\nvarying vec2 v_uv;\nvarying vec3 v_model;\n"
    "void main() {\n  vec3 p = a_position * u_eye.w;\n  gl_Position = u_mvp * vec4(p, 1.0);\n"
    "  v_normal = vec3(a_normal.x, a_normal.y / 255.0, 0.0);\n  v_color = a_color;\n  v_uv = a_uv * u_scale.xy;\n  v_model = p - u_eye.xyz;\n}\n";
constexpr const char *kGlSceneryPS =   // HdSceneryPS
    SRW64_GL_BLAST_LIGHT
    "uniform sampler2D u_texture;\n"
    "uniform sampler2D u_mirror;\n"
    "uniform vec3 u_scale;\n"
    "uniform vec4 u_haze;\n"
    "uniform vec3 u_reach;\n"
    "uniform vec3 u_glass;\n"
    "uniform vec3 u_tone;\n"
    "void main() {\n"
    "  float away = length(v_model);\n"
    "  vec3 d = v_model / away;\n"
    "  vec3 c = v_color.rgb * 2.0;\n"
    "  float alpha = v_color.a, kind = v_normal.x, param = v_normal.y;\n"
    "  if (kind < 3.5) {\n"
    "    vec4 pick = vec4(kind < 0.5 ? 1.0 : 0.0, abs(kind - 1.0) < 0.5 ? 1.0 : 0.0, abs(kind - 2.0) < 0.5 ? 1.0 : 0.0, kind > 2.5 ? 1.0 : 0.0);\n"
    "    float broad = dot(texture2D(u_texture, v_uv), pick);\n"
    "    float fine = dot(texture2D(u_texture, vec2(3.0 * v_uv.x + v_uv.y, 3.0 * v_uv.y - v_uv.x)), pick);\n"
    "    float close = 1.0 - smoothstep(110.0, 460.0, away);\n"
    "    float p = clamp(0.5 + (broad - 0.5) * 0.75 + (fine - 0.5) * (0.25 + 0.45 * close), 0.0, 1.0);\n"
    "    c *= mix(vec3(1.0), mix(vec3(0.62, 0.70, 0.80), vec3(1.32, 1.27, 1.12), p), param * u_reach.z);\n"
    "  } else {\n"
    "    vec4 s = texture2D(u_mirror, v_uv, -0.6);\n"
    "    c *= s.rgb;\n"
    "    if (kind < 4.5) {\n"
    "      if (s.a < 0.3) discard;\n"
    "      alpha *= smoothstep(0.3, 0.62, s.a);\n"
    "    } else {\n"
    "      float turn = param * 6.2831853 - 3.1415927;\n"
    "      vec2 n = vec2(sin(turn), cos(turn));\n"
    "      float facing = min(dot(d.xz, n), 0.0);\n"
    "      vec2 r = d.xz - 2.0 * facing * n;\n"
    "      vec3 sky = mix(u_haze.rgb, u_glass, smoothstep(0.0, 0.17, d.y + 0.035));\n"
    "      float sweep = r.x * 24.0 + d.y * 34.0;\n"
    "      sky = mix(sky, u_haze.rgb, 0.62 * smoothstep(0.30, 0.52, 0.62 * sin(sweep) + 0.38 * sin(sweep * 2.7 + 1.3)));\n"
    "      float graze = 1.0 + facing;\n"
    "      c = mix(c, sky, (1.0 - s.a) * (0.55 + 0.35 * graze * graze));\n"
    "    }\n"
    "  }\n"
    "  c *= blast_light(v_model, kind > 3.5 && kind < 4.5);\n"
    "  c = mix(c, 1.0 - 0.2 * exp(5.0 * (0.8 - c)), step(0.8, c));\n"
    "  c = mix(c, u_haze.rgb, clamp((away - u_reach.x) / u_reach.y, 0.0, 1.0) * u_haze.a);\n"
    "  gl_FragColor = vec4(c * u_tone, alpha * u_scale.z);\n"
    "}\n";
constexpr const char *kGlWaterPS =   // HdWaterPS
    "uniform vec3 u_deep;\n"
    "uniform vec3 u_clear;\n"
    "uniform vec3 u_low;\n"
    "uniform vec3 u_fade;\n"
    "uniform sampler2D u_texture;\n"
    "uniform sampler2D u_mirror;\n"
    "uniform sampler2D u_extra;\n"
    "uniform vec4 u_eye;\n"
    "uniform vec3 u_tone;\n"
    "uniform vec4 u_water;\n"
    "vec4 shore(float ahead, vec2 tilt, float top, vec2 fade, float blur) {\n"
    "  float run = max(u_eye.z - v_model.z, 1.0);\n"
    "  float y = max(u_eye.y - 5.0, 1.0) * ahead / run * 0.86 + tilt.y * (3.0 + 0.075 * ahead);\n"
    "  float x = v_model.x + (v_model.x - u_eye.x) * ahead / run + tilt.x * (1.5 + 0.075 * ahead);\n"
    "  float height = clamp(y / u_eye.w, 0.004, 0.996);\n"
    "  vec4 c = texture2D(u_mirror, vec2(x / 1000.0 + 0.5, top + 0.5 - 0.5 * height), blur);\n"
    "  return c * (1.0 - smoothstep(fade.x, fade.y, y / u_eye.w));\n"
    "}\n"
    "void main() {\n"
    "  float time = u_water.x;\n"
    "  vec2 p = vec2(v_model.x + 500.0, v_model.z + 341.0) * 0.001;\n"
    "  vec3 look = u_eye.xyz - v_model;\n"
    "  float range = length(look);\n"
    "  look /= max(range, 0.001);\n"
    "  vec4 a = texture2D(u_texture, vec2(3.0 * p.x + 0.5 * p.y, 3.1 * p.y) + fract(vec2(0.0031, -0.0190) * time));\n"
    "  vec4 b = texture2D(u_texture, vec2(2.0 * p.x - 1.0 * p.y, 1.0 * p.x + 2.3 * p.y) + fract(vec2(-0.0060, -0.0125) * time));\n"
    "  vec3 deep = u_deep, open = u_clear, low = u_low;\n"
    "  if (u_water.y >= 1.0) {\n"
    "    gl_FragColor = vec4(deep * (0.80 + 0.30 * b.b) * u_tone, 1.0);\n"
    "    return;\n"
    "  }\n"
    "  vec4 f = texture2D(u_extra, vec2(7.0 * p.x - 1.0 * p.y, 7.6 * p.y) + 0.03 * (a.rg - 0.5) + fract(vec2(-0.009, -0.026) * time));\n"
    "  vec4 g = texture2D(u_extra, vec2(5.0 * p.x + 2.0 * p.y, -2.0 * p.x + 5.6 * p.y) + fract(vec2(0.013, 0.006) * time));\n"
    "  float close = 1.0 - smoothstep(130.0, 520.0, range);\n"
    "  vec2 swell = (a.rg - 0.5) + 0.85 * (b.rg - 0.5);\n"
    "  vec2 chop = (f.rg - 0.5) + 0.8 * (g.rg - 0.5);\n"
    "  vec2 slope = mix(0.27, 0.40, smoothstep(70.0, 190.0, range)) * swell + (0.13 + 0.11 * close) * chop;\n"
    "  float lean = min(look.y, 0.235 + 0.06 * look.y) - dot(slope, look.xz / max(length(look.xz), 0.001));\n"
    "  float height = 0.55 * a.b + 0.45 * b.b;\n"
    "  float sky = 1.0 - smoothstep(0.055, 0.165, lean);\n"
    "  sky *= mix(0.45, 1.0, smoothstep(60.0, 170.0, range));\n"
    "  float mid = 1.0 - smoothstep(0.17, 0.27, lean);\n"
    "  float shade = smoothstep(0.33, 0.43, lean);\n"
    "  float glance = smoothstep(180.0, 620.0, range);\n"
    "  vec3 c = mix(deep, open, mid);\n"
    "  c = mix(c, deep * vec3(0.70, 0.72, 0.83), shade);\n"
    "  c += open * 0.2 * smoothstep(0.42, 0.72, height);\n"
    "  c = mix(c, mix(open, low, 0.7 + 0.3 * glance), sky * 0.86);\n"
    "  c = mix(c, mix(open, low, 0.76), 0.30 * glance);\n"
    "  vec2 tilt = swell * vec2(1.0, 1.6) + chop * 0.8;\n"
    "  float ahead = max(v_model.z - u_water.z, 0.0), away = smoothstep(480.0, 1000.0, range);\n"
    "  vec4 behind = shore(max(v_model.z - u_water.w, 0.0), tilt, 0.5, vec2(0.40, 0.92), 3.0 * away);\n"
    "  vec4 front = shore(ahead - 40.0 * smoothstep(0.0, 75.0, ahead), tilt, 0.0, vec2(0.10, 0.31), 3.0 * away);\n"
    "  float mirror = (0.42 + 0.34 * sky) * (0.72 + 0.38 * glance) * (1.0 - 0.45 * away);\n"
    "  c = mix(c, (behind.rgb * vec3(0.52, 0.80, 0.98) + deep * 0.16), behind.a * mirror * (1.0 - front.a));\n"
    "  c = mix(c, (front.rgb * vec3(0.72, 0.86, 0.98) + deep * 0.245), front.a * min(mirror * 1.25, 1.0) * (1.0 - 0.35 * smoothstep(30.0, 170.0, v_model.z - u_water.z)));\n"
    "  float gleam = smoothstep(0.16, 0.42, a.a * 0.65 + b.a * 0.45 + (0.5 * f.a + 0.4 * g.a) * close);\n"
    "  gleam *= 1.0 - smoothstep(0.06, 0.24, lean);\n"
    "  c = mix(c, mix(low, vec3(1.0), 0.55), gleam * (0.16 + 0.46 * smoothstep(60.0, 190.0, range)) * (1.0 - 0.6 * front.a));\n"
    "  c *= 1.0 - 0.07 * (1.0 - smoothstep(0.0, 22.0, v_model.z - u_water.z));\n"
    "  gl_FragColor = vec4(clamp(c, 0.0, 1.0) * u_tone + u_fade, mix(u_water.y, 0.93, clamp((range - 260.0) / 500.0, 0.0, 1.0)));\n"
    "}\n";

enum GlKind { gl_model, gl_shadow, gl_marker, gl_ring, gl_trail, gl_plate, gl_baked, gl_water, gl_painted, gl_scenery, gl_kinds };
struct GlProgram { GLuint id = 0; GLint mvp = -1, normal = -1, pull = -1, beacon = -1, halo = -1, water = -1, eye = -1, texture = -1, mirror = -1, extra = -1, tone = -1, scale = -1, haze = -1, reach = -1, glass = -1, deep = -1, clear = -1, low = -1, fade = -1, shadow = -1, lamp = -1, blast = -1; };
std::array<GlProgram, gl_kinds> glPrograms;
GLuint glMarkerVertices = 0, glMarkerIndices = 0;
std::atomic<uint64_t> glRendered{};

const GlProgram *gl_program(GlKind kind) {
    GlProgram& p = glPrograms[kind];
    if (p.id) return &p;
    static const char *const sources[gl_kinds] = {kGlModelPS, kGlShadowPS, kGlMarkerPS, kGlRingPS, kGlTrailPS, kGlPlatePS, kGlBakedPS, kGlWaterPS, kGlPaintedPS, kGlSceneryPS};
    std::string error;
    p.id = n64gl::link_program(std::string(kGlPreamble) + (kind == gl_scenery ? kGlSceneryVS : kGlMeshVS), std::string(kGlPreamble) + kGlVaryings + sources[kind],
                               {{0, "a_position"}, {1, "a_normal"}, {2, "a_color"}, {3, "a_uv"}}, error);
    if (!p.id) {
        std::fprintf(stderr, "SRW64_NATIVE_MODEL_GL program %d: %s\n", int(kind), error.c_str());
        return nullptr;
    }
    p.mvp = glGetUniformLocation(p.id, "u_mvp"); p.normal = glGetUniformLocation(p.id, "u_normal");
    p.pull = glGetUniformLocation(p.id, "u_pull");
    p.beacon = glGetUniformLocation(p.id, "u_beacon"); p.halo = glGetUniformLocation(p.id, "u_halo");
    p.water = glGetUniformLocation(p.id, "u_water"); p.eye = glGetUniformLocation(p.id, "u_eye");
    p.texture = glGetUniformLocation(p.id, "u_texture"); p.mirror = glGetUniformLocation(p.id, "u_mirror");
    p.extra = glGetUniformLocation(p.id, "u_extra"); p.tone = glGetUniformLocation(p.id, "u_tone");
    p.scale = glGetUniformLocation(p.id, "u_scale"); p.haze = glGetUniformLocation(p.id, "u_haze");
    p.reach = glGetUniformLocation(p.id, "u_reach"); p.glass = glGetUniformLocation(p.id, "u_glass");
    p.deep = glGetUniformLocation(p.id, "u_deep"); p.clear = glGetUniformLocation(p.id, "u_clear"); p.low = glGetUniformLocation(p.id, "u_low"); p.fade = glGetUniformLocation(p.id, "u_fade");
    p.shadow = glGetUniformLocation(p.id, "u_shadow");
    p.lamp = glGetUniformLocation(p.id, "u_lamp"); p.blast = glGetUniformLocation(p.id, "u_blast");
    return &p;
}

// Row-vector 4 x 4 products (a then b) and the normal transform: the inverse transpose of
// the model-view's 3 x 3, as RT64's normalView.
void gl_multiply(const float *a, const float *b, float *out) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
}
void gl_normal(const float *mv, float *out) {
    const float a = mv[0], b = mv[1], c = mv[2], d = mv[4], e = mv[5], f = mv[6], g = mv[8], h = mv[9], i = mv[10];
    const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    float det = a * A + b * B + c * C;
    if (std::fabs(det) < 1e-12f) det = 1;
    // inverse = adjugate / det; its transpose holds the cofactors in place
    const float cof[9] = {A, B, C, -(b * i - c * h), a * i - c * g, -(a * h - b * g), b * f - c * e, -(a * f - c * d), a * e - b * d};
    for (int k = 0; k < 9; ++k) out[k] = cof[k] / det;
}

GLuint gl_buffer(GLenum target, const std::vector<uint8_t>& bytes) {
    GLuint id = 0;
    glGenBuffers(1, &id);
    glBindBuffer(target, id);
    glBufferData(target, GLsizeiptr(bytes.size()), bytes.data(), GL_STATIC_DRAW);
    return id;
}
GLuint gl_picture(const std::vector<uint8_t>& rgba, int width, int height) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return id;
}

// Anisotropic filtering for the bound picture, where the context has it (gpu::Sampler::slanted).
void gl_slanted() {
    static const float most = [] {
        const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
        float value = 0;
        if (extensions && std::strstr(extensions, "GL_EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF, &value);   // MAX_TEXTURE_MAX_ANISOTROPY_EXT
        while (glGetError() != GL_NO_ERROR) {}
        return std::min(value, 8.f);
    }();
    if (most > 1) glTexParameterf(GL_TEXTURE_2D, 0x84FE, most);   // TEXTURE_MAX_ANISOTROPY_EXT
}

// A prepared picture (hd_texture.hpp) with its mips, as it is.
GLuint gl_compressed(const hd_texture::Compressed& c) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    const uint8_t *at = c.data->data();
    uint32_t w = c.width, h = c.height;
    for (uint32_t level = 0; level < c.levels; ++level, w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
        const size_t size = hd_texture::level_bytes(c.format, w, h);
        glCompressedTexImage2D(GL_TEXTURE_2D, GLint(level), c.format, GLsizei(w), GLsizei(h), 0, GLsizei(size), at);
        at += size;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, c.levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return id;
}

// The program with the draw's transforms; `local` goes before the game's (the marker's bob).
const GlProgram *gl_begin(GlKind kind, const n64gl::Command& command, const float *local = nullptr) {
    const GlProgram *p = gl_program(kind);
    if (!p) return nullptr;
    glUseProgram(p->id);
    float mvp[16], mv[16], normal[9];
    if (local) { gl_multiply(local, command.mvp, mvp); gl_multiply(local, command.modelview, mv); }
    else { std::memcpy(mvp, command.mvp, sizeof mvp); std::memcpy(mv, command.modelview, sizeof mv); }
    gl_normal(mv, normal);
    glUniformMatrix4fv(p->mvp, 1, GL_FALSE, mvp);
    if (p->normal >= 0) glUniformMatrix3fv(p->normal, 1, GL_FALSE, normal);
    if (p->pull >= 0) glUniform1f(p->pull, 0);
    if (p->texture >= 0) glUniform1i(p->texture, 0);
    if (p->mirror >= 0) glUniform1i(p->mirror, 1);
    if (p->extra >= 0) glUniform1i(p->extra, 2);
    return p;
}

// Meshes (models, the marker): the game's depth test and write, opaque unless `blend`.
void gl_mesh_state(const n64gl::Command& command, bool blend, bool write = true) {
    if (command.depth & 1) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); }
    else if (command.depth & 2) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(write && (command.depth & 2) ? GL_TRUE : GL_FALSE);
    if (blend) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
    else glDisable(GL_BLEND);
}

// An indexed mesh: position, normal, then an RGBA8 word (stride 28) or a uv and the word (36).
void gl_draw_mesh(GLuint vertices, GLuint indices, size_t stride, size_t index_count) {
    glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    const auto at = [](size_t offset) { return reinterpret_cast<const void *>(offset); };
    glEnableVertexAttribArray(0);
    if (stride == kSceneryStride) {   // HdSceneryVS's words: x, y, z; the material and its parameter; the uv; the colour
        glVertexAttribPointer(0, 3, GL_SHORT, GL_FALSE, GLsizei(stride), at(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_UNSIGNED_BYTE, GL_FALSE, GLsizei(stride), at(6));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, GLsizei(stride), at(12));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_SHORT, GL_FALSE, GLsizei(stride), at(8));
        glDrawElements(GL_TRIANGLES, GLsizei(index_count), GL_UNSIGNED_INT, nullptr);
        for (GLuint a = 0; a < 4; ++a) glDisableVertexAttribArray(a);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        return;
    }
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, GLsizei(stride), at(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, GLsizei(stride), at(12));
    if (stride >= 28) {
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, GLsizei(stride), at(stride == kTexturedStride ? 32 : 24));
    } else glVertexAttrib4f(2, 1, 1, 1, 1);
    if (stride == kTexturedStride) {
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, GLsizei(stride), at(24));
    }
    glDrawElements(GL_TRIANGLES, GLsizei(index_count), GL_UNSIGNED_INT, nullptr);
    for (GLuint a = 0; a < 4; ++a) glDisableVertexAttribArray(a);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Vertices built here: position, normal (unused), and uv (the ring's plane, the trail's
// across and colour, the plate's picture).
void gl_draw_strip(const std::vector<float>& position, const std::vector<float>& uv) {
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, position.data());
    glVertexAttrib3f(1, 0, 1, 0);
    glVertexAttrib4f(2, 1, 1, 1, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 0, uv.data());
    glDrawArrays(GL_TRIANGLE_STRIP, 0, GLsizei(position.size() / 3));
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(3);
}

// render_shadow's.
void gl_shadow_draw(const n64gl::Command& command, Model& m) {
    float normal[9];
    gl_normal(command.modelview, normal);
    ShadowQuad quad;
    if (!shadow_quad(m, normal, normal + 3, normal + 6, quad)) return;
    if (!m.shadow->gl) m.shadow->gl = m.shadow->prepared.data ? gl_compressed(m.shadow->prepared) : gl_picture(m.shadow->pixels, m.shadow->width, m.shadow->height);
    const GlProgram *p = gl_begin(gl_shadow, command);
    if (!p) return;
    glUniform1f(p->pull, quad.pull);
    glUniform4fv(p->shadow, 1, quad.colour);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m.shadow->gl);
    gl_mesh_state(command, true, false);
    const float x0 = quad.rect[0] + quad.shift[0], z0 = quad.rect[1] + quad.shift[1];
    const float x1 = quad.rect[2] + quad.shift[0], z1 = quad.rect[3] + quad.shift[1];
    gl_draw_strip({x0, quad.ground, z0, x1, quad.ground, z0, x0, quad.ground, z1, x1, quad.ground, z1}, {0, 0, 1, 0, 0, 1, 1, 1});
    ++m.shadows;
}

bool gl_model_draw(const n64gl::Command& command) {
    const size_t index = (command.native_id & (kOverGround - 1)) >> 1;
    if (index >= models.size()) return false;
    Model& m = *models[index];
    if (m.lazy) drop_scenery();
    if (m.shading == Shading::hidden || m.vertices.empty()) { ++m.suppressed; return true; }
    if (!m.glVertices) {
        m.glVertices = gl_buffer(GL_ARRAY_BUFFER, m.vertices);
        m.glIndices = gl_buffer(GL_ELEMENT_ARRAY_BUFFER, m.indices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        for (auto& picture : m.pictures)
            if (!picture->gl) picture->gl = picture->prepared.data ? gl_compressed(picture->prepared) : gl_picture(picture->pixels, picture->width, picture->height);
        if (m.shading == Shading::scenery) {   // the ground patterns repeat
            glBindTexture(GL_TEXTURE_2D, m.pictures[1]->gl);
            gl_slanted();
            glBindTexture(GL_TEXTURE_2D, m.pictures[0]->gl);
            gl_slanted();
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        }
        // Water repeats its waves both ways and its mirror along the shore.
        if (m.shading == Shading::water) {
            for (size_t i = 0; i < m.pictures.size(); ++i) {
                glBindTexture(GL_TEXTURE_2D, m.pictures[i]->gl);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                if (i != 1) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            }
        }
    }
    const GlKind kind = m.shading == Shading::baked ? gl_baked : m.shading == Shading::painted ? gl_painted
                      : m.shading == Shading::water ? gl_water : m.shading == Shading::scenery ? gl_scenery : gl_model;
    if (command.native_id & kOverGround) gl_shadow_draw(command, m);
    const GlProgram *p = gl_begin(kind, command);
    if (!p) return true;
    if (p->eye >= 0) {
        const auto eye = eye_of(command.mvp);
        glUniform4f(p->eye, eye[0], eye[1], eye[2], kind == gl_scenery ? m.scale[0] : m.mirror[2]);
    }
    const auto fade = kind == gl_water ? water_fade(m) : std::array<float, 4>{0, 0, 0, 1};
    if (p->tone >= 0) glUniform3f(p->tone, m.tone[0] * fade[3], m.tone[1] * fade[3], m.tone[2] * fade[3]);
    if (p->fade >= 0) glUniform3f(p->fade, fade[0], fade[1], fade[2]);
    if (p->scale >= 0) glUniform3f(p->scale, m.scale[1], m.scale[2], m.alpha);
    if (p->haze >= 0) glUniform4fv(p->haze, 1, m.haze.data());
    if (p->reach >= 0) glUniform3fv(p->reach, 1, m.reach.data());
    if (p->glass >= 0) glUniform3fv(p->glass, 1, m.glass.data());
    if (p->deep >= 0) glUniform3fv(p->deep, 1, m.waters[0].data());
    if (p->clear >= 0) glUniform3fv(p->clear, 1, m.waters[1].data());
    if (p->low >= 0) glUniform3fv(p->low, 1, m.waters[2].data());
    if (p->blast >= 0) {
        float lamp[8];
        blast_lamp(command.modelview, true, lamp);
        const auto eye = eye_of(command.mvp);
        glUniform4f(p->lamp, lamp[0] - eye[0], lamp[1] - eye[1], lamp[2] - eye[2], lamp[3]);
        glUniform4fv(p->blast, 1, lamp + 4);
    }
    if (p->water >= 0) glUniform4f(p->water, water_seconds(), m.alpha, m.mirror[0], m.mirror[1]);
    for (size_t i = m.pictures.size(); i-- > 0;) {   // unit 0 last: it stays the active one
        glActiveTexture(GLenum(GL_TEXTURE0 + i));
        glBindTexture(GL_TEXTURE_2D, m.pictures[i]->gl);
    }
    gl_mesh_state(command, kind == gl_scenery || (kind == gl_water && m.alpha < 1));
    const bool sorted = m.solid && !(command.depth & 1);   // render_model's
    if (sorted) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE); }
    gl_draw_mesh(m.glVertices, m.glIndices, m.stride, m.indices.size() / 4);
    if (sorted && !(command.depth & 2)) glClear(GL_DEPTH_BUFFER_BIT);
    ++m.rendered;
    return true;
}

bool gl_plate_draw(const n64gl::Command& command) {
    const size_t index = (command.native_id & 0xFFFF) >> 4;
    if (index >= models.size()) return false;
    Model& m = *models[index];
    const size_t locale = plate_slot(m, (command.native_id >> 1) & 7);
    if (m.plateFiles[locale].empty()) return true;
    if (!m.glPlates[locale]) {
        const auto pixels = plate_pixels(m, locale);
        if (pixels.empty()) return true;
        m.glPlates[locale] = gl_picture(pixels, m.plateWidth, m.plateHeight);
    }
    const GlProgram *p = gl_begin(gl_plate, command);
    if (!p) return true;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m.glPlates[locale]);
    gl_mesh_state(command, false);
    gl_draw_strip({-100, 0, 0, 100, 0, 0, -100, 30, 0, 100, 30, 0}, {0, 1, 1, 1, 0, 0, 1, 0});
    ++m.plateRendered;
    return true;
}

bool gl_trail_draw(const n64gl::Command& command) {
    const uint32_t serial = (command.native_id & 0xFFFF) >> 1;
    TrailDraw draw;
    {
        std::lock_guard lock(trail.mutex);
        const TrailDraw& slot = trail.ring[serial % kTrailRing];
        if (slot.serial != serial) { ++trail.stale; return true; }
        draw = slot;
    }
    if (draw.points.empty()) return true;
    // HdTrailVS on the CPU: two vertices per step across the direction of travel, the ends
    // carried half a square further; halo 1.45, pulled 2e-4 towards the eye.
    const float halo = 1.45f;
    const size_t n = draw.points.size();
    std::vector<float> position, uv;
    for (size_t i = 0; i < n; ++i) {
        const TrailPoint& here = draw.points[i];
        const TrailPoint& next = draw.points[std::min(i + 1, n - 1)];
        const TrailPoint& prev = draw.points[i > 0 ? i - 1 : 0];
        float dx = next.x - prev.x, dz = next.z - prev.z;
        const float length = std::sqrt(dx * dx + dz * dz);
        if (length > 1e-4f) { dx /= length; dz /= length; } else { dx = 1; dz = 0; }
        for (const float side : {-1.f, 1.f}) {
            float x = here.x - dz * draw.halfWidth * halo * side, z = here.z + dx * draw.halfWidth * halo * side;
            if (i == 0) { x -= dx * draw.halfWidth; z -= dz * draw.halfWidth; }
            if (i == n - 1) { x += dx * draw.halfWidth; z += dz * draw.halfWidth; }
            position.insert(position.end(), {x, here.y, z});
            uv.insert(uv.end(), {side * halo, here.c});
        }
    }
    const GlProgram *p = gl_begin(gl_trail, command);
    if (!p) return true;
    glUniform1f(p->pull, 2e-4f);
    glUniform1f(p->halo, halo);
    gl_mesh_state(command, true, false);
    gl_draw_strip(position, uv);
    ++trail.rendered;
    return true;
}

bool gl_marker_draw(const n64gl::Command& command) {
    if (command.native_id == 5602) {
        const BeaconState beacon = beacon_state();
        const GlProgram *p = gl_begin(gl_ring, command);
        if (!p) return true;
        glUniform4f(p->beacon, beacon.time, beacon.age, beacon.scale, beacon.bob);
        gl_mesh_state(command, true, false);
        gl_draw_strip({-17, 4, -17, 17, 4, -17, -17, 4, 17, 17, 4, 17}, {-17, -17, 17, -17, -17, 17, 17, 17});
        ++ringRendered;
        return true;
    }
    if (!glMarkerVertices) {
        glMarkerVertices = gl_buffer(GL_ARRAY_BUFFER, vertices);
        glMarkerIndices = gl_buffer(GL_ELEMENT_ARRAY_BUFFER, indices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    const BeaconState beacon = beacon_state();
    const float g = beacon.scale;  // grow in, then float gently above the ring
    const float local[16] = {g, 0, 0, 0, 0, g, 0, 0, 0, 0, g, 0, 0, beacon.bob, 0, 1};
    if (!gl_begin(gl_marker, command, local)) return true;
    gl_mesh_state(command, false);
    gl_draw_mesh(glMarkerVertices, glMarkerIndices, 24, indices.size() / 4);
    ++rendered;
    return true;
}
#endif  // SRW64_GL_RENDERER

void load_plate(Model& m, const std::filesystem::path& pack, const json& plate) {
    m.plateCommands = plate.at("triangle_commands").get<std::vector<uint32_t>>();
    if (m.plateCommands.empty()) throw std::runtime_error("Native plate without commands");
    m.plateDraw = m.plateCommands.front();
    std::sort(m.plateCommands.begin(), m.plateCommands.end());
    if (m.plateCommands.back() + 8 > m.referenceBytes) throw std::runtime_error("Invalid native plate command offsets");
    for (size_t l = 0; l < kPlateLocales.size(); ++l) {
        const auto file = pack / plate.at("textures").at(kPlateLocales[l]).get<std::string>();
        int width = 0, height = 0, channels = 0;
        if (!stbi_info(file.string().c_str(), &width, &height, &channels)) throw std::runtime_error("Cannot read native plate " + file.string());
        m.plateFiles[l] = file;
        if (l && (width != m.plateWidth || height != m.plateHeight)) throw std::runtime_error("Native plate sizes differ");
        m.plateWidth = width; m.plateHeight = height;
    }
#ifdef SRW64_NATIVE_DIALOGUE
    // Language packages' plates, the same size as ours; a wrong one is left out. Named as our
    // Japanese one without ".plate.ja": art/<locale>/plates/5590.png, 5599.6.png. Without
    // one, the pack's own for that locale (it carries Korean, ready for a Korean package).
    const auto& textures = plate.at("textures");
    std::string key = std::filesystem::path(textures.at("ja").get<std::string>()).filename().string();
    if (const auto at = key.find(".plate."); at != std::string::npos) key.resize(at);
    for (size_t l = kPlateLocales.size(); l < kPlateSlots; ++l) {
        if (plateSlotLocales[l].empty()) continue;
        auto file = srw64::mod_languages::art(plateSlotLocales[l], "plates/" + key + ".png");
        if (file.empty() && textures.contains(plateSlotLocales[l])) file = pack / textures.at(plateSlotLocales[l]).get<std::string>();
        if (file.empty()) continue;
        int width = 0, height = 0, channels = 0;
        // A package's plate is read in place from its .srw64mod (presentation/file_source.hpp).
        const auto bytes = srw64::presentation::read_file(file);
        const bool known = bytes && stbi_info_from_memory(bytes->data(), int(bytes->size()), &width, &height, &channels);
        if (!known || width != m.plateWidth || height != m.plateHeight) {
            std::fprintf(stderr, "SRW64_MOD_LANGUAGE_PROBLEM %s: %s must be a %dx%d PNG\n", plateSlotLocales[l].c_str(),
                         file.string().c_str(), m.plateWidth, m.plateHeight);
            continue;
        }
        m.plateFiles[l] = file;
        m.plateFromPackage[l] = true;
    }
#endif
}

void load_models(const std::filesystem::path& pack) {
    const json manifest = json::parse(app::read_text(pack / "manifest.json", 16u << 20));
    if (manifest.at("schema") != "srw64.native-models.v2") throw std::runtime_error("Unknown native model pack schema");
    // A model with a file missing or damaged is left out, and the game's own draws: an unpacked
    // HD pack can lose files (issue #42), and nobody catches an exception here.
    const auto each = [&](const json& entries, const auto& load) {
        for (const auto& entry : entries) {
            const size_t originals = pendingOriginals.size();
            try {
                load(entry);
            } catch (const std::exception& error) {
                pendingOriginals.resize(originals);   // they point into the model that went
                hd_texture::left_out(error.what());
            }
        }
    };
    std::map<std::filesystem::path, std::shared_ptr<Model::Picture>> pictureFiles;
    each(manifest.at("models"), [&](const json& entry) {
        auto m = std::make_unique<Model>();
        m->resource = entry.at("resource_id");
        m->name = entry.at("name");
        m->referenceBytes = entry.at("original_bytes");
        pendingOriginals.push_back({&m->reference, m->resource, m->referenceBytes, entry.at("original_sha256").get<std::string>()});
        m->vertices = read(pack / entry.at("vertices").get<std::string>());
        m->indices = read(pack / entry.at("indices").get<std::string>());
        m->commands = entry.at("triangle_commands").get<std::vector<uint32_t>>();
        const std::string shading = entry.value("shading", std::string("colour"));
        if (shading == "baked") m->shading = Shading::baked;
        else if (shading == "painted") m->shading = Shading::painted;
        else if (shading == "water") m->shading = Shading::water;
        else if (shading == "hidden") m->shading = Shading::hidden;
        else if (shading != "colour") throw std::runtime_error("Unknown native model shading " + shading);
        m->stride = m->shading == Shading::colour ? kModelStride : kTexturedStride;
        m->alpha = entry.value("alpha", 1.0f);
        m->tone = entry.value("tone", m->tone);
        if (!(m->alpha > 0 && m->alpha <= 1)) throw std::runtime_error("Invalid native model alpha");
        if (entry.value("vertex_stride", size_t(kModelStride)) != m->stride) throw std::runtime_error("Native model stride differs from its shading");
        std::vector<const char *> pictures;
        if (m->shading == Shading::baked || m->shading == Shading::painted) pictures = {"texture"};
        else if (m->shading == Shading::water) {
            pictures = {"texture", "mirror", "wavelets"};
            m->mirror = entry.at("mirror_rows").get<std::array<float, 3>>();
            if (!(m->mirror[2] > 0)) throw std::runtime_error("Invalid native water mirror");
        }
        for (const char *name : pictures) {
            const auto file = pack / entry.at(name).get<std::string>();
            auto& shared = pictureFiles[file];
            if (!shared) shared = read_picture(file);
            m->pictures.push_back(shared);
        }
        if (m->commands.empty()) throw std::runtime_error("Native model without commands");
        check_mesh(*m, m->vertices, m->indices);
        if (m->shading == Shading::colour) {
            m->low.fill(INFINITY); m->high.fill(-INFINITY);
            for (size_t v = 0; v < m->vertices.size(); v += m->stride)
                for (size_t k = 0; k < 3; ++k) {
                    float value; std::memcpy(&value, m->vertices.data() + v + k * 4, 4);
                    m->low[k] = std::min(m->low[k], value); m->high[k] = std::max(m->high[k], value);
                }
        }
        m->draw_command = m->commands.front();
        std::sort(m->commands.begin(), m->commands.end());
        if (entry.contains("plate") && !entry.at("plate").is_null()) load_plate(*m, pack, entry.at("plate"));
        if (entry.contains("shadow")) {
            const auto& shadow = entry.at("shadow");
            m->shadowRect = shadow.at("rect").get<std::array<float, 4>>();
            m->shadowHeight = shadow.at("height");
            try {
                m->shadow = read_picture(pack / shadow.at("picture").get<std::string>());
            } catch (const std::exception& error) {   // the ship sails without it
                hd_texture::left_out(error.what());
            }
        }
        if (m->draw_command != m->commands.front() || m->commands.back() + 8 > m->referenceBytes)
            throw std::runtime_error("Invalid native model command offsets");
        models.push_back(std::move(m));
    });
    each(manifest.value("scenery", json::array()), [&](const json& entry) {
        auto m = std::make_unique<Model>();
        m->lazy = true;
        m->resource = entry.at("resource_id");
        m->name = entry.at("name");
        m->referenceBytes = entry.at("original_bytes");
        m->referenceSha256 = entry.at("original_sha256");
        m->fingerprint = entry.at("fingerprint");
        m->records = entry.value("records", m->records);
        std::sort(m->records.begin(), m->records.end());
        m->commands = entry.at("triangle_commands").get<std::vector<uint32_t>>();
        if (m->commands.empty() || m->referenceBytes < kFingerprintBytes) throw std::runtime_error("Invalid scenery entry");
        m->draw_command = m->commands.front();
        std::sort(m->commands.begin(), m->commands.end());
        if (m->draw_command != m->commands.front() || m->commands.back() + 8 > m->referenceBytes)
            throw std::runtime_error("Invalid scenery command offsets");
        const std::string shading = entry.at("shading");
        if (shading == "scenery") m->shading = Shading::scenery;
        else if (shading == "water") m->shading = Shading::water;
        else if (shading == "hidden") m->shading = Shading::hidden;
        else throw std::runtime_error("Unknown scenery shading " + shading);
        m->stride = m->shading == Shading::scenery ? kSceneryStride : kTexturedStride;
        m->alpha = entry.value("alpha", 1.0f);
        m->tone = entry.value("tone", m->tone);
        m->haze = entry.value("haze", m->haze);
        m->reach = entry.value("reach", m->reach);
        m->glass = entry.value("glass", m->glass);
        m->waters = entry.value("waters", m->waters);
        m->scale = entry.value("scale", m->scale);
        m->mirror = entry.value("mirror_rows", m->mirror);
        m->solid = entry.value("solid", false);
        if (m->shading == Shading::water && !(m->mirror[2] > 0)) throw std::runtime_error("Invalid scenery mirror");
        if (m->shading != Shading::hidden) {
            m->verticesFile = pack / entry.at("vertices").get<std::string>();
            m->indicesFile = pack / entry.at("indices").get<std::string>();
            for (const auto& name : entry.at("pictures")) m->pictureFiles.push_back(pack / name.get<std::string>());
            if (m->pictureFiles.size() != (m->shading == Shading::water ? 3 : 2)) throw std::runtime_error("Scenery needs its pictures");
        }
        scenery.emplace(m->draw_command, uint32_t(models.size()));
        models.push_back(std::move(m));
    });
    // Plate-only entries: boards on a resource whose geometry stays original (the space
    // region 5599). No body commands, so only their plate is classified.
    each(manifest.value("plates", json::array()), [&](const json& entry) {
        auto m = std::make_unique<Model>();
        m->resource = entry.at("resource_id");
        m->name = entry.at("name");
        m->referenceBytes = entry.at("original_bytes");
        pendingOriginals.push_back({&m->reference, m->resource, m->referenceBytes, entry.at("original_sha256").get<std::string>()});
        load_plate(*m, pack, entry);
        models.push_back(std::move(m));
    });
    if (manifest.contains("trail")) {
        const auto& t = manifest.at("trail");
        trail.codeAddress = t.at("code_vram");
        trail.vertexBuffer = t.at("vertex_buffer");
        trail.vertexBytes = t.at("vertex_bytes");
        pendingTrail = {t.at("code_rom").get<size_t>(), t.at("code_bytes").get<size_t>(), t.at("code_sha256").get<std::string>()};
        if (!pendingTrail.bytes || pendingTrail.bytes % 4 || trail.vertexBytes < 0x80)
            throw std::runtime_error("Invalid native trail description");
        trail.enabled = true;
    }
}
}

bool replacement_enabled() {
    return markerPack && hd_mode();
}

namespace {
#ifdef SRW64_GL_RENDERER
std::atomic<bool> packs_loaded{false};   // the packs, for classify_gl (the GL-only host loads them on a thread)
#endif
#ifdef SRW64_GL_ONLY
std::thread pack_loader;
#endif
void configure_now(const std::filesystem::path& directory, const std::filesystem::path& marker_pack, const std::filesystem::path& models_pack) {
    output = directory;
#ifdef SRW64_NATIVE_DIALOGUE
    // Korean, ours on English (docs/design/korean.md), then the language packages, registered
    // before the graphics start (native_dialogue.cpp).
    size_t slot = kPlateLocales.size();
    plateSlotLocales[slot] = "ko";
    plateSlotFallback[slot] = built_in_plate("en");
    ++slot;
    for (const auto& language : srw64::mod_languages::languages()) {
        if (slot == kPlateSlots) break;
        plateSlotLocales[slot] = language.locale;
        plateSlotFallback[slot] = built_in_plate(language.fallback);
        ++slot;
    }
#endif
    const char *marker_env = std::getenv("SRW64_NATIVE_MARKER");
    std::error_code missing;
    const std::filesystem::path marker = marker_env && *marker_env ? std::filesystem::path(marker_env)
        : std::filesystem::exists(marker_pack / "manifest.json", missing) ? marker_pack : std::filesystem::path();
    if (!marker.empty()) {
        const std::filesystem::path& path = marker;
        const json manifest = json::parse(app::read_text(path / "manifest.json", 16u << 20));
        if (manifest.at("schema") != "srw64.native-marker.v2" || manifest.at("resource_id") != 5600)
            throw std::runtime_error("Unknown native marker pack schema");
        markerPack = true;
        pendingOriginals.push_back({&reference, 5600, 7048, manifest.at("original_resource_sha256").get<std::string>()});
        vertices = read(path / "vertices.bin"); indices = read(path / "indices.bin");
        if (vertices.empty() || vertices.size()%24 || indices.empty() || indices.size()%12)
            throw std::runtime_error("Invalid native marker asset sizes");
        for (size_t i=0; i<indices.size(); i+=4) {
            uint32_t index; std::memcpy(&index,indices.data()+i,4);
            if (index >= vertices.size()/24) throw std::runtime_error("Native marker index out of range");
        }
        for (size_t i=0; i<vertices.size(); i+=4) {
            float value; std::memcpy(&value,vertices.data()+i,4);
            if (!std::isfinite(value)) throw std::runtime_error("Native marker non-finite vertex");
        }
    }
    if (const char *pack = std::getenv("SRW64_NATIVE_MODELS"); pack && *pack) load_models(pack);
    else if (std::filesystem::exists(models_pack / "manifest.json", missing)) load_models(models_pack);
    if (!markerPack && models.empty() && !trail.enabled) return;
    if (!output.empty()) draws.open(output / "native-model-draws.jsonl");
#ifndef SRW64_GL_ONLY
    if (!renderer_mode::gl()) {
        RT64::SetNativeMeshHooks(classify, render);
        // SRW64_SHIP_AA=0 leaves the ships' edges to the scene (development, for comparisons).
        const char *ship_aa = std::getenv("SRW64_SHIP_AA");
        if (!models.empty() && !(ship_aa && *ship_aa == '0')) RT64::SetNativeMeshPrepare(prepare_ships);
    }
#endif
}
}  // namespace

void configure(const std::filesystem::path& directory, const std::filesystem::path& marker_pack, const std::filesystem::path& models_pack) {
#ifdef SRW64_GL_ONLY
    // Off the start: the packs' 26 MB took the Switch 1.5 s from its SD card. Until they are
    // in, the game's own models draw; the ROM's originals are checked here too, not at the
    // first triangle.
    pack_loader = std::thread([directory, marker_pack, models_pack] {
#ifdef __SWITCH__
        srw64_switch_background_thread();
#endif
        try {
            configure_now(directory, marker_pack, models_pack);
            if (markerPack || !models.empty() || trail.enabled) originals_ready();
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SRW64_NATIVE_MODELS_FAILED %s\n", error.what());
            markerPack = false; models.clear(); trail.enabled = false;
        }
        packs_loaded = true;
    });
    pack_loader.detach();
#else
    // A pack that cannot be read at all (its manifest, the marker's mesh) is left off whole.
    try {
        configure_now(directory, marker_pack, models_pack);
    } catch (const std::exception& error) {
        hd_texture::left_out(error.what());
        markerPack = false; models.clear(); trail.enabled = false; pendingOriginals.clear();
    }
#ifdef SRW64_GL_RENDERER
    // The originals come from the ROM at the first classification, as on RT64 (the ROM is
    // not loaded yet here).
    if (renderer_mode::gl()) packs_loaded = true;
#endif
#endif
}

void preload_scenery(uint32_t record, const std::vector<uint16_t>& resources) {
#ifdef SRW64_GL_RENDERER
    if (renderer_mode::gl() && !packs_loaded.load(std::memory_order_acquire)) return;
#endif
    if (!scenery.empty()) load_battle(record, resources);
}

void gpu_init() {
#ifndef SRW64_GL_ONLY
    if (renderer_mode::gl()) return;   // the GL renderer makes its own on first draw (draw_gl)
    if (!markerPack && models.empty() && !trail.enabled) return;
    if (markerPack) {
        markerProgram = std::make_unique<gpu::Program>("HdMarker", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer}});
        ringProgram = std::make_unique<gpu::Program>("HdRing", std::vector<gpu::Slot>{});
        vertexBuffer = std::make_unique<gpu::Buffer>(vertices);
        indexBuffer = std::make_unique<gpu::Buffer>(indices);
        markerMesh = markerProgram->bind({vertexBuffer.get(), indexBuffer.get()});
    }
    if (!scenery.empty()) gpu::on_idle_check(drop_scenery);
    if (!scenery.empty())
        sceneryProgram = std::make_unique<gpu::Program>("HdScenery", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer},
            {gpu::Slot::texture}, {gpu::Slot::texture},
            {gpu::Slot::sampler, {.linear = true, .mipmaps = true, .repeat_u = true, .repeat_v = true, .slanted = true}},
            {gpu::Slot::sampler, {.linear = true, .mipmaps = true, .slanted = true}}});
    const auto make_water = [] {
        waterProgram = std::make_unique<gpu::Program>("HdWater", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer},
            {gpu::Slot::texture}, {gpu::Slot::texture}, {gpu::Slot::texture},
            {gpu::Slot::sampler, {.linear = true, .mipmaps = true, .repeat_u = true, .repeat_v = true}},
            {gpu::Slot::sampler, {.linear = true, .mipmaps = true, .repeat_u = true}}});
    };
    for (auto& m : models) {
        if (m->shading == Shading::water && !waterProgram) make_water();
        if (m->lazy || m->vertices.empty()) continue;  // loaded with its battle; a plate-only entry
        m->vertexBuffer = std::make_unique<gpu::Buffer>(m->vertices);
        m->indexBuffer = std::make_unique<gpu::Buffer>(m->indices);
        if (m->shading == Shading::hidden) continue;
        if (m->shading != Shading::colour) {
            const gpu::Sampler clamped{.linear = true, .mipmaps = true};
            if (m->shading == Shading::baked && !bakedProgram)
                bakedProgram = std::make_unique<gpu::Program>("HdBaked", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer},
                    {gpu::Slot::texture}, {gpu::Slot::sampler, clamped}});
            if (m->shading == Shading::painted && !paintedProgram)
                paintedProgram = std::make_unique<gpu::Program>("HdPainted", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer},
                    {gpu::Slot::texture}, {gpu::Slot::sampler, clamped}});
            for (auto& picture : m->pictures)
                if (!picture->texture) upload_picture(*picture);
            continue;   // bound after the pictures upload (render_model)
        }
        if (!modelProgram)
            modelProgram = std::make_unique<gpu::Program>("HdModel", std::vector<gpu::Slot>{{gpu::Slot::buffer}, {gpu::Slot::buffer}});
        if (!shipTileProgram && RT64::GetNativeMeshPrepare()) {
            shipTileProgram = std::make_unique<gpu::Program>("HdShipTile", std::vector<gpu::Slot>{{gpu::Slot::texture}, {gpu::Slot::texture}});
            gpu::on_idle_check([] { drop_ship_tiles(gpu::kIdle); });
        }
        m->mesh = modelProgram->bind({m->vertexBuffer.get(), m->indexBuffer.get()});
        if (!m->shadow) continue;
        if (!shadowProgram)
            shadowProgram = std::make_unique<gpu::Program>("HdShadow", std::vector<gpu::Slot>{{gpu::Slot::texture},
                {gpu::Slot::sampler, {.linear = true, .mipmaps = true}}});
        upload_picture(*m->shadow);
    }
    if (trail.enabled) trailProgram = std::make_unique<gpu::Program>("HdTrail", std::vector<gpu::Slot>{});
    // Plate textures with mipmaps: the board shrinks to a few hundred pixels on screen.
    // The reading language's are made here and upload on first draw, on RT64's workload
    // command list; another language's are read when first drawn (render_plate).
    for (auto& m : models) {
        if (m->plateCommands.empty()) continue;
        if (!plateProgram)
            plateProgram = std::make_unique<gpu::Program>("HdPlate", std::vector<gpu::Slot>{{gpu::Slot::texture},
                {gpu::Slot::sampler, {.linear = true, .mipmaps = true}}});
        const size_t l = plate_slot(*m, plate_locale());
        if (auto pixels = plate_pixels(*m, l); !pixels.empty())
            m->plateTextures[l] = std::make_unique<gpu::Texture>(m->plateWidth, m->plateHeight, plume::RenderFormat::R8G8B8A8_UNORM,
                gpu::rgba_mips(std::move(pixels), m->plateWidth, m->plateHeight));
    }
#endif
}

void trim_background() {
#ifndef SRW64_GL_ONLY
    drop_ship_tiles({});
#endif
}

void shutdown() {
    if (!markerPack && models.empty() && !trail.enabled) return;
    if (markerPack)
        std::ofstream(output / "native-model-summary.json") << json({{"schema","srw64.native-marker-run.v1"},
            {"classified_triangles",classified.load()},{"native_draws",rendered},{"suppressed_triangles",suppressed},
            {"original_model_classifications",original_models.load()},
            {"ring_draws",ringRendered},{"ring_suppressed",ringSuppressed},
            {"vertices",vertices.size()/24},{"triangles",indices.size()/12},{"rdram_modified",false}}).dump(2) << '\n';
    if (!models.empty()) {
        json list = json::array();
        for (auto& m : models) {
            if (m->lazy && !m->classified && !m->original && !m->broken) continue;
            list.push_back({{"resource",m->resource},{"name",m->name},{"classified_commands",m->classified.load()},
                {"native_draws",m->rendered},{"shadow_draws",m->shadows},{"suppressed_commands",m->suppressed},{"original_draws",m->original.load()},
                {"plate_classified",m->plateClassified.load()},{"plate_draws",m->plateRendered},{"plate_suppressed",m->plateSuppressed},
                {"vertices",m->vertices.size()/m->stride},{"triangles",m->indices.size()/12}});
        }
        json summary = {{"schema","srw64.native-models-run.v1"},{"models",list},{"rdram_modified",false}};
        if (trail.enabled)
            summary["trail"] = {{"classified_quads",trail.classified.load()},{"snapshots",trail.snapshots.load()},
                {"snapshot_points",trail.points.load()},{"native_draws",trail.rendered},{"suppressed_quads",trail.suppressed},
                {"stale_draws",trail.stale},{"original_draws",trail.original.load()}};
        std::ofstream(output / "native-models-summary.json") << summary.dump(2) << '\n';
    }
    draws.close();
#ifndef SRW64_GL_ONLY
    for (auto& m : models) {
        for (auto& set : m->plateSets) set.reset();
        for (auto& texture : m->plateTextures) texture.reset();
        m->shadowSet.reset(); m->shadow.reset();
        m->mesh.reset(); m->pictures.clear(); m->vertexBuffer.reset(); m->indexBuffer.reset();
    }
    drop_ship_tiles({}); shipTileProgram.reset();
    markerMesh.reset(); vertexBuffer.reset(); indexBuffer.reset();
    markerProgram.reset(); ringProgram.reset(); modelProgram.reset(); shadowProgram.reset(); trailProgram.reset(); plateProgram.reset();
    bakedProgram.reset(); waterProgram.reset(); paintedProgram.reset(); sceneryProgram.reset();
#endif
}

#ifdef SRW64_GL_RENDERER
n64gl::MeshTag classify_gl(const uint8_t *rdram, uint32_t address, uint32_t segment4) {
    if (!packs_loaded.load(std::memory_order_acquire) || (!markerPack && models.empty() && !trail.enabled)) return {};
    const uint32_t id = classify_at(rdram, reinterpret_cast<const Words *>(rdram + (address & 0x7FFFFF)), segment4 & 0x7FFFFF);
    // Odd ids are a replaced model's other triangles (5601, 5603, the low bit of the rest).
    return {id, id != 0 && !(id & 1)};
}

bool draw_gl(const n64gl::Command& command, int width, int height) {
    const uint32_t id = command.native_id, base = id & 0xFFFF0000u;
    if (base != kModelIdBase && base != kPlateIdBase && base != kTrailIdBase && (id < 5600 || id > 5603)) return false;
    // The scissor in the target's pixels, as native_gl.cpp sets it.
    const float picture = n64gl::kPictureHeight * float(width) / float(height);
    const int picture_px = int(std::ceil(picture - 1e-3f));
    const int16_t *s = command.state.scissor;
    const int x0 = int(std::clamp<int>(s[0], 0, picture_px) * width / picture);
    const int x1 = int(std::clamp<int>(s[2], 0, picture_px) * width / picture + 0.5f);
    const int y0 = (n64gl::kPictureHeight - std::clamp<int>(s[3], 0, n64gl::kPictureHeight)) * height / n64gl::kPictureHeight;
    const int y1 = (n64gl::kPictureHeight - std::clamp<int>(s[1], 0, n64gl::kPictureHeight)) * height / n64gl::kPictureHeight;
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
    glDisable(GL_CULL_FACE);
    if (base == kModelIdBase) gl_model_draw(command);
    else if (base == kPlateIdBase) gl_plate_draw(command);
    else if (base == kTrailIdBase) gl_trail_draw(command);
    else gl_marker_draw(command);
    if (glRendered++ == 0) std::fprintf(stderr, "SRW64_NATIVE_MODEL_GL first draw %08X\n", id);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glUseProgram(0);
    return true;
}
#endif
}
