#include "app/Application.h"
#include "app/Config.h"
#include "core/AssetLibrary.h"
#include "ui/MainLayout.h"
#include "ui/PanelContext.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

// ============================================================================
//  Constants
// ============================================================================

#ifdef NDEBUG
static constexpr bool kUseValidationLayers = false;
#else
static constexpr bool kUseValidationLayers = true;
#endif

static const std::vector<const char*> kValidationLayers =
{
    "VK_LAYER_KHRONOS_validation"
};

static const std::vector<const char*> kDeviceExtensions =
{
    VK_KHR_SWAPCHAIN_EXTENSION_NAME
};

// ============================================================================
//  Construction / Destruction
// ============================================================================

Application::Application()  = default;
Application::~Application() = default; // RAII members auto-cleanup in reverse

// ============================================================================
//  Run — main entry point
// ============================================================================

void Application::Run()
{
    Config config;

    CreateWindow();
    CreateInstance();
    CreateSurface();
    PickPhysicalDevice();
    CreateDevice();
    CreateSwapchain();
    CreateSwapchainImageViews();
    InitImGui();
    CreateCommandPoolAndBuffers();
    CreateSyncObjects();

    // ── Asset library (database + scanner) ──
    AssetLibrary library;
    std::filesystem::path dbPath = config.Get().dbPath;
    if (dbPath.empty())
    {
        dbPath = std::filesystem::path(getenv("USERPROFILE")) / ".mole" / "mole.db";
    }

    if (!library.Open(dbPath))
    {
        std::fprintf(stderr, "Failed to open asset database: %s\n",
                     dbPath.string().c_str());
    }

    MainLayout layout;
    layout.Init({ &m_device, &m_physicalDevice, &m_commandPool, &m_graphicsQueue });

    // ── Main loop ──
    while (m_running)
    {
        // ── Event processing ──
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            ImGui_ImplSDL3_ProcessEvent(&event);

            if (event.type == SDL_EVENT_QUIT)
            {
                m_running = false;
            }

            if (event.type == SDL_EVENT_WINDOW_RESIZED &&
                event.window.windowID == m_windowID)
            {
                m_swapchainOutdated = true;
            }
        }

        // ── Flush scanner results into database (main thread only) ──
        library.FlushScanResults();

        // ── ImGui frame ──
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        layout.Draw(library);

        ImGui::Render();

        // ── Wait for in-flight fence & reset ──
        // Must wait BEFORE acquireNextImage to ensure the imageAvailableSemaphore
        // from the previous frame has no pending operations.
        static_cast<void>(m_device.waitForFences({ *m_inFlightFence }, VK_TRUE, UINT64_MAX));
        m_device.resetFences({ *m_inFlightFence });

        // ── Acquire swapchain image ──
        uint32_t imageIndex = 0;
        auto acquireResult = m_swapchain.acquireNextImage(
            UINT64_MAX,
            *m_imageAvailableSemaphore,
            {}
        );

        if (acquireResult.result == vk::Result::eErrorOutOfDateKHR)
        {
            RecreateSwapchain();

            continue;
        }

        if (acquireResult.result == vk::Result::eSuboptimalKHR || m_swapchainOutdated)
        {
            m_swapchainOutdated = false;
            RecreateSwapchain();

            continue;
        }

        imageIndex = acquireResult.value;

        // ── Record command buffer ──
        m_commandBuffers[imageIndex].reset({});
        RecordCommandBuffer(m_commandBuffers[imageIndex],imageIndex);

        // ── Submit ──
        vk::PipelineStageFlags waitStage = vk::PipelineStageFlagBits::eColorAttachmentOutput;

        vk::SubmitInfo submitInfo
        (
            1,
            &*m_imageAvailableSemaphore,
            &waitStage,
            1,
            &*m_commandBuffers[imageIndex],
            1,
            &*m_renderFinishedSemaphores[imageIndex]
        );

        m_graphicsQueue.submit(submitInfo, *m_inFlightFence);

        // ── Present ──
        vk::PresentInfoKHR presentInfo
        (
            1,
            &*m_renderFinishedSemaphores[imageIndex],
            1,
            &*m_swapchain,
            &imageIndex
        );

        try
        {
            static_cast<void>(m_presentQueue.presentKHR(presentInfo));
        }
        catch (vk::OutOfDateKHRError&)
        {
            RecreateSwapchain();
        }
        catch (vk::Error& err)
        {
            std::fprintf(stderr, "Present failed: %s\n", err.what());

            break;
        }
    }

    // ── Cleanup ──
    // Wait for device idle *before* RAII destructors fire.
    m_device.waitIdle();
    ShutdownImGui();
}

