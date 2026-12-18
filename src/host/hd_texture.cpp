#include "../native/presentation/frame_cost.hpp"
#include "hd_texture.hpp"
#include "hd_pack.hpp"
#include "app/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#ifdef __SWITCH__
#include <array>
#include <chrono>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <unistd.h>
#include <zstd.h>
#endif

namespace srw64::hd_texture {
namespace {
#ifdef __SWITCH__
// The reads under way, for the stall watchdog (stall_watchdog.cpp): on 2026-11-04 the render
// thread waited more than ten seconds on the SD card to open an HD picture while the sprite
// worker waited on another (docs/design/switch-port.md), and nothing told which or how long.
using Clock = std::chrono::steady_clock;
struct Reading { std::string path; Clock::time_point since; bool busy = false; };
std::mutex reading_mutex;
std::array<Reading, 8> reading;
struct Watched {
    size_t slot = reading.size();
    explicit Watched(const std::filesystem::path& path) {
        std::lock_guard lock(reading_mutex);
        for (size_t i = 0; i < reading.size(); ++i)
            if (!reading[i].busy) { reading[i] = {path.string(), Clock::now(), true}; slot = i; break; }
    }
    ~Watched() {
        if (slot == reading.size()) return;
        std::lock_guard lock(reading_mutex);
        reading[slot].busy = false;
    }
};
// The prepared pictures come out of the HD pack (hd_pack.cpp: art.pack, mounted as "hd:"),
// read at an offset with no file opened. A picture the pack does not hold is read as a
// file of its own: a MOD's, or all of them from an HD folder that was not packed.
bool from_pack(const std::string& path, std::string& out) { return hd_pack::read_file(path, out); }
double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
#endif
// The file: "MWTX", version 1, the GL format, width, height, level count (little-endian
// 32-bit words), then the zstd frame of every level's blocks, level 0 first.
constexpr uint32_t kMagic = 0x5854574D, kVersion = 1;
std::filesystem::path prepared(const std::filesystem::path& picture) {
    auto path = picture;
    return path.replace_extension(".mwtex");
}
}  // namespace

void block_size(uint32_t format, uint32_t& width, uint32_t& height) {
    switch (format) {
    case 0x93B0: width = 4; height = 4; break;   // GL_COMPRESSED_RGBA_ASTC_4x4_KHR
    case 0x93B4: width = 6; height = 6; break;   // GL_COMPRESSED_RGBA_ASTC_6x6_KHR
    case 0x93B7: width = 8; height = 8; break;   // GL_COMPRESSED_RGBA_ASTC_8x8_KHR
    case 0x8E8C: width = 4; height = 4; break;   // GL_COMPRESSED_RGBA_BPTC_UNORM (BC7)
    default: width = height = 0; break;
    }
}

size_t level_bytes(uint32_t format, uint32_t width, uint32_t height) {
    if (format == 0x8229) return size_t(width) * height;   // GL_R8: a map's palette indices
    if (format == 0x8058) return size_t(width) * height * 4;   // GL_RGBA8: pixel art, uncompressed
    uint32_t bw, bh;
    block_size(format, bw, bh);
    if (!bw) return 0;
    return size_t((width + bw - 1) / bw) * ((height + bh - 1) / bh) * 16;
}

bool exists(const std::filesystem::path& picture) {
#ifdef __SWITCH__
    // The pack the NRO carries or that sits beside it is whole as prepare-hd made it; a lookup on
    // the SD card costs milliseconds and the layers name some 1,700 pictures at start.
    (void)picture;
    return true;
#endif
    std::error_code error;
    return std::filesystem::exists(picture, error) || std::filesystem::exists(prepared(picture), error);
}

namespace {
std::atomic<size_t> absent{0};
}

void left_out(const std::string& what) {
    // The first few by name; the rest of a missing folder would say the same thousands of times.
    if (absent.fetch_add(1) < 5) std::fprintf(stderr, "SRW64_HD_MISSING %s\n", what.c_str());
}

bool present(const std::filesystem::path& picture, const std::filesystem::path& alpha) {
    const bool there = hd_texture::exists(picture);   // not std::filesystem's
    if (there && alpha.empty()) return true;
#ifdef __SWITCH__
    return true;
#endif
    std::error_code error;
    // A prepared copy has its alpha inside.
    if (there && (std::filesystem::exists(alpha, error) || std::filesystem::exists(prepared(picture), error))) return true;
    const auto name = (there ? alpha : picture).u8string();
    left_out(std::string(name.begin(), name.end()));
    return false;
}

size_t missing() { return absent.load(); }

bool load(const std::filesystem::path& picture, Compressed& out) {
#ifdef __SWITCH__
    const frame_cost::Timer cost("prepared picture", picture.filename().string());   // read and unpacked
    const Watched watched(prepared(picture));
    const auto started = Clock::now();
    std::string file;
    double looked = 0;
    if (!from_pack(prepared(picture).string(), file)) {
        std::error_code missing;
        if (!std::filesystem::is_regular_file(prepared(picture), missing)) return false;
        looked = ms_since(started);
        file = app::read_text(prepared(picture), 512u << 20);   // whole, not a byte at a time
    }
    // An SD card read slow enough to hold a frame up: which file, the lookup and the read.
    if (const double total = ms_since(started); total >= 300)
        std::fprintf(stderr, "SRW64_SLOW_READ %.0f ms (lookup %.0f, read %.0f) %zu bytes %s\n", total, looked, total - looked,
                     file.size(), prepared(picture).string().c_str());
    uint32_t head[6];
    if (file.size() < sizeof head) return false;
    std::memcpy(head, file.data(), sizeof head);
    if (head[0] != kMagic || head[1] != kVersion) return false;
    Compressed c{head[2], head[3], head[4], head[5], nullptr};
    size_t bytes = 0;
    for (uint32_t level = 0, w = c.width, h = c.height; level < c.levels; ++level, w = std::max(1u, w / 2), h = std::max(1u, h / 2))
        bytes += level_bytes(c.format, w, h);
    if (!bytes) return false;
    auto data = std::make_shared<std::vector<uint8_t>>(bytes);
    const size_t made = ZSTD_decompress(data->data(), bytes, file.data() + sizeof head, file.size() - sizeof head);
    if (ZSTD_isError(made) || made != bytes) {
        std::fprintf(stderr, "SRW64_HD_TEXTURE_BAD %s\n", prepared(picture).string().c_str());
        return false;
    }
    c.data = std::move(data);
    out = std::move(c);
    return true;
#else
    (void)picture; (void)out;
    return false;
#endif
}
}  // namespace srw64::hd_texture

#ifdef __SWITCH__
// For the stall watchdog: each HD picture still being read, and for how long.
std::string srw64_hd_reads_in_flight() {
    using namespace srw64::hd_texture;
    std::lock_guard lock(reading_mutex);
    std::string out;
    for (const auto& r : reading)
        if (r.busy) {
            char line[32];
            std::snprintf(line, sizeof line, "%s%.1fs ", out.empty() ? "" : "; ", ms_since(r.since) / 1000);
            out += line + r.path;
        }
    return out.empty() ? "none" : out;
}
#endif
