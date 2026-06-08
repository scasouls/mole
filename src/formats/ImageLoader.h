#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <cstdint>

struct ImageData
{
    unsigned char* pixels = nullptr;
    int            width  = 0;
    int            height = 0;
    int            channels = 0;

    void Free();
};

// Loads images with stb_image and creates Vulkan textures for ImGui.
class ImageLoader
{
public:
    ImageLoader()  = default;
    ~ImageLoader() = default;

    ImageLoader(const ImageLoader&) = delete;
    ImageLoader& operator=(const ImageLoader&) = delete;

    // Initialize with Vulkan device + command pool for texture uploads.
    void Init(vk::raii::Device&        device,
              vk::raii::PhysicalDevice& physicalDevice,
              vk::raii::CommandPool&    commandPool,
              vk::raii::Queue&          graphicsQueue);

    // Load image from disk (returns nullptr pixels on failure).
    static ImageData LoadImage(const std::filesystem::path& path,
                               int desiredChannels = 4);

    // Save RGBA pixel data to PNG file. Returns true on success.
    static bool SavePNG(const std::filesystem::path& path,
                        int width, int height,
                        const unsigned char* pixels);

    // Create a Vulkan texture from raw pixel data and return ImGui texture ID.
    // Returns nullptr on failure.
    void* CreateTexture(const unsigned char* pixels,
                        int width, int height);

    // Destroy a previously created texture.
    void DestroyTexture(void* textureID);

    // Shutdown — destroy all textures and release Vulkan resources.
    void Shutdown();

private:
    vk::raii::Device*        m_device         = nullptr;
    vk::raii::PhysicalDevice* m_physicalDevice = nullptr;
    vk::raii::CommandPool*    m_commandPool    = nullptr;
    vk::raii::Queue*          m_graphicsQueue  = nullptr;

    // Shared sampler for all thumbnail textures.
    vk::raii::Sampler       m_sampler        = nullptr;

    // Per-texture resources (tracked for cleanup).
    struct TextureResource
    {
        vk::raii::Image       image       = nullptr;
        vk::raii::DeviceMemory memory     = nullptr;
        vk::raii::ImageView   imageView   = nullptr;
    };

    // Map from ImGui texture ID to resources.
    std::vector<TextureResource> m_textures;

    uint32_t FindMemoryType(uint32_t typeFilter,
                            vk::MemoryPropertyFlags properties);
};