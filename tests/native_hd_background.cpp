// Issue #48: exercise the real pack reader, preload, display-list rewrite and GL
// quad provider on the CPU. Only the game state and ROM pixels are fixtures.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#include "presentation/rgba_file.hpp"
#include "app/runtime.hpp"
#include "hd_texture.hpp"
#include "native_background.hpp"
#include "native_quads.hpp"
#include "rom_art.hpp"
#include "wide_map.hpp"
#include <cassert>
#include <cstring>
#include <thread>
#include <latch>

namespace fs = std::filesystem;
using namespace srw64;
std::string srw64::app::read_text(const fs::path& path, size_t) {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
bool srw64::wide_map::battle_shown() { return true; }
bool srw64::rom_art::ready() { return true; }
rom_art::RgbaImage srw64::rom_art::picture_ci4(uint16_t, uint16_t, bool) {
    return {320, 240, std::vector<uint8_t>(320 * 240 * 4, 255)};
}

// One LOADTILE, SETTILESIZE and TEXRECT. If the game keeps the original
// rectangle, no marker is written and the caller gets no replacement pixels.
static std::vector<uint8_t> draw(uint16_t image, uint8_t kind = 0) {
    std::vector<uint8_t> ram(0x170000);
    constexpr unsigned slot = 0xFFA70 + 3 * 0xC4;
    ram[(slot + 1) ^ 3] = kind;
    auto put = [&](unsigned address, uint32_t word) { std::memcpy(ram.data() + address, &word, 4); };
    put(slot + 0x3C + 12, 1); // handles 0 and 1
    put(0x160340, 0x10000 | image);
    put(0x160340 + 20, 0x10000 | 6117);
    uint32_t commands[] = {0xF4000000, 0x0007C07C, 0xF2000000, 0, 0xE4080080, 0,
                           0xE1000000, 0, 0xF1000000, 0x04000400};
    std::memcpy(ram.data(), commands, sizeof commands);
    if (kind) assert(backgrounds::battle_sky(ram.data(), 3, 0) == (kind == 2));
    backgrounds::rewrite(ram.data(), {0, sizeof commands, 3, 0});
    if (!std::memcmp(ram.data(), commands, sizeof commands)) return {};
    uint32_t id;
    std::memcpy(&id, ram.data() + 12, 4);
    std::vector<native_quads::Quad> quads;
    assert(native_quads::find(id, quads) && !quads.empty());
    return *quads.front().pixels;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    const fs::path dir = argv[1];
    fs::create_directories(dir);
    const uint8_t white[6] = {255,255,255,255,255,255};
    for (auto name : {"clean", "sky-6067-6117", "same", "split"})
        assert(stbi_write_jpg((dir / (std::string(name) + ".jpg")).string().c_str(), 2, 1, 3, white, 95));
    const uint8_t mask[4] = {0,0,0,127};
    auto alpha = [&](const char* name, int width) {
        assert(stbi_write_png((dir / name).string().c_str(), width, 1, 2, mask, 0));
    };
    alpha("sky-6067-6117.alpha.png", 1);
    alpha("same.alpha.png", 2);
    alpha("split.alpha.png", 1);
    alpha("explicit.png", 2);
    std::ofstream(dir / "broken.jpg") << "truncated";
    std::ofstream(dir / "broken.png") << "truncated";
    std::ofstream(dir / "srw64-backgrounds-hd.json") << R"({
        "schema":"srw64.background-images.v1","size":[320,240],"source_size":[320,240],"images":[
        {"image":1,"palette":6117,"file":"clean.jpg","size":[2,1]},
        {"image":6067,"palette":6117,"file":"sky-6067-6117.jpg","size":[2,1]},
        {"image":2,"palette":6117,"file":"same.jpg","size":[2,1]},
        {"image":3,"palette":6117,"file":"split.jpg","alpha":"explicit.png","size":[2,1]},
        {"image":4,"palette":6117,"file":"broken.jpg","size":[2,1]},
        {"image":5,"palette":6117,"file":"broken.png","size":[2,1]},
        {"image":6,"palette":6117,"file":"clean.jpg","size":[1,1]},
        {"image":7,"palette":6117,"file":"split.jpg","alpha":"split.alpha.png","size":[2,1]},
        {"image":8,"palette":6117,"file":"same.jpg","alpha":"absent.png","size":[2,1]},
        {"image":9,"palette":6117,"file":"same.jpg","alpha":"broken.png","size":[2,1]},
        {"image":10,"palette":6117,"file":"clean.jpg","size":[2,1]}
    ]})";
    backgrounds::configure(dir, dir);
    const auto clean = draw(1);
    assert(clean.size() == 8 && clean[3] == 255 && clean[7] == 255);
    backgrounds::preload(6067, 6117);
    assert(draw(6067) == clean && draw(2) == clean);
    const auto split = draw(3);
    assert(split.size() == 8 && split[3] == 0 && split[7] == 127);
    // Unindexed callers (MODs) still use the conventional sibling.
    const auto automatic = presentation::load_rgba(dir / "same.jpg");
    assert(automatic.split && automatic.pixels[7] == 127);
    assert(hd_texture::missing() == 1 && draw(8).empty()); // declared alpha missing at configure

    // Keep the decoder busy until another preload and a draw request the same file.
    static std::atomic_int reads{0};
    static std::latch reading(1), release(1);
    const presentation::FileSource source{[](const fs::path& file) {
        if (file.filename() == "broken.jpg" && ++reads == 1) {
            reading.count_down();
            release.wait();
        }
        return presentation::read_whole(file);
    }};
    presentation::file_source() = &source;
    std::thread first([] { backgrounds::preload(4, 6117); });
    reading.wait();
    std::thread next([] { backgrounds::preload(4, 6117); });
    std::thread render([] { assert(draw(4).empty()); });
    release.count_down();
    first.join(); next.join(); render.join();
    assert(draw(4).empty() && reads == 1 && hd_texture::missing() == 2);
    presentation::file_source() = nullptr;

    assert(draw(5, 4).empty()); // drifting sky keeps original wrapped strips
    assert(draw(6).empty());    // manifest size mismatch
    backgrounds::preload(7, 6117);
    assert(draw(7, 2).size() == 320 * 240 * 4); // pitched sky uses ROM pixels
    assert(draw(9).empty());    // unreadable declared alpha
    assert(hd_texture::missing() == 6);
    assert(draw(1) == clean && draw(6067) == clean);

    // A programming error still propagates and leaves the loading flag clear.
    const presentation::FileSource unexpected{[](const fs::path&) -> std::optional<std::vector<unsigned char>> {
        throw std::logic_error("test reader");
    }};
    presentation::file_source() = &unexpected;
    try {
        backgrounds::preload(10, 6117);
        assert(false);
    } catch (const std::logic_error& error) {
        assert(std::string(error.what()) == "test reader");
    }
    presentation::file_source() = nullptr;
    assert(draw(10) == clean && hd_texture::missing() == 6);
}
