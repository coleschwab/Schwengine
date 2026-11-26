#include "VulkanContext.h"
#include "ModelLoader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "stb_image.h"

uint32_t VulkanContext::uploadMesh(const std::string& filename) {
    std::string assetDir = "Assets/";
    std::string fullPath = assetDir + filename;

    ModelData model = loadModel(fullPath, 1.0f);

    if (model.vertices.empty() || model.indices.empty()) {
        std::cout << "Warning: Model " << filename << " is empty. Returning default." << std::endl;
        return 0;
    }

    VulkanMesh newMesh{};
    newMesh.indexCount = static_cast<uint32_t>(model.indices.size());
    newMesh.subMeshes = model.subMeshes;

    VkDeviceSize vBufferSize = sizeof(model.vertices[0]) * model.vertices.size();
    VkBuffer vStagingBuffer;
    VkDeviceMemory vStagingMemory;
    createBuffer(vBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        vStagingBuffer, vStagingMemory);

    void* vData;
    vkMapMemory(device, vStagingMemory, 0, vBufferSize, 0, &vData);
    memcpy(vData, model.vertices.data(), (size_t)vBufferSize);
    vkUnmapMemory(device, vStagingMemory);

    createBuffer(vBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        newMesh.vertexBuffer, newMesh.vertexMemory);

    copyBuffer(vStagingBuffer, newMesh.vertexBuffer, vBufferSize);
    vkDestroyBuffer(device, vStagingBuffer, nullptr);
    vkFreeMemory(device, vStagingMemory, nullptr);

    VkDeviceSize iBufferSize = sizeof(model.indices[0]) * model.indices.size();
    VkBuffer iStagingBuffer;
    VkDeviceMemory iStagingMemory;
    createBuffer(iBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        iStagingBuffer, iStagingMemory);

    void* iData;
    vkMapMemory(device, iStagingMemory, 0, iBufferSize, 0, &iData);
    memcpy(iData, model.indices.data(), (size_t)iBufferSize);
    vkUnmapMemory(device, iStagingMemory);

    createBuffer(iBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        newMesh.indexBuffer, newMesh.indexMemory);

    copyBuffer(iStagingBuffer, newMesh.indexBuffer, iBufferSize);
    vkDestroyBuffer(device, iStagingBuffer, nullptr);
    vkFreeMemory(device, iStagingMemory, nullptr);

    bool rebuildDescriptors = false;
    uint32_t globalTextureOffset = static_cast<uint32_t>(textureImageViews.size());

    for (auto& tex : model.textures) {
        CachedTextureSource cached{};
        cached.width = tex.width;
        cached.height = tex.height;
        cached.isLinear = tex.isLinear;

        if (tex.pixels && tex.width > 0 && tex.height > 0) {
            size_t byteCount = static_cast<size_t>(tex.width) * static_cast<size_t>(tex.height) * 4;
            cached.rgbaPixels.assign(tex.pixels, tex.pixels + byteCount);
        }

        cachedTextureSources.push_back(std::move(cached));
        createTextureImage(tex.pixels, tex.width, tex.height, tex.isLinear);
        rebuildDescriptors = true;
    }

    std::cout << "[UPLOAD OFFSET] globalTextureOffset: " << globalTextureOffset
        << " | total textureImageViews after upload: " << textureImageViews.size() << std::endl;

    for (auto& subMesh : newMesh.subMeshes) {
        subMesh.textureIndex = (subMesh.textureIndex == UINT32_MAX) ? 0 : subMesh.textureIndex + globalTextureOffset;
        subMesh.emissiveIndex = (subMesh.emissiveIndex == UINT32_MAX) ? 0 : subMesh.emissiveIndex + globalTextureOffset;
        subMesh.aoIndex = (subMesh.aoIndex == UINT32_MAX) ? 0 : subMesh.aoIndex + globalTextureOffset;
        subMesh.normalIndex = (subMesh.normalIndex == UINT32_MAX) ? 0 : subMesh.normalIndex + globalTextureOffset;
        subMesh.metallicRoughnessIndex = (subMesh.metallicRoughnessIndex == UINT32_MAX) ? 0 : subMesh.metallicRoughnessIndex + globalTextureOffset;
    }

    if (rebuildDescriptors || textureSampler == VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);

        if (textureSampler == VK_NULL_HANDLE) {
            createTextureSampler();
        }

        const size_t MAX_SHADER_TEXTURES = 1024;
        std::vector<VkImageView> paddedViews = textureImageViews;

        if (paddedViews.size() > MAX_SHADER_TEXTURES) {
            std::cout << "CRITICAL WARNING: Loaded more than " << MAX_SHADER_TEXTURES
                << " textures! Truncating array to prevent GPU crash." << std::endl;
            paddedViews.resize(MAX_SHADER_TEXTURES);
        }

        while (paddedViews.size() < MAX_SHADER_TEXTURES) {
            paddedViews.push_back(paddedViews[0]);
        }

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

        rebuildPipelines();
    }

    uint32_t meshID = static_cast<uint32_t>(loadedMeshes.size());
    loadedMeshes.push_back(newMesh);

    if (!model.lights.empty()) {
        for (auto& l : model.lights) {
            l.meshID = meshID;
            importedLights.push_back(l);
			pointShadowsDirty = true;
        }
    }
    std::cout << "[LIGHTS] Imported " << model.lights.size()
        << " light(s) from " << filename
        << " for meshID " << meshID
        << " (total in scene light pool: " << importedLights.size() << ")" << std::endl;

    std::cout << "Asset Manager safely warehoused: " << filename << " at ID " << meshID << std::endl;
    return meshID;
}

