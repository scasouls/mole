#include "core/ThumbnailCache.h"
#include "formats/ImageLoader.h"
#include "renderer/ModelRenderer.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>

extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

ThumbnailCache::ThumbnailCache()  = default;
ThumbnailCache::~ThumbnailCache() { Shutdown(); }

void ThumbnailCache::Init(vk::raii::Device&        device,
                           vk::raii::PhysicalDevice& physicalDevice,
                           vk::raii::CommandPool&    commandPool,
                           vk::raii::Queue&          graphicsQueue)
{
    m_device         = &device;
    m_physicalDevice = &physicalDevice;
    m_commandPool    = &commandPool;
    m_graphicsQueue  = &graphicsQueue;

    m_imageLoader.Init(device, physicalDevice, commandPool, graphicsQueue);

    // Thumbnail disk cache directory.
    const char* home = std::getenv("USERPROFILE");
    if (home != nullptr)
    {
        m_cacheDir = std::filesystem::path(home) / ".mole" / "thumbs";
        std::filesystem::create_directories(m_cacheDir);
    }

    // Start background generation thread.
    m_running.store(true);
    m_thread = std::thread(&ThumbnailCache::GenerateThread, this);
}

void ThumbnailCache::Shutdown()
{
    m_running.store(false);

    if (m_thread.joinable())
    {
        m_thread.join();
    }

    m_imageLoader.Shutdown();
    m_cache.clear();
}

// ─── GetThumbnail ────────────────────────────────────────────────────────────

void* ThumbnailCache::GetThumbnail(const AssetRecord& asset)
{
    std::string key = HashPath(asset.path);

    // Already cached in memory.
    auto it = m_cache.find(key);
    if (it != m_cache.end())
    {
        return it->second;
    }

    // Check disk cache — if exists, load and upload immediately.
    std::filesystem::path thumbPath = m_cacheDir / (key + ".png");
    if (std::filesystem::exists(thumbPath))
    {
        ImageData img = ImageLoader::LoadImage(thumbPath, 4);
        if (img.pixels != nullptr)
        {
            void* texID = m_imageLoader.CreateTexture(img.pixels, img.width, img.height);
            img.Free();

            if (texID != nullptr)
            {
                m_cache[key] = texID;
                return texID;
            }
        }
    }

    // Queue for generation.
    if (Is3DModel(asset.format))
    {
        // 3D models need main-thread rendering.
        std::lock_guard lock(m_modelQueueMutex);
        m_modelQueue.push_back(asset);
    }
    else if (IsVideo(asset.format))
    {
        // Videos decoded in background thread.
        std::lock_guard lock(m_queueMutex);
        m_videoQueue.push_back(asset);
    }
    else if (asset.format == "png" || asset.format == "jpg" ||
             asset.format == "jpeg" || asset.format == "bmp" ||
             asset.format == "tga" || asset.format == "webp")
    {
        std::lock_guard lock(m_queueMutex);
        m_queue.push_back(asset);
    }

    return nullptr;
}

// ─── ProcessUploads (main thread) ───────────────────────────────────────────

int ThumbnailCache::ProcessUploads()
{
    // Process image thumbnail uploads (from background thread).
    std::vector<UploadEntry> entries;
    {
        std::lock_guard lock(m_uploadMutex);
        entries.swap(m_uploadQueue);
    }

    int uploaded = 0;
    for (auto& entry : entries)
    {
        void* texID = m_imageLoader.CreateTexture(
            entry.pixels, entry.width, entry.height);

        if (texID != nullptr)
        {
            m_cache[entry.key] = texID;
            ++uploaded;
        }

        delete[] entry.pixels;
    }

    // Process model thumbnail renders (main thread, Vulkan rendering).
    if (m_device != nullptr)
    {
        std::vector<AssetRecord> models;
        {
            std::lock_guard lock(m_modelQueueMutex);
            models.swap(m_modelQueue);
        }

        constexpr int kThumbSize = 256;

        for (auto& asset : models)
        {
            std::string key = HashPath(asset.path);

            // Skip if already cached (e.g. by another code path).
            if (m_cache.count(key) > 0)
            {
                continue;
            }

            // Render front-view thumbnail.
            auto pixels = ModelRenderer::RenderFrontView(
                asset.path, *m_device, *m_physicalDevice,
                *m_commandPool, *m_graphicsQueue,
                kThumbSize, kThumbSize);

            if (!pixels.empty())
            {
                // Save to disk cache.
                std::filesystem::path thumbPath = m_cacheDir / (key + ".png");
                ImageLoader::SavePNG(thumbPath, kThumbSize, kThumbSize,
                                     pixels.data());

                // Upload as ImGui texture.
                void* texID = m_imageLoader.CreateTexture(
                    pixels.data(), kThumbSize, kThumbSize);

                if (texID != nullptr)
                {
                    m_cache[key] = texID;
                    ++uploaded;
                }
            }
        }
    }

    return uploaded;
}

