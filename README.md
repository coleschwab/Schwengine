# Schwengine ⚙️

> *Note: Schwengine is currently in active architectural development. Asset loading and file paths are statically linked to facilitate rapid iteration on core Vulkan rendering and memory pipelines.*

A custom 3D graphics rendering engine built entirely from scratch in C++ and Vulkan.

---

<img width="3426" height="1360" alt="pic2" src="https://github.com/user-attachments/assets/df32ae7d-dbac-4ba5-aa17-8ee73cc7f90a" />
<img width="3435" height="1396" alt="pic1" src="https://github.com/user-attachments/assets/c3d27a59-9e67-4187-81dd-4c63417a7251" />
<img width="3433" height="1307" alt="pic3" src="https://github.com/user-attachments/assets/0edb9ed0-4d30-48fa-9d2f-67ae73460c0f" />

---

## Architecture & Features
To deepen understanding of graphics programming and low-level memory management, this engine intentionally avoids standard heavy math libraries (like GLM) in favor of native implementations.

- **Custom Math Library:** Proprietary implementations for all core linear algebra, 3D spatial transformations, matrix logic, and camera raycasting calculations (`Matrix4x4`, `Vector4`).
- **Modular Vulkan 1.3 Rendering Pipeline:** `VulkanContext` (device, swapchain, framebuffers, command buffers, sync objects, frustum culling, opaque/transparent draw sorting, and ImGui UI) paired with `VulkanResources` (mesh/texture uploads, mipmap generation, CPU pixel caching, and VRAM budget queries), `VulkanShadows` (directional and point-light shadow passes), `Descriptors` (`set = 0`, bindings `0..8`), and `Pipeline`.
- **Bindless & Instanced Material Architecture:** Global VRAM texture array (`sampler2D[1024]`) using descriptor indexing (`shaderSampledImageArrayNonUniformIndexing`, `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`) and per-image SSBO instance streaming (`InstanceData` indexed via `gl_InstanceIndex`).
- **PBR & Material Routing:** Real-time parsing and routing for Base Color, Metallic-Roughness maps (`mrTexIdx`, `metalFactor`, `roughFactor`), Emissive Maps, Ambient Occlusion (AO) maps, Normal Maps, and alpha modes (`OPAQUE`, `MASK`, and distance-sorted `BLEND`).
- **Image-Based Lighting (IBL):** Equirectangular HDR environment conversion (`equirect_to_cube.comp`) into diffuse irradiance (`irradiance.comp`), prefiltered specular (`prefilter.comp`), and split-sum BRDF LUT (`brdf_lut.comp`) maps.
- **Directional & Cached Point-Light Shadows:** Orthographic directional shadow map (`2048×2048` `D32_SFLOAT` with PCF) plus a cached `samplerCubeArray` (`MAX_POINT_SHADOW_LIGHTS = 24`, 6 faces per light, normalized linear depth) gated by a `pointShadowsDirty` flag for zero-overhead static-scene frames.
- **Dynamic Texture Resolution Capping & VRAM Budget Tracking:** Runtime `maxTextureSize` resizing (`reloadTexturesWithCap`) backed by CPU-side `CachedTextureSource` pixel buffers and live device-local heap/budget logging via `VK_EXT_memory_budget` (`logVRAMBudget`).
- **Hardware Tessellation & ECS:** Support for GLSL Tessellation Control (`shader.tesc`) and Evaluation (`shader.tese`) shaders alongside a custom data-oriented Entity Component System for transforms and scene objects.

---

## How to Use

1. **Launch the Engine:** Compile and run the executable (`x64-Release` recommended for full compiler optimizations and faster mesh/texture loading).
2. **Spawn Assets:**
   - Open the **Asset Spawner** panel in the ImGui UI.
   - Select your target asset (e.g., Sponza / `.glb`) and click spawn.
   - Monitor the console window to track imported materials/lights, texture counts, point-shadow baking, and VRAM heap usage (`Total`, `Budget`, `Used`).
