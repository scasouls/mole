#include "renderer/ModelRenderer.h"

#include <stb_image.h>

#include <array>
#include <unordered_map>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

// ─── OrbitCamera ─────────────────────────────────────────────────────────────

glm::mat4 OrbitCamera::GetViewMatrix() const
{
    return glm::lookAt(GetPosition(), target, glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::vec3 OrbitCamera::GetPosition() const
{
    float cosElev = std::cos(elevation);
    return target + glm::vec3(
        distance * cosElev * std::sin(azimuth),
        distance * std::sin(elevation),
        distance * cosElev * std::cos(azimuth));
}

// ─── ModelRenderer ───────────────────────────────────────────────────────────

void ModelRenderer::Init(vk::raii::Device&        device,
                          vk::raii::PhysicalDevice& physicalDevice,
                          vk::raii::CommandPool&    commandPool,
                          vk::raii::Queue&          graphicsQueue)
{
    m_device         = &device;
    m_physicalDevice = &physicalDevice;
    m_commandPool    = &commandPool;
    m_graphicsQueue  = &graphicsQueue;

    // Shared sampler for model textures.
    vk::SamplerCreateInfo samplerInfo{};
    samplerInfo.setMagFilter(vk::Filter::eLinear)
               .setMinFilter(vk::Filter::eLinear)
               .setMipmapMode(vk::SamplerMipmapMode::eLinear)
               .setAddressModeU(vk::SamplerAddressMode::eRepeat)
               .setAddressModeV(vk::SamplerAddressMode::eRepeat)
               .setAddressModeW(vk::SamplerAddressMode::eRepeat)
               .setMaxLod(16.0f)
               .setMaxAnisotropy(8.0f);

    m_texSampler = vk::raii::Sampler(*m_device, samplerInfo);
}

bool ModelRenderer::LoadModel(const std::filesystem::path& path)
{
    Model model = ModelLoader::Load(path);
    if (model.meshes.empty())
    {
        return false;
    }

    // Center camera on model.
    glm::vec3 center;
    model.bounds.GetCenter(&center.x);
    m_camera.target   = center;
    m_camera.distance = model.bounds.GetRadius() * 2.5f;

    if (m_camera.distance < 0.1f)
    {
        m_camera.distance = 1.0f;
    }

    m_device->waitIdle();

    // Cleanup previous state.
    Shutdown();

    // Merge all meshes and build draw regions.
    std::vector<Vertex>   allVertices;
    std::vector<uint32_t> allIndices;
    uint32_t vertexOffset = 0;
    uint32_t indexOffset  = 0;

    // Map texture path → index in m_textures.
    std::unordered_map<std::string, int> texMap;
    // Map embedded texture index → index in m_textures.
    std::unordered_map<int, int> embTexMap;

    for (auto& mesh : model.meshes)
    {
        for (auto& idx : mesh.indices)
        {
            allIndices.push_back(idx + vertexOffset);
        }
        allVertices.insert(allVertices.end(),
                           mesh.vertices.begin(), mesh.vertices.end());
        vertexOffset += static_cast<uint32_t>(mesh.vertices.size());

        // Resolve texture index for this mesh.
        int texIdx = -1;
        if (!mesh.diffuseTexPath.empty())
        {
            auto it = texMap.find(mesh.diffuseTexPath);
            if (it != texMap.end())
            {
                texIdx = it->second;
            }
            else
            {
                texIdx = LoadTexture(mesh.diffuseTexPath);
                texMap[mesh.diffuseTexPath] = texIdx;
            }
        }
        else if (mesh.embeddedTexIndex >= 0)
        {
            auto it = embTexMap.find(mesh.embeddedTexIndex);
            if (it != embTexMap.end())
            {
                texIdx = it->second;
            }
            else if (static_cast<size_t>(mesh.embeddedTexIndex) <
                     model.embeddedTextures.size())
            {
                const auto& emb = model.embeddedTextures[mesh.embeddedTexIndex];
                texIdx = LoadTextureFromMemory(emb.data.data(),
                    static_cast<unsigned int>(emb.data.size()),
                    emb.formatHint);
                embTexMap[mesh.embeddedTexIndex] = texIdx;
            }
        }

        DrawRegion region;
        region.indexOffset = indexOffset;
        region.indexCount  = static_cast<uint32_t>(mesh.indices.size());
        region.texIndex    = texIdx;
        m_drawRegions.push_back(region);

        indexOffset += region.indexCount;
    }

    // Create white fallback for meshes without textures.
    CreateWhiteFallback();

    // Assign fallback to meshes with no texture.
    for (auto& region : m_drawRegions)
    {
        if (region.texIndex < 0)
        {
            region.texIndex = m_whiteTexIndex;
        }
    }

    UploadBuffers(allVertices, allIndices);
    CreateUniformBuffer();

    // Descriptor set layout: binding 0 = UBO, binding 1 = texture, binding 2 = sampler.
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};

    bindings[0].setBinding(0)
               .setDescriptorType(vk::DescriptorType::eUniformBuffer)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eVertex |
                              vk::ShaderStageFlagBits::eFragment);

    bindings[1].setBinding(1)
               .setDescriptorType(vk::DescriptorType::eSampledImage)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eFragment);

    bindings[2].setBinding(2)
               .setDescriptorType(vk::DescriptorType::eSampler)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eFragment);

    vk::DescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.setBindings(bindings);

    m_descriptorLayout = vk::raii::DescriptorSetLayout(*m_device, layoutInfo);

    if (!CreatePipeline())
    {
        std::fprintf(stderr, "Failed to create pipeline.\n");
        return false;
    }

    // Descriptor pool — enough for all draw regions.
    uint32_t setCount = static_cast<uint32_t>(m_drawRegions.size());
    std::array<vk::DescriptorPoolSize, 3> poolSizes{};
    poolSizes[0] = { vk::DescriptorType::eUniformBuffer, setCount };
    poolSizes[1] = { vk::DescriptorType::eSampledImage, setCount };
    poolSizes[2] = { vk::DescriptorType::eSampler, setCount };

    vk::DescriptorPoolCreateInfo poolCI{};
    poolCI.setPoolSizes(poolSizes)
          .setMaxSets(setCount);

    m_descriptorPool = vk::raii::DescriptorPool(*m_device, poolCI);

    // Allocate one descriptor set per draw region.
    std::vector<vk::DescriptorSetLayout> layouts(setCount, *m_descriptorLayout);
    vk::DescriptorSetAllocateInfo allocInfo{};
    allocInfo.setDescriptorPool(*m_descriptorPool)
             .setSetLayouts(layouts);

    auto sets = m_device->allocateDescriptorSets(allocInfo);
    m_descriptorSets.clear();
    for (auto& s : sets)
    {
        m_descriptorSets.push_back(std::move(s));
    }

    // Write descriptor sets — one per draw region.
    for (size_t i = 0; i < m_drawRegions.size(); ++i)
    {
        int texIdx = m_drawRegions[i].texIndex;

        vk::DescriptorBufferInfo bufferInfo{};
        bufferInfo.setBuffer(*m_uniformBuffer)
                  .setOffset(0)
                  .setRange(sizeof(UniformData));

        vk::DescriptorImageInfo texImageInfo{};
        texImageInfo.setImageView(*m_textures[texIdx].view)
                    .setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);

        vk::DescriptorImageInfo samplerInfo{};
        samplerInfo.setSampler(*m_texSampler);

        std::array<vk::WriteDescriptorSet, 3> writes{};

        writes[0].setDstSet(*m_descriptorSets[i])
                 .setDstBinding(0)
                 .setDescriptorType(vk::DescriptorType::eUniformBuffer)
                 .setBufferInfo(bufferInfo);

        writes[1].setDstSet(*m_descriptorSets[i])
                 .setDstBinding(1)
                 .setDescriptorType(vk::DescriptorType::eSampledImage)
                 .setImageInfo(texImageInfo);

        writes[2].setDstSet(*m_descriptorSets[i])
                 .setDstBinding(2)
                 .setDescriptorType(vk::DescriptorType::eSampler)
                 .setImageInfo(samplerInfo);

        m_device->updateDescriptorSets(writes, nullptr);
    }

    m_modelLoaded = true;
    return true;
}