// ============================================================================
//  CreateWindow
// ============================================================================

void Application::CreateWindow()
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        std::exit(1);
    }

    m_window = SDL_CreateWindow("mole — Asset Manager",
                                1280, 800,
                                SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (m_window == nullptr)
    {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        std::exit(1);
    }

    m_windowID = SDL_GetWindowID(m_window);
}

// ============================================================================
//  CreateInstance
// ============================================================================

void Application::CreateInstance()
{
    // --- Gather SDL3-required Vulkan instance extensions -------------------
    uint32_t sdlExtCount = 0;
    const char* const* sdlExtensions = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);

    std::vector<const char*> extensions(sdlExtensions,
                                        sdlExtensions + sdlExtCount);
    if (kUseValidationLayers)
    {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    // --- Application info --------------------------------------------------
    vk::ApplicationInfo appInfo
    (
        "mole",
        VK_MAKE_VERSION(0, 1, 0),
        "mole",
        VK_MAKE_VERSION(0, 1, 0),
        VK_API_VERSION_1_3
    );

    // --- Debug messenger create info ───────────────────────────────────────
    // 5-arg constructor taking raw PFN_vk* type is the non-deprecated overload.
    vk::DebugUtilsMessengerCreateInfoEXT debugInfo
    (
        {},
        vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
            vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
        vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
            vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
            vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance,
        PFN_vkDebugUtilsMessengerCallbackEXT(DebugCallback),
        nullptr
    );

    // --- Instance create info ----------------------------------------------
    vk::InstanceCreateInfo instanceInfo
    (
        {},
        &appInfo,
        kUseValidationLayers
            ? static_cast<uint32_t>(kValidationLayers.size())
            : 0u,
        kUseValidationLayers
            ? kValidationLayers.data()
            : nullptr,
        static_cast<uint32_t>(extensions.size()),
        extensions.data()
    );

    if (kUseValidationLayers)
    {
        instanceInfo.pNext = &debugInfo;
    }

    m_instance = vk::raii::Instance(m_context, instanceInfo);

    // --- Create debug messenger separately (more flexible) -----------------
    if (kUseValidationLayers)
    {
        m_debugMessenger = vk::raii::DebugUtilsMessengerEXT(m_instance, debugInfo);
    }
}

// ============================================================================
//  CreateSurface  (SDL3 -> VkSurfaceKHR)
// ============================================================================

void Application::CreateSurface()
{
    VkSurfaceKHR rawSurface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(m_window, *m_instance, nullptr, &rawSurface))
    {
        std::fprintf(stderr, "SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
        std::exit(1);
    }

    // Wrap raw VkSurfaceKHR in RAII handle.
    m_surface = vk::raii::SurfaceKHR(m_instance, rawSurface);
}

// ============================================================================
//  PickPhysicalDevice
// ============================================================================

void Application::PickPhysicalDevice()
{
    auto devices = m_instance.enumeratePhysicalDevices();
    for (auto& device : devices)
    {
        if (CheckDeviceSuitable(device))
        {
            m_physicalDevice = std::move(device);

            break;
        }
    }

    if (*m_physicalDevice == VK_NULL_HANDLE)
    {
        std::fprintf(stderr, "No suitable Vulkan physical device found.\n");
        std::exit(1);
    }
}

