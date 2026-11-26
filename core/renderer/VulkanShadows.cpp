#include "VulkanContext.h"
#include "Vertex.h"

#include <stdexcept>

void VulkanContext::createShadowResources() {
    VkFormat shadowFormat = VK_FORMAT_D32_SFLOAT;

    createImage(
        SHADOW_MAP_SIZE, SHADOW_MAP_SIZE, 1,
        shadowFormat,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        shadowImage, shadowImageMemory
    );

    shadowImageView = createImageView(shadowImage, shadowFormat, VK_IMAGE_ASPECT_DEPTH_BIT, 1);

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    samplerInfo.compareEnable = VK_TRUE;
    samplerInfo.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = 1.0f;

    if (vkCreateSampler(device, &samplerInfo, nullptr, &shadowSampler) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create shadow comparison sampler!");
    }

    deletionQueue.push_back([this]() {
        if (shadowSampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, shadowSampler, nullptr);
            shadowSampler = VK_NULL_HANDLE;
        }
        if (shadowImageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, shadowImageView, nullptr);
            shadowImageView = VK_NULL_HANDLE;
        }
        if (shadowImage != VK_NULL_HANDLE) {
            vkDestroyImage(device, shadowImage, nullptr);
            shadowImage = VK_NULL_HANDLE;
        }
        if (shadowImageMemory != VK_NULL_HANDLE) {
            vkFreeMemory(device, shadowImageMemory, nullptr);
            shadowImageMemory = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::createShadowRenderPass() {
    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = VK_FORMAT_D32_SFLOAT;
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference depthAttachmentRef{ 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    Array<VkSubpassDependency, 2> dependencies{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &depthAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    renderPassInfo.pDependencies = dependencies.data();

    if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &shadowRenderPass) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create shadow render pass!");
    }

    deletionQueue.push_back([this]() {
        if (shadowRenderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, shadowRenderPass, nullptr);
            shadowRenderPass = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::createShadowFramebuffer() {
    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = shadowRenderPass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &shadowImageView;
    framebufferInfo.width = SHADOW_MAP_SIZE;
    framebufferInfo.height = SHADOW_MAP_SIZE;
    framebufferInfo.layers = 1;

    if (vkCreateFramebuffer(device, &framebufferInfo, nullptr, &shadowFramebuffer) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create shadow framebuffer!");
    }

    deletionQueue.push_back([this]() {
        if (shadowFramebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, shadowFramebuffer, nullptr);
            shadowFramebuffer = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::createShadowPipeline() {
    VkShaderModule vertModule = Pipeline::createShaderModule(device, "shaders/shadow.vert.spv");

    VkPipelineShaderStageCreateInfo vertStage{};
    vertStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertStage.module = vertModule;
    vertStage.pName = "main";

    auto bindingDescription = Vertex::getBindingDescription();
    auto attributeDescriptions = Vertex::getAttributeDescriptions();

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.5f;
    rasterizer.depthBiasSlopeFactor = 1.75f;
    rasterizer.lineWidth = 1.0f;    

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 0;

    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(Matrix4x4);

    VkDescriptorSetLayout descLayout = descriptors->getLayout();
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushConstantRange;

    if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &shadowPipelineLayout) != VK_SUCCESS) {
        vkDestroyShaderModule(device, vertModule, nullptr);
        throw std::runtime_error("Failed to create shadow pipeline layout!");
    }

    VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 1;
    pipelineInfo.pStages = &vertStage;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.layout = shadowPipelineLayout;
    pipelineInfo.renderPass = shadowRenderPass;
    pipelineInfo.pDynamicState = &dynamicState;

    VkResult res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &shadowRawPipeline);
    vkDestroyShaderModule(device, vertModule, nullptr);

    if (res != VK_SUCCESS) {
        throw std::runtime_error("Failed to create shadow graphics pipeline!");
    }

    deletionQueue.push_back([this]() {
        if (shadowRawPipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, shadowRawPipeline, nullptr);
            shadowRawPipeline = VK_NULL_HANDLE;
        }
        if (shadowPipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, shadowPipelineLayout, nullptr);
            shadowPipelineLayout = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::recordShadowPass(
    VkCommandBuffer commandBuffer,
    uint32_t imageIndex,
    const std::unordered_map<uint32_t, std::vector<InstanceData>>& batchedInstances)
{
    if (shadowRenderPass == VK_NULL_HANDLE || shadowFramebuffer == VK_NULL_HANDLE || shadowRawPipeline == VK_NULL_HANDLE) {
        return;
    }

    VkRenderPassBeginInfo shadowPassInfo{};
    shadowPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    shadowPassInfo.renderPass = shadowRenderPass;
    shadowPassInfo.framebuffer = shadowFramebuffer;
    shadowPassInfo.renderArea.offset = { 0, 0 };
    shadowPassInfo.renderArea.extent = { SHADOW_MAP_SIZE, SHADOW_MAP_SIZE };

    VkClearValue clearValue{};
    clearValue.depthStencil = { 1.0f, 0 };
    shadowPassInfo.clearValueCount = 1;
    shadowPassInfo.pClearValues = &clearValue;

    vkCmdBeginRenderPass(commandBuffer, &shadowPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowRawPipeline);

    VkViewport viewport{ 0.0f, 0.0f, static_cast<float>(SHADOW_MAP_SIZE), static_cast<float>(SHADOW_MAP_SIZE), 0.0f, 1.0f };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{ {0, 0}, { SHADOW_MAP_SIZE, SHADOW_MAP_SIZE } };
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    VkDescriptorSet activeSet = descriptors->getSet(imageIndex);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipelineLayout, 0, 1, &activeSet, 0, nullptr);

    vkCmdPushConstants(commandBuffer, shadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Matrix4x4), &currentLightSpaceMatrix);

    uint32_t instanceOffset = 0;
    for (const auto& pair : batchedInstances) {
        uint32_t meshID = pair.first;
        uint32_t instanceCount = static_cast<uint32_t>(pair.second.size());

        if (instanceCount == 0) continue;
        if (meshID >= loadedMeshes.size()) {
            instanceOffset += instanceCount;
            continue;
        }

        VulkanMesh& mesh = loadedMeshes[meshID];
        if (mesh.vertexBuffer != VK_NULL_HANDLE && mesh.indexBuffer != VK_NULL_HANDLE) {
            VkBuffer vertexBuffers[] = { mesh.vertexBuffer };
            VkDeviceSize offsets[] = { 0 };
            vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, offsets);
            vkCmdBindIndexBuffer(commandBuffer, mesh.indexBuffer, 0, VK_INDEX_TYPE_UINT32);

            for (const auto& subMesh : mesh.subMeshes) {
                if (subMesh.alphaMode == 2) continue; // Skip alpha-blended meshes
                vkCmdDrawIndexed(commandBuffer, subMesh.indexCount, instanceCount, subMesh.startIndex, 0, instanceOffset);
            }
        }

        instanceOffset += instanceCount;
    }

    vkCmdEndRenderPass(commandBuffer);
}

namespace {
    struct PointShadowPushData {
        Matrix4x4 lightViewProj;
        Vector4 lightPosAndRadius;
    };
}

void VulkanContext::createPointShadowResources() {
    const uint32_t totalLayers = MAX_POINT_SHADOW_LIGHTS * 6;
    const VkFormat shadowFormat = VK_FORMAT_D32_SFLOAT;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent = { POINT_SHADOW_MAP_SIZE, POINT_SHADOW_MAP_SIZE, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = totalLayers;
    imageInfo.format = shadowFormat;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateImage(device, &imageInfo, nullptr, &pointShadowImage) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create point shadow cubemap array image!");
    }

    VkMemoryRequirements memReqs;
    vkGetImageMemoryRequirements(device, pointShadowImage, &memReqs);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReqs.size;
    allocInfo.memoryTypeIndex = findMemoryType(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (vkAllocateMemory(device, &allocInfo, nullptr, &pointShadowMemory) != VK_SUCCESS) {
        throw std::runtime_error("Failed to allocate point shadow cubemap array memory!");
    }
    vkBindImageMemory(device, pointShadowImage, pointShadowMemory, 0);

    // Whole cube array view for fragment shader sampling
    VkImageViewCreateInfo cubeArrayViewInfo{};
    cubeArrayViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    cubeArrayViewInfo.image = pointShadowImage;
    cubeArrayViewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    cubeArrayViewInfo.format = shadowFormat;
    cubeArrayViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    cubeArrayViewInfo.subresourceRange.baseMipLevel = 0;
    cubeArrayViewInfo.subresourceRange.levelCount = 1;
    cubeArrayViewInfo.subresourceRange.baseArrayLayer = 0;
    cubeArrayViewInfo.subresourceRange.layerCount = totalLayers;

    if (vkCreateImageView(device, &cubeArrayViewInfo, nullptr, &pointShadowCubeArrayView) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create point shadow cube array view!");
    }

    // Per-face 2D views for rendering
    pointShadowFaceViews.resize(totalLayers, VK_NULL_HANDLE);
    for (uint32_t layer = 0; layer < totalLayers; ++layer) {
        VkImageViewCreateInfo faceViewInfo{};
        faceViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        faceViewInfo.image = pointShadowImage;
        faceViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        faceViewInfo.format = shadowFormat;
        faceViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        faceViewInfo.subresourceRange.baseMipLevel = 0;
        faceViewInfo.subresourceRange.levelCount = 1;
        faceViewInfo.subresourceRange.baseArrayLayer = layer;
        faceViewInfo.subresourceRange.layerCount = 1;

        if (vkCreateImageView(device, &faceViewInfo, nullptr, &pointShadowFaceViews[layer]) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create point shadow face view!");
        }
    }

    // Standard linear sampler (linear depth is compared manually in shader.frag)
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = 1.0f;

    if (vkCreateSampler(device, &samplerInfo, nullptr, &pointShadowSampler) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create point shadow sampler!");
    }

    // Transition all layers to SHADER_READ_ONLY_OPTIMAL so unused slots are valid on frame 0
    VkCommandBuffer cmd = beginSingleTimeCommands();
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = pointShadowImage;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, totalLayers };
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier
    );
    endSingleTimeCommands(cmd);

    deletionQueue.push_back([this]() {
        if (pointShadowSampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, pointShadowSampler, nullptr);
            pointShadowSampler = VK_NULL_HANDLE;
        }
        for (auto v : pointShadowFaceViews) {
            if (v != VK_NULL_HANDLE) vkDestroyImageView(device, v, nullptr);
        }
        pointShadowFaceViews.clear();
        if (pointShadowCubeArrayView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, pointShadowCubeArrayView, nullptr);
            pointShadowCubeArrayView = VK_NULL_HANDLE;
        }
        if (pointShadowImage != VK_NULL_HANDLE) {
            vkDestroyImage(device, pointShadowImage, nullptr);
            pointShadowImage = VK_NULL_HANDLE;
        }
        if (pointShadowMemory != VK_NULL_HANDLE) {
            vkFreeMemory(device, pointShadowMemory, nullptr);
            pointShadowMemory = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::createPointShadowRenderPass() {
    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = VK_FORMAT_D32_SFLOAT;
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference depthRef{ 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthRef;

    Array<VkSubpassDependency, 2> dependencies{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpInfo.attachmentCount = 1;
    rpInfo.pAttachments = &depthAttachment;
    rpInfo.subpassCount = 1;
    rpInfo.pSubpasses = &subpass;
    rpInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    rpInfo.pDependencies = dependencies.data();

    if (vkCreateRenderPass(device, &rpInfo, nullptr, &pointShadowRenderPass) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create point shadow render pass!");
    }

    deletionQueue.push_back([this]() {
        if (pointShadowRenderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, pointShadowRenderPass, nullptr);
            pointShadowRenderPass = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::createPointShadowFramebuffers() {
    const uint32_t totalLayers = MAX_POINT_SHADOW_LIGHTS * 6;
    pointShadowFramebuffers.resize(totalLayers, VK_NULL_HANDLE);

    for (uint32_t layer = 0; layer < totalLayers; ++layer) {
        VkFramebufferCreateInfo fbInfo{};
        fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbInfo.renderPass = pointShadowRenderPass;
        fbInfo.attachmentCount = 1;
        fbInfo.pAttachments = &pointShadowFaceViews[layer];
        fbInfo.width = POINT_SHADOW_MAP_SIZE;
        fbInfo.height = POINT_SHADOW_MAP_SIZE;
        fbInfo.layers = 1;

        if (vkCreateFramebuffer(device, &fbInfo, nullptr, &pointShadowFramebuffers[layer]) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create point shadow framebuffer!");
        }
    }

    deletionQueue.push_back([this]() {
        for (auto fb : pointShadowFramebuffers) {
            if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device, fb, nullptr);
        }
        pointShadowFramebuffers.clear();
        });
}

void VulkanContext::createPointShadowPipeline() {
    VkShaderModule vertModule = Pipeline::createShaderModule(device, "shaders/point_shadow.vert.spv");
    VkShaderModule fragModule = Pipeline::createShaderModule(device, "shaders/point_shadow.frag.spv");

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName = "main";

    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    auto bindingDescription = Vertex::getBindingDescription();
    auto attributeDescriptions = Vertex::getAttributeDescriptions();

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = VK_CULL_MODE_NONE; // Safe with unfixed Sponza normals
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.25f;
    rasterizer.depthBiasSlopeFactor = 1.5f;
    rasterizer.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 0;

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = sizeof(PointShadowPushData);

    VkDescriptorSetLayout descLayout = descriptors->getLayout();
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;

    if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pointShadowPipelineLayout) != VK_SUCCESS) {
        vkDestroyShaderModule(device, vertModule, nullptr);
        vkDestroyShaderModule(device, fragModule, nullptr);
        throw std::runtime_error("Failed to create point shadow pipeline layout!");
    }

    VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.layout = pointShadowPipelineLayout;
    pipelineInfo.renderPass = pointShadowRenderPass;
    pipelineInfo.pDynamicState = &dynamicState;

    VkResult res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pointShadowPipeline);
    vkDestroyShaderModule(device, vertModule, nullptr);
    vkDestroyShaderModule(device, fragModule, nullptr);

    if (res != VK_SUCCESS) {
        throw std::runtime_error("Failed to create point shadow graphics pipeline!");
    }

    deletionQueue.push_back([this]() {
        if (pointShadowPipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pointShadowPipeline, nullptr);
            pointShadowPipeline = VK_NULL_HANDLE;
        }
        if (pointShadowPipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, pointShadowPipelineLayout, nullptr);
            pointShadowPipelineLayout = VK_NULL_HANDLE;
        }
        });
}

void VulkanContext::recordPointShadowPass(
    VkCommandBuffer commandBuffer,
    uint32_t imageIndex,
    const std::vector<RenderObject>& sceneObjects,
    const std::unordered_map<uint32_t, std::vector<InstanceData>>& batchedInstances)
{
    if (!pointShadowsDirty || pointShadowPipeline == VK_NULL_HANDLE || sceneObjects.empty()) {
        return;
    }

    // Collect world-space point lights in the same order as updateLightBuffer
    struct ShadowLight {
        Vector4 pos;
        float radius;
    };
    std::vector<ShadowLight> lights;
    lights.reserve(MAX_POINT_SHADOW_LIGHTS);

    for (const auto& obj : sceneObjects) {
        float sx = std::sqrt(
            obj.transform.m[0] * obj.transform.m[0] +
            obj.transform.m[1] * obj.transform.m[1] +
            obj.transform.m[2] * obj.transform.m[2]
        );
        float scaleFactor = (sx > 1e-4f) ? sx : 1.0f;

        for (const auto& spawn : importedLights) {
            if (spawn.meshID != obj.meshID) continue;
            if (lights.size() >= MAX_POINT_SHADOW_LIGHTS) break;

            Vector4 worldPos = obj.transform * Vector4(spawn.x, spawn.y, spawn.z, 1.0f);
            lights.push_back({ worldPos, spawn.light.radius * scaleFactor });
        }
    }

    if (lights.empty()) return;

    // 6 cubemap face directions (+X, -X, +Y, -Y, +Z, -Z)
    const Vector4 faceDirs[6] = {
        {  1.0f,  0.0f,  0.0f, 0.0f },
        { -1.0f,  0.0f,  0.0f, 0.0f },
        {  0.0f,  1.0f,  0.0f, 0.0f },
        {  0.0f, -1.0f,  0.0f, 0.0f },
        {  0.0f,  0.0f,  1.0f, 0.0f },
        {  0.0f,  0.0f, -1.0f, 0.0f }
    };
    // Note: If Matrix4x4::Perspective already flips Y for Vulkan, flip the Y signs below if faces look inverted
    const Vector4 faceUps[6] = {
        { 0.0f, -1.0f,  0.0f, 0.0f },
        { 0.0f, -1.0f,  0.0f, 0.0f },
        { 0.0f,  0.0f,  1.0f, 0.0f },
        { 0.0f,  0.0f, -1.0f, 0.0f },
        { 0.0f, -1.0f,  0.0f, 0.0f },
        { 0.0f, -1.0f,  0.0f, 0.0f }
    };

    VkViewport viewport{ 0.0f, 0.0f, static_cast<float>(POINT_SHADOW_MAP_SIZE), static_cast<float>(POINT_SHADOW_MAP_SIZE), 0.0f, 1.0f };
    VkRect2D scissor{ {0, 0}, { POINT_SHADOW_MAP_SIZE, POINT_SHADOW_MAP_SIZE } };
    VkDescriptorSet activeSet = descriptors->getSet(imageIndex);
    VkClearValue clearValue{};
    clearValue.depthStencil = { 1.0f, 0 };

    constexpr float fov90 = 1.57079632679f;

    for (uint32_t lightIdx = 0; lightIdx < static_cast<uint32_t>(lights.size()); ++lightIdx) {
        const auto& lgt = lights[lightIdx];
        Matrix4x4 proj = Matrix4x4::Perspective(fov90, 1.0f, 0.1f, lgt.radius);

        for (uint32_t face = 0; face < 6; ++face) {
            uint32_t layer = lightIdx * 6 + face;

            VkRenderPassBeginInfo rpInfo{};
            rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpInfo.renderPass = pointShadowRenderPass;
            rpInfo.framebuffer = pointShadowFramebuffers[layer];
            rpInfo.renderArea.offset = { 0, 0 };
            rpInfo.renderArea.extent = { POINT_SHADOW_MAP_SIZE, POINT_SHADOW_MAP_SIZE };
            rpInfo.clearValueCount = 1;
            rpInfo.pClearValues = &clearValue;

            vkCmdBeginRenderPass(commandBuffer, &rpInfo, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pointShadowPipeline);
            vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pointShadowPipelineLayout, 0, 1, &activeSet, 0, nullptr);

            Matrix4x4 view = Matrix4x4::LookAt(lgt.pos, lgt.pos + faceDirs[face], faceUps[face]);
            PointShadowPushData push{};
            push.lightViewProj = proj * view;
            push.lightPosAndRadius = Vector4(lgt.pos.x, lgt.pos.y, lgt.pos.z, lgt.radius);

            vkCmdPushConstants(commandBuffer, pointShadowPipelineLayout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(PointShadowPushData), &push);

            uint32_t instanceOffset = 0;
            for (const auto& pair : batchedInstances) {
                uint32_t meshID = pair.first;
                uint32_t instanceCount = static_cast<uint32_t>(pair.second.size());
                if (instanceCount == 0) continue;
                if (meshID >= loadedMeshes.size()) {
                    instanceOffset += instanceCount;
                    continue;
                }

                VulkanMesh& mesh = loadedMeshes[meshID];
                if (mesh.vertexBuffer != VK_NULL_HANDLE && mesh.indexBuffer != VK_NULL_HANDLE) {
                    VkBuffer vertexBuffers[] = { mesh.vertexBuffer };
                    VkDeviceSize offsets[] = { 0 };
                    vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, offsets);
                    vkCmdBindIndexBuffer(commandBuffer, mesh.indexBuffer, 0, VK_INDEX_TYPE_UINT32);

                    for (const auto& subMesh : mesh.subMeshes) {
                        if (subMesh.alphaMode == 2) continue;
                        vkCmdDrawIndexed(commandBuffer, subMesh.indexCount, instanceCount, subMesh.startIndex, 0, instanceOffset);
                    }
                }
                instanceOffset += instanceCount;
            }

            vkCmdEndRenderPass(commandBuffer);
        }
    }

    // Cached! Won't re-render until a light/object sets pointShadowsDirty = true
    pointShadowsDirty = false;
}