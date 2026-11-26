#pragma once
#include "Types.h"
#include "../../math/Matrix4x4.h"
#include "../../math/Vector4.h"

// 1. Spatial Data (Local space only)
struct TransformComponent {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float yaw = 0.0f;
    float scale = 1.0f;

    // The absolute final matrix the renderer uses
    Matrix4x4 worldMatrix = Matrix4x4::Identity();

    Matrix4x4 getLocalMatrix() const {
        return Matrix4x4::Translation(x, y, z) * Matrix4x4::RotationY(yaw) * Matrix4x4::Scale(scale);
    }
};

// 2. Hierarchy Data (The Scene Graph)
struct HierarchyComponent {
    Entity parent = MAX_ENTITIES;
    Entity firstChild = MAX_ENTITIES;
    Entity nextSibling = MAX_ENTITIES;
    Entity prevSibling = MAX_ENTITIES;
};

// 3. Visual Data
struct MeshComponent {
    uint32_t meshID = 0;
    bool isVisible = true;
};

// 4. Local Point & Spot Lights
enum class LightType : uint32_t {
    Point = 0,
    Spot = 1
};

struct LocalLightComponent {
    LightType type = LightType::Point;
    float r = 1.0f, g = 0.85f, b = 0.65f;
    float intensity = 15.0f;
    float radius = 20.0f;
    // Spot-specific parameters (in degrees; converted to cosines when uploading)
    float dirX = 0.0f, dirY = -1.0f, dirZ = 0.0f;
    float innerConeDeg = 25.0f;
    float outerConeDeg = 38.0f;
};

struct LocalLightGPU {
    // xyz = world position, w = 0.0f (point) or 1.0f (spot)
    Vector4 positionAndType;
    // rgb = color, a = intensity
    Vector4 colorAndIntensity;
    // xyz = normalized spot direction (light -> scene), w = cos(innerCone)
    Vector4 directionAndInnerCone;
    // x = radius, y = cos(outerCone), zw = reserved
    Vector4 params;
};

struct LightBufferObject {
    LocalLightGPU lights[100];
    int activeLightCount = 0;
    int _pad0 = 0;
    int _pad1 = 0;
    int _pad2 = 0;
};