#pragma once

#include "formats/ModelLoader.h"
#include "renderer/OffscreenRenderer.h"

#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#define GLM_FORCE_LEFT_HANDED
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <memory>

// Uniform buffer data (must match common.slang).
struct UniformData
{
    glm::mat4 model;
    glm::mat4 view;
    glm::mat4 projection;
    glm::vec3 lightDir;
    float     _pad0;
    glm::vec3 cameraPos;
    float     _pad1;
    glm::vec3 baseColor;
    float     _pad2;
};

// Orbit camera for 3D model preview.
struct OrbitCamera
{
    float   distance  = 5.0f;
    float   azimuth   = 0.0f;    // radians
    float   elevation = 0.3f;    // radians
    glm::vec3 target   = { 0, 0, 0 };

    glm::mat4 GetViewMatrix() const;
    glm::vec3 GetPosition() const;
};

// Renders 3D models to an offscreen framebuffer with Phong shading.
class ModelRenderer
{
public:
    ModelRenderer()  = default;
    ~ModelRenderer() = default;

    ModelRenderer(const ModelRenderer&) = delete;
    ModelRenderer& operator=(const ModelRenderer&) = delete;

    void Init(vk::raii::Device&        device,
              vk::raii::PhysicalDevice& physicalDevice,
              vk::raii::CommandPool&    commandPool,
              vk::raii::Queue&          graphicsQueue);

    bool LoadModel(const std::filesystem::path& path);
    bool LoadModelFromData(const Model& model);  // Lightweight: no texture loading.
    void* Render(OffscreenRenderer& offscreen, int width, int height);

    OrbitCamera& GetCamera() { return m_camera; }
    void HandleMouseInput(float deltaX, float deltaY, float scrollY,
                          bool leftButton, bool rightButton);
    bool HasModel() const { return m_modelLoaded; }
    void Shutdown();

    // Render a front-view thumbnail of a model and read back RGBA pixels.
    // Returns empty vector on failure. Caller provides Vulkan resources.
    static std::vector<unsigned char> RenderFrontView(
        const std::filesystem::path& path,
        vk::raii::Device& device,
        vk::raii::PhysicalDevice& physicalDevice,
        vk::raii::CommandPool& commandPool,
        vk::raii::Queue& graphicsQueue,
        int width, int height);

private:
    // Per-mesh draw region (index range + texture binding).
    struct DrawRegion
    {
        uint32_t indexOffset = 0;
        uint32_t indexCount  = 0;
        int      texIndex    = -1;  // Index into m_textures, -1 = white fallback.
    };

    // Vulkan texture resources for a single diffuse texture.
    struct TextureResource
    {
        vk::raii::Image       image   = nullptr;
        vk::raii::DeviceMemory memory = nullptr;
        vk::raii::ImageView   view    = nullptr;
    };

    bool CreatePipeline();
    void CreateUniformBuffer();
    void UploadBuffers(const std::vector<Vertex>&   vertices,
                       const std::vector<uint32_t>& indices);
    void UpdateUniforms(int width, int height);
    int  LoadTexture(const std::filesystem::path& path);
    int  LoadTextureFromMemory(const unsigned char* data, unsigned int size,
                               const std::string& formatHint);
    void CreateWhiteFallback();

    vk::raii::Device*        m_device         = nullptr;
    vk::raii::PhysicalDevice* m_physicalDevice = nullptr;
    vk::raii::CommandPool*    m_commandPool    = nullptr;
    vk::raii::Queue*          m_graphicsQueue  = nullptr;

    vk::raii::PipelineLayout m_pipelineLayout = nullptr;
    vk::raii::Pipeline       m_pipeline       = nullptr;

    vk::raii::Buffer         m_uniformBuffer  = nullptr;
    vk::raii::DeviceMemory   m_uniformMemory  = nullptr;

    vk::raii::Buffer         m_vertexBuffer   = nullptr;
    vk::raii::DeviceMemory   m_vertexMemory   = nullptr;
    vk::raii::Buffer         m_indexBuffer    = nullptr;
    vk::raii::DeviceMemory   m_indexMemory    = nullptr;

    // Textures.
    vk::raii::Sampler             m_texSampler = nullptr;
    std::vector<TextureResource>  m_textures;       // Loaded diffuse textures.
    int                           m_whiteTexIndex = -1;

    // Per-mesh draw regions.
    std::vector<DrawRegion> m_drawRegions;

    // Descriptor resources.
    vk::raii::DescriptorPool      m_descriptorPool   = nullptr;
    vk::raii::DescriptorSetLayout m_descriptorLayout = nullptr;
    std::vector<vk::raii::DescriptorSet> m_descriptorSets;

    OrbitCamera m_camera;
    bool m_modelLoaded = false;

    void CreateBuffer(vk::DeviceSize size,
                      vk::BufferUsageFlags usage,
                      vk::MemoryPropertyFlags properties,
                      vk::raii::Buffer& buffer,
                      vk::raii::DeviceMemory& memory);

    uint32_t FindMemoryType(uint32_t typeFilter,
                            vk::MemoryPropertyFlags properties);
};