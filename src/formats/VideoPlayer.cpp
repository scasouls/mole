#include "formats/VideoPlayer.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"

#include <cstdio>
#include <cstring>
#include <vector>

extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

VideoPlayer::VideoPlayer()  = default;
VideoPlayer::~VideoPlayer() { Shutdown(); }

void VideoPlayer::Init(vk::raii::Device&        device,
                        vk::raii::PhysicalDevice& physicalDevice,
                        vk::raii::CommandPool&    commandPool,
                        vk::raii::Queue&          graphicsQueue)
{
    m_device         = &device;
    m_physicalDevice = &physicalDevice;
    m_commandPool    = &commandPool;
    m_graphicsQueue  = &graphicsQueue;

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

bool VideoPlayer::Open(const std::filesystem::path& path)
{
    Close();

    if (avformat_open_input(&m_formatCtx, path.string().c_str(),
                            nullptr, nullptr) != 0)
    {
        std::fprintf(stderr, "Failed to open video: %s\n", path.string().c_str());
        return false;
    }

    if (avformat_find_stream_info(m_formatCtx, nullptr) < 0)
    {
        Close();
        return false;
    }

    // Find video stream.
    for (unsigned int i = 0; i < m_formatCtx->nb_streams; ++i)
    {
        if (m_formatCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            m_videoStream = static_cast<int>(i);
            break;
        }
    }

    if (m_videoStream < 0)
    {
        std::fprintf(stderr, "No video stream found.\n");
        Close();
        return false;
    }

    // Open codec.
    AVCodecParameters* codecPar = m_formatCtx->streams[m_videoStream]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecPar->codec_id);
    if (codec == nullptr)
    {
        std::fprintf(stderr, "Unsupported codec.\n");
        Close();
        return false;
    }

    m_codecCtx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(m_codecCtx, codecPar);

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0)
    {
        std::fprintf(stderr, "Failed to open codec.\n");
        Close();
        return false;
    }

    m_width  = m_codecCtx->width;
    m_height = m_codecCtx->height;

    AVStream* stream = m_formatCtx->streams[m_videoStream];
    m_timeBase = av_q2d(stream->time_base);
    m_duration = (stream->duration > 0)
        ? stream->duration * m_timeBase
        : (m_formatCtx->duration > 0)
            ? static_cast<double>(m_formatCtx->duration) / AV_TIME_BASE
            : 0.0;

    // Calculate frame duration from frame rate.
    AVRational fps = av_guess_frame_rate(m_formatCtx, stream, nullptr);
    m_frameDuration = (fps.num > 0 && fps.den > 0)
        ? static_cast<double>(fps.den) / static_cast<double>(fps.num)
        : 1.0 / 30.0;  // fallback to 30fps

    // Allocate frames.
    m_frame     = av_frame_alloc();
    m_rgbaFrame = av_frame_alloc();

    m_rgbaFrame->format = AV_PIX_FMT_RGBA;
    m_rgbaFrame->width  = m_width;
    m_rgbaFrame->height = m_height;
    av_frame_get_buffer(m_rgbaFrame, 0);

    // Create swscale context for RGBA conversion.
    m_swsCtx = sws_getContext(
        m_width, m_height, m_codecCtx->pix_fmt,
        m_width, m_height, AV_PIX_FMT_RGBA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);

    m_packet    = av_packet_alloc();
    m_isOpen    = true;
    m_playing   = false;
    m_currentPts = 0.0;

    return true;
}

void VideoPlayer::Close()
{
    if (m_packet != nullptr)
    {
        av_packet_free(&m_packet);
    }
    if (m_rgbaFrame != nullptr)
    {
        av_frame_free(&m_rgbaFrame);
    }
    if (m_frame != nullptr)
    {
        av_frame_free(&m_frame);
    }
    if (m_swsCtx != nullptr)
    {
        sws_freeContext(m_swsCtx);
        m_swsCtx = nullptr;
    }
    if (m_codecCtx != nullptr)
    {
        avcodec_free_context(&m_codecCtx);
    }
    if (m_formatCtx != nullptr)
    {
        avformat_close_input(&m_formatCtx);
    }

    DestroyTexture();

    m_isOpen     = false;
    m_playing    = false;
    m_videoStream = -1;
    m_width      = 0;
    m_height     = 0;
    m_duration   = 0.0;
    m_currentPts = 0.0;
}

void VideoPlayer::Play()    { m_playing = true; }
void VideoPlayer::Pause()   { m_playing = false; }
void VideoPlayer::TogglePlayPause() { m_playing = !m_playing; }

double VideoPlayer::GetCurrentTime() const
{
    return m_currentPts;
}

void VideoPlayer::Seek(double timeInSeconds)
{
    if (!m_isOpen || m_formatCtx == nullptr)
    {
        return;
    }

    int64_t timestamp = static_cast<int64_t>(timeInSeconds / m_timeBase);
    av_seek_frame(m_formatCtx, m_videoStream, timestamp,
                  AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecCtx);
    m_currentPts = timeInSeconds;
}

