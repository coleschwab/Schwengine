#version 450

layout(location = 0) in vec4 inPosition;

layout(push_constant) uniform ShadowPush {
    mat4 lightSpaceMatrix;
} push;

struct InstanceData {
    mat4 model;
    uint textureIndex;
    float pad1, pad2, pad3;
};

layout(std140, set = 0, binding = 3) readonly buffer InstanceBuffer {
    InstanceData instances[];
} instanceData;

void main() {
    mat4 currentModel = instanceData.instances[gl_InstanceIndex].model;
    gl_Position = push.lightSpaceMatrix * currentModel * vec4(inPosition.xyz, 1.0);
}