#include "VulkanContext.h"
#include "Vertex.h"
#include "Array.h"
#include "camera.h"

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_vulkan.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace {
    Matrix4x4 makeVulkanOrtho(float left, float right, float bottom, float top, float nearP, float farP) {
        Matrix4x4 res;
        for (int i = 0; i < 16; ++i) res.m[i] = 0.0f;

        float rl = right - left;
        float tb = top - bottom;
        float fn = farP - nearP;

        res.m[0] = 2.0f / rl;
        res.m[5] = -2.0f / tb; // Vulkan NDC Y points down
        res.m[10] = -1.0f / fn; // Vulkan depth [0, 1]
        res.m[12] = -(right + left) / rl;
        res.m[13] = (top + bottom) / tb;
        res.m[14] = -nearP / fn;
        res.m[15] = 1.0f;
        return res;
    }

    void extractFrustumPlanes(const Matrix4x4& vp, Vector4 planes[6]) {
        planes[0] = Vector4(vp.m[3] + vp.m[0], vp.m[7] + vp.m[4], vp.m[11] + vp.m[8], vp.m[15] + vp.m[12]);
        planes[1] = Vector4(vp.m[3] - vp.m[0], vp.m[7] - vp.m[4], vp.m[11] - vp.m[8], vp.m[15] - vp.m[12]);
        planes[2] = Vector4(vp.m[3] + vp.m[1], vp.m[7] + vp.m[5], vp.m[11] + vp.m[9], vp.m[15] + vp.m[13]);
        planes[3] = Vector4(vp.m[3] - vp.m[1], vp.m[7] - vp.m[5], vp.m[11] - vp.m[9], vp.m[15] - vp.m[13]);
        planes[4] = Vector4(vp.m[2], vp.m[6], vp.m[10], vp.m[14]);
        planes[5] = Vector4(vp.m[3] - vp.m[2], vp.m[7] - vp.m[6], vp.m[11] - vp.m[10], vp.m[15] - vp.m[14]);
    }

    bool isBoxInFrustum(const AABB& localBox, const Matrix4x4& model, const Vector4 planes[6]) {
        Vector4 corners[8] = {
            model * Vector4(localBox.minBounds.x, localBox.minBounds.y, localBox.minBounds.z, 1.0f),
            model * Vector4(localBox.maxBounds.x, localBox.minBounds.y, localBox.minBounds.z, 1.0f),
            model * Vector4(localBox.minBounds.x, localBox.maxBounds.y, localBox.minBounds.z, 1.0f),
            model * Vector4(localBox.maxBounds.x, localBox.maxBounds.y, localBox.minBounds.z, 1.0f),
            model * Vector4(localBox.minBounds.x, localBox.minBounds.y, localBox.maxBounds.z, 1.0f),
            model * Vector4(localBox.maxBounds.x, localBox.minBounds.y, localBox.maxBounds.z, 1.0f),
            model * Vector4(localBox.minBounds.x, localBox.maxBounds.y, localBox.maxBounds.z, 1.0f),
            model * Vector4(localBox.maxBounds.x, localBox.maxBounds.y, localBox.maxBounds.z, 1.0f),
        };

        for (int p = 0; p < 6; ++p) {
            int outsideCount = 0;
            for (int c = 0; c < 8; ++c) {
                float dist = planes[p].x * corners[c].x + planes[p].y * corners[c].y + planes[p].z * corners[c].z + planes[p].w;
                if (dist < 0.0f) {
                    outsideCount++;
                }
            }
            if (outsideCount == 8) return false;
        }
        return true;
    }
}

VulkanContext::VulkanContext()
    : instance(VK_NULL_HANDLE),
    surface(VK_NULL_HANDLE),
    physicalDevice(VK_NULL_HANDLE),
    device(VK_NULL_HANDLE),
    graphicsQueue(VK_NULL_HANDLE),
    presentQueue(VK_NULL_HANDLE),
    swapChain(VK_NULL_HANDLE),
    swapChainImageFormat(VK_FORMAT_UNDEFINED),
    renderPass(VK_NULL_HANDLE),
    depthImage(VK_NULL_HANDLE),
    depthImageMemory(VK_NULL_HANDLE),
    depthImageView(VK_NULL_HANDLE),
    vertexBuffer(VK_NULL_HANDLE),
    vertexBufferMemory(VK_NULL_HANDLE),
    activeImageCount(0),
    currentVertexCount(0)
{
    swapChainExtent = { 0, 0 };
}

VulkanContext::~VulkanContext() {
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
    }

    graphicsPipeline.reset();
    wireframePipeline.reset();
    transparentPipeline.reset();
    shadowPipeline.reset();
    descriptors.reset();

    cleanupVertexBuffer();
    cleanupIndexBuffer();
    cleanupTexture();
    cleanupSwapChain();

    // Free all dynamically loaded 3D models in the warehouse
    for (auto& mesh : loadedMeshes) {
        if (mesh.vertexBuffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, mesh.vertexBuffer, nullptr);
            vkFreeMemory(device, mesh.vertexMemory, nullptr);
        }
        if (mesh.indexBuffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, mesh.indexBuffer, nullptr);
            vkFreeMemory(device, mesh.indexMemory, nullptr);
        }
    }

    for (auto it = deletionQueue.rbegin(); it != deletionQueue.rend(); ++it) {
        (*it)();
    }
    deletionQueue.clear();
}