3. **Navigation:** Once the scene loads into memory, use standard **WASD** keys combined with mouse look to navigate freely through the 3D environment.
4. **Engine Settings UI:**
   - Use the **Engine Settings** window to monitor `ms/frame` and FPS, adjust **Mouse Sensitivity**, and toggle **Wireframe Mode**, **V-Sync**, and **Backface Culling**.
   - Adjust **Max Texture Size** to re-upload cached textures at a different resolution cap and inspect the resulting VRAM usage change.
   - *Known limitation:* The engine settings mesh selector is currently nonfunctional and is scheduled for architectural removal in a future update.

---

## Engine Architecture Roadmap

The roadmap below tracks what is in place and what comes next as Schwengine evolves:

### Phase 1: Performance & Multi-Threading Optimization
- **CPU-Side Frustum Culling:** Implemented bounding-box vs. camera frustum checks (`extractFrustumPlanes`, `isBoxInFrustum`) for single-instance submeshes and back-to-front sorting for transparent (`alphaMode == 2`) draws.
- **Worker Thread Command Buffer Recording:** Move `recordCommandBuffer` loops to a parallel job system to saturate CPU cores.
- **GPU Profiling:** Integrate RenderDoc capture passes to isolate driver stalls and draw-call overhead.

### Phase 2: Dynamic Lighting & Shadows
- **Directional PCF & Cached Point Shadows:** Implemented a `2048×2048` directional shadow pass with PCF and a cached `samplerCubeArray` point-light shadow pass (`pointShadowsDirty`) for up to 24 point lights.
- **Selective / Dynamic Shadow Updates & CSM:** Add per-light invalidation or static-cache + dynamic-draw overlays for moving meshes/lights, and expand directional shadows toward Cascaded Shadow Maps (CSM) for larger outdoor worlds.
- **Clustered / Tiled Lighting:** Scale local light evaluation for larger scenes with many active lights.

### Phase 3: Modern PBR (Physically Based Rendering)
- **Metallic, Roughness & IBL:** Wired metallic-roughness maps/factors and split-sum IBL cubemaps (`irradiance`, `prefilter`, `BRDF LUT`) into the descriptor set and material pipeline.
- **BRDF & Material Refinement:** Continue tuning microfacet specular response, roughness/normal map interactions, and material parameter handling.

### Phase 4: Scene Architecture & Systems
- **Dynamic Texture Resolution Capping & VRAM Telemetry:** Implemented `CachedTextureSource`, `reloadTexturesWithCap()`, and `VK_EXT_memory_budget` reporting (`logVRAMBudget()`).
- **Spatial Partitioning (BVH):** Implement Bounding Volume Hierarchies for raycasting, collision detection, and efficient queries.
- **Async Asset Streaming:** Move file I/O and texture decoding to background worker threads to eliminate stutter.

---

## Key Code References for Review
- `core/math/Matrix4x4.h` & `Vector4.h` — Native mathematical implementations (including perspective/orthographic projections, `LookAt`, and raycasting/transform math).
- `core/camera.cpp` — Custom camera raycasting, raw Win32 mouse hooking, and view matrix calculations.
- `renderer/VulkanContext.h` & `renderer/VulkanContext.cpp` — Vulkan 1.3 device/swapchain setup, uniform/light/instance buffer updates, frustum culling, transparent sorting, and ImGui integration.
- `renderer/VulkanResources.cpp` — `.glb` mesh/texture uploading, mipmap generation, `CachedTextureSource`, `reloadTexturesWithCap()`, and `logVRAMBudget()`.
- `renderer/VulkanShadows.cpp` — Directional PCF shadow pass and cached `samplerCubeArray` point-light shadow pass.
- `renderer/Descriptors.h` & `renderer/Descriptors.cpp` — Descriptor set layout, pool, and per-frame descriptor updates across bindings `0..8`.
- `renderer/Pipeline.h` & `renderer/Pipeline.cpp` — Graphics pipeline creation for opaque, wireframe, and transparent passes.
- `renderer/renderer.md` — Subsystem overview, frame flow, descriptor bindings, shadow tradeoffs, and engine invariants.
- `core/ecs/registry.h` & `core/systems/TransformSystem.h` — Underlying logic for the ECS and hierarchical matrix multiplication.
- `shaders/shader.vert`, `shaders/shader.frag`, `shaders/point_shadow.vert`, & `shaders/point_shadow.frag` — Instanced vertex ingestion, PBR/IBL/shadow fragment evaluation, and linear point-shadow depth output.
