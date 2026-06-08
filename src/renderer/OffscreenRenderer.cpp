#include "renderer/OffscreenRenderer.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"

#include <cstdio>
#include <cstring>

void OffscreenRenderer::Init(vk::raii::Device&        device,
                              vk::raii::PhysicalDevice& physicalDevice,
                              vk::raii::CommandPool&    commandPool,
                              vk::raii::Queue&          graphicsQueue)
{
    m_device         = &device;
    m_physicalDevice = &physicalDevice;
    m_commandPool    = &commandPool;
    m_graphicsQueue  = &graphicsQueue;

    // Create sampler for ImGui texture.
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

void* OffscreenRenderer::Resize(int width, int height)
{
    if (width == m_width && height == m_height && m_textureID != nullptr)
    {
        return m_textureID;
    }

    if (width <= 0 || height <= 0)
    {
        return nullptr;
    }

    // Wait for device idle before destroying resources.
    m_device->waitIdle();

    DestroyResources();

    m_width  = width;
    m_height = height;

    CreateResources(width, height);

    return m_textureID;
}

void OffscreenRenderer::CreateResources(int width, int height)
{
    vk::Extent3D extent(static_cast<uint32_t>(width),
                        static_cast<uint32_t>(height), 1);

    // ── Color image ────────────────────────────────────────────────────────
    vk::ImageCreateInfo colorInfo{};
    colorInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eR8G8B8A8Unorm)
             .setExtent(extent)
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eColorAttachment |
                       vk::ImageUsageFlagBits::eSampled)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    m_colorImage = vk::raii::Image(*m_device, colorInfo);

    vk::MemoryRequirements colorMemReq = m_colorImage.getMemoryRequirements();
    vk::MemoryAllocateInfo colorAllocInfo{};
    colorAllocInfo.setAllocationSize(colorMemReq.size)
                  .setMemoryTypeIndex(
                      FindMemoryType(colorMemReq.memoryTypeBits,
                                     vk::MemoryPropertyFlagBits::eDeviceLocal));

    m_colorMemory = vk::raii::DeviceMemory(*m_device, colorAllocInfo);
    m_colorImage.bindMemory(*m_colorMemory, 0);

    vk::ImageViewCreateInfo colorViewInfo{};
    colorViewInfo.setImage(*m_colorImage)
                 .setViewType(vk::ImageViewType::e2D)
                 .setFormat(vk::Format::eR8G8B8A8Unorm)
                 .setSubresourceRange(vk::ImageSubresourceRange(
                     vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    m_colorView = vk::raii::ImageView(*m_device, colorViewInfo);

    // ── Depth image ────────────────────────────────────────────────────────
    vk::ImageCreateInfo depthInfo{};
    depthInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eD32Sfloat)
             .setExtent(extent)
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eDepthStencilAttachment)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    m_depthImage = vk::raii::Image(*m_device, depthInfo);

    vk::MemoryRequirements depthMemReq = m_depthImage.getMemoryRequirements();
    vk::MemoryAllocateInfo depthAllocInfo{};
    depthAllocInfo.setAllocationSize(depthMemReq.size)
                  .setMemoryTypeIndex(
                      FindMemoryType(depthMemReq.memoryTypeBits,
                                     vk::MemoryPropertyFlagBits::eDeviceLocal));

    m_depthMemory = vk::raii::DeviceMemory(*m_device, depthAllocInfo);
    m_depthImage.bindMemory(*m_depthMemory, 0);

    vk::ImageViewCreateInfo depthViewInfo{};
    depthViewInfo.setImage(*m_depthImage)
                 .setViewType(vk::ImageViewType::e2D)
                 .setFormat(vk::Format::eD32Sfloat)
                 .setSubresourceRange(vk::ImageSubresourceRange(
                     vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1));

    m_depthView = vk::raii::ImageView(*m_device, depthViewInfo);

    // ── ImGui texture ──────────────────────────────────────────────────────
    m_textureID = static_cast<void*>(
        ImGui_ImplVulkan_AddTexture(
            *m_sampler, *m_colorView,
            static_cast<VkImageLayout>(vk::ImageLayout::eShaderReadOnlyOptimal)));
}

void OffscreenRenderer::DestroyResources()
{
    // Remove ImGui texture descriptor before destroying the image view.
    if (m_textureID != nullptr)
    {
        ImGui_ImplVulkan_RemoveTexture(static_cast<VkDescriptorSet>(m_textureID));
        m_textureID = nullptr;
    }

    m_colorView   = nullptr;
    m_colorMemory = nullptr;
    m_colorImage  = nullptr;
    m_depthView   = nullptr;
    m_depthMemory = nullptr;
    m_depthImage  = nullptr;

    m_width     = 0;
    m_height    = 0;
}