void VulkanContext::initVulkan(HWND hwnd) {
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Schwengine";
    appInfo.apiVersion = VK_API_VERSION_1_3;
    windowHandle = hwnd;

    const char* extensionNames[] = { "VK_KHR_surface", "VK_KHR_win32_surface", "VK_EXT_memory_budget" };

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledExtensionCount = 2;
    createInfo.ppEnabledExtensionNames = extensionNames;

    if (vkCreateInstance(&createInfo, nullptr, &instance) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create Vulkan instance!");
    }

    deletionQueue.push_back([this]() { vkDestroyInstance(instance, nullptr); });

    createSurface(hwnd);
    deletionQueue.push_back([this]() { vkDestroySurfaceKHR(instance, surface, nullptr); });

    pickPhysicalDevice();
    createLogicalDevice();
    initSwapChain();
    createImageViews();
    createRenderPass();
    createDepthResources();
    createFramebuffers();

    createCommandPool();
    createCommandBuffers();

    scanAssetsFolder();

    createUniformBuffers();

    if (textureSampler == VK_NULL_HANDLE) {
        createTextureSampler();
    }
    if (textureImageViews.empty()) {
        createTextureImage(nullptr, 1, 1);
    }

    std::vector<VkImageView> paddedViews = textureImageViews;
    while (paddedViews.size() < 1024) {
        paddedViews.push_back(paddedViews[0]);
    }

    loadHDREnvironment("meadow_2_2k.hdr");
    createEnvCubemap(512);
    convertEquirectToCubemap(512);

    createIBLResources();
    generateIrradianceMap(32);
    generatePrefilteredMap(128);
    generateBRDFLUT(512);

    createShadowResources();
    createShadowRenderPass();
    createShadowFramebuffer();

    createPointShadowResources();
    createPointShadowRenderPass();
    createPointShadowFramebuffers();

    descriptors = std::make_unique<Descriptors>(
        device,
        activeImageCount,
        uniformBuffers.data(),
        sizeof(UniformBufferObject),
        lightBuffers.data(),
        sizeof(LightBufferObject),
        instanceBuffers.data(),
        sizeof(InstanceData) * 50000,
        paddedViews,
        textureSampler,
        irradianceView,
        prefilterView,
        brdfLUTView,
        iblSampler,
        shadowImageView,
        shadowSampler,
        pointShadowCubeArrayView,
        pointShadowSampler
    );

    createShadowPipeline();
    createPointShadowPipeline();
    rebuildPipelines();

    createSyncObjects();
    createImGuiDescriptorPool();
    initImGui();

    std::cout << "Schwengine Graphics Pipeline fully initialized!" << std::endl;
}

void VulkanContext::listGPUs() {
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
    if (deviceCount == 0) throw std::runtime_error("Failed to find GPUs with Vulkan support!");

    Array<VkPhysicalDevice, 16> devices{};
    if (deviceCount > 16) deviceCount = 16;
    vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

    std::cout << "Found " << deviceCount << " GPU(s):" << std::endl;
    for (uint32_t i = 0; i < deviceCount; i++) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        std::cout << " - " << properties.deviceName << std::endl;
    }
}

void VulkanContext::createSurface(HWND hwnd) {
    VkWin32SurfaceCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    createInfo.hwnd = hwnd;
    createInfo.hinstance = GetModuleHandle(nullptr);

    if (vkCreateWin32SurfaceKHR(instance, &createInfo, nullptr, &surface) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create Vulkan surface!");
    }
}

bool VulkanContext::isDeviceSuitable(VkPhysicalDevice device) {
    VkPhysicalDeviceProperties deviceProperties;
    vkGetPhysicalDeviceProperties(device, &deviceProperties);
    return deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
}

void VulkanContext::pickPhysicalDevice() {
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);

    Array<VkPhysicalDevice, 16> devices{};
    if (deviceCount > 16) deviceCount = 16;
    vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

    for (uint32_t i = 0; i < deviceCount; i++) {
        if (isDeviceSuitable(devices[i])) {
            physicalDevice = devices[i];
            break;
        }
    }
    if (physicalDevice == VK_NULL_HANDLE) physicalDevice = devices[0];

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    std::cout << "Selected GPU: " << props.deviceName << std::endl;
}

QueueFamilyIndices VulkanContext::findQueueFamilies(VkPhysicalDevice device) {
    QueueFamilyIndices indices;
    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);

    Array<VkQueueFamilyProperties, 32> queueFamilies{};
    if (queueFamilyCount > 32) queueFamilyCount = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

    for (uint32_t i = 0; i < queueFamilyCount; i++) {
        if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) indices.graphicsFamily = i;
        VkBool32 presentSupport = false;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
        if (presentSupport) indices.presentFamily = i;
        if (indices.isComplete()) break;
    }
    return indices;
}

void VulkanContext::createLogicalDevice() {
    QueueFamilyIndices indices = findQueueFamilies(physicalDevice);

    uint32_t extCount = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> availableExts(extCount);
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, availableExts.data());

    bool hasMemoryBudget = false;
    for (const auto& ext : availableExts) {
        if (std::strcmp(ext.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0) {
            hasMemoryBudget = true;
            break;
        }
    }

    std::vector<const char*> deviceExtensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    if (hasMemoryBudget) {
        deviceExtensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    }

    float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueCreateInfo{};
    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = indices.graphicsFamily.value();
    queueCreateInfo.queueCount = 1;
    queueCreateInfo.pQueuePriorities = &queuePriority;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    features12.runtimeDescriptorArray = VK_TRUE;
    features12.descriptorBindingPartiallyBound = VK_TRUE;

    VkPhysicalDeviceFeatures2 deviceFeatures2{};
    deviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    deviceFeatures2.pNext = &features12;
    deviceFeatures2.features.tessellationShader = VK_TRUE;
    deviceFeatures2.features.samplerAnisotropy = VK_TRUE;
    deviceFeatures2.features.imageCubeArray = VK_TRUE;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.pQueueCreateInfos = &queueCreateInfo;
    createInfo.queueCreateInfoCount = 1;
    createInfo.pNext = &deviceFeatures2;
    createInfo.pEnabledFeatures = nullptr;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
    createInfo.ppEnabledExtensionNames = deviceExtensions.data();

    if (vkCreateDevice(physicalDevice, &createInfo, nullptr, &device) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create logical device!");
    }

    vkGetDeviceQueue(device, indices.graphicsFamily.value(), 0, &graphicsQueue);
    vkGetDeviceQueue(device, indices.presentFamily.value(), 0, &presentQueue);

    deletionQueue.push_back([this]() { vkDestroyDevice(device, nullptr); });
}

