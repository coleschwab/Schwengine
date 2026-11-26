#pragma once
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <vulkan/vulkan.h>
#include <optional>
#include <algorithm>
#include <deque>
#include <functional>
#include <memory>
#include <vector>
#include <string>
#include <unordered_map>

// Engine component headers
#include "Vector4.h"
#include "Matrix4x4.h"
#include "Array.h"
#include "Descriptors.h" 
#include "Pipeline.h"    
#include "../ecs/components.h"
#include "ModelLoader.h"

constexpr int MAX_SWAPCHAIN_IMAGES = 4;

struct SwapChainSupportDetails {
    VkSurfaceCapabilitiesKHR capabilities{};
    Array<VkSurfaceFormatKHR, 64> formats{};
    Array<VkPresentModeKHR, 16> presentModes{};
    int formatCount = 0;
    int presentModeCount = 0;
};

struct QueueFamilyIndices {
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;

    bool isComplete() {
        return graphicsFamily.has_value() && presentFamily.has_value();
    }
};

struct UniformBufferObject {
    Matrix4x4 view;
    Matrix4x4 projection;
    Vector4 cameraPos;
    Matrix4x4 lightSpaceMatrix;
};

struct PushConstantData {
    Matrix4x4 modelMatrix;
    uint32_t textureIndex;
};

// Each render submission specifies its transform AND which mesh slot in VRAM to draw
struct RenderObject {
    Matrix4x4 transform;
    uint32_t meshID = 0;
};

// Represents one independent model stored in VRAM
struct VulkanMesh {
    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexMemory = VK_NULL_HANDLE;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory indexMemory = VK_NULL_HANDLE;
    uint32_t indexCount = 0;
    std::vector<SubMesh> subMeshes;
};

class Camera;

class VulkanContext {
public:
    VulkanContext();
    ~VulkanContext();

    void initVulkan(HWND hwnd);
    void createSurface(HWND hwnd);
    void listGPUs();
    void pickPhysicalDevice();
    void createLogicalDevice();
    void initSwapChain();
    void drawFrame(const Matrix4x4& viewMatrix, Camera* camera, const std::vector<RenderObject>& sceneObjects);
    void setResizeFlag() { framebufferResized = true; }
    void beginUI();
    void logVRAMBudget();

    std::unique_ptr<Pipeline> graphicsPipeline;
    std::unique_ptr<Pipeline> wireframePipeline;
    std::unique_ptr<Pipeline> transparentPipeline;

    // Uploads a GLB to a new VRAM slot and returns its meshID
    uint32_t uploadMesh(const std::string& filename);
    void freeMesh(uint32_t meshID);

private:
    VkDescriptorPool imguiPool = VK_NULL_HANDLE;
    void createImGuiDescriptorPool();
    void initImGui();

    bool useWireframe = false;
    bool useVSync = true;
    bool enableCulling = false;

    void rebuildPipelines();

    // Window & OS States
    HWND windowHandle = nullptr;
    bool framebufferResized = false;
    void updateUniformBuffer(uint32_t currentImage, const Matrix4x4& viewMatrix, float modelScale);

    // Core Vulkan Instance & Hardware Handles
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue;
    VkQueue presentQueue;

    // Swapchain Subsystem Handles
    VkSwapchainKHR swapChain;
    unsigned int activeImageCount = 0;
    Array<VkImage, MAX_SWAPCHAIN_IMAGES> swapChainImages{};
    VkFormat swapChainImageFormat;
    VkExtent2D swapChainExtent;
    Array<VkImageView, MAX_SWAPCHAIN_IMAGES> swapChainImageViews{};
    Array<VkFramebuffer, MAX_SWAPCHAIN_IMAGES> swapChainFramebuffers{};

    // Global Render Abstractions
    VkRenderPass renderPass;

    // RAII Subsystem Unique Pointers
    std::unique_ptr<Descriptors> descriptors;

    // Depth Stencil Buffers
    VkImage depthImage;
    VkDeviceMemory depthImageMemory;
    VkImageView depthImageView;

    // VRAM Warehouse: all loaded models live here
    std::vector<VulkanMesh> loadedMeshes;
    std::vector<uint32_t> freeMeshSlots; // Recycled indices

    // Legacy single-buffer hooks (to be phased out)
    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexBufferMemory = VK_NULL_HANDLE;
    uint32_t currentVertexCount = 0;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory indexBufferMemory = VK_NULL_HANDLE;
    uint32_t currentIndexCount = 0;

    Matrix4x4 currentViewMatrix;