// ─── LoadModelFromData ───────────────────────────────────────────────────────

bool ModelRenderer::LoadModelFromData(const Model& model)
{
    if (model.meshes.empty())
    {
        return false;
    }

    // Center camera on model.
    glm::vec3 center;
    model.bounds.GetCenter(&center.x);
    m_camera.target   = center;
    m_camera.distance = model.bounds.GetRadius() * 2.5f;

    if (m_camera.distance < 0.1f)
    {
        m_camera.distance = 1.0f;
    }

    Shutdown();

    // Merge all meshes.
    std::vector<Vertex>   allVertices;
    std::vector<uint32_t> allIndices;
    uint32_t vertexOffset = 0;

    for (auto& mesh : model.meshes)
    {
        for (auto& idx : mesh.indices)
        {
            allIndices.push_back(idx + vertexOffset);
        }
        allVertices.insert(allVertices.end(),
                           mesh.vertices.begin(), mesh.vertices.end());
        vertexOffset += static_cast<uint32_t>(mesh.vertices.size());
    }

    // Single draw region with white fallback texture.
    DrawRegion region;
    region.indexOffset = 0;
    region.indexCount  = static_cast<uint32_t>(allIndices.size());
    m_drawRegions.push_back(region);

    UploadBuffers(allVertices, allIndices);
    CreateUniformBuffer();
    CreateWhiteFallback();

    m_drawRegions[0].texIndex = m_whiteTexIndex;

    // Descriptor set layout.
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};
    bindings[0].setBinding(0)
               .setDescriptorType(vk::DescriptorType::eUniformBuffer)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eVertex |
                              vk::ShaderStageFlagBits::eFragment);
    bindings[1].setBinding(1)
               .setDescriptorType(vk::DescriptorType::eSampledImage)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eFragment);
    bindings[2].setBinding(2)
               .setDescriptorType(vk::DescriptorType::eSampler)
               .setDescriptorCount(1)
               .setStageFlags(vk::ShaderStageFlagBits::eFragment);

    vk::DescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.setBindings(bindings);
    m_descriptorLayout = vk::raii::DescriptorSetLayout(*m_device, layoutInfo);

    if (!CreatePipeline())
    {
        return false;
    }

    // Descriptor pool + set (single set).
    std::array<vk::DescriptorPoolSize, 3> poolSizes{};
    poolSizes[0] = { vk::DescriptorType::eUniformBuffer, 1 };
    poolSizes[1] = { vk::DescriptorType::eSampledImage, 1 };
    poolSizes[2] = { vk::DescriptorType::eSampler, 1 };

    vk::DescriptorPoolCreateInfo poolCI{};
    poolCI.setPoolSizes(poolSizes).setMaxSets(1);
    m_descriptorPool = vk::raii::DescriptorPool(*m_device, poolCI);

    vk::DescriptorSetAllocateInfo allocInfo{};
    allocInfo.setDescriptorPool(*m_descriptorPool)
             .setSetLayouts(*m_descriptorLayout);

    auto sets = m_device->allocateDescriptorSets(allocInfo);
    m_descriptorSets.push_back(std::move(sets[0]));

    // Write descriptor set.
    vk::DescriptorBufferInfo bufferInfo{};
    bufferInfo.setBuffer(*m_uniformBuffer).setOffset(0).setRange(sizeof(UniformData));

    vk::DescriptorImageInfo texImageInfo{};
    texImageInfo.setImageView(*m_textures[m_whiteTexIndex].view)
                .setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);

    vk::DescriptorImageInfo samplerInfo{};
    samplerInfo.setSampler(*m_texSampler);

    std::array<vk::WriteDescriptorSet, 3> writes{};
    writes[0].setDstSet(*m_descriptorSets[0]).setDstBinding(0)
             .setDescriptorType(vk::DescriptorType::eUniformBuffer)
             .setBufferInfo(bufferInfo);
    writes[1].setDstSet(*m_descriptorSets[0]).setDstBinding(1)
             .setDescriptorType(vk::DescriptorType::eSampledImage)
             .setImageInfo(texImageInfo);
    writes[2].setDstSet(*m_descriptorSets[0]).setDstBinding(2)
             .setDescriptorType(vk::DescriptorType::eSampler)
             .setImageInfo(samplerInfo);

    m_device->updateDescriptorSets(writes, nullptr);

    m_modelLoaded = true;
    return true;
}

