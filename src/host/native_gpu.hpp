#pragma once
// The host-drawn HD layers on any Plume backend: Metal, Vulkan or D3D12
// (docs/design/three-platform-port.md, X1). Shaders are HLSL in src/host/shaders
// (bindings in NativeGpu.hlsli), embedded at build time by cmake/NativeGpu.cmake.
//
// Everything here runs on RT64's workload thread, inside the native mesh hook, and
// relies on RT64 waiting for each workload's GPU work before recording the next
// (rt64_workload_queue.cpp): data and uploads recorded for one workload are done
// before a later workload runs.
#ifdef SRW64_GL_ONLY
#include "native_gpu_cpu.hpp"
#else
#include "plume_render_interface.h"
#include "rhi/rt64_render_hooks.h"
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <tuple>
#include <variant>
#include <vector>

namespace srw64::gpu {
enum class Blend : uint8_t {
    opaque,         // overwrite
    premultiplied,  // ONE, ONE_MINUS_SRC_ALPHA
    straight,       // SRC_ALPHA, ONE_MINUS_SRC_ALPHA; alpha ONE, ONE_MINUS_SRC_ALPHA
};

struct State {
    Blend blend = Blend::opaque;
    bool depth_test = false, depth_write = false;  // the test compares LESS_EQUAL
    plume::RenderCullMode cull = plume::RenderCullMode::NONE;
    bool counter_clockwise = false;                 // front faces
    plume::RenderPrimitiveTopology topology = plume::RenderPrimitiveTopology::TRIANGLE_STRIP;
    auto operator<=>(const State&) const = default;
};

struct Sampler {
    bool linear = true, mipmaps = false;
    bool repeat_u = false, repeat_v = false;  // otherwise clamped
    bool slanted = false;                     // grounds seen at a low angle: anisotropic
};

// A draw's resolution as the HD layers' shaders take it (NativeFrame in NativeGpu.hlsli):
// the call's N64 frame (320 x 240), then the width of the picture RT64 draws into, in
// the same pixels (384 at 16:10, game_frame.hpp), and where the frame's x = 0 falls
// in it: the original's rectangles stay centred (RT64's rect aspect ADJUST).
inline void frame_resolution(const RT64::NativeMeshDraw& call, float out[4]) {
    out[0] = float(call.fbWidth); out[1] = float(call.fbHeight);
    const float picture = call.viewport.height > 0 ? call.viewport.width * call.fbHeight / call.viewport.height : out[0];
    out[2] = picture; out[3] = (picture - out[0]) / 2;
}

// Called from the render hooks' init and deinit.
void init(plume::RenderInterface* rhi, plume::RenderDevice* device);
void shutdown();
bool ready();

// Stores one draw's constants in the shared ring and returns the index of its first
// float4, for NativeParams.data (0 without a device). At most kMaxDrawData float4s.
inline constexpr uint32_t kMaxDrawData = 1u << 14;
uint32_t push_data(const void* data, size_t bytes);

// A box-filtered RGBA8 mip chain from level 0 (odd edges clamp), for Texture.
std::vector<std::vector<uint8_t>> rgba_mips(std::vector<uint8_t> level0, uint32_t width, uint32_t height);

// Keeps a GPU object alive until the work recorded with it has finished.
void retire(std::shared_ptr<void> object);
// With the GPU idle (graphics.cpp's background trim): what was retired goes now.
void flush_retired();
// Render thread, every two seconds while anything native draws and before that draw is
// recorded: what a layer has not used for a while goes, whichever layer is drawing now.
// `release` takes the layer's own locks.
void on_idle_check(void (*release)());
// Pictures not drawn for this long may go. A large one (a battle's sky, a whole HD page) goes
// then; small ones only beyond the budget, the longest unused first, since each is decoded
// again when it returns.
inline constexpr auto kIdle = std::chrono::seconds(20);
inline constexpr uint64_t kLargePicture = 8u << 20, kSmallPictures = 64u << 20;
// Bytes the layers' Textures and Buffers hold, for the debug status.
struct Held { uint64_t textures = 0, buffers = 0; };
Held held();

// A texture in shader-read layout, filled on first use from CPU levels.
class Texture {
public:
    // RGBA8_UNORM (4 bytes per pixel) or R8_UINT (1); levels[0] is width x height,
    // each further level half the size (at least 1), rows tightly packed.
    Texture(uint32_t width, uint32_t height, plume::RenderFormat format, std::vector<std::vector<uint8_t>> levels);
    ~Texture();
    // Records the upload the first time; false without a device.
    bool upload(plume::RenderCommandList* list);
    plume::RenderTexture* get() const { return texture.get(); }
    uint64_t bytes() const { return bytes_; }   // on the GPU, mips included
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    // The top level's pixels while not uploaded (the GL renderer never uploads: native_quads.hpp).
    const std::vector<uint8_t>* pixels() const { return texture || levels.empty() ? nullptr : &levels[0]; }
private:
    uint32_t width_, height_;
    plume::RenderFormat format;
    std::vector<std::vector<uint8_t>> levels;
    uint64_t bytes_ = 0;
    std::unique_ptr<plume::RenderTexture> texture;
};

// A texture and the view shaders read it through (one of a Tile's).
struct View {
    const plume::RenderTexture* texture = nullptr;
    const plume::RenderTextureView* view = nullptr;
};

// False where Plume's allocation failed: it returns an object without its native handle
// (native_gpu_made.cpp). `format` tells the backend.
bool made(plume::RenderShaderFormat format, const plume::RenderTexture& texture);
bool made(plume::RenderShaderFormat format, const plume::RenderTextureView& view);
bool made(plume::RenderShaderFormat format, const plume::RenderFramebuffer& framebuffer);

// A one-sample colour and depth target of the host's own, drawn before RT64's scene pass opens
// (NativeMeshPrepare) and read in it.
class Tile {
public:
    static constexpr plume::RenderFormat kColour = plume::RenderFormat::R8G8B8A8_UNORM, kDepth = plume::RenderFormat::D32_FLOAT;
    Tile(uint32_t width, uint32_t height);   // throws where it cannot be made
    ~Tile();
    // Binds it, cleared to nothing (0) and the far depth (1).
    void begin(plume::RenderCommandList* list);
    // Ends its pass: shaders may read it.
    void end(plume::RenderCommandList* list);
    plume::RenderFramebuffer* framebuffer() const;
    View colour() const;
    View depth() const;
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
private:
    struct Parts;
    uint32_t width_, height_;
    std::shared_ptr<Parts> parts;
};

// Immutable shader-readable data (StructuredBuffer<uint>), such as mesh vertices and
// indices. Needs gpu::init.
class Buffer {
public:
    explicit Buffer(const std::vector<uint8_t>& bytes);
    ~Buffer();
    plume::RenderBuffer* get() const { return buffer.get(); }
    uint64_t size() const { return size_; }
private:
    uint64_t size_;
    std::unique_ptr<plume::RenderBuffer> buffer;
};

// A program's own resources in set 1 (space1), one binding each, in this order.
struct Slot {
    enum Kind : uint8_t { texture, buffer, sampler } kind = texture;
    Sampler filter{};  // for samplers (immutable)
};
using Resource = std::variant<Texture*, Buffer*, View>;

// One shader pair with its own resources. Pipelines are made per RT64 target and State.
class Program {
public:
    Program(const char* name, std::vector<Slot> slots);
    // Textures t0.. then immutable samplers.
    Program(const char* name, uint32_t textures, std::vector<Sampler> samplers);
    ~Program();
    // A descriptor set with the textures and buffers, in slot order (textures uploaded).
    std::unique_ptr<plume::RenderDescriptorSet> bind(std::initializer_list<Resource> resources) const;
    std::unique_ptr<plume::RenderDescriptorSet> bind_textures(std::span<Texture* const> textures) const;
    // Sets pipeline, descriptors, push constants, viewport and scissor for a draw on
    // RT64's scene target; issue the draw call after. False if the target is unusable.
    bool begin(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer, const RT64::NativeMeshDraw& call,
               const State& state, plume::RenderDescriptorSet* textures, uint32_t data, uint32_t flags = 0) const;
private:
    struct Shaders;
    const char* name;
    std::vector<Slot> slots;
    std::vector<std::unique_ptr<plume::RenderSampler>> samplers;
    std::unique_ptr<Shaders> shaders;
    plume::RenderDescriptorSetDesc texture_set_desc{};
    std::vector<plume::RenderDescriptorRange> texture_ranges;
    std::vector<const plume::RenderSampler*> sampler_pointers;
    std::unique_ptr<plume::RenderPipelineLayout> layout;
    using Key = std::tuple<plume::RenderFormat, plume::RenderFormat, plume::RenderSampleCounts, State>;
    mutable std::map<Key, std::unique_ptr<plume::RenderPipeline>> pipelines;
    mutable std::mutex pipelines_mutex;   // RT64 also draws the 1x picture for the RDRAM, on another thread
    void create() const;
};
}
#endif  // SRW64_GL_ONLY
