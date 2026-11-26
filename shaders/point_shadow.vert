#version 450

layout(location = 0) in vec4 inPosition;

layout(push_constant) uniform PointShadowPush {
    mat4 lightViewProj;
    vec4 lightPosAndRadius; // xyz = world pos, w = radius
} push;

struct InstanceData {
    mat4 model;
    uint textureIndex;
    float pad1, pad2, pad3;
};

layout(std140, set = 0, binding = 3) readonly buffer InstanceBuffer {
    InstanceData instances[];
} instanceData;

layout(location = 0) out vec3 fragWorldPos;

void main() {
    mat4 currentModel = instanceData.instances[gl_InstanceIndex].model;
    vec4 worldPos = currentModel * vec4(inPosition.xyz, 1.0);
    fragWorldPos = worldPos.xyz;
    gl_Position = push.lightViewProj * worldPos;
}