// ─── UploadBuffers ───────────────────────────────────────────────────────────

void ModelRenderer::UploadBuffers(const std::vector<Vertex>&   vertices,
                                   const std::vector<uint32_t>& indices)
{
    if (vertices.empty() || indices.empty())
    {
        return;
    }

    vk::DeviceSize vertexSize = vertices.size() * sizeof(Vertex);
    CreateBuffer(vertexSize,
                 vk::BufferUsageFlagBits::eVertexBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible |
                 vk::MemoryPropertyFlagBits::eHostCoherent,
                 m_vertexBuffer, m_vertexMemory);

    void* mapped = m_vertexMemory.mapMemory(0, vertexSize);
    std::memcpy(mapped, vertices.data(), vertexSize);
    m_vertexMemory.unmapMemory();

    vk::DeviceSize indexSize = indices.size() * sizeof(uint32_t);
    CreateBuffer(indexSize,
                 vk::BufferUsageFlagBits::eIndexBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible |
                 vk::MemoryPropertyFlagBits::eHostCoherent,
                 m_indexBuffer, m_indexMemory);

    mapped = m_indexMemory.mapMemory(0, indexSize);
    std::memcpy(mapped, indices.data(), indexSize);
    m_indexMemory.unmapMemory();
}

// ─── LoadTexture ─────────────────────────────────────────────────────────────

