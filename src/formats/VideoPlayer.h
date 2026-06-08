#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <string>
#include <cstdint>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct SwsContext;
struct AVPacket;

// Simple video player that decodes frames and uploads them as Vulkan textures.
class VideoPlayer
{
public:
    VideoPlayer();
    ~VideoPlayer();

    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    // Initialize Vulkan resources for texture uploads.
    void Init(vk::raii::Device&        device,
              vk::raii::PhysicalDevice& physicalDevice,
              vk::raii::CommandPool&    commandPool,
              vk::raii::Queue&          graphicsQueue);

    // Open a video file. Returns true on success.
    bool Open(const std::filesystem::path& path);

    // Close the current video.
    void Close();

    // Is a video currently loaded?
    bool IsOpen() const { return m_isOpen; }

    // Get video dimensions.
    int GetWidth()  const { return m_width; }
    int GetHeight() const { return m_height; }

    // Get video duration in seconds.
    double GetDuration() const { return m_duration; }

    // Get current playback position in seconds.
    double GetCurrentTime() const;

    // Playback controls.
    void Play();
    void Pause();
    void TogglePlayPause();
    bool IsPlaying() const { return m_playing; }

    // Seek to a specific time in seconds.
    void Seek(double timeInSeconds);

    // Advance one frame if playing. Returns ImGui texture ID.
    // Call once per frame from the main thread.
    void* Update();

    // Shutdown — release all resources.
    void Shutdown();

private:
    void UploadFrame(const uint8_t* rgba, int width, int height);
    void DestroyTexture();

    // FFmpeg contexts.
    AVFormatContext* m_formatCtx  = nullptr;
    AVCodecContext*  m_codecCtx   = nullptr;
    AVFrame*         m_frame      = nullptr;
    AVFrame*         m_rgbaFrame  = nullptr;
    SwsContext*      m_swsCtx     = nullptr;
    AVPacket*        m_packet     = nullptr;
    int              m_videoStream = -1;

    // Video info.
    int    m_width    = 0;
    int    m_height   = 0;
    double m_duration = 0.0;
    double m_timeBase = 0.0;
    bool   m_isOpen   = false;
    bool   m_playing  = false;

    // Timing.
    double m_frameDuration = 0.0;  // seconds per frame
    double m_lastFrameTime = 0.0;
    double m_currentPts    = 0.0;

    // Vulkan texture.
    vk::raii::Device*         m_device         = nullptr;
    vk::raii::PhysicalDevice* m_physicalDevice = nullptr;
    vk::raii::CommandPool*    m_commandPool    = nullptr;
    vk::raii::Queue*          m_graphicsQueue  = nullptr;

    vk::raii::Sampler      m_sampler      = nullptr;
    vk::raii::Image        m_textureImage = nullptr;
    vk::raii::DeviceMemory m_textureMemory = nullptr;
    vk::raii::ImageView    m_textureView  = nullptr;
    void*                  m_imguiTexID   = nullptr;

    bool m_needsUpload = false;

    uint32_t FindMemoryType(uint32_t typeFilter,
                            vk::MemoryPropertyFlags properties);
};