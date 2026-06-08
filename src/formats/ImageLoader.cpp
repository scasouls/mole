#include "formats/ImageLoader.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"

#include <cstdio>
#include <cstring>
#include <vector>

// stb_image — define implementation in exactly one translation unit.
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

// ─── ImageData ───────────────────────────────────────────────────────────────

void ImageData::Free()
{
    if (pixels != nullptr)
    {
        stbi_image_free(pixels);
        pixels = nullptr;
    }
}

// ─── ImageLoader ─────────────────────────────────────────────────────────────

void ImageLoader::Init(vk::raii::Device&        device,
                       vk::raii::PhysicalDevice& physicalDevice,
                       vk::raii::CommandPool&    commandPool,
                       vk::raii::Queue&          graphicsQueue)
{
    m_device         = &device;
    m_physicalDevice = &physicalDevice;
    m_commandPool    = &commandPool;
    m_graphicsQueue  = &graphicsQueue;

    // Create a shared sampler with linear filtering.
    vk::SamplerCreateInfo samplerInfo{};
    samplerInfo.setMagFilter(vk::Filter::eLinear)
               .setMinFilter(vk::Filter::eLinear)
               .setMipmapMode(vk::SamplerMipmapMode::eLinear)
               .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
               .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
               .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
               .setMaxLod(1.0f);

    m_sampler = vk::raii::Sampler(*m_device, samplerInfo);
}

ImageData ImageLoader::LoadImage(const std::filesystem::path& path,
                                  int desiredChannels)
{
    ImageData img;
    img.pixels = stbi_load(path.string().c_str(),
                           &img.width, &img.height, &img.channels,
                           desiredChannels);
    img.channels = desiredChannels;

    return img;
}

bool ImageLoader::SavePNG(const std::filesystem::path& path,
                           int width, int height,
                           const unsigned char* pixels)
{
    return stbi_write_png(path.string().c_str(),
                          width, height, 4,
                          pixels, width * 4) != 0;
}