int ModelRenderer::LoadTexture(const std::filesystem::path& path)
{
    // Load image with stb_image.
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load(path.string().c_str(), &w, &h, &channels, 4);
    if (pixels == nullptr)
    {
        std::fprintf(stderr, "Failed to load texture: %s\n", path.string().c_str());
        return -1;
    }

    vk::DeviceSize imageSize = static_cast<vk::DeviceSize>(w) * h * 4;

    // Staging buffer.
    vk::BufferCreateInfo stagingInfo{};
    stagingInfo.setSize(imageSize)
               .setUsage(vk::BufferUsageFlagBits::eTransferSrc);

    vk::raii::Buffer stagingBuf(*m_device, stagingInfo);
    vk::MemoryRequirements stagingReq = stagingBuf.getMemoryRequirements();

    vk::MemoryAllocateInfo stagingAlloc{};
    stagingAlloc.setAllocationSize(stagingReq.size)
                .setMemoryTypeIndex(
                    FindMemoryType(stagingReq.memoryTypeBits,
                                   vk::MemoryPropertyFlagBits::eHostVisible |
                                   vk::MemoryPropertyFlagBits::eHostCoherent));

    vk::raii::DeviceMemory stagingMem(*m_device, stagingAlloc);
    stagingBuf.bindMemory(*stagingMem, 0);

    void* mapped = stagingMem.mapMemory(0, imageSize);
    std::memcpy(mapped, pixels, static_cast<size_t>(imageSize));
    stagingMem.unmapMemory();

    stbi_image_free(pixels);

    // VkImage.
    vk::ImageCreateInfo imageInfo{};
    imageInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eR8G8B8A8Unorm)
             .setExtent(vk::Extent3D(static_cast<uint32_t>(w),
                                     static_cast<uint32_t>(h), 1))
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eTransferDst |
                       vk::ImageUsageFlagBits::eSampled)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    vk::raii::Image image(*m_device, imageInfo);
    vk::MemoryRequirements imageReq = image.getMemoryRequirements();

    vk::MemoryAllocateInfo imageAlloc{};
    imageAlloc.setAllocationSize(imageReq.size)
              .setMemoryTypeIndex(
                  FindMemoryType(imageReq.memoryTypeBits,
                                 vk::MemoryPropertyFlagBits::eDeviceLocal));

    vk::raii::DeviceMemory imageMem(*m_device, imageAlloc);
    image.bindMemory(*imageMem, 0);

    // Record copy + layout transition.
    vk::CommandBufferAllocateInfo cmdAlloc{};
    cmdAlloc.setCommandPool(*m_commandPool)
            .setLevel(vk::CommandBufferLevel::ePrimary)
            .setCommandBufferCount(1);

    auto cmds = m_device->allocateCommandBuffers(cmdAlloc);
    vk::raii::CommandBuffer& cmd = cmds[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    // UNDEFINED → TRANSFER_DST_OPTIMAL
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

    vk::BufferImageCopy region{};
    region.setImageSubresource(vk::ImageSubresourceLayers(
               vk::ImageAspectFlagBits::eColor, 0, 0, 1))
          .setImageExtent(vk::Extent3D(
              static_cast<uint32_t>(w),
              static_cast<uint32_t>(h), 1));

    cmd.copyBufferToImage(*stagingBuf, *image,
                          vk::ImageLayout::eTransferDstOptimal, region);

    // TRANSFER_DST_OPTIMAL → SHADER_READ_ONLY_OPTIMAL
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

    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);
    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    // ImageView.
    vk::ImageViewCreateInfo viewInfo{};
    viewInfo.setImage(*image)
            .setViewType(vk::ImageViewType::e2D)
            .setFormat(vk::Format::eR8G8B8A8Unorm)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    vk::raii::ImageView view(*m_device, viewInfo);

    int index = static_cast<int>(m_textures.size());
    m_textures.push_back(TextureResource{
        std::move(image), std::move(imageMem), std::move(view)
    });

    return index;
}

// ─── LoadTextureFromMemory ───────────────────────────────────────────────────