bool Application::CheckDeviceSuitable(vk::PhysicalDevice device) const
{
    // --- Vulkan 1.3 + dynamicRendering check ------------------------------
    auto props = device.getProperties2<vk::PhysicalDeviceProperties2,
                                       vk::PhysicalDeviceVulkan13Properties>();
    auto vulkan13Props = props.get<vk::PhysicalDeviceVulkan13Properties>();
    if (vulkan13Props.minSubgroupSize == 0)  // proxy for Vulkan 1.3 support
    {
        // Fall back: check apiVersion directly
        auto deviceProps = device.getProperties();
        if (deviceProps.apiVersion < VK_API_VERSION_1_3)
        {
            return false;
        }
    }

    auto features = device.getFeatures2<vk::PhysicalDeviceFeatures2,
                                         vk::PhysicalDeviceVulkan13Features>();
    auto vulkan13Features = features.get<vk::PhysicalDeviceVulkan13Features>();
    if (!vulkan13Features.dynamicRendering || !vulkan13Features.synchronization2)
    {
        return false;
    }

    // --- Queue families ----------------------------------------------------
    auto queueProps = device.getQueueFamilyProperties();

    int graphicsIdx = -1;
    int presentIdx  = -1;

    for (uint32_t i = 0; i < static_cast<uint32_t>(queueProps.size()); ++i)
    {
        if (queueProps[i].queueFlags & vk::QueueFlagBits::eGraphics)
        {
            graphicsIdx = static_cast<int>(i);
        }

        if (device.getSurfaceSupportKHR(i, *m_surface))
        {
            presentIdx = static_cast<int>(i);
        }
    }

    if (graphicsIdx < 0 || presentIdx < 0)
    {
        return false;
    }

    // --- Device extensions -------------------------------------------------
    auto availableExts = device.enumerateDeviceExtensionProperties();

    for (auto& required : kDeviceExtensions)
    {
        bool found = false;

        for (auto& avail : availableExts)
        {
            if (std::strcmp(required, avail.extensionName) == 0)
            {
                found = true;

                break;
            }
        }

        if (!found)
        {
            return false;
        }
    }

    return true;
}

// ============================================================================
//  CreateDevice  (logical device + queues)
// ============================================================================

void Application::CreateDevice()
{
    auto queueProps = m_physicalDevice.getQueueFamilyProperties();

    for (uint32_t i = 0; i < static_cast<uint32_t>(queueProps.size()); ++i)
    {
        if (queueProps[i].queueFlags & vk::QueueFlagBits::eGraphics)
        {
            m_graphicsQueueIndex = i;
        }

        if (m_physicalDevice.getSurfaceSupportKHR(i, *m_surface))
        {
            m_presentQueueIndex = i;
        }
    }

    // --- Queue creation ----------------------------------------------------
    float               queuePriority    = 1.0f;
    std::vector<uint32_t> uniqueQueues   = { m_graphicsQueueIndex };

    if (m_presentQueueIndex != m_graphicsQueueIndex)
    {
        uniqueQueues.push_back(m_presentQueueIndex);
    }

    std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;
    for (auto idx : uniqueQueues)
    {
        queueCreateInfos.emplace_back
        (
            vk::DeviceQueueCreateInfo({}, idx, 1, &queuePriority)
        );
    }

    // --- Device features via StructureChain --------------------------------
    vk::PhysicalDeviceVulkan13Features vulkan13Features;
    vulkan13Features.setDynamicRendering(VK_TRUE);
    vulkan13Features.setSynchronization2(VK_TRUE);

    vk::PhysicalDeviceFeatures2 features2;
    features2.setPNext(&vulkan13Features);

    // --- Device creation ---------------------------------------------------
    // Device layers are deprecated since Vulkan 1.0 — always pass 0 / nullptr.
    vk::DeviceCreateInfo deviceInfo(
        {},
        static_cast<uint32_t>(queueCreateInfos.size()),
        queueCreateInfos.data(),
        0,
        nullptr,
        static_cast<uint32_t>(kDeviceExtensions.size()),
        kDeviceExtensions.data()
    );
    deviceInfo.setPNext(&features2);

    m_device = vk::raii::Device(m_physicalDevice, deviceInfo);

    // --- Retrieve queues ---------------------------------------------------
    m_graphicsQueue = vk::raii::Queue(m_device, m_graphicsQueueIndex, 0);
    m_presentQueue  = vk::raii::Queue(m_device, m_presentQueueIndex, 0);
}

// ============================================================================
//  ImGui initialization
// ============================================================================