void OffscreenRenderer::BeginRender(vk::raii::CommandBuffer& cmd)
{
    if (m_width <= 0 || m_height <= 0)
    {
        return;
    }

    // Transition color image: SHADER_READ → COLOR_ATTACHMENT_OPTIMAL
    vk::ImageMemoryBarrier barrier{};
    barrier.setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
           .setNewLayout(vk::ImageLayout::eColorAttachmentOptimal)
           .setSrcAccessMask(vk::AccessFlagBits::eShaderRead)
           .setDstAccessMask(vk::AccessFlagBits::eColorAttachmentWrite)
           .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
           .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
           .setImage(*m_colorImage)
           .setSubresourceRange(vk::ImageSubresourceRange(
               vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eFragmentShader,
                        vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        {}, {}, {}, barrier);

    // Begin dynamic rendering.
    vk::RenderingAttachmentInfo colorAttachment{};
    colorAttachment.setImageView(*m_colorView)
                   .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
                   .setLoadOp(vk::AttachmentLoadOp::eClear)
                   .setStoreOp(vk::AttachmentStoreOp::eStore)
                   .setClearValue(vk::ClearColorValue(0.18f, 0.18f, 0.2f, 1.0f));

    vk::RenderingAttachmentInfo depthAttachment{};
    depthAttachment.setImageView(*m_depthView)
                   .setImageLayout(vk::ImageLayout::eDepthStencilAttachmentOptimal)
                   .setLoadOp(vk::AttachmentLoadOp::eClear)
                   .setStoreOp(vk::AttachmentStoreOp::eDontCare)
                   .setClearValue(vk::ClearDepthStencilValue(1.0f, 0));

    vk::RenderingInfo renderInfo{};
    renderInfo.setRenderArea(vk::Rect2D({0, 0},
              {static_cast<uint32_t>(m_width),
               static_cast<uint32_t>(m_height)}))
              .setLayerCount(1)
              .setColorAttachments(colorAttachment)
              .setPDepthAttachment(&depthAttachment);

    cmd.beginRendering(renderInfo);
}

void OffscreenRenderer::EndRender(vk::raii::CommandBuffer& cmd)
{
    if (m_width <= 0 || m_height <= 0)
    {
        return;
    }

    cmd.endRendering();

    // Transition color image: COLOR_ATTACHMENT_OPTIMAL → SHADER_READ_ONLY_OPTIMAL
    vk::ImageMemoryBarrier barrier{};
    barrier.setOldLayout(vk::ImageLayout::eColorAttachmentOptimal)
           .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
           .setSrcAccessMask(vk::AccessFlagBits::eColorAttachmentWrite)
           .setDstAccessMask(vk::AccessFlagBits::eShaderRead)
           .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
           .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
           .setImage(*m_colorImage)
           .setSubresourceRange(vk::ImageSubresourceRange(
               vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, barrier);
}

std::vector<unsigned char> OffscreenRenderer::ReadBackPixels()
{
    std::vector<unsigned char> pixels;
    if (m_width <= 0 || m_height <= 0)
    {
        return pixels;
    }

    vk::DeviceSize imageSize = static_cast<vk::DeviceSize>(m_width) * m_height * 4;

    // Staging buffer for readback.
    vk::BufferCreateInfo stagingInfo{};
    stagingInfo.setSize(imageSize)
               .setUsage(vk::BufferUsageFlagBits::eTransferDst);

    vk::raii::Buffer stagingBuf(*m_device, stagingInfo);
    vk::MemoryRequirements memReq = stagingBuf.getMemoryRequirements();

    vk::MemoryAllocateInfo allocInfo{};
    allocInfo.setAllocationSize(memReq.size)
             .setMemoryTypeIndex(
                 FindMemoryType(memReq.memoryTypeBits,
                                vk::MemoryPropertyFlagBits::eHostVisible |
                                vk::MemoryPropertyFlagBits::eHostCoherent));

    vk::raii::DeviceMemory stagingMem(*m_device, allocInfo);
    stagingBuf.bindMemory(*stagingMem, 0);

    // Record copy command.
    vk::CommandBufferAllocateInfo cmdAlloc{};
    cmdAlloc.setCommandPool(*m_commandPool)
            .setLevel(vk::CommandBufferLevel::ePrimary)
            .setCommandBufferCount(1);

    auto cmds = m_device->allocateCommandBuffers(cmdAlloc);
    vk::raii::CommandBuffer& cmd = cmds[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    // SHADER_READ_ONLY → TRANSFER_SRC
    vk::ImageMemoryBarrier barrier1{};
    barrier1.setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
            .setSrcAccessMask(vk::AccessFlagBits::eShaderRead)
            .setDstAccessMask(vk::AccessFlagBits::eTransferRead)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*m_colorImage)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eFragmentShader,
                        vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier1);

    vk::BufferImageCopy copyRegion{};
    copyRegion.setImageSubresource(vk::ImageSubresourceLayers(
                  vk::ImageAspectFlagBits::eColor, 0, 0, 1))
              .setImageExtent(vk::Extent3D(
                  static_cast<uint32_t>(m_width),
                  static_cast<uint32_t>(m_height), 1));

    cmd.copyImageToBuffer(*m_colorImage,
                          vk::ImageLayout::eTransferSrcOptimal,
                          *stagingBuf, copyRegion);

    // TRANSFER_SRC → SHADER_READ_ONLY
    vk::ImageMemoryBarrier barrier2{};
    barrier2.setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
            .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setSrcAccessMask(vk::AccessFlagBits::eTransferRead)
            .setDstAccessMask(vk::AccessFlagBits::eShaderRead)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*m_colorImage)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, barrier2);

    cmd.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);
    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    // Map and copy pixels.
    void* mapped = stagingMem.mapMemory(0, imageSize);
    pixels.resize(static_cast<size_t>(imageSize));
    std::memcpy(pixels.data(), mapped, static_cast<size_t>(imageSize));
    stagingMem.unmapMemory();

    return pixels;
}

void OffscreenRenderer::Shutdown()
{
    m_device->waitIdle();
    DestroyResources();
    m_sampler = nullptr;
}

uint32_t OffscreenRenderer::FindMemoryType(uint32_t typeFilter,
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