int ModelRenderer::LoadTextureFromMemory(const unsigned char* data,
                                         unsigned int size,
                                         const std::string& /*formatHint*/)
{
    if (data == nullptr || size == 0)
    {
        return -1;
    }

    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        data, static_cast<int>(size), &w, &h, &channels, 4);
    if (pixels == nullptr)
    {
        std::fprintf(stderr, "Failed to decode embedded texture\n");
        return -1;
    }

    vk::DeviceSize imageSize = static_cast<vk::DeviceSize>(w) * h * 4;

    // Staging buffer.
    vk::BufferCreateInfo stagingInfo{};
    stagingInfo.setSize(imageSize)
               .setUsage(vk::BufferUsageFlagBits::eTransferSrc);

    vk::raii::Buffer stagingBuf(*m_device, stagingInfo);
    vk::MemoryRequirements stagingReq = stagingBuf.getMemoryRequirements();

    vk::MemoryAllocateInfo stagingAlloc{};
    stagingAlloc.setAllocationSize(stagingReq.size)
                .setMemoryTypeIndex(
                    FindMemoryType(stagingReq.memoryTypeBits,
                                   vk::MemoryPropertyFlagBits::eHostVisible |
                                   vk::MemoryPropertyFlagBits::eHostCoherent));

    vk::raii::DeviceMemory stagingMem(*m_device, stagingAlloc);
    stagingBuf.bindMemory(*stagingMem, 0);

    void* mapped = stagingMem.mapMemory(0, imageSize);
    std::memcpy(mapped, pixels, static_cast<size_t>(imageSize));
    stagingMem.unmapMemory();

    stbi_image_free(pixels);

    // VkImage.
    vk::ImageCreateInfo imageInfo{};
    imageInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eR8G8B8A8Unorm)
             .setExtent(vk::Extent3D(static_cast<uint32_t>(w),
                                     static_cast<uint32_t>(h), 1))
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eTransferDst |
                       vk::ImageUsageFlagBits::eSampled)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    vk::raii::Image image(*m_device, imageInfo);
    vk::MemoryRequirements imageReq = image.getMemoryRequirements();

    vk::MemoryAllocateInfo imageAlloc{};
    imageAlloc.setAllocationSize(imageReq.size)
              .setMemoryTypeIndex(
                  FindMemoryType(imageReq.memoryTypeBits,
                                 vk::MemoryPropertyFlagBits::eDeviceLocal));

    vk::raii::DeviceMemory imageMem(*m_device, imageAlloc);
    image.bindMemory(*imageMem, 0);

    // Record copy + layout transition.
    vk::CommandBufferAllocateInfo cmdAlloc{};
    cmdAlloc.setCommandPool(*m_commandPool)
            .setLevel(vk::CommandBufferLevel::ePrimary)
            .setCommandBufferCount(1);

    auto cmds = m_device->allocateCommandBuffers(cmdAlloc);
    vk::raii::CommandBuffer& cmd = cmds[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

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

    vk::BufferImageCopy region{};
    region.setImageSubresource(vk::ImageSubresourceLayers(
               vk::ImageAspectFlagBits::eColor, 0, 0, 1))
          .setImageExtent(vk::Extent3D(
              static_cast<uint32_t>(w),
              static_cast<uint32_t>(h), 1));

    cmd.copyBufferToImage(*stagingBuf, *image,
                          vk::ImageLayout::eTransferDstOptimal, region);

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

    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);
    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    // ImageView.
    vk::ImageViewCreateInfo viewInfo{};
    viewInfo.setImage(*image)
            .setViewType(vk::ImageViewType::e2D)
            .setFormat(vk::Format::eR8G8B8A8Unorm)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    vk::raii::ImageView view(*m_device, viewInfo);

    int index = static_cast<int>(m_textures.size());
    m_textures.push_back(TextureResource{
        std::move(image), std::move(imageMem), std::move(view)
    });

    return index;
}

// ─── CreateWhiteFallback ─────────────────────────────────────────────────────

void ModelRenderer::CreateWhiteFallback()
{
    if (m_whiteTexIndex >= 0)
    {
        return;
    }

    // 1x1 white pixel.
    uint32_t white = 0xFFFFFFFF;
    vk::DeviceSize imageSize = 4;

    // Staging buffer.
    vk::BufferCreateInfo stagingInfo{};
    stagingInfo.setSize(imageSize)
               .setUsage(vk::BufferUsageFlagBits::eTransferSrc);

    vk::raii::Buffer stagingBuf(*m_device, stagingInfo);
    vk::MemoryRequirements stagingReq = stagingBuf.getMemoryRequirements();

    vk::MemoryAllocateInfo stagingAlloc{};
    stagingAlloc.setAllocationSize(stagingReq.size)
                .setMemoryTypeIndex(
                    FindMemoryType(stagingReq.memoryTypeBits,
                                   vk::MemoryPropertyFlagBits::eHostVisible |
                                   vk::MemoryPropertyFlagBits::eHostCoherent));

    vk::raii::DeviceMemory stagingMem(*m_device, stagingAlloc);
    stagingBuf.bindMemory(*stagingMem, 0);

    void* mapped = stagingMem.mapMemory(0, imageSize);
    std::memcpy(mapped, &white, 4);
    stagingMem.unmapMemory();

    // VkImage.
    vk::ImageCreateInfo imageInfo{};
    imageInfo.setImageType(vk::ImageType::e2D)
             .setFormat(vk::Format::eR8G8B8A8Unorm)
             .setExtent(vk::Extent3D(1, 1, 1))
             .setMipLevels(1)
             .setArrayLayers(1)
             .setSamples(vk::SampleCountFlagBits::e1)
             .setTiling(vk::ImageTiling::eOptimal)
             .setUsage(vk::ImageUsageFlagBits::eTransferDst |
                       vk::ImageUsageFlagBits::eSampled)
             .setInitialLayout(vk::ImageLayout::eUndefined);

    vk::raii::Image image(*m_device, imageInfo);
    vk::MemoryRequirements imageReq = image.getMemoryRequirements();

    vk::MemoryAllocateInfo imageAlloc{};
    imageAlloc.setAllocationSize(imageReq.size)
              .setMemoryTypeIndex(
                  FindMemoryType(imageReq.memoryTypeBits,
                                 vk::MemoryPropertyFlagBits::eDeviceLocal));

    vk::raii::DeviceMemory imageMem(*m_device, imageAlloc);
    image.bindMemory(*imageMem, 0);

    // Record copy + transition.
    vk::CommandBufferAllocateInfo cmdAlloc{};
    cmdAlloc.setCommandPool(*m_commandPool)
            .setLevel(vk::CommandBufferLevel::ePrimary)
            .setCommandBufferCount(1);

    auto cmds = m_device->allocateCommandBuffers(cmdAlloc);
    vk::raii::CommandBuffer& cmd = cmds[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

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

    vk::BufferImageCopy copyRegion{};
    copyRegion.setImageSubresource(vk::ImageSubresourceLayers(
                  vk::ImageAspectFlagBits::eColor, 0, 0, 1))
              .setImageExtent(vk::Extent3D(1, 1, 1));

    cmd.copyBufferToImage(*stagingBuf, *image,
                          vk::ImageLayout::eTransferDstOptimal, copyRegion);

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

    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);
    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    // ImageView.
    vk::ImageViewCreateInfo viewInfo{};
    viewInfo.setImage(*image)
            .setViewType(vk::ImageViewType::e2D)
            .setFormat(vk::Format::eR8G8B8A8Unorm)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    vk::raii::ImageView view(*m_device, viewInfo);

    m_whiteTexIndex = static_cast<int>(m_textures.size());
    m_textures.push_back(TextureResource{
        std::move(image), std::move(imageMem), std::move(view)
    });
}

