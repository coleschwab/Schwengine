#include "Descriptors.h"
#include <stdexcept>
#include <array>
#include <iostream>

Descriptors::Descriptors(VkDevice device, uint32_t activeImageCount,
    VkBuffer* uniformBuffers, VkDeviceSize uboSize,
    VkBuffer* lightBuffers, VkDeviceSize lightBufferSize,
    VkBuffer* instanceBuffers, VkDeviceSize instanceBufferSize,
    const std::vector<VkImageView>& imageViews, VkSampler sampler,
    VkImageView irradianceView,
    VkImageView prefilterView,
    VkImageView brdfLUTView,
    VkSampler iblSampler,
    VkImageView shadowMapView,
    VkSampler shadowSampler,
    VkImageView pointShadowMapView,
    VkSampler pointShadowSampler)
    : device(device), activeImageCount(activeImageCount),
    uniformBuffers(uniformBuffers), uboSize(uboSize),
    lightBuffers(lightBuffers), lightBufferSize(lightBufferSize),
    instanceBuffers(instanceBuffers), instanceBufferSize(instanceBufferSize),
    irradianceView(irradianceView), prefilterView(prefilterView),
    brdfLUTView(brdfLUTView), iblSampler(iblSampler),
    shadowMapView(shadowMapView), shadowSampler(shadowSampler),
    pointShadowMapView(pointShadowMapView), pointShadowSampler(pointShadowSampler) {

    createDescriptorSetLayout();
    createDescriptorPool();
    createDescriptorSets(imageViews, sampler, irradianceView, prefilterView, brdfLUTView, iblSampler, shadowMapView, shadowSampler);
}

Descriptors::~Descriptors() {
    vkDestroyDescriptorPool(device, descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(device, descriptorSetLayout, nullptr);
}

void Descriptors::createDescriptorSetLayout() {
    VkDescriptorSetLayoutBinding uboLayoutBinding{};
    uboLayoutBinding.binding = 0;
    uboLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboLayoutBinding.descriptorCount = 1;
    uboLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 1;
    samplerLayoutBinding.descriptorCount = 1024;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.pImmutableSamplers = nullptr;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding lightLayoutBinding{};
    lightLayoutBinding.binding = 2;
    lightLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    lightLayoutBinding.descriptorCount = 1;
    lightLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 3: Instance SSBO
    VkDescriptorSetLayoutBinding instanceLayoutBinding{};
    instanceLayoutBinding.binding = 3;
    instanceLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    instanceLayoutBinding.descriptorCount = 1;
    instanceLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

    // Binding 4: Diffuse Irradiance Cubemap
    VkDescriptorSetLayoutBinding irradianceBinding{};
    irradianceBinding.binding = 4;
    irradianceBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    irradianceBinding.descriptorCount = 1;
    irradianceBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 5: Prefiltered Specular Cubemap
    VkDescriptorSetLayoutBinding prefilterBinding{};
    prefilterBinding.binding = 5;
    prefilterBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    prefilterBinding.descriptorCount = 1;
    prefilterBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 6: BRDF Integration LUT
    VkDescriptorSetLayoutBinding brdfLUTBinding{};
    brdfLUTBinding.binding = 6;
    brdfLUTBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    brdfLUTBinding.descriptorCount = 1;
    brdfLUTBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 7: Directional Shadow Map (sampler2DShadow)
    VkDescriptorSetLayoutBinding shadowBinding{};
    shadowBinding.binding = 7;
    shadowBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    shadowBinding.descriptorCount = 1;
    shadowBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 8: Point-Light Shadow Cubemap Array (samplerCubeArray)
    VkDescriptorSetLayoutBinding pointShadowBinding{};
    pointShadowBinding.binding = 8;
    pointShadowBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pointShadowBinding.descriptorCount = 1;
    pointShadowBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    std::array<VkDescriptorSetLayoutBinding, 9> bindings = {
        uboLayoutBinding, samplerLayoutBinding, lightLayoutBinding, instanceLayoutBinding,
        irradianceBinding, prefilterBinding, brdfLUTBinding, shadowBinding, pointShadowBinding
    };

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &descriptorSetLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor set layout!");
    }
}

void Descriptors::createDescriptorPool() {
    std::array<VkDescriptorPoolSize, 3> poolSizes{};

    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    poolSizes[0].descriptorCount = activeImageCount * 2; // MVP + Lights

    // Textures (1024 * activeImageCount) + 3 IBL maps + 1 shadow map per frame
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSizes[1].descriptorCount = (activeImageCount + 3) * 1024 + activeImageCount * 5;

    poolSizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[2].descriptorCount = activeImageCount;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();
    poolInfo.maxSets = activeImageCount;

    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor pool!");
    }
}

void Descriptors::createDescriptorSets(const std::vector<VkImageView>& imageViews, VkSampler sampler,
    VkImageView irradianceView, VkImageView prefilterView, VkImageView brdfLUTView, VkSampler iblSampler,
    VkImageView shadowMapView, VkSampler shadowSampler) {
    std::vector<VkDescriptorSetLayout> layouts(activeImageCount, descriptorSetLayout);
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = activeImageCount;
    allocInfo.pSetLayouts = layouts.data();

    descriptorSets.resize(activeImageCount);
    if (vkAllocateDescriptorSets(device, &allocInfo, descriptorSets.data()) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate descriptor sets!");
    }

    updateTextures(imageViews, sampler);
}