void Application::InitImGui()
{
    // --- ImGui descriptor pool (must stay alive for ImGui lifetime) --------
    vk::DescriptorPoolSize poolSize(vk::DescriptorType::eCombinedImageSampler, 100);

    vk::DescriptorPoolCreateInfo poolInfo
    (
        vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
        100,
        poolSize
    );

    m_imguiDescriptorPool = vk::raii::DescriptorPool(m_device, poolInfo);

    // --- ImGui context -----------------------------------------------------
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGuiIO& io            = ImGui::GetIO();
    io.ConfigFlags        |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename         = nullptr;

    // --- Fonts -------------------------------------------------------------
    // Inter (English) + Symbols Nerd Font (icons) + SimHei (CJK fallback).
    // Fonts are loaded from assets/fonts/ relative to the executable.
    {
        // Resolve font directory from executable path.
        std::filesystem::path fontDir = std::filesystem::path(SDL_GetBasePath()) / "assets" / "fonts";

        // If running from build dir, try project root as fallback.
        if (!std::filesystem::exists(fontDir / "Inter.ttf"))
        {
            fontDir = std::filesystem::current_path() / "assets" / "fonts";
        }

        float fontSize = 16.0f;

        // Main font: Inter.
        std::string interPath = (fontDir / "Inter.ttf").string();
        io.Fonts->AddFontFromFileTTF(interPath.c_str(), fontSize, nullptr,
                                      io.Fonts->GetGlyphRangesDefault());

        // Merge NerdFont icons.
        std::string nerdPath = (fontDir / "SymbolsNerdFont.ttf").string();
        if (std::filesystem::exists(fontDir / "SymbolsNerdFont.ttf"))
        {
            ImFontConfig iconConfig;
            iconConfig.MergeMode  = true;
            iconConfig.PixelSnapH = true;
            iconConfig.OversampleH = 1;
            iconConfig.OversampleV = 1;

            // NerdFont icon ranges (Private Use Area).
            static const ImWchar iconRanges[] =
            {
                0xE0B0, 0xE0D4,  // Powerline
                0xF001, 0xF8FF,  // Seti-UI / Custom / Dev / Weather / etc.
                0
            };

            io.Fonts->AddFontFromFileTTF(nerdPath.c_str(), fontSize - 2.0f,
                                          &iconConfig, iconRanges);
        }

        // Merge CJK fallback (SimHei).
        std::string cjkPath = "C:/Windows/Fonts/simhei.ttf";
        if (std::filesystem::exists(cjkPath))
        {
            ImFontConfig cjkConfig;
            cjkConfig.MergeMode  = true;
            cjkConfig.PixelSnapH = true;
            cjkConfig.OversampleH = 1;
            cjkConfig.OversampleV = 1;

            io.Fonts->AddFontFromFileTTF(cjkPath.c_str(), fontSize,
                                          &cjkConfig,
                                          io.Fonts->GetGlyphRangesChineseFull());
        }
    }

    // --- Backends ----------------------------------------------------------
    ImGui_ImplSDL3_InitForVulkan(m_window);

    VkFormat colorFormat = static_cast<VkFormat>(m_swapchainFormat);

    VkPipelineRenderingCreateInfoKHR pipelineRenderingInfo{};
    pipelineRenderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    pipelineRenderingInfo.colorAttachmentCount = 1;
    pipelineRenderingInfo.pColorAttachmentFormats = &colorFormat;

    ImGui_ImplVulkan_InitInfo initInfo  = {};
    initInfo.ApiVersion                 = VK_API_VERSION_1_3;
    initInfo.Instance                   = *m_instance;
    initInfo.PhysicalDevice             = *m_physicalDevice;
    initInfo.Device                     = *m_device;
    initInfo.QueueFamily                = m_graphicsQueueIndex;
    initInfo.Queue                      = *m_graphicsQueue;
    initInfo.DescriptorPool             = *m_imguiDescriptorPool;
    initInfo.MinImageCount              = 2;
    initInfo.ImageCount                 = static_cast<uint32_t>(m_swapchainImageViews.size());
    initInfo.UseDynamicRendering        = true;
    initInfo.PipelineInfoMain.PipelineRenderingCreateInfo = pipelineRenderingInfo;
    initInfo.CheckVkResultFn            = [](VkResult r)
    {
        if (r != VK_SUCCESS)
        {
            std::fprintf(stderr, "ImGui Vulkan error: %d\n", r);
        }
    };

    if (!ImGui_ImplVulkan_Init(&initInfo))
    {
        std::fprintf(stderr, "ImGui_ImplVulkan_Init failed.\n");
        std::exit(1);
    }
}

void Application::ShutdownImGui()
{
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyPlatformWindows();
    ImGui::DestroyContext();
}

// ============================================================================
//  Swapchain
// ============================================================================