// ─── CreateUniformBuffer ─────────────────────────────────────────────────────

void ModelRenderer::CreateUniformBuffer()
{
    CreateBuffer(sizeof(UniformData),
                 vk::BufferUsageFlagBits::eUniformBuffer,
                 vk::MemoryPropertyFlagBits::eHostVisible |
                 vk::MemoryPropertyFlagBits::eHostCoherent,
                 m_uniformBuffer, m_uniformMemory);
}

// ─── CreateBuffer ────────────────────────────────────────────────────────────

void ModelRenderer::CreateBuffer(vk::DeviceSize size,
                                  vk::BufferUsageFlags usage,
                                  vk::MemoryPropertyFlags properties,
                                  vk::raii::Buffer& buffer,
                                  vk::raii::DeviceMemory& memory)
{
    vk::BufferCreateInfo bufferInfo{};
    bufferInfo.setSize(size)
              .setUsage(usage);

    buffer = vk::raii::Buffer(*m_device, bufferInfo);

    vk::MemoryRequirements memReq = buffer.getMemoryRequirements();
    vk::MemoryAllocateInfo allocInfo{};
    allocInfo.setAllocationSize(memReq.size)
             .setMemoryTypeIndex(FindMemoryType(memReq.memoryTypeBits, properties));

    memory = vk::raii::DeviceMemory(*m_device, allocInfo);
    buffer.bindMemory(*memory, 0);
}

// ─── CreatePipeline ──────────────────────────────────────────────────────────