void VulkanContext::createImage(uint32_t width, uint32_t height, uint32_t mipLevels, VkFormat format,
    VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties,
    VkImage& image, VkDeviceMemory& imageMemory) {

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent = { width, height, 1 };
    imageInfo.mipLevels = mipLevels;
    imageInfo.arrayLayers = 1;
    imageInfo.format = format;
    imageInfo.tiling = tiling;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = usage;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateImage(device, &imageInfo, nullptr, &image) != VK_SUCCESS) {
        throw std::runtime_error("failed to create image!");
    }

    VkMemoryRequirements memReqs;
    vkGetImageMemoryRequirements(device, image, &memReqs);

    VkMemoryAllocateInfo allocInfo{
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        nullptr,
        memReqs.size,
        findMemoryType(memReqs.memoryTypeBits, properties)
    };

    VkResult res = vkAllocateMemory(device, &allocInfo, nullptr, &imageMemory);
    if (res != VK_SUCCESS) {
        std::cerr << "vkAllocateMemory failed! VkResult = " << res
            << " | Requested bytes: " << memReqs.size
            << " | Image: " << width << "x" << height
            << " | Mips: " << mipLevels << std::endl;
        throw std::runtime_error("failed to allocate image memory!");
    }

    vkBindImageMemory(device, image, imageMemory, 0);
}

VkImageView VulkanContext::createImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags, uint32_t mipLevels) {
    VkImageViewCreateInfo viewInfo{
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        nullptr,
        0,
        image,
        VK_IMAGE_VIEW_TYPE_2D,
        format,
        {},
        { aspectFlags, 0, mipLevels, 0, 1 }
    };

    VkImageView imageView;
    if (vkCreateImageView(device, &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
        throw std::runtime_error("failed to create image view!");
    }
    return imageView;
}

void VulkanContext::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, VkBuffer& buffer, VkDeviceMemory& bufferMemory) {
    VkBufferCreateInfo bufferInfo{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size, usage, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    if (vkCreateBuffer(device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) throw std::runtime_error("failed to create buffer!");

    VkMemoryRequirements memRequirements;
    vkGetBufferMemoryRequirements(device, buffer, &memRequirements);

    VkMemoryAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, memRequirements.size, findMemoryType(memRequirements.memoryTypeBits, properties) };
    if (vkAllocateMemory(device, &allocInfo, nullptr, &bufferMemory) != VK_SUCCESS) throw std::runtime_error("failed to allocate buffer memory!");

    vkBindBufferMemory(device, buffer, bufferMemory, 0);
}

uint32_t VulkanContext::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) {
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);
    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) return i;
    }
    throw std::runtime_error("failed to find suitable memory type!");
}