SwapChainSupportDetails VulkanContext::querySwapChainSupport(VkPhysicalDevice device) {
    SwapChainSupportDetails details;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, surface, &details.capabilities);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, nullptr);
    if (formatCount != 0) {
        if (formatCount > 64) formatCount = 64;
        details.formatCount = formatCount;
        vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, details.formats.data());
    }

    uint32_t presentModeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, nullptr);
    if (presentModeCount != 0) {
        if (presentModeCount > 16) presentModeCount = 16;
        details.presentModeCount = presentModeCount;
        vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, details.presentModes.data());
    }
    return details;
}

VkSurfaceFormatKHR VulkanContext::chooseSwapSurfaceFormat(const SwapChainSupportDetails& support) {
    for (int i = 0; i < support.formatCount; i++) {
        if (support.formats[i].format == VK_FORMAT_B8G8R8A8_SRGB && support.formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return support.formats[i];
        }
    }
    return support.formats[0];
}

VkPresentModeKHR VulkanContext::chooseSwapPresentMode(const SwapChainSupportDetails& support) {
    if (!useVSync) {
        for (int i = 0; i < support.presentModeCount; i++) {
            if (support.presentModes[i] == VK_PRESENT_MODE_MAILBOX_KHR) return support.presentModes[i];
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D VulkanContext::chooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities) {
    if (capabilities.currentExtent.width != UINT32_MAX) return capabilities.currentExtent;
    VkExtent2D actualExtent = { 800, 600 };
    actualExtent.width = std::max(capabilities.minImageExtent.width, std::min(capabilities.maxImageExtent.width, actualExtent.width));
    actualExtent.height = std::max(capabilities.minImageExtent.height, std::min(capabilities.maxImageExtent.height, actualExtent.height));
    return actualExtent;
}

void VulkanContext::rebuildPipelines() {
    vkDeviceWaitIdle(device);

    graphicsPipeline.reset();
    wireframePipeline.reset();
    transparentPipeline.reset();

    std::string tescPath = "";
    std::string tesePath = "";

    VkCullModeFlags cullMode = enableCulling ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;

    graphicsPipeline = std::make_unique<Pipeline>(
        device, renderPass, descriptors->getLayout(),
        "shaders/vert.spv", "shaders/frag.spv",
        tescPath, tesePath, VK_POLYGON_MODE_FILL, cullMode,
        false, // enableBlending
        true   // depthWriteEnable
    );

    wireframePipeline = std::make_unique<Pipeline>(
        device, renderPass, descriptors->getLayout(),
        "shaders/vert.spv", "shaders/frag.spv",
        tescPath, tesePath, VK_POLYGON_MODE_LINE, cullMode,
        false, // enableBlending
        true   // depthWriteEnable
    );

    transparentPipeline = std::make_unique<Pipeline>(
        device, renderPass, descriptors->getLayout(),
        "shaders/vert.spv", "shaders/frag.spv",
        tescPath, tesePath, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE,
        true,  // enableBlending
        false  // depthWriteEnable
    );
}

void VulkanContext::initSwapChain() {
    SwapChainSupportDetails swapChainSupport = querySwapChainSupport(physicalDevice);
    VkSurfaceFormatKHR surfaceFormat = chooseSwapSurfaceFormat(swapChainSupport);
    VkPresentModeKHR presentMode = chooseSwapPresentMode(swapChainSupport);
    VkExtent2D extent = chooseSwapExtent(swapChainSupport.capabilities);

    uint32_t imageCount = swapChainSupport.capabilities.minImageCount + 1;
    if (swapChainSupport.capabilities.maxImageCount > 0 && imageCount > swapChainSupport.capabilities.maxImageCount) {
        imageCount = swapChainSupport.capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = surfaceFormat.format;
    createInfo.imageColorSpace = surfaceFormat.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
    uint32_t queueFamilyIndices[] = { indices.graphicsFamily.value(), indices.presentFamily.value() };

    if (indices.graphicsFamily != indices.presentFamily) {
        createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        createInfo.queueFamilyIndexCount = 2;
        createInfo.pQueueFamilyIndices = queueFamilyIndices;
    }
    else {
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    createInfo.preTransform = swapChainSupport.capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapChain) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create swap chain!");
    }

    vkGetSwapchainImagesKHR(device, swapChain, &imageCount, nullptr);
    if (imageCount > MAX_SWAPCHAIN_IMAGES) imageCount = MAX_SWAPCHAIN_IMAGES;
    activeImageCount = imageCount;
    vkGetSwapchainImagesKHR(device, swapChain, &imageCount, swapChainImages.data());

    swapChainImageFormat = surfaceFormat.format;
    swapChainExtent = extent;
}

void VulkanContext::createImageViews() {
    for (uint32_t i = 0; i < activeImageCount; i++) {
        swapChainImageViews[i] = createImageView(swapChainImages[i], swapChainImageFormat, VK_IMAGE_ASPECT_COLOR_BIT);
    }
}

void VulkanContext::createDepthResources() {
    VkFormat depthFormat = findDepthFormat();
    createImage(swapChainExtent.width, swapChainExtent.height, 1, depthFormat,
        VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, depthImage, depthImageMemory);
    depthImageView = createImageView(depthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT, 1);
}

void VulkanContext::createRenderPass() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = swapChainImageFormat;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = findDepthFormat();
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference depthAttachmentRef{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    Array<VkAttachmentDescription, 2> attachments = { colorAttachment, depthAttachment };
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 2;
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &renderPass) != VK_SUCCESS) {
        throw std::runtime_error("failed to create render pass!");
    }

    deletionQueue.push_back([this]() { vkDestroyRenderPass(device, renderPass, nullptr); });
}