bool ModelRenderer::CreatePipeline()
{
    // Load SPIR-V shaders.
    std::vector<uint32_t> vertCode, fragCode;
    {
        std::ifstream file("shaders/phong.vert.spv", std::ios::ate | std::ios::binary);
        if (!file.is_open())
        {
            std::fprintf(stderr, "Failed to open phong.vert.spv\n");
            return false;
        }
        size_t size = file.tellg();
        vertCode.resize(size / sizeof(uint32_t));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(vertCode.data()), static_cast<std::streamsize>(size));
    }
    {
        std::ifstream file("shaders/phong.frag.spv", std::ios::ate | std::ios::binary);
        if (!file.is_open())
        {
            std::fprintf(stderr, "Failed to open phong.frag.spv\n");
            return false;
        }
        size_t size = file.tellg();
        fragCode.resize(size / sizeof(uint32_t));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(fragCode.data()), static_cast<std::streamsize>(size));
    }

    vk::raii::ShaderModule vertModule(*m_device, vk::ShaderModuleCreateInfo{}.setCode(vertCode));
    vk::raii::ShaderModule fragModule(*m_device, vk::ShaderModuleCreateInfo{}.setCode(fragCode));

    // Pipeline layout.
    vk::PipelineLayoutCreateInfo layoutCI{};
    layoutCI.setSetLayouts(*m_descriptorLayout);

    m_pipelineLayout = vk::raii::PipelineLayout(*m_device, layoutCI);

    // Vertex input.
    vk::VertexInputBindingDescription bindingDesc{};
    bindingDesc.setBinding(0)
               .setStride(sizeof(Vertex))
               .setInputRate(vk::VertexInputRate::eVertex);

    std::array<vk::VertexInputAttributeDescription, 3> attrDescs{};
    attrDescs[0].setBinding(0).setLocation(0).setFormat(vk::Format::eR32G32B32Sfloat).setOffset(offsetof(Vertex, position));
    attrDescs[1].setBinding(0).setLocation(1).setFormat(vk::Format::eR32G32B32Sfloat).setOffset(offsetof(Vertex, normal));
    attrDescs[2].setBinding(0).setLocation(2).setFormat(vk::Format::eR32G32Sfloat).setOffset(offsetof(Vertex, uv));

    vk::PipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.setVertexBindingDescriptions(bindingDesc)
               .setVertexAttributeDescriptions(attrDescs);

    vk::PipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.setTopology(vk::PrimitiveTopology::eTriangleList);

    vk::PipelineViewportStateCreateInfo viewportState{};
    viewportState.setViewportCount(1)
                 .setScissorCount(1);

    // Rasterizer — CW front face because GLM left-handed + Vulkan Y-down.
    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.setPolygonMode(vk::PolygonMode::eFill)
              .setCullMode(vk::CullModeFlagBits::eBack)
              .setFrontFace(vk::FrontFace::eClockwise)
              .setLineWidth(1.0f);

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.setRasterizationSamples(vk::SampleCountFlagBits::e1);

    vk::PipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.setDepthTestEnable(VK_TRUE)
                .setDepthWriteEnable(VK_TRUE)
                .setDepthCompareOp(vk::CompareOp::eLess);

    vk::PipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.setColorWriteMask(
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA);

    vk::PipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.setAttachments(colorBlendAttachment);

    std::array<vk::DynamicState, 2> dynamicStates = {
        vk::DynamicState::eViewport,
        vk::DynamicState::eScissor
    };
    vk::PipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.setDynamicStates(dynamicStates);

    // Shader stages — Slang entry point is "main" in SPIR-V.
    vk::PipelineShaderStageCreateInfo vertStage{};
    vertStage.setStage(vk::ShaderStageFlagBits::eVertex)
             .setModule(*vertModule)
             .setPName("main");

    vk::PipelineShaderStageCreateInfo fragStage{};
    fragStage.setStage(vk::ShaderStageFlagBits::eFragment)
             .setModule(*fragModule)
             .setPName("main");

    std::array<vk::PipelineShaderStageCreateInfo, 2> shaderStages = {
        vertStage, fragStage
    };

    // Dynamic rendering — no VkRenderPass needed.
    std::array<vk::Format, 1> colorFormats = { vk::Format::eR8G8B8A8Unorm };
    vk::PipelineRenderingCreateInfo renderingInfo{};
    renderingInfo.setColorAttachmentFormats(colorFormats)
                 .setDepthAttachmentFormat(vk::Format::eD32Sfloat);

    vk::GraphicsPipelineCreateInfo pipelineCI{};
    pipelineCI.setPNext(&renderingInfo)
              .setStages(shaderStages)
              .setPVertexInputState(&vertexInput)
              .setPInputAssemblyState(&inputAssembly)
              .setPViewportState(&viewportState)
              .setPRasterizationState(&rasterizer)
              .setPMultisampleState(&multisampling)
              .setPDepthStencilState(&depthStencil)
              .setPColorBlendState(&colorBlending)
              .setPDynamicState(&dynamicState)
              .setLayout(*m_pipelineLayout);

    m_pipeline = vk::raii::Pipeline(*m_device, nullptr, pipelineCI);

    return true;
}

// ─── UpdateUniforms ──────────────────────────────────────────────────────────

void ModelRenderer::UpdateUniforms(int width, int height)
{
    UniformData ubo{};

    ubo.model      = glm::mat4(1.0f);
    ubo.view       = m_camera.GetViewMatrix();

    float aspect   = (height > 0) ? static_cast<float>(width) / height : 1.0f;
    ubo.projection = glm::perspective(glm::radians(60.0f), aspect, 0.01f, 1000.0f);

    // Light from upper-right.
    ubo.lightDir   = glm::normalize(glm::vec3(-0.5f, -0.8f, -0.3f));
    ubo.cameraPos  = m_camera.GetPosition();
    ubo.baseColor  = glm::vec3(0.7f, 0.7f, 0.75f);

    void* mapped = m_uniformMemory.mapMemory(0, sizeof(UniformData));
    std::memcpy(mapped, &ubo, sizeof(UniformData));
    m_uniformMemory.unmapMemory();
}

// ─── Render ──────────────────────────────────────────────────────────────────