void* ImageLoader::CreateTexture(const unsigned char* pixels,
                                  int width, int height)
{
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        return nullptr;
    }

    vk::DeviceSize imageSize = static_cast<vk::DeviceSize>(width) * height * 4;

    // ── Staging buffer ─────────────────────────────────────────────────────
    vk::BufferCreateInfo stagingInfo{};
    stagingInfo.setSize(imageSize)
               .setUsage(vk::BufferUsageFlagBits::eTransferSrc);

    vk::raii::Buffer stagingBuffer(*m_device, stagingInfo);

    vk::MemoryRequirements stagingMemReq = stagingBuffer.getMemoryRequirements();

    vk::MemoryAllocateInfo stagingAllocInfo{};
    stagingAllocInfo.setAllocationSize(stagingMemReq.size)
                    .setMemoryTypeIndex(
                        FindMemoryType(stagingMemReq.memoryTypeBits,
                                       vk::MemoryPropertyFlagBits::eHostVisible |
                                       vk::MemoryPropertyFlagBits::eHostCoherent));

    vk::raii::DeviceMemory stagingMemory(*m_device, stagingAllocInfo);
    stagingBuffer.bindMemory(*stagingMemory, 0);

    void* mapped = stagingMemory.mapMemory(0, imageSize);
    std::memcpy(mapped, pixels, static_cast<size_t>(imageSize));
    stagingMemory.unmapMemory();

    // ── VkImage ────────────────────────────────────────────────────────────
    vk::ImageCreateInfo imageInfo{};
    imageInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eR8G8B8A8Unorm)
             .setExtent(vk::Extent3D(static_cast<uint32_t>(width),
                                     static_cast<uint32_t>(height), 1))
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eTransferDst |
                       vk::ImageUsageFlagBits::eSampled)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    vk::raii::Image image(*m_device, imageInfo);

    vk::MemoryRequirements imageMemReq = image.getMemoryRequirements();

    vk::MemoryAllocateInfo imageAllocInfo{};
    imageAllocInfo.setAllocationSize(imageMemReq.size)
                  .setMemoryTypeIndex(
                      FindMemoryType(imageMemReq.memoryTypeBits,
                                     vk::MemoryPropertyFlagBits::eDeviceLocal));

    vk::raii::DeviceMemory imageMemory(*m_device, imageAllocInfo);
    image.bindMemory(*imageMemory, 0);

    // ── Record and submit copy + layout transition ─────────────────────────
    vk::CommandBufferAllocateInfo cmdAllocInfo{};
    cmdAllocInfo.setCommandPool(*m_commandPool)
                .setLevel(vk::CommandBufferLevel::ePrimary)
                .setCommandBufferCount(1);

    auto cmdBuffers = m_device->allocateCommandBuffers(cmdAllocInfo);
    vk::raii::CommandBuffer& cmd = cmdBuffers[0];

    cmd.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    // Transition: UNDEFINED → TRANSFER_DST_OPTIMAL
    vk::ImageMemoryBarrier barrier1{};
    barrier1.setOldLayout(vk::ImageLayout::eUndefined)
            .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
            .setSrcAccessMask(vk::AccessFlagBits::eNone)
            .setDstAccessMask(vk::AccessFlagBits::eTransferWrite)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*image)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                        vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier1);

    // Copy buffer → image
    vk::BufferImageCopy region{};
    region.setImageSubresource(vk::ImageSubresourceLayers(
               vk::ImageAspectFlagBits::eColor, 0, 0, 1))
          .setImageExtent(vk::Extent3D(
              static_cast<uint32_t>(width),
              static_cast<uint32_t>(height), 1));

    cmd.copyBufferToImage(*stagingBuffer, *image,
                          vk::ImageLayout::eTransferDstOptimal, region);

    // Transition: TRANSFER_DST_OPTIMAL → SHADER_READ_ONLY_OPTIMAL
    vk::ImageMemoryBarrier barrier2{};
    barrier2.setOldLayout(vk::ImageLayout::eTransferDstOptimal)
            .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setSrcAccessMask(vk::AccessFlagBits::eTransferWrite)
            .setDstAccessMask(vk::AccessFlagBits::eShaderRead)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*image)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, barrier2);

    cmd.end();

    // Submit and wait.
    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);

    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    // ── ImageView ──────────────────────────────────────────────────────────
    vk::ImageViewCreateInfo viewInfo{};
    viewInfo.setImage(*image)
            .setViewType(vk::ImageViewType::e2D)
            .setFormat(vk::Format::eR8G8B8A8Unorm)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    vk::raii::ImageView imageView(*m_device, viewInfo);

    // ── ImGui texture ──────────────────────────────────────────────────────
    VkDescriptorSet descSet = ImGui_ImplVulkan_AddTexture(
        *m_sampler, *imageView,
        static_cast<VkImageLayout>(vk::ImageLayout::eShaderReadOnlyOptimal));

    // Store resources for later cleanup.
    m_textures.push_back(TextureResource{
        std::move(image),
        std::move(imageMemory),
        std::move(imageView)
    });

    // ImTextureID is uint64_t; VkDescriptorSet is a pointer.
    return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(descSet));
}

void ImageLoader::DestroyTexture(void* textureID)
{
    // For now, all textures are bulk-destroyed in Shutdown().
    // Per-texture cleanup would require tracking the mapping.
    (void)textureID;
}

void ImageLoader::Shutdown()
{
    m_textures.clear();
    m_sampler = nullptr;
}

uint32_t ImageLoader::FindMemoryType(uint32_t typeFilter,
                                      vk::MemoryPropertyFlags properties)
{
    auto memProps = m_physicalDevice->getMemoryProperties();

    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
    {
        if ((typeFilter & (1 << i)) &&
            (memProps.memoryTypes[i].propertyFlags & properties) == properties)
        {
            return i;
        }
    }

    std::fprintf(stderr, "Failed to find suitable memory type.\n");

    return 0;
}