void VulkanContext::createFramebuffers() {
    for (uint32_t i = 0; i < activeImageCount; i++) {
        Array<VkImageView, 2> attachments = { swapChainImageViews[i], depthImageView };
        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = renderPass;
        framebufferInfo.attachmentCount = 2;
        framebufferInfo.pAttachments = attachments.data();
        framebufferInfo.width = swapChainExtent.width;
        framebufferInfo.height = swapChainExtent.height;
        framebufferInfo.layers = 1;
        if (vkCreateFramebuffer(device, &framebufferInfo, nullptr, &swapChainFramebuffers[i]) != VK_SUCCESS) {
            throw std::runtime_error("failed to create framebuffer!");
        }
    }
}

void VulkanContext::cleanupSwapChain() {
    if (depthImageView != VK_NULL_HANDLE) vkDestroyImageView(device, depthImageView, nullptr);
    if (depthImage != VK_NULL_HANDLE) vkDestroyImage(device, depthImage, nullptr);
    if (depthImageMemory != VK_NULL_HANDLE) vkFreeMemory(device, depthImageMemory, nullptr);

    for (uint32_t i = 0; i < activeImageCount; i++) {
        if (swapChainFramebuffers[i] != VK_NULL_HANDLE) vkDestroyFramebuffer(device, swapChainFramebuffers[i], nullptr);
        if (swapChainImageViews[i] != VK_NULL_HANDLE) vkDestroyImageView(device, swapChainImageViews[i], nullptr);
    }
    if (swapChain != VK_NULL_HANDLE) vkDestroySwapchainKHR(device, swapChain, nullptr);
}

void VulkanContext::recreateSwapChain() {
    RECT rect;
    GetClientRect(windowHandle, &rect);
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;

    while (width == 0 || height == 0) {
        MSG msg;
        if (GetMessage(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        GetClientRect(windowHandle, &rect);
        width = rect.right - rect.left;
        height = rect.bottom - rect.top;
    }

    vkDeviceWaitIdle(device);

    cleanupSwapChain();

    initSwapChain();
    createImageViews();
    createDepthResources();
    createFramebuffers();
}

void VulkanContext::createCommandPool() {
    QueueFamilyIndices queueFamilyIndices = findQueueFamilies(physicalDevice);

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamilyIndices.graphicsFamily.value();

    if (vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool) != VK_SUCCESS) {
        throw std::runtime_error("failed to create command pool!");
    }

    deletionQueue.push_back([this]() { vkDestroyCommandPool(device, commandPool, nullptr); });
}

void VulkanContext::createCommandBuffers() {
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = activeImageCount;

    if (vkAllocateCommandBuffers(device, &allocInfo, commandBuffers.data()) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate command buffers!");
    }
}

void VulkanContext::createSyncObjects() {
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (uint32_t i = 0; i < activeImageCount; i++) {
        if (vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailableSemaphores[i]) != VK_SUCCESS ||
            vkCreateSemaphore(device, &semaphoreInfo, nullptr, &renderFinishedSemaphores[i]) != VK_SUCCESS ||
            vkCreateFence(device, &fenceInfo, nullptr, &inFlightFences[i]) != VK_SUCCESS) {
            throw std::runtime_error("failed to create synchronization objects for a frame!");
        }

        deletionQueue.push_back([this, i]() {
            vkDestroySemaphore(device, imageAvailableSemaphores[i], nullptr);
            vkDestroySemaphore(device, renderFinishedSemaphores[i], nullptr);
            vkDestroyFence(device, inFlightFences[i], nullptr);
            });
    }
}

void VulkanContext::createUniformBuffers() {
    VkDeviceSize bufferSize = sizeof(UniformBufferObject);
    VkDeviceSize lightBufferSize = sizeof(LightBufferObject);
    VkDeviceSize instanceBufferSize = sizeof(InstanceData) * 50000;

    for (unsigned int i = 0; i < activeImageCount; i++) {
        createBuffer(bufferSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            uniformBuffers[i], uniformBuffersMemory[i]);

        createBuffer(lightBufferSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            lightBuffers[i], lightBuffersMemory[i]);

        createBuffer(instanceBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            instanceBuffers[i],
            instanceBuffersMemory[i]);

        vkMapMemory(device, instanceBuffersMemory[i], 0, instanceBufferSize, 0, &instanceBuffersMapped[i]);

        deletionQueue.push_back([this, i]() {
            vkDestroyBuffer(device, uniformBuffers[i], nullptr);
            vkFreeMemory(device, uniformBuffersMemory[i], nullptr);
            vkDestroyBuffer(device, lightBuffers[i], nullptr);
            vkFreeMemory(device, lightBuffersMemory[i], nullptr);
            vkDestroyBuffer(device, instanceBuffers[i], nullptr);
            vkFreeMemory(device, instanceBuffersMemory[i], nullptr);
            });
    }
}