void* ModelRenderer::Render(OffscreenRenderer& offscreen, int width, int height)
{
    if (!m_modelLoaded || m_drawRegions.empty() || m_pipeline == nullptr)
    {
        return nullptr;
    }

    if (width <= 0 || height <= 0)
    {
        return nullptr;
    }

    void* texID = offscreen.Resize(width, height);
    if (texID == nullptr)
    {
        return nullptr;
    }

    UpdateUniforms(width, height);

    // Record command buffer.
    vk::CommandBufferAllocateInfo cmdAllocInfo{};
    cmdAllocInfo.setCommandPool(*m_commandPool)
                .setLevel(vk::CommandBufferLevel::ePrimary)
                .setCommandBufferCount(1);

    auto cmdBuffers = m_device->allocateCommandBuffers(cmdAllocInfo);
    vk::raii::CommandBuffer& cmd = cmdBuffers[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    offscreen.BeginRender(cmd);

    // Set viewport (Y-flipped for Vulkan).
    vk::Viewport viewport(0.0f, static_cast<float>(height),
                          static_cast<float>(width),
                          -static_cast<float>(height), 0.0f, 1.0f);
    cmd.setViewport(0, viewport);

    vk::Rect2D scissor({0, 0},
                       {static_cast<uint32_t>(width),
                        static_cast<uint32_t>(height)});
    cmd.setScissor(0, scissor);

    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);

    vk::DeviceSize offset = 0;
    cmd.bindVertexBuffers(0, *m_vertexBuffer, offset);
    cmd.bindIndexBuffer(*m_indexBuffer, 0, vk::IndexType::eUint32);

    // Draw each mesh with its own descriptor set (texture).
    for (size_t i = 0; i < m_drawRegions.size(); ++i)
    {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                               *m_pipelineLayout, 0,
                               *m_descriptorSets[i], nullptr);

        cmd.drawIndexed(m_drawRegions[i].indexCount, 1,
                        m_drawRegions[i].indexOffset, 0, 0);
    }

    offscreen.EndRender(cmd);

    cmd.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.setCommandBuffers(*cmd);

    m_graphicsQueue->submit(submitInfo, nullptr);
    m_graphicsQueue->waitIdle();

    return texID;
}

// ─── HandleMouseInput ────────────────────────────────────────────────────────

void ModelRenderer::HandleMouseInput(float deltaX, float deltaY, float scrollY,
                                      bool leftButton, bool /*rightButton*/)
{
    if (leftButton)
    {
        m_camera.azimuth   += deltaX * 0.01f;
        m_camera.elevation += deltaY * 0.01f;

        constexpr float kMaxElev = 1.5f;
        m_camera.elevation = glm::clamp(m_camera.elevation, -kMaxElev, kMaxElev);
    }

    if (scrollY != 0.0f)
    {
        m_camera.distance *= (1.0f - scrollY * 0.1f);
        m_camera.distance = std::max(m_camera.distance, 0.01f);
    }
}

// ─── Shutdown ────────────────────────────────────────────────────────────────

void ModelRenderer::Shutdown()
{
    m_device->waitIdle();

    m_pipeline        = nullptr;
    m_pipelineLayout  = nullptr;
    m_descriptorSets.clear();
    m_descriptorLayout = nullptr;
    m_descriptorPool  = nullptr;
    m_uniformBuffer   = nullptr;
    m_uniformMemory   = nullptr;
    m_vertexBuffer    = nullptr;
    m_vertexMemory    = nullptr;
    m_indexBuffer     = nullptr;
    m_indexMemory     = nullptr;

    m_textures.clear();
    m_drawRegions.clear();
    m_whiteTexIndex = -1;

    m_modelLoaded = false;
}

// ─── FindMemoryType ──────────────────────────────────────────────────────────

uint32_t ModelRenderer::FindMemoryType(uint32_t typeFilter,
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

// ─── RenderFrontView (static) ────────────────────────────────────────────────

std::vector<unsigned char> ModelRenderer::RenderFrontView(
    const std::filesystem::path& path,
    vk::raii::Device& device,
    vk::raii::PhysicalDevice& physicalDevice,
    vk::raii::CommandPool& commandPool,
    vk::raii::Queue& graphicsQueue,
    int width, int height)
{
    std::vector<unsigned char> pixels;

    if (width <= 0 || height <= 0)
    {
        return pixels;
    }

    // Load model.
    Model model = ModelLoader::Load(path);
    if (model.meshes.empty())
    {
        return pixels;
    }

    // Initialize temporary renderer.
    ModelRenderer renderer;
    renderer.Init(device, physicalDevice, commandPool, graphicsQueue);

    OffscreenRenderer offscreen;
    offscreen.Init(device, physicalDevice, commandPool, graphicsQueue);

    // Load model (white fallback only — no texture loading needed).
    if (!renderer.LoadModelFromData(model))
    {
        offscreen.Shutdown();
        renderer.Shutdown();
        return pixels;
    }

    // Right-upper camera angle, closer.
    renderer.m_camera.azimuth   = 0.6f;   // ~34° to the right
    renderer.m_camera.elevation = 0.5f;   // ~29° above
    renderer.m_camera.distance *= 0.7f;   // closer (LoadModelFromData uses 2.5x)

    // Render.
    void* texID = renderer.Render(offscreen, width, height);
    if (texID == nullptr)
    {
        offscreen.Shutdown();
        renderer.Shutdown();
        return pixels;
    }

    pixels = offscreen.ReadBackPixels();

    offscreen.Shutdown();
    renderer.Shutdown();

    return pixels;
}