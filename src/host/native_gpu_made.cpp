// Whether Plume really made a texture or framebuffer: a failed allocation only prints and leaves
// the native handle empty. In a file of its own for the platform headers' macros (as post_filter.cpp).
#include "native_gpu.hpp"
#include "plume_vulkan.h"
#ifdef __APPLE__
#include "plume_metal.h"
#endif
#ifdef _WIN32
#include "plume_d3d12.h"
#endif

namespace srw64::gpu {
bool made(plume::RenderShaderFormat format, const plume::RenderTexture& texture) {
#ifdef __APPLE__
    if (format == plume::RenderShaderFormat::METAL) return static_cast<const plume::MetalTexture&>(texture).mtl != nullptr;
#endif
#ifdef _WIN32
    if (format == plume::RenderShaderFormat::DXIL) return static_cast<const plume::D3D12Texture&>(texture).d3d != nullptr;
#endif
    if (format != plume::RenderShaderFormat::SPIRV) return true;
    const auto& vulkan = static_cast<const plume::VulkanTexture&>(texture);
    return vulkan.vk != VK_NULL_HANDLE && vulkan.imageView != VK_NULL_HANDLE;
}

bool made(plume::RenderShaderFormat format, const plume::RenderTextureView& view) {
#ifdef __APPLE__
    if (format == plume::RenderShaderFormat::METAL) return static_cast<const plume::MetalTextureView&>(view).texture != nullptr;
#endif
    // A D3D12 view only describes one.
    return format != plume::RenderShaderFormat::SPIRV || static_cast<const plume::VulkanTextureView&>(view).vk != VK_NULL_HANDLE;
}

bool made(plume::RenderShaderFormat format, const plume::RenderFramebuffer& framebuffer) {
    if (format != plume::RenderShaderFormat::SPIRV) return true;   // the others hold only the textures
    const auto& vulkan = static_cast<const plume::VulkanFramebuffer&>(framebuffer);
    return vulkan.renderPass != VK_NULL_HANDLE && vulkan.vk != VK_NULL_HANDLE;
}
}