void VulkanContext::updateUniformBuffer(uint32_t currentImage, const Matrix4x4& viewMatrix, float modelScale) {
    UniformBufferObject ubo{};
    ubo.view = viewMatrix;

    float aspect = swapChainExtent.width / (float)swapChainExtent.height;
    ubo.projection = Matrix4x4::Perspective(0.7853f, aspect, 0.1f, 1000.0f);

    const float* m = viewMatrix.m;
    float camX = -(m[0] * m[12] + m[1] * m[13] + m[2] * m[14]);
    float camY = -(m[4] * m[12] + m[5] * m[13] + m[6] * m[14]);
    float camZ = -(m[8] * m[12] + m[9] * m[13] + m[10] * m[14]);
    ubo.cameraPos = Vector4(camX, camY, camZ, 1.0f);

    // Steep downward sun (~78 deg elevation instead of ~59 deg)
    Vector4 sunDir = Vector4(0.15f, 1.0f, 0.10f, 0.0f).normalize();
    Vector4 lightTarget(0.0f, 1.5f, 0.0f, 1.0f);
    Vector4 lightPos = lightTarget + sunDir * 45.0f;
    Vector4 lightUp(0.0f, 0.0f, -1.0f, 0.0f); // Avoids up-vector gimbal issues near vertical

    Matrix4x4 lightView = Matrix4x4::LookAt(lightPos, lightTarget, lightUp);
    Matrix4x4 lightProj = makeVulkanOrtho(-22.0f, 22.0f, -22.0f, 22.0f, 1.0f, 90.0f);
    currentLightSpaceMatrix = lightProj * lightView;
    ubo.lightSpaceMatrix = currentLightSpaceMatrix;

    void* data;
    vkMapMemory(device, uniformBuffersMemory[currentImage], 0, sizeof(ubo), 0, &data);
    memcpy(data, &ubo, sizeof(ubo));
    vkUnmapMemory(device, uniformBuffersMemory[currentImage]);
}

void VulkanContext::updateLightBuffer(uint32_t currentImage, const std::vector<RenderObject>& sceneObjects) {
    LightBufferObject lightData{};
    constexpr float deg2rad = 0.01745329251f;

    int count = 0;
    for (const auto& obj : sceneObjects) {
        // Uniform scale estimate from the first basis column for light radius
        float sx = std::sqrt(
            obj.transform.m[0] * obj.transform.m[0] +
            obj.transform.m[1] * obj.transform.m[1] +
            obj.transform.m[2] * obj.transform.m[2]
        );
        float scaleFactor = (sx > 1e-4f) ? sx : 1.0f;

        for (const auto& spawn : importedLights) {
            if (spawn.meshID != obj.meshID) continue;
            if (count >= 100) break;

            const auto& lgt = spawn.light;
            Vector4 worldPos = obj.transform * Vector4(spawn.x, spawn.y, spawn.z, 1.0f);
            Vector4 worldDir = obj.transform * Vector4(lgt.dirX, lgt.dirY, lgt.dirZ, 0.0f);
            if (worldDir.lengthSquared() > 1e-6f) {
                worldDir = worldDir.normalize();
            }
            else {
                worldDir = Vector4(0.0f, -1.0f, 0.0f, 0.0f);
            }

            float typeW = (lgt.type == LightType::Spot) ? 1.0f : 0.0f;
            float cosInner = std::cos(lgt.innerConeDeg * deg2rad);
            float cosOuter = std::cos(lgt.outerConeDeg * deg2rad);
            float shadowSlot = (count < static_cast<int>(MAX_POINT_SHADOW_LIGHTS)) ? static_cast<float>(count) : -1.0f;

            lightData.lights[count].positionAndType = Vector4(worldPos.x, worldPos.y, worldPos.z, typeW);
            lightData.lights[count].colorAndIntensity = Vector4(lgt.r, lgt.g, lgt.b, lgt.intensity);
            lightData.lights[count].directionAndInnerCone = Vector4(worldDir.x, worldDir.y, worldDir.z, cosInner);
            lightData.lights[count].params = Vector4(lgt.radius * scaleFactor, cosOuter, shadowSlot, 0.0f);
            ++count;
        }
    }

    lightData.activeLightCount = count;

    void* data = nullptr;
    vkMapMemory(device, lightBuffersMemory[currentImage], 0, sizeof(LightBufferObject), 0, &data);
    memcpy(data, &lightData, sizeof(LightBufferObject));
    vkUnmapMemory(device, lightBuffersMemory[currentImage]);
}