void Application::CreateSwapchain()
{
    // --- Surface capabilities ----------------------------------------------
    auto caps = m_physicalDevice.getSurfaceCapabilitiesKHR(*m_surface);

    // --- Format ------------------------------------------------------------
    auto formats   = m_physicalDevice.getSurfaceFormatsKHR(*m_surface);
    m_swapchainFormat = vk::Format::eB8G8R8A8Unorm;

    for (auto& f : formats)
    {
        if (f.format == vk::Format::eB8G8R8A8Unorm &&
            f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear)
        {
            m_swapchainFormat = f.format;

            break;
        }
    }

    // --- Present mode (prefer Mailbox) -------------------------------------
    auto presentModes   = m_physicalDevice.getSurfacePresentModesKHR(*m_surface);
    vk::PresentModeKHR presentMode = vk::PresentModeKHR::eFifo;

    for (auto pm : presentModes)
    {
        if (pm == vk::PresentModeKHR::eMailbox)
        {
            presentMode = pm;

            break;
        }
    }

    // --- Extent ------------------------------------------------------------
    if (caps.currentExtent.width != UINT32_MAX)
    {
        m_swapchainExtent = caps.currentExtent;
    }
    else
    {
        int w = 0;
        int h = 0;

        SDL_GetWindowSizeInPixels(m_window, &w, &h);

        m_swapchainExtent.width  = std::clamp(static_cast<uint32_t>(w),
                                              caps.minImageExtent.width,
                                              caps.maxImageExtent.width);
        m_swapchainExtent.height = std::clamp(static_cast<uint32_t>(h),
                                              caps.minImageExtent.height,
                                              caps.maxImageExtent.height);
    }

    // --- Image count -------------------------------------------------------
    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount)
    {
        imageCount = caps.maxImageCount;
    }

    // --- Swapchain creation ------------------------------------------------
    vk::SwapchainCreateInfoKHR swapchainInfo
    (
        {},
        *m_surface,
        imageCount,
        m_swapchainFormat,
        vk::ColorSpaceKHR::eSrgbNonlinear,
        m_swapchainExtent,
        1,
        vk::ImageUsageFlagBits::eColorAttachment,
        (m_graphicsQueueIndex != m_presentQueueIndex)
            ? vk::SharingMode::eConcurrent
            : vk::SharingMode::eExclusive,
        (m_graphicsQueueIndex != m_presentQueueIndex)
            ? 2u
            : 0u,
        (m_graphicsQueueIndex != m_presentQueueIndex)
            ? std::array{ m_graphicsQueueIndex, m_presentQueueIndex }.data()
            : nullptr,
        caps.currentTransform,
        vk::CompositeAlphaFlagBitsKHR::eOpaque,
        presentMode,
        VK_TRUE,
        VK_NULL_HANDLE   // oldSwapchain
    );

    m_swapchain = vk::raii::SwapchainKHR(m_device, swapchainInfo);
}

void Application::CreateSwapchainImageViews()
{
    auto images = m_swapchain.getImages();
    m_swapchainImageViews.clear();
    m_swapchainImageViews.reserve(images.size());

    vk::ImageViewCreateInfo viewInfo
    (
        {},
        VK_NULL_HANDLE,
        vk::ImageViewType::e2D,
        m_swapchainFormat,
        {},
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1)
    );

    for (auto& image : images)
    {
        viewInfo.image = image;
        m_swapchainImageViews.emplace_back(m_device, viewInfo);
    }
}

void Application::CreateCommandPoolAndBuffers()
{
    // --- Pool ---
    vk::CommandPoolCreateInfo poolInfo
    (
        vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
        m_graphicsQueueIndex
    );

    m_commandPool = vk::raii::CommandPool(m_device, poolInfo);

    // --- Buffers ---
    auto imageCount   = m_swapchainImageViews.size();
    m_commandBuffers  = m_device.allocateCommandBuffers(
        { *m_commandPool, vk::CommandBufferLevel::ePrimary,
          static_cast<uint32_t>(imageCount) });
}

void Application::CreateSyncObjects()
{
    vk::SemaphoreCreateInfo semInfo{};
    vk::FenceCreateInfo     fenceInfo(vk::FenceCreateFlagBits::eSignaled);

    m_imageAvailableSemaphore = vk::raii::Semaphore(m_device, semInfo);

    m_renderFinishedSemaphores.clear();
    m_renderFinishedSemaphores.reserve(m_swapchainImageViews.size());
    for (size_t i = 0; i < m_swapchainImageViews.size(); ++i)
    {
        m_renderFinishedSemaphores.emplace_back(m_device, semInfo);
    }

    m_inFlightFence = vk::raii::Fence(m_device, fenceInfo);
}