VkFormat VulkanContext::findSupportedFormat(VkFormat* candidates, int candidateCount, VkImageTiling tiling, VkFormatFeatureFlags features) {
    for (int i = 0; i < candidateCount; i++) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(physicalDevice, candidates[i], &props);
        if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) return candidates[i];
        if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features) return candidates[i];
    }
    throw std::runtime_error("failed to find supported format!");
}

VkFormat VulkanContext::findDepthFormat() {
    VkFormat candidates[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT };
    return findSupportedFormat(candidates, 3, VK_IMAGE_TILING_OPTIMAL, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
}

VkCommandBuffer VulkanContext::beginSingleTimeCommands() {
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer commandBuffer;
    vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    vkBeginCommandBuffer(commandBuffer, &beginInfo);

    return commandBuffer;
}

void VulkanContext::endSingleTimeCommands(VkCommandBuffer commandBuffer) {
    vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vkQueueSubmit(graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphicsQueue);

    vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
}

void VulkanContext::transitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels) {
    VkCommandBuffer commandBuffer = beginSingleTimeCommands();

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkPipelineStageFlags sourceStage;
    VkPipelineStageFlags destinationStage;

    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }
    else {
        throw std::invalid_argument("unsupported layout transition!");
    }

    vkCmdPipelineBarrier(
        commandBuffer,
        sourceStage, destinationStage,
        0,
        0, nullptr,
        0, nullptr,
        1, &barrier
    );

    endSingleTimeCommands(commandBuffer);
}

void VulkanContext::copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height) {
    VkCommandBuffer commandBuffer = beginSingleTimeCommands();

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = { 0, 0, 0 };
    region.imageExtent = { width, height, 1 };

    vkCmdCopyBufferToImage(commandBuffer, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    endSingleTimeCommands(commandBuffer);
}

void VulkanContext::copyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size) {
    VkCommandBuffer commandBuffer = beginSingleTimeCommands();

    VkBufferCopy copyRegion{};
    copyRegion.size = size;
    vkCmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, 1, &copyRegion);

    endSingleTimeCommands(commandBuffer);
}