void VulkanContext::recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex, const std::vector<RenderObject>& sceneObjects, const Matrix4x4& viewProj) {
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
        throw std::runtime_error("failed to begin recording command buffer!");
    }

    static std::unordered_map<uint32_t, std::vector<InstanceData>> batchedInstances;
    static std::vector<InstanceData> flatInstanceBuffer;

    for (auto& pair : batchedInstances) {
        pair.second.clear();
    }
    flatInstanceBuffer.clear();

    for (const auto& obj : sceneObjects) {
        InstanceData inst{};
        inst.modelMatrix = obj.transform;
        inst.textureIndex = 0;
        batchedInstances[obj.meshID].push_back(inst);
    }

    flatInstanceBuffer.reserve(sceneObjects.size());
    for (const auto& pair : batchedInstances) {
        flatInstanceBuffer.insert(flatInstanceBuffer.end(), pair.second.begin(), pair.second.end());
    }

    if (!flatInstanceBuffer.empty()) {
        size_t dataSize = flatInstanceBuffer.size() * sizeof(InstanceData);
        size_t maxCapacity = 50000 * sizeof(InstanceData);

        if (dataSize > maxCapacity) {
            std::cout << "WARNING: Capping instances to fit VRAM." << std::endl;
            dataSize = maxCapacity;
        }

        if (instanceBuffersMapped[imageIndex] == nullptr) {
            std::cout << "CRITICAL ERROR: instanceBuffersMapped[" << imageIndex << "] is NULL!" << std::endl;
            if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
                throw std::runtime_error("failed to end recording command buffer!");
            }
            return;
        }

        memcpy(instanceBuffersMapped[imageIndex], flatInstanceBuffer.data(), dataSize);
    }

    // 1. Directional & Cached Point Shadow Depth Passes
    recordShadowPass(commandBuffer, imageIndex, batchedInstances);
    recordPointShadowPass(commandBuffer, imageIndex, sceneObjects, batchedInstances);

    // 2. Main Scene Render Pass
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = renderPass;
    renderPassInfo.framebuffer = swapChainFramebuffers[imageIndex];
    renderPassInfo.renderArea.offset = { 0, 0 };
    renderPassInfo.renderArea.extent = swapChainExtent;

    VkClearValue clearValues[2]{};
    clearValues[0].color = { {0.05f, 0.05f, 0.05f, 1.0f} };
    clearValues[1].depthStencil = { 1.0f, 0 };

    renderPassInfo.clearValueCount = 2;
    renderPassInfo.pClearValues = clearValues;

    vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

    if (useWireframe) {
        wireframePipeline->bind(commandBuffer);
    }
    else {
        graphicsPipeline->bind(commandBuffer);
    }

    VkViewport viewport{ 0.0f, 0.0f, (float)swapChainExtent.width, (float)swapChainExtent.height, 0.0f, 1.0f };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{ {0, 0}, swapChainExtent };
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    VkDescriptorSet activeSet = descriptors->getSet(imageIndex);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline->getLayout(), 0, 1, &activeSet, 0, nullptr);

    struct PushConstantData {
        Matrix4x4 modelMatrix;
        uint32_t textureIndex;
        uint32_t emissiveIndex;
        uint32_t aoIndex;
        uint32_t normalIndex;
        uint32_t metallicRoughnessIndex;
        float metallicFactor;
        float roughnessFactor;
        uint32_t alphaMode;
        float alphaCutoff;
    };

    const float* vm = currentViewMatrix.m;
    float camX = -(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]);
    float camY = -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]);
    float camZ = -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14]);

    Vector4 frustumPlanes[6];
    extractFrustumPlanes(viewProj, frustumPlanes);

    struct TransparentDrawItem {
        uint32_t meshID;
        uint32_t subMeshIndex;
        uint32_t globalInstanceIndex;
        float distSq;
    };
    static std::vector<TransparentDrawItem> transparentItems;
    transparentItems.clear();

    uint32_t instanceOffset = 0;
    for (const auto& pair : batchedInstances) {
        uint32_t meshID = pair.first;
        const auto& instances = pair.second;

        if (meshID >= loadedMeshes.size()) continue;

        VulkanMesh& mesh = loadedMeshes[meshID];
        uint32_t instanceCount = static_cast<uint32_t>(instances.size());

        if (instanceCount == 0) continue;

        VkBuffer vertexBuffers[] = { mesh.vertexBuffer };
        VkDeviceSize offsets[] = { 0 };
        vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, offsets);
        vkCmdBindIndexBuffer(commandBuffer, mesh.indexBuffer, 0, VK_INDEX_TYPE_UINT32);

        for (uint32_t s = 0; s < static_cast<uint32_t>(mesh.subMeshes.size()); ++s) {
            const auto& subMesh = mesh.subMeshes[s];

            if (subMesh.alphaMode == 2) {
                Vector4 localCenter(
                    0.5f * (subMesh.bounds.minBounds.x + subMesh.bounds.maxBounds.x),
                    0.5f * (subMesh.bounds.minBounds.y + subMesh.bounds.maxBounds.y),
                    0.5f * (subMesh.bounds.minBounds.z + subMesh.bounds.maxBounds.z),
                    1.0f
                );

                for (uint32_t inst = 0; inst < instanceCount; ++inst) {
                    if (instanceCount == 1 && !isBoxInFrustum(subMesh.bounds, instances[inst].modelMatrix, frustumPlanes)) {
                        continue;
                    }
                    Vector4 worldCenter = instances[inst].modelMatrix * localCenter;
                    float dx = worldCenter.x - camX;
                    float dy = worldCenter.y - camY;
                    float dz = worldCenter.z - camZ;
                    float dSq = dx * dx + dy * dy + dz * dz;

                    transparentItems.push_back({
                        meshID,
                        s,
                        instanceOffset + inst,
                        dSq
                        });
                }
                continue;
            }

            if (instanceCount == 1 && !isBoxInFrustum(subMesh.bounds, instances[0].modelMatrix, frustumPlanes)) {
                continue;
            }

            PushConstantData pushData{};
            pushData.modelMatrix = Matrix4x4();
            pushData.textureIndex = (subMesh.textureIndex >= 1024) ? 0 : subMesh.textureIndex;
            pushData.emissiveIndex = (subMesh.emissiveIndex >= 1024) ? 0 : subMesh.emissiveIndex;
            pushData.aoIndex = (subMesh.aoIndex >= 1024) ? 0 : subMesh.aoIndex;
            pushData.normalIndex = (subMesh.normalIndex >= 1024) ? 0 : subMesh.normalIndex;
            pushData.metallicRoughnessIndex = (subMesh.metallicRoughnessIndex >= 1024) ? 0 : subMesh.metallicRoughnessIndex;
            pushData.metallicFactor = subMesh.metallicFactor;
            pushData.roughnessFactor = subMesh.roughnessFactor;
            pushData.alphaMode = static_cast<uint32_t>(std::max(0, subMesh.alphaMode));
            pushData.alphaCutoff = subMesh.alphaCutoff;

            vkCmdPushConstants(commandBuffer, graphicsPipeline->getLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(PushConstantData), &pushData);

            vkCmdDrawIndexed(commandBuffer, subMesh.indexCount, instanceCount, subMesh.startIndex, 0, instanceOffset);
        }

        instanceOffset += instanceCount;
    }

    if (!useWireframe && transparentPipeline && !transparentItems.empty()) {
        std::sort(transparentItems.begin(), transparentItems.end(),
            [](const TransparentDrawItem& a, const TransparentDrawItem& b) {
                return a.distSq > b.distSq;
            });

        transparentPipeline->bind(commandBuffer);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, transparentPipeline->getLayout(), 0, 1, &activeSet, 0, nullptr);

        uint32_t boundMeshID = UINT32_MAX;
        for (const auto& item : transparentItems) {
            if (item.meshID >= loadedMeshes.size()) continue;
            VulkanMesh& mesh = loadedMeshes[item.meshID];
            if (item.subMeshIndex >= mesh.subMeshes.size()) continue;
            const auto& subMesh = mesh.subMeshes[item.subMeshIndex];

            if (item.meshID != boundMeshID) {
                VkBuffer vertexBuffers[] = { mesh.vertexBuffer };
                VkDeviceSize offsets[] = { 0 };
                vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, offsets);
                vkCmdBindIndexBuffer(commandBuffer, mesh.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                boundMeshID = item.meshID;
            }

            PushConstantData pushData{};
            pushData.modelMatrix = Matrix4x4();
            pushData.textureIndex = (subMesh.textureIndex >= 1024) ? 0 : subMesh.textureIndex;
            pushData.emissiveIndex = (subMesh.emissiveIndex >= 1024) ? 0 : subMesh.emissiveIndex;
            pushData.aoIndex = (subMesh.aoIndex >= 1024) ? 0 : subMesh.aoIndex;
            pushData.normalIndex = (subMesh.normalIndex >= 1024) ? 0 : subMesh.normalIndex;
            pushData.metallicRoughnessIndex = (subMesh.metallicRoughnessIndex >= 1024) ? 0 : subMesh.metallicRoughnessIndex;
            pushData.metallicFactor = subMesh.metallicFactor;
            pushData.roughnessFactor = subMesh.roughnessFactor;
            pushData.alphaMode = static_cast<uint32_t>(std::max(0, subMesh.alphaMode));
            pushData.alphaCutoff = subMesh.alphaCutoff;

            vkCmdPushConstants(commandBuffer, transparentPipeline->getLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(PushConstantData), &pushData);

            vkCmdDrawIndexed(commandBuffer, subMesh.indexCount, 1, subMesh.startIndex, 0, item.globalInstanceIndex);
        }
    }

    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);

    vkCmdEndRenderPass(commandBuffer);

    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        throw std::runtime_error("failed to record command buffer!");
    }
}

