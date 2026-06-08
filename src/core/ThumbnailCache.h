#pragma once

#include "core/Database.h"
#include "formats/ImageLoader.h"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

// Manages a disk cache of thumbnail images and their Vulkan texture IDs.
// Thumbnails are generated asynchronously in a background thread.
class ThumbnailCache
{
public:
    ThumbnailCache();
    ~ThumbnailCache();

    ThumbnailCache(const ThumbnailCache&) = delete;
    ThumbnailCache& operator=(const ThumbnailCache&) = delete;

    // Initialize with Vulkan resources for texture uploads.
    void Init(vk::raii::Device&        device,
              vk::raii::PhysicalDevice& physicalDevice,
              vk::raii::CommandPool&    commandPool,
              vk::raii::Queue&          graphicsQueue);

    // Request a thumbnail for the given asset. Returns ImGui texture ID
    // if available, or nullptr if not yet generated.
    // Queues background generation if thumbnail doesn't exist.
    void* GetThumbnail(const AssetRecord& asset);

    // Process pending thumbnail uploads (call from main thread each frame).
    // Returns number of textures uploaded.
    int ProcessUploads();

    // Shutdown — stop background thread, release all resources.
    void Shutdown();

private:
    void GenerateThread();
    void GenerateThumbnail(const AssetRecord& asset);
    void GenerateVideoThumbnail(const AssetRecord& asset);

    ImageLoader m_imageLoader;

    // Disk cache directory.
    std::filesystem::path m_cacheDir;

    // Vulkan resources for main-thread model thumbnail rendering.
    vk::raii::Device*         m_device         = nullptr;
    vk::raii::PhysicalDevice* m_physicalDevice = nullptr;
    vk::raii::CommandPool*    m_commandPool    = nullptr;
    vk::raii::Queue*          m_graphicsQueue  = nullptr;

    // Background generation thread.
    std::thread           m_thread;
    std::atomic<bool>     m_running = false;

    // Pending assets to generate (producer: main thread, consumer: bg thread).
    std::mutex                m_queueMutex;
    std::vector<AssetRecord>  m_queue;

    // Generated textures ready for upload (producer: bg thread, consumer: main thread).
    std::mutex                m_uploadMutex;
    struct UploadEntry
    {
        std::string key;
        unsigned char* pixels = nullptr;
        int width  = 0;
        int height = 0;
    };
    std::vector<UploadEntry>  m_uploadQueue;

    // Cache: key → ImGui texture ID (main thread only).
    std::unordered_map<std::string, void*> m_cache;

    // Model thumbnail queue (rendered on main thread).
    std::mutex               m_modelQueueMutex;
    std::vector<AssetRecord> m_modelQueue;

    // Video thumbnail queue (decoded in background thread).
    std::mutex               m_videoQueueMutex;
    std::vector<AssetRecord> m_videoQueue;

    static std::string HashPath(const std::filesystem::path& path);
    static bool Is3DModel(const std::string& format);
    static bool IsVideo(const std::string& format);
};