// ─── Background thread ───────────────────────────────────────────────────────

void ThumbnailCache::GenerateThread()
{
    while (m_running.load())
    {
        // Drain image queue.
        std::vector<AssetRecord> batch;
        {
            std::lock_guard lock(m_queueMutex);
            batch.swap(m_queue);
        }

        // Drain video queue.
        std::vector<AssetRecord> videoBatch;
        {
            std::lock_guard lock(m_videoQueueMutex);
            videoBatch.swap(m_videoQueue);
        }

        if (batch.empty() && videoBatch.empty())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        for (auto& asset : batch)
        {
            if (!m_running.load())
            {
                break;
            }

            GenerateThumbnail(asset);
        }

        for (auto& asset : videoBatch)
        {
            if (!m_running.load())
            {
                break;
            }

            GenerateVideoThumbnail(asset);
        }
    }
}

void ThumbnailCache::GenerateThumbnail(const AssetRecord& asset)
{
    std::string key = HashPath(asset.path);

    // Load image at full resolution.
    ImageData img = ImageLoader::LoadImage(asset.path, 4);
    if (img.pixels == nullptr)
    {
        return;
    }

    int thumbW = img.width;
    int thumbH = img.height;

    // Save to disk cache as PNG.
    std::filesystem::path thumbPath = m_cacheDir / (key + ".png");
    ImageLoader::SavePNG(thumbPath, thumbW, thumbH, img.pixels);

    // Copy pixels BEFORE freeing the source image.
    size_t pixelBytes = static_cast<size_t>(thumbW) * thumbH * 4;
    UploadEntry entry;
    entry.key    = std::move(key);
    entry.pixels = new unsigned char[pixelBytes];
    std::memcpy(entry.pixels, img.pixels, pixelBytes);
    entry.width  = thumbW;
    entry.height = thumbH;

    img.Free();

    {
        std::lock_guard lock(m_uploadMutex);
        m_uploadQueue.push_back(std::move(entry));
    }
}

// ─── GenerateVideoThumbnail ─────────────────────────────────────────────────