void Application::RecreateSwapchain()
{
    // ── Wait for any in-flight work ──
    m_device.waitIdle();

    // ── Destroy old resources (RAII: just reassign, old handles auto-clean) ──
    // Release order matters: command buffers → image views → swapchain.
    // By clearing these vectors we trigger their destructors immediately.
    m_commandBuffers.clear();
    m_swapchainImageViews.clear();
    m_swapchain.clear();

    // ── Query new window size (minimized → skip) ──
    int w = 0;
    int h = 0;

    SDL_GetWindowSizeInPixels(m_window, &w, &h);
    if (w == 0 || h == 0)
    {
        return;
    }

    // ── Recreate ──
    CreateSwapchain();
    CreateSwapchainImageViews();
    CreateCommandPoolAndBuffers();
    CreateSyncObjects();
}

// ============================================================================
//  RecordCommandBuffer
// ============================================================================

void Application::RecordCommandBuffer(const vk::raii::CommandBuffer& cmd,
                                       uint32_t imageIndex)
{
    cmd.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));

    // --- Image layout transition: undefined → color attachment optimal ─────
    vk::ImageMemoryBarrier2 barrier(
        vk::PipelineStageFlagBits2::eNone,                  // srcStageMask
        vk::AccessFlagBits2::eNone,                          // srcAccessMask
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,  // dstStageMask
        vk::AccessFlagBits2::eColorAttachmentWrite,          // dstAccessMask
        vk::ImageLayout::eUndefined,                         // oldLayout
        vk::ImageLayout::eColorAttachmentOptimal,            // newLayout
        VK_QUEUE_FAMILY_IGNORED,                             // srcQueueFamilyIndex
        VK_QUEUE_FAMILY_IGNORED,                             // dstQueueFamilyIndex
        m_swapchain.getImages()[imageIndex],                 // image
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1)
    );

    vk::DependencyInfo depInfo({}, 0, nullptr, 0, nullptr, 1, &barrier);
    cmd.pipelineBarrier2(depInfo);

    // --- Begin dynamic rendering ───────────────────────────────────────────
    vk::ClearValue clearValue(vk::ClearColorValue(0.12f, 0.12f, 0.14f, 1.0f));

    vk::RenderingAttachmentInfo colorAttachment;
    colorAttachment.setImageView(*m_swapchainImageViews[imageIndex]);
    colorAttachment.setImageLayout(vk::ImageLayout::eColorAttachmentOptimal);
    colorAttachment.setLoadOp(vk::AttachmentLoadOp::eClear);
    colorAttachment.setStoreOp(vk::AttachmentStoreOp::eStore);
    colorAttachment.setClearValue(clearValue);

    vk::RenderingInfo renderingInfo(
        {},                                                  // flags
        vk::Rect2D({0, 0}, m_swapchainExtent),               // renderArea
        1,                                                   // layerCount
        0,                                                   // viewMask
        1,                                                   // colorAttachmentCount
        &colorAttachment,                                    // pColorAttachments
        nullptr,                                             // pDepthAttachment
        nullptr                                              // pStencilAttachment
    );

    cmd.beginRendering(renderingInfo);

    // --- ImGui draw ────────────────────────────────────────────────────────
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(*cmd));

    cmd.endRendering();

    // --- Image layout transition: color attachment optimal → present ──────
    barrier.setSrcStageMask(vk::PipelineStageFlagBits2::eColorAttachmentOutput);
    barrier.setSrcAccessMask(vk::AccessFlagBits2::eColorAttachmentWrite);
    barrier.setDstStageMask(vk::PipelineStageFlagBits2::eNone);
    barrier.setDstAccessMask(vk::AccessFlagBits2::eNone);
    barrier.setOldLayout(vk::ImageLayout::eColorAttachmentOptimal);
    barrier.setNewLayout(vk::ImageLayout::ePresentSrcKHR);
    cmd.pipelineBarrier2(depInfo);

    cmd.end();
}

// ============================================================================
//  Debug messenger callback
// ============================================================================

VKAPI_ATTR VkBool32 VKAPI_CALL
Application::DebugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT  severity,
    VkDebugUtilsMessageTypeFlagsEXT         /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*                                   /*userData*/)
{
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        std::fprintf(stderr, "[Vulkan] ERROR: %s\n", data->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        std::fprintf(stderr, "[Vulkan] WARN:  %s\n", data->pMessage);
    }

    return VK_FALSE;
}