void VulkanContext::generateMipmaps(VkImage image, VkFormat imageFormat,
    int32_t texWidth, int32_t texHeight, uint32_t mipLevels) {

    VkFormatProperties formatProperties;
    vkGetPhysicalDeviceFormatProperties(physicalDevice, imageFormat, &formatProperties);
    if (!(formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {
        throw std::runtime_error("Texture image format does not support linear blitting!");
    }

    VkCommandBuffer commandBuffer = beginSingleTimeCommands();

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = image;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    barrier.subresourceRange.levelCount = 1;

    int32_t mipWidth = texWidth;
    int32_t mipHeight = texHeight;

    for (uint32_t i = 1; i < mipLevels; i++) {
        barrier.subresourceRange.baseMipLevel = i - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        vkCmdPipelineBarrier(commandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
            0, nullptr, 0, nullptr, 1, &barrier);

        VkImageBlit blit{};
        blit.srcOffsets[0] = { 0, 0, 0 };
        blit.srcOffsets[1] = { mipWidth, mipHeight, 1 };
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = i - 1;
        blit.srcSubresource.baseArrayLayer = 0;
        blit.srcSubresource.layerCount = 1;

        blit.dstOffsets[0] = { 0, 0, 0 };
        blit.dstOffsets[1] = { mipWidth > 1 ? mipWidth / 2 : 1, mipHeight > 1 ? mipHeight / 2 : 1, 1 };
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel = i;
        blit.dstSubresource.baseArrayLayer = 0;
        blit.dstSubresource.layerCount = 1;

        vkCmdBlitImage(commandBuffer,
            image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &blit, VK_FILTER_LINEAR);

        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        vkCmdPipelineBarrier(commandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
            0, nullptr, 0, nullptr, 1, &barrier);

        if (mipWidth > 1) mipWidth /= 2;
        if (mipHeight > 1) mipHeight /= 2;
    }

    barrier.subresourceRange.baseMipLevel = mipLevels - 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(commandBuffer,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
        0, nullptr, 0, nullptr, 1, &barrier);

    endSingleTimeCommands(commandBuffer);
}

void VulkanContext::createTextureImage(unsigned char* pixels, int texWidth, int texHeight, bool isLinear) {
    bool ownsPixelBuffer = false;

    if (!pixels) {
        std::cout << "CRITICAL: glTF texture missing! Generating emergency white pixel." << std::endl;
        texWidth = 1;
        texHeight = 1;
        pixels = new stbi_uc[4]{ 255, 255, 255, 255 };
        ownsPixelBuffer = true;
    }

    uint32_t cap = std::max<uint32_t>(1, maxTextureSize);
    while (static_cast<uint32_t>(texWidth) > cap || static_cast<uint32_t>(texHeight) > cap) {
        int newW = std::max(1, texWidth / 2);
        int newH = std::max(1, texHeight / 2);
        unsigned char* resized = new unsigned char[newW * newH * 4];

        for (int y = 0; y < newH; ++y) {
            for (int x = 0; x < newW; ++x) {
                int sx = x * 2;
                int sy = y * 2;
                for (int c = 0; c < 4; ++c) {
                    int sum =
                        pixels[(sy * texWidth + sx) * 4 + c] +
                        pixels[(sy * texWidth + std::min(sx + 1, texWidth - 1)) * 4 + c] +
                        pixels[(std::min(sy + 1, texHeight - 1) * texWidth + sx) * 4 + c] +
                        pixels[(std::min(sy + 1, texHeight - 1) * texWidth + std::min(sx + 1, texWidth - 1)) * 4 + c];
                    resized[(y * newW + x) * 4 + c] = static_cast<unsigned char>(sum / 4);
                }
            }
        }

        if (ownsPixelBuffer) {
            delete[] pixels;
        }
        pixels = resized;
        texWidth = newW;
        texHeight = newH;
        ownsPixelBuffer = true;
    }

    VkFormat format = isLinear ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB;
    uint32_t mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(texWidth, texHeight)))) + 1;
    VkDeviceSize imageSize = static_cast<VkDeviceSize>(texWidth) * texHeight * 4;

    VkBuffer stagingBuffer;
    VkDeviceMemory stagingBufferMemory;
    createBuffer(imageSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        stagingBuffer, stagingBufferMemory);

    void* data;
    vkMapMemory(device, stagingBufferMemory, 0, imageSize, 0, &data);
    memcpy(data, pixels, static_cast<size_t>(imageSize));
    vkUnmapMemory(device, stagingBufferMemory);

    if (ownsPixelBuffer) {
        delete[] pixels;
    }

    VkImage newImage;
    VkDeviceMemory newMemory;

    createImage(
        static_cast<uint32_t>(texWidth), static_cast<uint32_t>(texHeight),
        mipLevels,
        format,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        newImage,
        newMemory
    );

    transitionImageLayout(newImage, format,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels);
    copyBufferToImage(stagingBuffer, newImage, static_cast<uint32_t>(texWidth), static_cast<uint32_t>(texHeight));
    generateMipmaps(newImage, format, texWidth, texHeight, mipLevels);

    vkDestroyBuffer(device, stagingBuffer, nullptr);
    vkFreeMemory(device, stagingBufferMemory, nullptr);

    textureImages.push_back(newImage);
    textureImageMemories.push_back(newMemory);
    textureImageViews.push_back(createImageView(newImage, format, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels));
}