void VulkanContext::drawFrame(const Matrix4x4& viewMatrix, Camera* camera, const std::vector<RenderObject>& sceneObjects) {
    vkWaitForFences(device, 1, &inFlightFences[currentFrame], VK_TRUE, UINT64_MAX);

    ImGui::Begin("Engine Settings");
    ImGui::Text("Performance");
    ImGui::Text("Application average %.3f ms/frame (%.1f FPS)", 1000.0f / ImGui::GetIO().Framerate, ImGui::GetIO().Framerate);
    ImGui::Separator();

    if (camera) {
        ImGui::SliderFloat("Mouse Sensitivity", camera->getSensitivityPtr(), 0.01f, 0.5f);
    }
    ImGui::Checkbox("Wireframe Mode", &useWireframe);

    const char* texCaps[] = { "512", "1024", "2048", "4096" };
    const uint32_t texCapValues[] = { 512, 1024, 2048, 4096 };
    int currentCapIdx = 2;
    for (int i = 0; i < 4; ++i) {
        if (texCapValues[i] == maxTextureSize) {
            currentCapIdx = i;
            break;
        }
    }

    if (ImGui::Combo("Max Texture Size", &currentCapIdx, texCaps, 4)) {
        reloadTexturesWithCap(texCapValues[currentCapIdx]);
    }

    if (ImGui::Checkbox("V-Sync (Limit FPS)", &useVSync)) {
        vkDeviceWaitIdle(device);
        recreateSwapChain();
    }

    if (ImGui::Checkbox("Backface Culling", &enableCulling)) {
        rebuildPipelines();
    }

    if (!availableMeshes.empty()) {
        const char* previewValue = availableMeshes[currentMeshIndex].c_str();
        if (ImGui::BeginCombo("Select Mesh", previewValue)) {
            for (int i = 0; i < availableMeshes.size(); i++) {
                bool isSelected = (currentMeshIndex == i);
                if (ImGui::Selectable(availableMeshes[i].c_str(), isSelected)) {
                    if (currentMeshIndex != i) {
                        currentMeshIndex = i;
                        vkDeviceWaitIdle(device);
                    }
                }
                if (isSelected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    ImGui::End();

    ImGui::Render();

    uint32_t imageIndex;
    VkResult result = vkAcquireNextImageKHR(device, swapChain, UINT64_MAX, imageAvailableSemaphores[currentFrame], VK_NULL_HANDLE, &imageIndex);

    if (result == VK_ERROR_OUT_OF_DATE_KHR || framebufferResized) {
        framebufferResized = false;
        recreateSwapChain();
        return;
    }
    else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("failed to acquire swap chain image!");
    }

    vkResetFences(device, 1, &inFlightFences[currentFrame]);

    vkResetCommandBuffer(commandBuffers[currentFrame], 0);
    currentViewMatrix = viewMatrix;
    updateUniformBuffer(imageIndex, viewMatrix, currentMeshScale);
    updateLightBuffer(imageIndex, sceneObjects);

    float aspect = swapChainExtent.width / (float)swapChainExtent.height;
    Matrix4x4 proj = Matrix4x4::Perspective(0.7853f, aspect, 0.1f, 1000.0f);
    Matrix4x4 viewProj = proj * viewMatrix;
    recordCommandBuffer(commandBuffers[currentFrame], imageIndex, sceneObjects, viewProj);

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

    VkSemaphore waitSemaphores[] = { imageAvailableSemaphores[currentFrame] };
    VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;

    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffers[currentFrame];

    VkSemaphore signalSemaphores[] = { renderFinishedSemaphores[currentFrame] };
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    if (vkQueueSubmit(graphicsQueue, 1, &submitInfo, inFlightFences[currentFrame]) != VK_SUCCESS) {
        throw std::runtime_error("failed to submit draw command buffer!");
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;

    VkSwapchainKHR swapChains[] = { swapChain };
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapChains;
    presentInfo.pImageIndices = &imageIndex;

    VkResult presentResult = vkQueuePresentKHR(presentQueue, &presentInfo);

    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR) {
        recreateSwapChain();
    }

    currentFrame = (currentFrame + 1) % activeImageCount;
}

void VulkanContext::scanAssetsFolder() {
    availableMeshes.clear();

    std::string assetDir = "Assets/";

    if (std::filesystem::exists(assetDir)) {
        for (const auto& entry : std::filesystem::directory_iterator(assetDir)) {
            if (entry.path().extension() == ".glb") {
                availableMeshes.push_back(entry.path().filename().string());
            }
        }
    }
    else {
        std::cout << "Assets directory not found! Expected path: " << std::filesystem::absolute(assetDir) << std::endl;
    }
}

void VulkanContext::beginUI() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void VulkanContext::createImGuiDescriptorPool() {
    VkDescriptorPoolSize pool_sizes[] = {
        { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
    };

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = 1000;
    pool_info.poolSizeCount = std::size(pool_sizes);
    pool_info.pPoolSizes = pool_sizes;

    if (vkCreateDescriptorPool(device, &pool_info, nullptr, &imguiPool) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create ImGui descriptor pool!");
    }

    deletionQueue.push_back([this]() { vkDestroyDescriptorPool(device, imguiPool, nullptr); });
}

void VulkanContext::initImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(windowHandle);

    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.Instance = instance;
    init_info.PhysicalDevice = physicalDevice;
    init_info.Device = device;

    QueueFamilyIndices indices = findQueueFamilies(physicalDevice);
    init_info.QueueFamily = indices.graphicsFamily.value();
    init_info.Queue = graphicsQueue;

    init_info.PipelineCache = VK_NULL_HANDLE;
    init_info.DescriptorPool = imguiPool;
    init_info.MinImageCount = activeImageCount;
    init_info.ImageCount = activeImageCount;
    init_info.UseDynamicRendering = false;
    init_info.PipelineInfoMain.RenderPass = renderPass;
    init_info.PipelineInfoMain.Subpass = 0;
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;

    ImGui_ImplVulkan_Init(&init_info);

    deletionQueue.push_back([]() {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        });
}

void VulkanContext::cleanupVertexBuffer() {
    if (vertexBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, vertexBuffer, nullptr);
        vertexBuffer = VK_NULL_HANDLE;
    }
    if (vertexBufferMemory != VK_NULL_HANDLE) {
        vkFreeMemory(device, vertexBufferMemory, nullptr);
        vertexBufferMemory = VK_NULL_HANDLE;
    }
}

void VulkanContext::createIndexBuffer(const std::vector<uint32_t>& indices) {
    currentIndexCount = static_cast<uint32_t>(indices.size());
    VkDeviceSize bufferSize = sizeof(indices[0]) * indices.size();

    createBuffer(
        bufferSize,
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        indexBuffer,
        indexBufferMemory
    );

    void* data;
    vkMapMemory(device, indexBufferMemory, 0, bufferSize, 0, &data);
    memcpy(data, indices.data(), (size_t)bufferSize);
    vkUnmapMemory(device, indexBufferMemory);
}

void VulkanContext::cleanupIndexBuffer() {
    if (indexBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, indexBuffer, nullptr);
        indexBuffer = VK_NULL_HANDLE;
    }
    if (indexBufferMemory != VK_NULL_HANDLE) {
        vkFreeMemory(device, indexBufferMemory, nullptr);
        indexBufferMemory = VK_NULL_HANDLE;
    }
    currentIndexCount = 0;
}