void ThumbnailCache::GenerateVideoThumbnail(const AssetRecord& asset)
{
    std::string key = HashPath(asset.path);

    AVFormatContext* formatCtx = nullptr;
    if (avformat_open_input(&formatCtx, asset.path.string().c_str(),
                            nullptr, nullptr) != 0)
    {
        return;
    }

    if (avformat_find_stream_info(formatCtx, nullptr) < 0)
    {
        avformat_close_input(&formatCtx);
        return;
    }

    // Find video stream.
    int videoStream = -1;
    for (unsigned int i = 0; i < formatCtx->nb_streams; ++i)
    {
        if (formatCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            videoStream = static_cast<int>(i);
            break;
        }
    }

    if (videoStream < 0)
    {
        avformat_close_input(&formatCtx);
        return;
    }

    // Open codec.
    AVCodecParameters* codecPar = formatCtx->streams[videoStream]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecPar->codec_id);
    if (codec == nullptr)
    {
        avformat_close_input(&formatCtx);
        return;
    }

    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(codecCtx, codecPar);

    if (avcodec_open2(codecCtx, codec, nullptr) < 0)
    {
        avcodec_free_context(&codecCtx);
        avformat_close_input(&formatCtx);
        return;
    }

    // Seek to a random position (10%-90% of duration).
    AVStream* stream = formatCtx->streams[videoStream];
    double duration = 0.0;
    if (stream->duration > 0)
    {
        duration = stream->duration * av_q2d(stream->time_base);
    }
    else if (formatCtx->duration > 0)
    {
        duration = static_cast<double>(formatCtx->duration) / AV_TIME_BASE;
    }

    if (duration > 0.0)
    {
        // Simple hash-based pseudo-random from path.
        std::hash<std::string> hasher;
        size_t h = hasher(asset.path.string());
        double ratio = 0.1 + 0.8 * (static_cast<double>(h % 10000) / 10000.0);
        int64_t targetTs = static_cast<int64_t>(ratio * duration / av_q2d(stream->time_base));
        av_seek_frame(formatCtx, videoStream, targetTs, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(codecCtx);
    }

    // Decode a few frames to get a good one (first after seek may be corrupt).
    AVFrame* frame = av_frame_alloc();
    AVFrame* rgbaFrame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();

    rgbaFrame->format = AV_PIX_FMT_RGBA;
    rgbaFrame->width  = codecCtx->width;
    rgbaFrame->height = codecCtx->height;
    av_frame_get_buffer(rgbaFrame, 0);

    SwsContext* swsCtx = sws_getContext(
        codecCtx->width, codecCtx->height, codecCtx->pix_fmt,
        codecCtx->width, codecCtx->height, AV_PIX_FMT_RGBA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);

    bool gotFrame = false;
    int attempts = 0;
    while (av_read_frame(formatCtx, packet) >= 0 && attempts < 30)
    {
        if (packet->stream_index != videoStream)
        {
            av_packet_unref(packet);
            continue;
        }

        avcodec_send_packet(codecCtx, packet);
        av_packet_unref(packet);
        ++attempts;

        if (avcodec_receive_frame(codecCtx, frame) == 0)
        {
            sws_scale(swsCtx,
                      frame->data, frame->linesize, 0, codecCtx->height,
                      rgbaFrame->data, rgbaFrame->linesize);
            gotFrame = true;
            break;
        }
    }

    if (gotFrame)
    {
        int thumbW = codecCtx->width;
        int thumbH = codecCtx->height;

        // Save to disk cache.
        std::filesystem::path thumbPath = m_cacheDir / (key + ".png");
        ImageLoader::SavePNG(thumbPath, thumbW, thumbH, rgbaFrame->data[0]);

        // Queue for upload.
        size_t pixelBytes = static_cast<size_t>(thumbW) * thumbH * 4;
        UploadEntry entry;
        entry.key    = std::move(key);
        entry.pixels = new unsigned char[pixelBytes];
        std::memcpy(entry.pixels, rgbaFrame->data[0], pixelBytes);
        entry.width  = thumbW;
        entry.height = thumbH;

        {
            std::lock_guard lock(m_uploadMutex);
            m_uploadQueue.push_back(std::move(entry));
        }
    }

    sws_freeContext(swsCtx);
    av_packet_free(&packet);
    av_frame_free(&rgbaFrame);
    av_frame_free(&frame);
    avcodec_free_context(&codecCtx);
    avformat_close_input(&formatCtx);
}

// ─── Is3DModel ──────────────────────────────────────────────────────────────

bool ThumbnailCache::Is3DModel(const std::string& format)
{
    return format == "fbx" || format == "obj" ||
           format == "gltf" || format == "glb" ||
           format == "stl" || format == "3ds";
}

// ─── IsVideo ────────────────────────────────────────────────────────────────

bool ThumbnailCache::IsVideo(const std::string& format)
{
    return format == "mp4" || format == "avi" || format == "mov" ||
           format == "mkv" || format == "wmv" || format == "flv";
}

// ─── HashPath ────────────────────────────────────────────────────────────────

std::string ThumbnailCache::HashPath(const std::filesystem::path& path)
{
    std::hash<std::string> hasher;
    size_t hash = hasher(path.string());

    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx",
                  static_cast<unsigned long long>(hash));

    return std::string(buf);
}