void VulkanContext::reloadTexturesWithCap(uint32_t newMaxSize) {
    if (device == VK_NULL_HANDLE || cachedTextureSources.empty()) {
        maxTextureSize = newMaxSize;
        return;
    }

    vkQueueWaitIdle(graphicsQueue);
    vkDeviceWaitIdle(device);
    maxTextureSize = newMaxSize;
    cleanupTexture();

    for (const auto& src : cachedTextureSources) {
        unsigned char* ptr = src.rgbaPixels.empty()
            ? nullptr
            : const_cast<unsigned char*>(src.rgbaPixels.data());
        createTextureImage(ptr, src.width, src.height, src.isLinear);
    }

    if (textureSampler == VK_NULL_HANDLE) {
        createTextureSampler();
    }

    const size_t MAX_SHADER_TEXTURES = 1024;
    std::vector<VkImageView> paddedViews = textureImageViews;
    if (paddedViews.size() > MAX_SHADER_TEXTURES) {
        paddedViews.resize(MAX_SHADER_TEXTURES);
    }
    while (!paddedViews.empty() && paddedViews.size() < MAX_SHADER_TEXTURES) {
        paddedViews.push_back(paddedViews[0]);
    }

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

    rebuildPipelines();
    logVRAMBudget();
}

void VulkanContext::cleanupTexture() {
    if (textureSampler != VK_NULL_HANDLE) {
        vkDestroySampler(device, textureSampler, nullptr);
        textureSampler = VK_NULL_HANDLE;
    }

    for (auto imageView : textureImageViews) {
        if (imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, imageView, nullptr);
        }
    }
    textureImageViews.clear();

    for (auto image : textureImages) {
        if (image != VK_NULL_HANDLE) {
            vkDestroyImage(device, image, nullptr);
        }
    }
    textureImages.clear();

    for (auto memory : textureImageMemories) {
        if (memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, memory, nullptr);
        }
    }
    textureImageMemories.clear();
}

void VulkanContext::createTextureSampler() {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.anisotropyEnable = VK_TRUE;
    samplerInfo.maxAnisotropy = properties.limits.maxSamplerAnisotropy;
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
    samplerInfo.mipLodBias = 0.0f;

    if (vkCreateSampler(device, &samplerInfo, nullptr, &textureSampler) != VK_SUCCESS) {
        throw std::runtime_error("failed to create texture sampler!");
    }
}

#include <iomanip>

void VulkanContext::logVRAMBudget() {
    if (physicalDevice == VK_NULL_HANDLE) return;

    VkPhysicalDeviceMemoryBudgetPropertiesEXT budgetProps{};
    budgetProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;

    VkPhysicalDeviceMemoryProperties2 memProps2{};
    memProps2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    memProps2.pNext = &budgetProps;

    vkGetPhysicalDeviceMemoryProperties2(physicalDevice, &memProps2);

    const auto& memProps = memProps2.memoryProperties;
    for (uint32_t i = 0; i < memProps.memoryHeapCount; ++i) {
        if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            constexpr double MiB = 1024.0 * 1024.0;
            double heapMB = static_cast<double>(memProps.memoryHeaps[i].size) / MiB;
            double budgetBytes = (budgetProps.heapBudget[i] > 0)
                ? static_cast<double>(budgetProps.heapBudget[i])
                : static_cast<double>(memProps.memoryHeaps[i].size);
            double budgetMB = budgetBytes / MiB;
            double usageMB = static_cast<double>(budgetProps.heapUsage[i]) / MiB;

            std::cout << std::fixed << std::setprecision(1)
                << "[VRAM Heap " << i << "] Total: " << heapMB << " MB | "
                << "Budget: " << budgetMB << " MB | "
                << "Used: " << usageMB << " MB" << std::endl;
        }
    }
}