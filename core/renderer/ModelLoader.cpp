#include "ModelLoader.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <iostream>
#include <stdexcept>
#include <thread>

#include "stb_image.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

namespace {
    bool containsCaseInsensitive(const std::string& haystack, const std::string& needle) {
        std::string h = haystack;
        std::string n = needle;
        std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return h.find(n) != std::string::npos;
    }

    bool isFoliageMaterialName(const std::string& name) {
        return containsCaseInsensitive(name, "leaf") ||
            containsCaseInsensitive(name, "cypress") ||
            containsCaseInsensitive(name, "spring") ||
            containsCaseInsensitive(name, "foliage") ||
            containsCaseInsensitive(name, "canopy");
    }
}

ModelData loadModel(const std::string& filepath, float scale) {
    ModelData model;

    cgltf_options options = {};
    cgltf_data* data = nullptr;

    // 1. Parse the JSON/Header structure of the .glb file
    cgltf_result result = cgltf_parse_file(&options, filepath.c_str(), &data);
    if (result != cgltf_result_success) {
        throw std::runtime_error("Failed to parse glTF file: " + filepath);
    }

    // 2. Load the actual binary data (Vertices, Textures, etc.) into memory
    result = cgltf_load_buffers(&options, data, filepath.c_str());
    if (result != cgltf_result_success) {
        cgltf_free(data);
        throw std::runtime_error("Failed to load glTF buffers: " + filepath);
    }

    // --- EXTRACT EMBEDDED IMAGES (MULTITHREADED) ---
    model.textures.resize(data->images_count, TextureData{ nullptr, 0, 0, 0, false });

    std::atomic<cgltf_size> nextImage{ 0 };
    unsigned int numThreads = std::thread::hardware_concurrency();
    if (numThreads == 0) numThreads = 4;
    if (numThreads > data->images_count) numThreads = static_cast<unsigned int>(data->images_count);

    std::vector<std::thread> workers;
    workers.reserve(numThreads);

    for (unsigned int t = 0; t < numThreads; ++t) {
        workers.emplace_back([&]() {
            while (true) {
                cgltf_size i = nextImage.fetch_add(1);
                if (i >= data->images_count) break;

                cgltf_image* image = &data->images[i];
                if (image->buffer_view) {
                    uint8_t* bufferData = (uint8_t*)image->buffer_view->buffer->data + image->buffer_view->offset;
                    TextureData& texData = model.textures[i];
                    texData.pixels = stbi_load_from_memory(
                        bufferData,
                        static_cast<int>(image->buffer_view->size),
                        &texData.width,
                        &texData.height,
                        &texData.channels,
                        STBI_rgb_alpha
                    );
                }
            }
            });
    }

    for (auto& w : workers) {
        w.join();
    }

    std::cout << "Successfully loaded glTF!" << std::endl;
    std::cout << "Found " << data->meshes_count << " mesh(es), "
        << data->materials_count << " material(s), and "
        << data->lights_count << " light(s)." << std::endl;

    uint32_t vertexOffset = 0;
    uint32_t indexOffset = 0;

    for (cgltf_size i = 0; i < data->nodes_count; ++i) {
        if (i % 50 == 0) {
            std::cout << "Parsing 3D geometry node " << i << " of " << data->nodes_count << "..." << std::endl;
        }
        cgltf_node* node = &data->nodes[i];

        float transformMat[16];
        cgltf_node_transform_world(node, transformMat);

        float det =
            transformMat[0] * (transformMat[5] * transformMat[10] - transformMat[9] * transformMat[6]) -
            transformMat[4] * (transformMat[1] * transformMat[10] - transformMat[9] * transformMat[2]) +
            transformMat[8] * (transformMat[1] * transformMat[6] - transformMat[5] * transformMat[2]);
        bool isMirrored = (det < 0.0f);

        // Extract punctual point/spot lights attached to this node
        if (node->light) {
            const cgltf_light* lgt = node->light;
            if (lgt->type == cgltf_light_type_point || lgt->type == cgltf_light_type_spot) {
                SceneLightSpawn spawn{};
                spawn.x = transformMat[12] * scale;
                spawn.y = transformMat[13] * scale;
                spawn.z = transformMat[14] * scale;

                spawn.light.type = (lgt->type == cgltf_light_type_spot) ? LightType::Spot : LightType::Point;
                spawn.light.r = lgt->color[0];
                spawn.light.g = lgt->color[1];
                spawn.light.b = lgt->color[2];

                float rawIntensity = (lgt->intensity > 0.0f) ? lgt->intensity : 60.0f;
                spawn.light.intensity = std::min(std::max(rawIntensity * 0.25f, 45.0f), 250.0f);
                spawn.light.radius = (lgt->range > 0.0f) ? std::max(lgt->range * scale, 18.0f) : 28.0f;

                // glTF lights point down local -Z
                Vector4 dirVec(-transformMat[8], -transformMat[9], -transformMat[10], 0.0f);
                if (dirVec.lengthSquared() > 1e-6f) {
                    dirVec = dirVec.normalize();
                }
                else {
                    dirVec = Vector4(0.0f, -1.0f, 0.0f, 0.0f);
                }
                spawn.light.dirX = dirVec.x;
                spawn.light.dirY = dirVec.y;
                spawn.light.dirZ = dirVec.z;

                constexpr float rad2deg = 57.295779513f;
                if (lgt->type == cgltf_light_type_spot) {
                    float innerDeg = lgt->spot_inner_cone_angle * rad2deg;
                    float outerDeg = lgt->spot_outer_cone_angle * rad2deg;
                    spawn.light.innerConeDeg = (innerDeg > 0.0f) ? innerDeg : 20.0f;
                    spawn.light.outerConeDeg = (outerDeg > spawn.light.innerConeDeg) ? outerDeg : (spawn.light.innerConeDeg + 12.0f);
                }

                std::cout << "  [Light #" << model.lights.size() << "] pos=("
                    << spawn.x << ", " << spawn.y << ", " << spawn.z << ")"
                    << " | rawI=" << lgt->intensity
                    << " -> I=" << spawn.light.intensity
                    << " | rad=" << spawn.light.radius << std::endl;

                model.lights.push_back(spawn);
            }
        }

        if (!node->mesh) continue;

        cgltf_mesh* mesh = node->mesh;

        for (cgltf_size j = 0; j < mesh->primitives_count; ++j) {
            cgltf_primitive* primitive = &mesh->primitives[j];
            if (primitive->type != cgltf_primitive_type_triangles) continue;

            cgltf_accessor* posAccessor = nullptr;
            cgltf_accessor* normAccessor = nullptr;
            cgltf_accessor* uvAccessor = nullptr;

            for (cgltf_size k = 0; k < primitive->attributes_count; ++k) {
                cgltf_attribute* attr = &primitive->attributes[k];
                if (attr->type == cgltf_attribute_type_position) posAccessor = attr->data;
                else if (attr->type == cgltf_attribute_type_normal) normAccessor = attr->data;
                else if (attr->type == cgltf_attribute_type_texcoord && attr->index == 0) uvAccessor = attr->data;
            }

            if (!posAccessor || !primitive->indices) continue;

            SubMesh subMesh{};
            subMesh.startIndex = indexOffset;
            subMesh.indexCount = static_cast<uint32_t>(primitive->indices->count);
            subMesh.textureIndex = UINT32_MAX;
            subMesh.emissiveIndex = UINT32_MAX;
            subMesh.aoIndex = UINT32_MAX;
            subMesh.normalIndex = UINT32_MAX;
            subMesh.metallicRoughnessIndex = UINT32_MAX;
            subMesh.metallicFactor = 1.0f;
            subMesh.roughnessFactor = 1.0f;
            subMesh.alphaMode = 0;
            subMesh.alphaCutoff = 0.5f;

            float matColor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

            if (primitive->material) {
                subMesh.alphaMode = static_cast<int>(primitive->material->alpha_mode);
                subMesh.alphaCutoff = primitive->material->alpha_cutoff;

                if (primitive->material->has_pbr_metallic_roughness) {
                    auto& pbr = primitive->material->pbr_metallic_roughness;

                    if (pbr.base_color_texture.texture && pbr.base_color_texture.texture->image) {
                        subMesh.textureIndex = static_cast<uint32_t>(pbr.base_color_texture.texture->image - data->images);
                    }

                    if (pbr.metallic_roughness_texture.texture && pbr.metallic_roughness_texture.texture->image) {
                        subMesh.metallicRoughnessIndex = static_cast<uint32_t>(pbr.metallic_roughness_texture.texture->image - data->images);
                        model.textures[subMesh.metallicRoughnessIndex].isLinear = true;
                    }

                    subMesh.metallicFactor = pbr.metallic_factor;
                    subMesh.roughnessFactor = pbr.roughness_factor;

                    if (primitive->material->name) {
                        if (subMesh.metallicFactor > 0.1f || subMesh.metallicRoughnessIndex != UINT32_MAX) {
                            std::cout << "[Mat] " << primitive->material->name
                                << " | mrTexIdx: " << (subMesh.metallicRoughnessIndex == UINT32_MAX ? -1 : (int)subMesh.metallicRoughnessIndex)
                                << " | metalFactor: " << subMesh.metallicFactor
                                << " | roughFactor: " << subMesh.roughnessFactor << std::endl;
                        }
                    }

                    matColor[0] = pbr.base_color_factor[0];
                    matColor[1] = pbr.base_color_factor[1];
                    matColor[2] = pbr.base_color_factor[2];
                    matColor[3] = pbr.base_color_factor[3];
                }

                if (primitive->material->emissive_texture.texture && primitive->material->emissive_texture.texture->image) {
                    subMesh.emissiveIndex = static_cast<uint32_t>(primitive->material->emissive_texture.texture->image - data->images);
                }

                if (primitive->material->occlusion_texture.texture && primitive->material->occlusion_texture.texture->image) {
                    subMesh.aoIndex = static_cast<uint32_t>(primitive->material->occlusion_texture.texture->image - data->images);
                    model.textures[subMesh.aoIndex].isLinear = true;
                }

                if (primitive->material->normal_texture.texture && primitive->material->normal_texture.texture->image) {
                    subMesh.normalIndex = static_cast<uint32_t>(primitive->material->normal_texture.texture->image - data->images);
                    model.textures[subMesh.normalIndex].isLinear = true;
                }

                if (primitive->material->name && isFoliageMaterialName(primitive->material->name)) {
                    int rawTexIdx = (subMesh.textureIndex == UINT32_MAX) ? -1 : static_cast<int>(subMesh.textureIndex);
                    int w = 0, h = 0;
                    bool hasPixels = false;
                    std::string imgName = "<none>";

                    if (rawTexIdx >= 0 && static_cast<size_t>(rawTexIdx) < model.textures.size()) {
                        w = model.textures[rawTexIdx].width;
                        h = model.textures[rawTexIdx].height;
                        hasPixels = (model.textures[rawTexIdx].pixels != nullptr);
                    }
                    if (rawTexIdx >= 0 && static_cast<cgltf_size>(rawTexIdx) < data->images_count && data->images[rawTexIdx].name) {
                        imgName = data->images[rawTexIdx].name;
                    }

                    std::cout << "[LEAF DEBUG] Mat: " << primitive->material->name
                        << " | rawTexIdx: " << rawTexIdx
                        << " | imgName: " << imgName
                        << " | size: " << w << "x" << h
                        << " | hasPixels: " << hasPixels
                        << " | alphaMode: " << primitive->material->alpha_mode
                        << " | alphaCutoff: " << primitive->material->alpha_cutoff
                        << " | roughFactor: " << subMesh.roughnessFactor << std::endl;
                }
            }

            // Extract and bake vertices
            for (cgltf_size v = 0; v < posAccessor->count; ++v) {
                Vertex vertex{};

                float pos[3] = { 0, 0, 0 };
                cgltf_accessor_read_float(posAccessor, v, pos, 3);

                float worldX = transformMat[0] * pos[0] + transformMat[4] * pos[1] + transformMat[8] * pos[2] + transformMat[12];
                float worldY = transformMat[1] * pos[0] + transformMat[5] * pos[1] + transformMat[9] * pos[2] + transformMat[13];
                float worldZ = transformMat[2] * pos[0] + transformMat[6] * pos[1] + transformMat[10] * pos[2] + transformMat[14];

                vertex.pos = { worldX * scale, worldY * scale, worldZ * scale, 1.0f };

                subMesh.bounds.minBounds.x = std::min(subMesh.bounds.minBounds.x, vertex.pos.x);
                subMesh.bounds.minBounds.y = std::min(subMesh.bounds.minBounds.y, vertex.pos.y);
                subMesh.bounds.minBounds.z = std::min(subMesh.bounds.minBounds.z, vertex.pos.z);

                subMesh.bounds.maxBounds.x = std::max(subMesh.bounds.maxBounds.x, vertex.pos.x);
                subMesh.bounds.maxBounds.y = std::max(subMesh.bounds.maxBounds.y, vertex.pos.y);
                subMesh.bounds.maxBounds.z = std::max(subMesh.bounds.maxBounds.z, vertex.pos.z);

                if (normAccessor) {
                    float norm[3] = { 0, 0, 0 };
                    cgltf_accessor_read_float(normAccessor, v, norm, 3);

                    float normX = transformMat[0] * norm[0] + transformMat[4] * norm[1] + transformMat[8] * norm[2];
                    float normY = transformMat[1] * norm[0] + transformMat[5] * norm[1] + transformMat[9] * norm[2];
                    float normZ = transformMat[2] * norm[0] + transformMat[6] * norm[1] + transformMat[10] * norm[2];

                    vertex.normal = { normX, normY, normZ, 0.0f };
                }
                else {
                    vertex.normal = { 0.0f, 1.0f, 0.0f, 0.0f };
                }

                if (uvAccessor) {
                    float uv[2] = { 0, 0 };
                    cgltf_accessor_read_float(uvAccessor, v, uv, 2);
                    vertex.texCoord = { uv[0], uv[1] };
                }
                else {
                    vertex.texCoord = { 0.0f, 0.0f };
                }

                vertex.color = { matColor[0], matColor[1], matColor[2], matColor[3] };
                model.vertices.push_back(vertex);
            }

            // Extract Indices
            for (cgltf_size idx = 0; idx + 2 < primitive->indices->count; idx += 3) {
                uint32_t i0 = cgltf_accessor_read_index(primitive->indices, idx) + vertexOffset;
                uint32_t i1 = cgltf_accessor_read_index(primitive->indices, idx + 1) + vertexOffset;
                uint32_t i2 = cgltf_accessor_read_index(primitive->indices, idx + 2) + vertexOffset;

                if (isMirrored) {
                    std::swap(i1, i2);
                }

                model.indices.push_back(i0);
                model.indices.push_back(i1);
                model.indices.push_back(i2);
            }

            model.subMeshes.push_back(subMesh);

            vertexOffset += static_cast<uint32_t>(posAccessor->count);
            indexOffset += static_cast<uint32_t>(primitive->indices->count);
        }
    }

    std::cout << "--- All glTF Materials (" << data->materials_count << ") ---" << std::endl;
    for (cgltf_size m = 0; m < data->materials_count; ++m) {
        const cgltf_material& mat = data->materials[m];
        int baseTexIdx = -1;
        if (mat.has_pbr_metallic_roughness &&
            mat.pbr_metallic_roughness.base_color_texture.texture &&
            mat.pbr_metallic_roughness.base_color_texture.texture->image) {
            baseTexIdx = static_cast<int>(mat.pbr_metallic_roughness.base_color_texture.texture->image - data->images);
        }
        std::cout << "  [" << m << "] " << (mat.name ? mat.name : "<unnamed>")
            << " | baseTexIdx: " << baseTexIdx
            << " | alphaMode: " << mat.alpha_mode
            << " | alphaCutoff: " << mat.alpha_cutoff << std::endl;
    }

    cgltf_free(data);
    return model;
}