    void createIndexBuffer(const std::vector<uint32_t>& indices);
    void cleanupIndexBuffer();
    void copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size);

    void createImage(uint32_t width, uint32_t height, uint32_t mipLevels, VkFormat format,
        VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties,
        VkImage& image, VkDeviceMemory& imageMemory);

    VkImageView createImageView(VkImage image, VkFormat format,
        VkImageAspectFlags aspectFlags, uint32_t mipLevels = 1);

    void transitionImageLayout(VkImage image, VkFormat format,
        VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels = 1);

    void generateMipmaps(VkImage image, VkFormat imageFormat,
        int32_t texWidth, int32_t texHeight, uint32_t mipLevels);

    // Uniform Buffers
    Array<VkBuffer, MAX_SWAPCHAIN_IMAGES> uniformBuffers{};
    Array<VkDeviceMemory, MAX_SWAPCHAIN_IMAGES> uniformBuffersMemory{};
    Array<void*, MAX_SWAPCHAIN_IMAGES> uniformBuffersMapped{};
    Array<VkBuffer, MAX_SWAPCHAIN_IMAGES> lightBuffers{};
    Array<VkDeviceMemory, MAX_SWAPCHAIN_IMAGES> lightBuffersMemory{};
    Array<VkBuffer, MAX_SWAPCHAIN_IMAGES> instanceBuffers{};
    Array<VkDeviceMemory, MAX_SWAPCHAIN_IMAGES> instanceBuffersMemory{};
    Array<void*, MAX_SWAPCHAIN_IMAGES> instanceBuffersMapped{};

    // Command Management
    VkCommandPool commandPool = VK_NULL_HANDLE;
    Array<VkCommandBuffer, MAX_SWAPCHAIN_IMAGES> commandBuffers{};

    // Sync Objects
    Array<VkSemaphore, MAX_SWAPCHAIN_IMAGES> imageAvailableSemaphores{};
    Array<VkSemaphore, MAX_SWAPCHAIN_IMAGES> renderFinishedSemaphores{};
    Array<VkFence, MAX_SWAPCHAIN_IMAGES> inFlightFences{};
    size_t currentFrame = 0;

    // Equirectangular HDR source (can be destroyed after cubemap generation if you want)
    VkImage        hdrImage = VK_NULL_HANDLE;
    VkDeviceMemory hdrImageMemory = VK_NULL_HANDLE;
    VkImageView    hdrImageView = VK_NULL_HANDLE;

    // 6-layer Environment Cubemap
    VkImage        envCubemapImage = VK_NULL_HANDLE;
    VkDeviceMemory envCubemapMemory = VK_NULL_HANDLE;
    VkImageView    envCubemapView = VK_NULL_HANDLE; // VK_IMAGE_VIEW_TYPE_CUBE (for fragment shader)
    VkImageView    envCubemapStorageView = VK_NULL_HANDLE; // VK_IMAGE_VIEW_TYPE_2D_ARRAY (for compute shader)
    VkSampler      iblSampler = VK_NULL_HANDLE;

    void loadHDREnvironment(const std::string& filename);
    void createEnvCubemap(uint32_t size = 512);

    void transitionCubemapLayout(VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels = 1);
    void convertEquirectToCubemap(uint32_t size = 512);

    // Low-Level Internal Query Helpers
    SwapChainSupportDetails querySwapChainSupport(VkPhysicalDevice device);
    VkSurfaceFormatKHR chooseSwapSurfaceFormat(const SwapChainSupportDetails& support);
    VkPresentModeKHR chooseSwapPresentMode(const SwapChainSupportDetails& support);
    VkExtent2D chooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities);

    bool isDeviceSuitable(VkPhysicalDevice device);
    QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device);

    std::deque<std::function<void()>> deletionQueue;

    void createImageViews();
    void createRenderPass();
    void createFramebuffers();
    void createDepthResources();
    void createUniformBuffers();
    void createCommandPool();
    void createCommandBuffers();
    void createSyncObjects();

    uint32_t maxTextureSize = 2048;

    struct CachedTextureSource {
        std::vector<unsigned char> rgbaPixels;
        int width = 0;
        int height = 0;
        bool isLinear = false;
    };
    std::vector<CachedTextureSource> cachedTextureSources;

    void reloadTexturesWithCap(uint32_t newMaxSize);

    std::vector<std::string> availableMeshes;
    int currentMeshIndex = 0;
    float currentMeshScale = 1.0f;

    void scanAssetsFolder();
    void cleanupVertexBuffer();

    // Directional Shadow Map (PCF)
    static constexpr uint32_t SHADOW_MAP_SIZE = 2048;
    VkImage shadowImage = VK_NULL_HANDLE;
    VkDeviceMemory shadowImageMemory = VK_NULL_HANDLE;
    VkImageView shadowImageView = VK_NULL_HANDLE;
    VkSampler shadowSampler = VK_NULL_HANDLE;
    VkRenderPass shadowRenderPass = VK_NULL_HANDLE;
    VkFramebuffer shadowFramebuffer = VK_NULL_HANDLE;
    std::unique_ptr<Pipeline> shadowPipeline;
    Matrix4x4 currentLightSpaceMatrix;

    void updateLightBuffer(uint32_t currentImage, const std::vector<RenderObject>& sceneObjects);
    void createShadowResources();
    void createShadowRenderPass();
    void createShadowFramebuffer();
    void createShadowPipeline();
    void recordShadowPass(VkCommandBuffer commandBuffer, uint32_t imageIndex, const std::unordered_map<uint32_t, std::vector<InstanceData>>& batchedInstances);
    VkPipeline shadowRawPipeline = VK_NULL_HANDLE;
    VkPipelineLayout shadowPipelineLayout = VK_NULL_HANDLE;

    // Diffuse Irradiance Cubemap (32x32)
    VkImage        irradianceImage = VK_NULL_HANDLE;
    VkDeviceMemory irradianceMemory = VK_NULL_HANDLE;
    VkImageView    irradianceView = VK_NULL_HANDLE; // CUBE (fragment)
    VkImageView    irradianceStorageView = VK_NULL_HANDLE; // 2D_ARRAY (compute)

    // Prefiltered Specular Cubemap (128x128, 5 mip levels)
    static constexpr uint32_t PREFILTER_MIP_LEVELS = 5;
    VkImage        prefilterImage = VK_NULL_HANDLE;
    VkDeviceMemory prefilterMemory = VK_NULL_HANDLE;
    VkImageView    prefilterView = VK_NULL_HANDLE; // CUBE, all 5 mips (fragment)

    // BRDF Integration LUT (512x512, RG16F)
    VkImage        brdfLUTImage = VK_NULL_HANDLE;
    VkDeviceMemory brdfLUTMemory = VK_NULL_HANDLE;
    VkImageView    brdfLUTView = VK_NULL_HANDLE; // 2D (compute + fragment)

    void createIBLResources();
    void generateIrradianceMap(uint32_t size = 32);
    void generatePrefilteredMap(uint32_t baseSize = 128);
    void generateBRDFLUT(uint32_t size = 512);

    // Texture Pipeline
    std::vector<VkImage> textureImages;
    std::vector<VkDeviceMemory> textureImageMemories;
    std::vector<VkImageView> textureImageViews;
    VkSampler textureSampler = VK_NULL_HANDLE;
    std::vector<SubMesh> currentSubMeshes;

    // Cached Point-Light Shadow Cubemap Array
    static constexpr uint32_t MAX_POINT_SHADOW_LIGHTS = 24;
    static constexpr uint32_t POINT_SHADOW_MAP_SIZE = 512;

    VkImage pointShadowImage = VK_NULL_HANDLE;
    VkDeviceMemory pointShadowMemory = VK_NULL_HANDLE;
    VkImageView pointShadowCubeArrayView = VK_NULL_HANDLE;
    VkSampler pointShadowSampler = VK_NULL_HANDLE;
    VkRenderPass pointShadowRenderPass = VK_NULL_HANDLE;
    VkPipeline pointShadowPipeline = VK_NULL_HANDLE;
    VkPipelineLayout pointShadowPipelineLayout = VK_NULL_HANDLE;

    std::vector<VkImageView> pointShadowFaceViews;
    std::vector<VkFramebuffer> pointShadowFramebuffers;
    bool pointShadowsDirty = true;

    void createPointShadowResources();
    void createPointShadowRenderPass();
    void createPointShadowFramebuffers();
    void createPointShadowPipeline();
    void recordPointShadowPass(
        VkCommandBuffer commandBuffer,
        uint32_t imageIndex,
        const std::vector<RenderObject>& sceneObjects,
        const std::unordered_map<uint32_t, std::vector<InstanceData>>& batchedInstances
    );

    void createTextureImage(unsigned char* pixels, int texWidth, int texHeight, bool isLinear = false);

    void recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex, const std::vector<RenderObject>& sceneObjects, const Matrix4x4& viewProj);
    void createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, VkBuffer& buffer, VkDeviceMemory& bufferMemory);
    void cleanupSwapChain();
    void recreateSwapChain();
    VkCommandBuffer beginSingleTimeCommands();
    void endSingleTimeCommands(VkCommandBuffer commandBuffer);
    void copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height);
    void cleanupTexture();
    void createTextureSampler();

    VkFormat findDepthFormat();
    VkFormat findSupportedFormat(VkFormat* candidates, int candidateCount, VkImageTiling tiling, VkFormatFeatureFlags features);
    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties);

    std::vector<SceneLightSpawn> importedLights;
};