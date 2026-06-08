#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan_raii.hpp>
#include <vector>
#include <cstdint>

class Application
{
public:
    Application();
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void Run();

private:
    // ── Member variables ────────────────────────────────────────────────────
    // Declared in initialization order; destructors run in reverse order.
    vk::raii::Context                 m_context               {};
    vk::raii::Instance                m_instance              = nullptr;
    vk::raii::DebugUtilsMessengerEXT  m_debugMessenger        = nullptr;

    vk::raii::SurfaceKHR              m_surface               = nullptr;
    vk::raii::PhysicalDevice          m_physicalDevice        = nullptr;
    vk::raii::Device                  m_device                = nullptr;

    vk::raii::Queue                   m_graphicsQueue         = nullptr;
    vk::raii::Queue                   m_presentQueue          = nullptr;
    uint32_t                          m_graphicsQueueIndex    = UINT32_MAX;
    uint32_t                          m_presentQueueIndex     = UINT32_MAX;

    vk::raii::DescriptorPool          m_imguiDescriptorPool   = nullptr;

    vk::Format                        m_swapchainFormat       = vk::Format::eUndefined;
    vk::Extent2D                      m_swapchainExtent       = { 0u, 0u };
    vk::raii::SwapchainKHR            m_swapchain             = nullptr;
    std::vector<vk::raii::ImageView>  m_swapchainImageViews;

    vk::raii::CommandPool             m_commandPool           = nullptr;
    std::vector<vk::raii::CommandBuffer> m_commandBuffers;

    vk::raii::Semaphore               m_imageAvailableSemaphore = nullptr;
    std::vector<vk::raii::Semaphore>  m_renderFinishedSemaphores;
    vk::raii::Fence                   m_inFlightFence           = nullptr;

    SDL_Window*                       m_window                = nullptr;
    SDL_WindowID                      m_windowID              = 0;

    bool                              m_running               = true;
    bool                              m_swapchainOutdated     = false;

    // ── Private methods ─────────────────────────────────────────────────────
    void CreateWindow();
    void CreateInstance();
    void CreateSurface();
    void PickPhysicalDevice();
    void CreateDevice();
    void InitImGui();

    void CreateSwapchain();
    void CreateSwapchainImageViews();
    void CreateCommandPoolAndBuffers();
    void CreateSyncObjects();

    void ShutdownImGui();
    void RecreateSwapchain();
    void RecordCommandBuffer(const vk::raii::CommandBuffer& cmd,
                             uint32_t imageIndex);

    bool CheckDeviceSuitable(vk::PhysicalDevice device) const;

    static VKAPI_ATTR VkBool32 VKAPI_CALL
    DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT  severity,
                  VkDebugUtilsMessageTypeFlagsEXT         type,
                  const VkDebugUtilsMessengerCallbackDataEXT* data,
                  void*                                   userData);
};