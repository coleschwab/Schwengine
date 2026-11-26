#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Vertex.h"
#include "Vector4.h"
#include "../ecs/components.h"

struct AABB {
    Vector4 minBounds{ 1e30f,  1e30f,  1e30f, 1.0f };
    Vector4 maxBounds{ -1e30f, -1e30f, -1e30f, 1.0f };
};

struct SubMesh {
    uint32_t startIndex = 0;
    uint32_t indexCount = 0;
    uint32_t textureIndex = UINT32_MAX;
    uint32_t emissiveIndex = UINT32_MAX;
    uint32_t aoIndex = UINT32_MAX;
    uint32_t normalIndex = UINT32_MAX;
    uint32_t metallicRoughnessIndex = UINT32_MAX;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    int alphaMode = 0;       // 0 = OPAQUE, 1 = MASK, 2 = BLEND (cgltf_alpha_mode)
    float alphaCutoff = 0.5f;
    AABB bounds;
};

struct TextureData {
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    int channels = 0;
    bool isLinear = false;
};

struct SceneLightSpawn {
    uint32_t meshID = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    LocalLightComponent light;
};

struct ModelData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SubMesh> subMeshes;
    std::vector<TextureData> textures;
    std::vector<SceneLightSpawn> lights;
};

ModelData loadModel(const std::string& filepath, float scale = 1.0f);