void* VideoPlayer::Update()
{
    if (!m_isOpen)
    {
        return nullptr;
    }

    if (!m_playing)
    {
        return m_imguiTexID;
    }

    // Frame rate control: only decode when enough time has passed.
    double now = ImGui::GetTime();
    if (m_lastFrameTime > 0.0 && (now - m_lastFrameTime) < m_frameDuration)
    {
        return m_imguiTexID;
    }

    // Decode next frame.
    bool gotFrame = false;
    while (av_read_frame(m_formatCtx, m_packet) >= 0)
    {
        if (m_packet->stream_index != m_videoStream)
        {
            av_packet_unref(m_packet);
            continue;
        }

        avcodec_send_packet(m_codecCtx, m_packet);
        av_packet_unref(m_packet);

        int ret = avcodec_receive_frame(m_codecCtx, m_frame);
        if (ret == 0)
        {
            m_currentPts = m_frame->pts * m_timeBase;

            // Convert to RGBA.
            sws_scale(m_swsCtx,
                      m_frame->data, m_frame->linesize, 0, m_height,
                      m_rgbaFrame->data, m_rgbaFrame->linesize);

            UploadFrame(m_rgbaFrame->data[0], m_width, m_height);
            gotFrame = true;
            m_lastFrameTime = now;
            break;
        }
    }

    // Loop when reaching end.
    if (!gotFrame)
    {
        Seek(0.0);
        m_playing = false;
    }

    return m_imguiTexID;
}

void VideoPlayer::UploadFrame(const uint8_t* rgba, int width, int height)
{
    vk::DeviceSize imageSize = static_cast<vk::DeviceSize>(width) * height * 4;

    // Create or reuse texture if dimensions changed.
    if (m_textureImage == nullptr || m_needsUpload)
    {
        DestroyTexture();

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

        m_textureImage = vk::raii::Image(*m_device, imageInfo);

        vk::MemoryRequirements memReq = m_textureImage.getMemoryRequirements();
        vk::MemoryAllocateInfo allocInfo{};
        allocInfo.setAllocationSize(memReq.size)
                 .setMemoryTypeIndex(
                     FindMemoryType(memReq.memoryTypeBits,
                                    vk::MemoryPropertyFlagBits::eDeviceLocal));

        m_textureMemory = vk::raii::DeviceMemory(*m_device, allocInfo);
        m_textureImage.bindMemory(*m_textureMemory, 0);

        vk::ImageViewCreateInfo viewInfo{};
        viewInfo.setImage(*m_textureImage)
                .setViewType(vk::ImageViewType::e2D)
                .setFormat(vk::Format::eR8G8B8A8Unorm)
                .setSubresourceRange(vk::ImageSubresourceRange(
                    vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

        m_textureView = vk::raii::ImageView(*m_device, viewInfo);

        m_imguiTexID = static_cast<void*>(
            ImGui_ImplVulkan_AddTexture(
                *m_sampler, *m_textureView,
                static_cast<VkImageLayout>(vk::ImageLayout::eShaderReadOnlyOptimal)));

        m_needsUpload = false;
    }

    // Staging buffer upload.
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
    std::memcpy(mapped, rgba, static_cast<size_t>(imageSize));
    stagingMemory.unmapMemory();

    // Record and submit copy + layout transition.
    vk::CommandBufferAllocateInfo cmdAllocInfo{};
    cmdAllocInfo.setCommandPool(*m_commandPool)
                .setLevel(vk::CommandBufferLevel::ePrimary)
                .setCommandBufferCount(1);

    auto cmdBuffers = m_device->allocateCommandBuffers(cmdAllocInfo);
    vk::raii::CommandBuffer& cmd = cmdBuffers[0];

    cmd.begin(vk::CommandBufferBeginInfo(
        vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    // UNDEFINED → TRANSFER_DST
    vk::ImageMemoryBarrier barrier1{};
    barrier1.setOldLayout(vk::ImageLayout::eUndefined)
            .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*m_textureImage)
            .setSubresourceRange(vk::ImageSubresourceRange(
                vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));

    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                        vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier1);

    // Copy buffer → image.
    vk::BufferImageCopy region{};
    region.setImageSubresource(vk::ImageSubresourceLayers(
               vk::ImageAspectFlagBits::eColor, 0, 0, 1))
          .setImageExtent(vk::Extent3D(
              static_cast<uint32_t>(width),
              static_cast<uint32_t>(height), 1));

    cmd.copyBufferToImage(*stagingBuffer, *m_textureImage,
                          vk::ImageLayout::eTransferDstOptimal, region);

    // TRANSFER_DST → SHADER_READ
    vk::ImageMemoryBarrier barrier2{};
    barrier2.setOldLayout(vk::ImageLayout::eTransferDstOptimal)
            .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setImage(*m_textureImage)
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
}

void VideoPlayer::DestroyTexture()
{
    if (m_device != nullptr && m_imguiTexID != nullptr)
    {
        // Wait for GPU to finish using the texture before destroying.
        m_device->waitIdle();
        ImGui_ImplVulkan_RemoveTexture(static_cast<VkDescriptorSet>(m_imguiTexID));
    }

    m_imguiTexID   = nullptr;
    m_textureView  = nullptr;
    m_textureMemory = nullptr;
    m_textureImage = nullptr;
}

void VideoPlayer::Shutdown()
{
    Close();
    m_sampler = nullptr;
}

uint32_t VideoPlayer::FindMemoryType(uint32_t typeFilter,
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