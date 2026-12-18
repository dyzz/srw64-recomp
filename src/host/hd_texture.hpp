#pragma once
// HD pictures as the Switch's NRO carries them (tools/release/switch/prepare-hd): beside
// each picture of the HD pack, <stem>.mwtex holds it premultiplied, with its mip chain, in a
// GPU-compressed format (BC7; the Switch's driver decodes ASTC on the CPU), zstd-packed. The GL
// renderer uploads the levels as they are (native_gl.cpp); a quarter of RGBA8's memory, and no
// JPEG to decode. A released pack holds them all in hd/art.pack (tools/release/switch/pack_hd.py).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace srw64::hd_texture {
struct Compressed {
    uint32_t format = 0;          // the GL internal format (GL_COMPRESSED_RGBA_ASTC_4x4_KHR, ...; GL_R8 for indices, GL_RGBA8 for pixel art)
    uint32_t width = 0, height = 0, levels = 0;
    std::shared_ptr<const std::vector<uint8_t>> data;   // level 0 first, each level's blocks in a row
};
// The prepared copy of `picture` (its .mwtex), when there is one and this build reads them.
bool load(const std::filesystem::path& picture, Compressed& out);
// Whether `picture` or its prepared copy is there (always, on the Switch: see hd_texture.cpp).
bool exists(const std::filesystem::path& picture);
// exists(), for a picture the pack's own lists name: one that is not there is counted and
// logged (SRW64_HD_MISSING), and the caller leaves it out, so the game's own picture shows in
// its place. An unpacked HD pack can lose files (issue #42 lacked art/unit-extras), and
// the renderer's thread has nobody to catch an exception: the game closed before the title.
// `alpha`: the transparency beside a JPEG (compress_hd.py), when the list names one; without
// it the picture would draw as an opaque box.
bool present(const std::filesystem::path& picture, const std::filesystem::path& alpha = {});
// The same count and log for a layer that found out otherwise: a model or a map left out
// because a file of it could not be read (`what` says which).
void left_out(const std::string& what);
// What present() and left_out() counted in this run.
size_t missing();
// A compressed format's block size in texels (4 x 4 for ASTC 4x4), 0 for an unknown format.
void block_size(uint32_t format, uint32_t& width, uint32_t& height);
// One level's bytes in a compressed format.
size_t level_bytes(uint32_t format, uint32_t width, uint32_t height);
}  // namespace srw64::hd_texture
