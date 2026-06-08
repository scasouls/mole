#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <vector>
#include <cstdint>

// Manages an offscreen Vulkan framebuffer for rendering 3D models to a texture.
// The output can be displayed in ImGui via ImGui_ImplVulkan_AddTexture().
class OffscreenRenderer
{
public:
    OffscreenRenderer()  = default;
    ~OffscreenRenderer() = default;

    OffscreenRenderer(const OffscreenRenderer&) = delete;
    OffscreenRenderer& operator=(const OffscreenRenderer&) = delete;

    // Initialize with Vulkan device and physical device.
    void Init(vk::raii::Device&        device,
              vk::raii::PhysicalDevice& physicalDevice,
              vk::raii::CommandPool&    commandPool,
              vk::raii::Queue&          graphicsQueue);

    // Resize the offscreen framebuffer. Returns ImGui texture ID.
    void* Resize(int width, int height);

    // Get the current ImGui texture ID (nullptr if not initialized).
    void* GetTextureID() const { return m_textureID; }

    // Get the current framebuffer dimensions.
    int GetWidth()  const { return m_width; }
    int GetHeight() const { return m_height; }

    // Begin rendering to the offscreen framebuffer.
    // Call this before recording draw commands.
    void BeginRender(vk::raii::CommandBuffer& cmd);

    // End rendering and transition the image to shader-read layout.
    void EndRender(vk::raii::CommandBuffer& cmd);

    // Read back pixels from the color attachment (RGBA, 4 bytes per pixel).
    // Transitions image layout for copy, then back to shader-read.
    std::vector<unsigned char> ReadBackPixels();

    // Shutdown — release all resources.
    void Shutdown();

private:
    void CreateResources(int width, int height);
    void DestroyResources();

    vk::raii::Device*        m_device         = nullptr;
    vk::raii::PhysicalDevice* m_physicalDevice = nullptr;
    vk::raii::CommandPool*    m_commandPool    = nullptr;
    vk::raii::Queue*          m_graphicsQueue  = nullptr;

    int m_width  = 0;
    int m_height = 0;

    // Color attachment.
    vk::raii::Image       m_colorImage   = nullptr;
    vk::raii::DeviceMemory m_colorMemory  = nullptr;
    vk::raii::ImageView   m_colorView    = nullptr;

    // Depth attachment.
    vk::raii::Image       m_depthImage   = nullptr;
    vk::raii::DeviceMemory m_depthMemory  = nullptr;
    vk::raii::ImageView   m_depthView    = nullptr;

    // Sampler for ImGui texture.
    vk::raii::Sampler     m_sampler      = nullptr;

    // ImGui texture ID.
    void* m_textureID = nullptr;

    uint32_t FindMemoryType(uint32_t typeFilter,
                            vk::MemoryPropertyFlags properties);
};