void Descriptors::updateTextures(const std::vector<VkImageView>& imageViews, VkSampler sampler) {
    if (imageViews.empty() || sampler == VK_NULL_HANDLE) {
        std::cout << "Skipping descriptor update: Texture arrays are empty." << std::endl;
        return;
    }

    // Fallback to IBL view/sampler if shadow map isn't created yet during initial setup
    VkImageView effectiveShadowView = (shadowMapView != VK_NULL_HANDLE) ? shadowMapView : brdfLUTView;
    VkSampler effectiveShadowSampler = (shadowSampler != VK_NULL_HANDLE) ? shadowSampler : iblSampler;

    for (size_t i = 0; i < activeImageCount; i++) {
        VkDescriptorBufferInfo bufferInfo{};
        bufferInfo.buffer = uniformBuffers[i];
        bufferInfo.offset = 0;
        bufferInfo.range = uboSize;

        VkDescriptorBufferInfo lightInfo{};
        lightInfo.buffer = lightBuffers[i];
        lightInfo.offset = 0;
        lightInfo.range = lightBufferSize;

        VkDescriptorBufferInfo instanceInfo{};
        instanceInfo.buffer = instanceBuffers[i];
        instanceInfo.offset = 0;
        instanceInfo.range = instanceBufferSize;

        VkImageView effectivePointShadowView = (pointShadowMapView != VK_NULL_HANDLE) ? pointShadowMapView : irradianceView;
        VkSampler effectivePointShadowSampler = (pointShadowSampler != VK_NULL_HANDLE) ? pointShadowSampler : iblSampler;

        std::vector<VkDescriptorImageInfo> imageInfos(1024);
        for (size_t j = 0; j < 1024; j++) {
            imageInfos[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            imageInfos[j].imageView = (j < imageViews.size()) ? imageViews[j] : imageViews[0];
            imageInfos[j].sampler = sampler;
        }

        std::array<VkWriteDescriptorSet, 9> descriptorWrites{};

        descriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[0].dstSet = descriptorSets[i];
        descriptorWrites[0].dstBinding = 0;
        descriptorWrites[0].dstArrayElement = 0;
        descriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        descriptorWrites[0].descriptorCount = 1;
        descriptorWrites[0].pBufferInfo = &bufferInfo;

        descriptorWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[1].dstSet = descriptorSets[i];
        descriptorWrites[1].dstBinding = 1;
        descriptorWrites[1].dstArrayElement = 0;
        descriptorWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[1].descriptorCount = 1024;
        descriptorWrites[1].pImageInfo = imageInfos.data();

        descriptorWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[2].dstSet = descriptorSets[i];
        descriptorWrites[2].dstBinding = 2;
        descriptorWrites[2].dstArrayElement = 0;
        descriptorWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        descriptorWrites[2].descriptorCount = 1;
        descriptorWrites[2].pBufferInfo = &lightInfo;

        descriptorWrites[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[3].dstSet = descriptorSets[i];
        descriptorWrites[3].dstBinding = 3;
        descriptorWrites[3].dstArrayElement = 0;
        descriptorWrites[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        descriptorWrites[3].descriptorCount = 1;
        descriptorWrites[3].pBufferInfo = &instanceInfo;

        VkDescriptorImageInfo irradianceInfo{ iblSampler, irradianceView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo prefilterInfo{ iblSampler, prefilterView,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo brdfLUTInfo{ iblSampler, brdfLUTView,    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo shadowInfo{ effectiveShadowSampler, effectiveShadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

        descriptorWrites[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[4].dstSet = descriptorSets[i];
        descriptorWrites[4].dstBinding = 4;
        descriptorWrites[4].dstArrayElement = 0;
        descriptorWrites[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[4].descriptorCount = 1;
        descriptorWrites[4].pImageInfo = &irradianceInfo;

        descriptorWrites[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[5].dstSet = descriptorSets[i];
        descriptorWrites[5].dstBinding = 5;
        descriptorWrites[5].dstArrayElement = 0;
        descriptorWrites[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[5].descriptorCount = 1;
        descriptorWrites[5].pImageInfo = &prefilterInfo;

        descriptorWrites[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[6].dstSet = descriptorSets[i];
        descriptorWrites[6].dstBinding = 6;
        descriptorWrites[6].dstArrayElement = 0;
        descriptorWrites[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[6].descriptorCount = 1;
        descriptorWrites[6].pImageInfo = &brdfLUTInfo;

        descriptorWrites[7].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[7].dstSet = descriptorSets[i];
        descriptorWrites[7].dstBinding = 7;
        descriptorWrites[7].dstArrayElement = 0;
        descriptorWrites[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[7].descriptorCount = 1;
        descriptorWrites[7].pImageInfo = &shadowInfo;

        VkDescriptorImageInfo pointShadowInfo{ effectivePointShadowSampler, effectivePointShadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

        descriptorWrites[8].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrites[8].dstSet = descriptorSets[i];
        descriptorWrites[8].dstBinding = 8;
        descriptorWrites[8].dstArrayElement = 0;
        descriptorWrites[8].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrites[8].descriptorCount = 1;
        descriptorWrites[8].pImageInfo = &pointShadowInfo;

        vkUpdateDescriptorSets(device, static_cast<uint32_t>(descriptorWrites.size()), descriptorWrites.data(), 0, nullptr);
    }
}