# Schwengine Renderer (`renderer/`)

Schwengine's renderer is a custom Vulkan 1.3 pipeline built from scratch in C++ around instanced draw batching, non-uniform descriptor indexing, split-sum Image-Based Lighting (IBL), directional PCF shadows, cached point-light shadow cubemap arrays, and runtime texture resolution capping.

---

## 0. Core Vulkan & Graphics Concepts

Before diving into the files and passes, these are the core terms used throughout Schwengine's renderer:

* **Buffer Objects (`VkBuffer` + `VkDeviceMemory`):** Contiguous blocks of raw bytes allocated in memory (`DEVICE_LOCAL` GPU VRAM or `HOST_VISIBLE` CPU-accessible memory) used to store vertices, triangle indices, shader data, or staging copies.
* **Uniform Buffer Object (`UBO` — `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER`):** A small, read-only GPU buffer updated once per frame/image for data that stays constant across an entire draw call or frame—such as camera `view` and `projection` matrices, `cameraPos`, `lightSpaceMatrix`, and `LightBufferObject`.
* **Storage Buffer Object (`SSBO` — `VK_DESCRIPTOR_TYPE_STORAGE_BUFFER`):** A larger buffer shaders can read (and in compute/other stages, write) as a dynamic array—used here for `InstanceData` (`50,000` capacity) indexed by `gl_InstanceIndex` in `shader.vert`, `shadow.vert`, and `point_shadow.vert`.
* **Render Passes (`VkRenderPass` & `VkFramebuffer`):** A render pass defines the image attachments (color, depth) and how they are loaded, stored, and transitioned across subpasses (for example, clearing depth at the start of a shadow pass and ending in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL` so the main shader can sample it). A framebuffer binds concrete `VkImageView`s to those attachments at a specific width, height, and layer count.
* **Pipelines (`VkPipeline` & `VkPipelineLayout`):** A compiled graphics state object combining SPIR-V shaders (`.vert`, `.frag`, etc.) with fixed-function rules—primitive topology, viewport/scissor, rasterizer polygon mode and culling, depth testing/writing, color blending, and the descriptor/push-constant layout (`VkPipelineLayout`). Schwengine splits main rendering into separate pipelines (`graphicsPipeline`, `wireframePipeline`, `transparentPipeline`) plus dedicated shadow pipelines because Vulkan bakes states like polygon fill vs. line, blending, and render pass compatibility into the pipeline.
* **Draw Batching & Instancing:** Instead of issuing a separate draw call for every object in the scene, `recordCommandBuffer()` groups `sceneObjects` sharing the same `meshID` into `batchedInstances`, writes all transforms into `flatInstanceBuffer` -> `instanceBuffersMapped[imageIndex]`, and issues a single `vkCmdDrawIndexed` with `instanceCount` and `firstInstance` (`instanceOffset`) so the GPU renders multiple copies in one call.
* **Fences (`VkFence`):** A **CPU-to-GPU** synchronization primitive. The CPU waits on `inFlightFences[currentFrame]` (`vkWaitForFences`) before reusing that frame's command buffer or overwriting per-frame mapped buffers that the GPU may still be reading.
* **Semaphores (`VkSemaphore`):** A **GPU-to-GPU** synchronization primitive. `imageAvailableSemaphores` gates graphics execution until the swapchain image is acquired, and `renderFinishedSemaphores` gates `vkQueuePresentKHR` until rendering to that image has finished.
* **Descriptors (`VkDescriptorSetLayout`, `VkDescriptorPool`, `VkDescriptorSet`):** Typed bindings (`0..8`) that tell shaders which buffers, samplers, and images (`VkImageView`s) correspond to each shader resource declaration.

## 1. File & Subsystem Architecture

* **`VulkanContext` (`VulkanContext.h`, `VulkanContext.cpp`)**
  * **Device & Swapchain:** Initializes the `VkInstance` (`VK_API_VERSION_1_3`), selects a discrete GPU (`pickPhysicalDevice`), enables Vulkan 1.2 descriptor indexing features (`shaderSampledImageArrayNonUniformIndexing`, `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`), `tessellationShader`, `samplerAnisotropy`, `imageCubeArray`, and `VK_EXT_memory_budget` (when supported), and manages the swapchain (`MAX_SWAPCHAIN_IMAGES = 4`), main `VkRenderPass`, depth attachment, and per-frame synchronization primitives (`imageAvailableSemaphores`, `renderFinishedSemaphores`, `inFlightFences`).
  * **Per-Frame Execution:** Updates `UniformBufferObject`, `LightBufferObject`, and the flat `InstanceData` SSBO; runs view-frustum culling (`extractFrustumPlanes`, `isBoxInFrustum`); partitions draws into opaque/cutout vs. distance-sorted transparent passes; and renders the ImGui `Engine Settings` overlay.
* **`VulkanResources` (`VulkanResources.cpp`)**
  * **Mesh & Texture Ingestion (`uploadMesh`):** Loads `.glb` assets via `ModelLoader`, uploads vertex and index buffers into `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT` memory via host-visible staging buffers, offsets per-submesh texture indices by `globalTextureOffset`, registers imported scene lights (`importedLights`), and triggers descriptor/pipeline rebuilds when new textures arrive.
  * **Image & Mipmap Pipeline:** Allocates optimal-tiling `VkImage`s, transitions layouts (`UNDEFINED -> TRANSFER_DST_OPTIMAL -> SHADER_READ_ONLY_OPTIMAL`), generates full mip chains via `vkCmdBlitImage` (`VK_FILTER_LINEAR`), caches CPU-side RGBA source pixels (`CachedTextureSource`), handles runtime resolution capping (`reloadTexturesWithCap`), and queries device-local heap usage (`logVRAMBudget`).
* **`VulkanShadows` (`VulkanShadows.cpp`)**
  * **Directional Shadows:** Owns the `2048×2048` `VK_FORMAT_D32_SFLOAT` shadow image, hardware depth-comparison sampler (`VK_COMPARE_OP_LESS_OR_EQUAL`), depth-only `shadowRenderPass`, `shadowFramebuffer`, `shadowRawPipeline`, and `recordShadowPass()`.
  * **Point-Light Shadows:** Owns the `MAX_POINT_SHADOW_LIGHTS * 6` (`24 * 6 = 144` layers) cube-compatible `D32_SFLOAT` array image, `VK_IMAGE_VIEW_TYPE_CUBE_ARRAY` shader view, 144 per-face `2D` views/framebuffers, `pointShadowRenderPass`, `pointShadowPipeline`, and `recordPointShadowPass()`.
* **`Descriptors` (`Descriptors.h`, `Descriptors.cpp`)**
  * Allocates `VkDescriptorSetLayout`, `VkDescriptorPool`, and `activeImageCount` descriptor sets covering bindings `0..8`, padding the 1024-element texture array and supplying fallback views when optional resources are not yet initialized.
* **`Pipeline` (`Pipeline.h`, `Pipeline.cpp`)**
  * Encapsulates `VkPipeline` and `VkPipelineLayout` construction for opaque fill (`graphicsPipeline`), wireframe (`wireframePipeline`), and alpha-blended (`transparentPipeline`) passes, loading compiled SPIR-V shader modules (`.spv`).
* **Shaders (`shaders/`)**
  * Graphics stages: `shader.vert`, `shader.frag`, `shadow.vert`, `point_shadow.vert`, `point_shadow.frag`, plus optional tessellation stages (`shader.tesc`, `shader.tese`).
  * IBL precomputation compute stages: `equirect_to_cube.comp`, `irradiance.comp`, `prefilter.comp`, `brdf_lut.comp`.

---

## 2. Frame Execution Pipeline (`drawFrame` & `recordCommandBuffer`)

Each frame executes the following sequence:

1. **CPU-GPU Synchronization & Swapchain Acquisition**
   * Waits on `inFlightFences[currentFrame]` so the command buffer and per-frame mapped buffers for `currentFrame` are no longer in flight on the GPU.
   * Builds the ImGui `Engine Settings` UI (`ms/frame`, FPS, mouse sensitivity, wireframe toggle, V-Sync toggle, backface culling toggle, texture resolution cap selector, and mesh selector).
   * Calls `vkAcquireNextImageKHR` to retrieve `imageIndex`. If `VK_ERROR_OUT_OF_DATE_KHR` or `framebufferResized` is set, calls `recreateSwapChain()` and aborts the frame early.
   * Resets `inFlightFences[currentFrame]` and `commandBuffers[currentFrame]`.
2. **Per-Image Buffer Updates (`imageIndex`)**
   * **`updateUniformBuffer()`:** Computes `ubo.view`, `ubo.projection` (FOV `0.7853 rad`, near `0.1`, far `1000.0`), world-space `ubo.cameraPos` extracted from the inverse rotation/translation of `viewMatrix`, and `ubo.lightSpaceMatrix` (`lightProj * lightView`) using `makeVulkanOrtho`.
   * **`updateLightBuffer()`:** Iterates `sceneObjects` and matches `importedLights` by `meshID`. Transforms local light coordinates and directions into world space via `obj.transform`, scales `lgt.radius` by the norm of the model matrix's first basis column (`scaleFactor`), converts inner/outer spotlight angles to cosines, assigns `shadowSlot` (`0 .. MAX_POINT_SHADOW_LIGHTS - 1`, or `-1.0f` if exceeding 24 lights) into `params.z`, and uploads `LightBufferObject` (`max 100 lights`).
   * **Instance Batching:** Groups `sceneObjects` by `meshID` into `batchedInstances`, flattens them contiguously into `flatInstanceBuffer` (capped at `50,000` instances), and `memcpy`s the array into `instanceBuffersMapped[imageIndex]`. Each `batchedInstances` bucket occupies a contiguous slice `[instanceOffset, instanceOffset + instanceCount)` in the SSBO so `gl_InstanceIndex` maps directly to that instance's `modelMatrix`.
3. **Pass 1: Directional Shadow Map (`recordShadowPass`)**
   * Begins `shadowRenderPass` (`LOAD_OP_CLEAR` depth `1.0f`, `STORE_OP_STORE`, transitioning to `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`) on the `2048×2048` `shadowFramebuffer`.
   * Binds `shadowRawPipeline` (`VK_CULL_MODE_NONE`, depth bias constant `1.5f`, slope `1.75f`) and pushes `currentLightSpaceMatrix` via vertex push constants.
   * Iterates `batchedInstances` in deterministic `meshID` order, drawing all submeshes except `alphaMode == 2` (alpha-blended) using `vkCmdDrawIndexed(..., instanceCount, subMesh.startIndex, 0, instanceOffset)`.
4. **Pass 2: Cached Point-Light Shadow Cubemap Array (`recordPointShadowPass`)**
   * Exits immediately if `!pointShadowsDirty`, `pointShadowPipeline == VK_NULL_HANDLE`, or `sceneObjects.empty()`.
   * When `pointShadowsDirty == true`, collects up to `MAX_POINT_SHADOW_LIGHTS` (24) world-space point lights in the exact same iteration order as `updateLightBuffer()`.
   * For each light (`0..N-1`) and each cubemap face (`0..5`: `+X, -X, +Y, -Y, +Z, -Z`), begins `pointShadowRenderPass` on `pointShadowFramebuffers[lightIdx * 6 + face]`, builds `proj * view` with a 90° (`1.57079632679f`) perspective projection (`near = 0.1f`, `far = lgt.radius`), pushes `{ lightViewProj, vec4(lightPos, radius) }`, and renders all non-`alphaMode == 2` submeshes.
   * Sets `pointShadowsDirty = false` upon completion so subsequent frames incur zero point-shadow rendering overhead until invalidated.
5. **Pass 3: Main Scene Render Pass & ImGui**
   * Begins `renderPass` on `swapChainFramebuffers[imageIndex]`, clearing color to `(0.05, 0.05, 0.05, 1.0)` and depth to `1.0`.
   * Binds `wireframePipeline` or `graphicsPipeline` and descriptor set `descriptors->getSet(imageIndex)`.
   * **Opaque & Cutout Pass:** Iterates `batchedInstances`. For single-instance meshes (`instanceCount == 1`), tests the submesh's local `AABB` transformed by `instances[0].modelMatrix` against the 6 frustum planes extracted from `proj * viewMatrix` (`isBoxInFrustum`). Pushes material/texture indices (`textureIndex`, `emissiveIndex`, `aoIndex`, `normalIndex`, `metallicRoughnessIndex`, factors, `alphaMode`, `alphaCutoff`) and issues instanced `vkCmdDrawIndexed` calls. Submeshes with `alphaMode == 2` are deferred to `transparentItems`.
   * **Transparent Pass:** When not in wireframe mode and `!transparentItems.empty()`, sorts `transparentItems` back-to-front (`a.distSq > b.distSq`), binds `transparentPipeline` (alpha blending enabled, depth writes disabled), and draws each transparent submesh instance individually (`instanceCount = 1`, `firstInstance = item.globalInstanceIndex`).
   * Records `ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer)`, ends `renderPass`, ends `commandBuffer`, submits to `graphicsQueue`, and calls `vkQueuePresentKHR`.

---

## 3. GPU Data Layouts & Descriptor Bindings (`set = 0`)

### Descriptor Set Layout (`Descriptors`)
`Descriptors` allocates `activeImageCount` descriptor sets from a single `VkDescriptorPool`:

| Binding | Descriptor Type | Count | Stages | Resource |
| :--- | :--- | :--- | :--- | :--- |
| `0` | `UNIFORM_BUFFER` | `1` | `VERTEX \| FRAGMENT` | `UniformBufferObject` (`view`, `projection`, `cameraPos`, `lightSpaceMatrix`) |
| `1` | `COMBINED_IMAGE_SAMPLER` | `1024` | `FRAGMENT` | Global texture array (`textureImageViews` padded to 1024 with `textureImageViews[0]`) |
| `2` | `UNIFORM_BUFFER` | `1` | `FRAGMENT` | `LightBufferObject` (up to 100 lights + `activeLightCount`) |
| `3` | `STORAGE_BUFFER` | `1` | `VERTEX` | `InstanceData` array (`50,000` capacity, indexed via `gl_InstanceIndex`) |
| `4` | `COMBINED_IMAGE_SAMPLER` | `1` | `FRAGMENT` | `irradianceView` (`32×32` diffuse irradiance cubemap) |
| `5` | `COMBINED_IMAGE_SAMPLER` | `1` | `FRAGMENT` | `prefilterView` (`128×128`, 5-mip prefiltered specular cubemap) |
| `6` | `COMBINED_IMAGE_SAMPLER` | `1` | `FRAGMENT` | `brdfLUTView` (`512×512` `RG16F` split-sum BRDF integration LUT) |
| `7` | `COMBINED_IMAGE_SAMPLER` | `1` | `FRAGMENT` | `shadowImageView` + `shadowSampler` (`sampler2DShadow`, hardware PCF compare) |
| `8` | `COMBINED_IMAGE_SAMPLER` | `1` | `FRAGMENT` | `pointShadowCubeArrayView` + `pointShadowSampler` (`samplerCubeArray`) |

### Buffer & Push Constant Contracts
* **`UniformBufferObject` (Binding 0):** `mat4 view`, `mat4 projection`, `vec4 cameraPos`, `mat4 lightSpaceMatrix`.
* **`LightBufferObject` (Binding 2):** Array of 100 light entries (`vec4 positionAndType`, `vec4 colorAndIntensity`, `vec4 directionAndInnerCone`, `vec4 params` where `x = radius`, `y = cosOuter`, `z = shadowSlot`) plus `int activeLightCount`.
* **`InstanceData` (Binding 3):** `mat4 modelMatrix`, `uint textureIndex`, and 3 padding floats (`std140` alignment).
* **Main Pass Push Constants:** Material indices clamped to `< 1024` (falling back to index `0`), `metallicFactor`, `roughnessFactor`, `alphaMode` (`0 = OPAQUE`, `1 = MASK`, `2 = BLEND`), and `alphaCutoff`.
* **Point Shadow Push Constants:** `mat4 lightViewProj` and `vec4 lightPosAndRadius` (`xyz = worldPos`, `w = radius`).

---

## 4. Shadow Architecture & Design Tradeoffs

### Directional Shadows (Orthographic + Hardware PCF)
* **Projection:** `makeVulkanOrtho` constructs a Vulkan NDC projection (`Y` inverted via `-2.0f / (top - bottom)`, depth mapped to `[0, 1]` via `-1.0f / (farP - nearP)`).
* **Sampling & Bias:** In `shader.frag`, `lightClip.xyz / lightClip.w` maps `xy` from `[-1, 1]` to `[0, 1]` while `projCoords.z` stays in `[0, 1]`. Fragments outside `[0, 1]` return `1.0` (unshadowed), matching the sampler's `VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE`. Slope-scaled bias `max(0.004 * (1.0 - NdotL), 0.0008)` prevents shadow acne on angled surfaces, and multi-tap PCF softens edges.

### Point-Light Shadows (`samplerCubeArray` + Dirty Flag)
* **Storage Layout:** A single `VkImage` (`VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT`, `VK_FORMAT_D32_SFLOAT`, `24 * 6 = 144` array layers) backs both a `VK_IMAGE_VIEW_TYPE_CUBE_ARRAY` view for `shader.frag` (`texture(pointShadowMaps, vec4(dir, shadowSlot))`) and 144 `VK_IMAGE_VIEW_TYPE_2D` layer views for per-face rendering.
* **Linear Depth Output:** `point_shadow.frag` writes `clamp(length(fragWorldPos - lightPos) / radius, 0.0, 1.0)` directly to `gl_FragDepth`, avoiding non-linear perspective depth precision issues near the light origin and simplifying comparison in `shader.frag`.
* **Dirty-Flag Caching vs. Static-Cache + Dynamic-Draw:**
  * **Current Design (`pointShadowsDirty`):** Renders all active point-light cubemaps once on scene load or invalidation, then skips the pass (`0 ms/frame`) while the camera moves through a static scene.
  * **Tradeoff:** Static-cache + dynamic-draw (copying static depth via `vkCmdCopyImage` into a scratch cubemap and rasterizing only dynamic meshes with `LOAD_OP_LOAD`) is faster per frame when a single dynamic actor moves near a light in a heavy static scene, but it doubles shadow memory, adds `vkCmdCopyImage` layout barriers and a second render pass, and requires partitioning `RenderObject` into static/dynamic batches. `pointShadowsDirty` gives identical `0 ms/frame` cost for static geometry without that complexity, and serves as the invalidation hook when dynamic objects are added later.

---

## 5. Texture Pipeline, Resolution Capping & VRAM Budget

* **Formats & Mipmaps:** Color/albedo textures use `VK_FORMAT_R8G8B8A8_SRGB`; linear data maps (`isLinear == true`, such as metallic-roughness or normal textures) use `VK_FORMAT_R8G8B8A8_UNORM`. `generateMipmaps()` generates `floor(log2(max(w, h))) + 1` mip levels on the GPU using sequential `VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL` -> `TRANSFER_DST_OPTIMAL` `vkCmdBlitImage` calls.
* **CPU Source Cache & Runtime Resizing (`reloadTexturesWithCap`):**
  * `uploadMesh()` copies each decoded texture's RGBA bytes into `cachedTextureSources` (`std::vector<CachedTextureSource>`) before calling `createTextureImage()`.
  * `createTextureImage()` tracks `ownsPixelBuffer` separately so newly allocated buffers (such as the 1×1 fallback pixel or 2×2 box-filtered buffers produced while downscaling to `maxTextureSize`) are freed via `delete[]` after staging upload without freeing or mutating `cachedTextureSources`.
  * `reloadTexturesWithCap(newMaxSize)` calls `vkDeviceWaitIdle(device)`, destroys existing `textureImageViews`, `textureImages`, and `textureImageMemories` via `cleanupTexture()`, re-uploads from `cachedTextureSources` at the new `maxTextureSize` cap, recreates `descriptors` and graphics pipelines, and logs updated VRAM usage.
* **VRAM Budget Tracking (`logVRAMBudget`):**
  * Enables `VK_EXT_memory_budget` on the logical device when supported and queries `VkPhysicalDeviceMemoryProperties2` chained with `VkPhysicalDeviceMemoryBudgetPropertiesEXT`, reporting total heap size, driver-reported budget, and live usage in MiB for `VK_MEMORY_HEAP_DEVICE_LOCAL_BIT` heaps.

---

## 6. Critical Invariants & Maintenance Notes

1. **Synchronize Light Order Between `updateLightBuffer` and `recordPointShadowPass`:** Both functions must iterate `sceneObjects` and `importedLights` in the exact same order so `params.z` (`shadowSlot`) indexes the cubemap slice baked for that light.
2. **Synchronize Sun Direction Between C++ and `shader.frag`:** `sunDir` in `VulkanContext::updateUniformBuffer()` and `L` in `shaders/shader.frag` must remain identical so diffuse/specular shading and orthographic shadow projection stay aligned.
3. **Free Device Memory Before Re-Uploading Textures:** `cleanupTexture()` must destroy views/images and free `VkDeviceMemory` after `vkDeviceWaitIdle` before `reloadTexturesWithCap()` allocates new textures, or repeated cap toggles will leak device-local memory.
4. **Respect Device VRAM Budget at High Resolution Caps:** An uncompressed `4096×4096` `RGBA8` texture with 13 mip levels consumes ~85.3 MiB; across dozens of textures, high caps can exceed device-local budget (`VK_ERROR_OUT_OF_DEVICE_MEMORY`) on 8 GB GPUs.
5. **Recompile `.spv` Shaders After GLSL Edits:** CMake copies compiled shaders from `${CMAKE_BINARY_DIR}/shaders` to the executable's `shaders/` directory on build; ensure `.spv` targets rebuild whenever `.vert`, `.frag`, or `.comp` files change.