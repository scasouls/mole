#pragma once

#include <vulkan/vulkan_raii.hpp>

// Shared Vulkan resources passed to UI panels for initialization.
struct PanelContext
{
    vk::raii::Device*         device         = nullptr;
    vk::raii::PhysicalDevice* physicalDevice = nullptr;
    vk::raii::CommandPool*    commandPool    = nullptr;
    vk::raii::Queue*          graphicsQueue  = nullptr;
};
