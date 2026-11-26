#version 450

layout(location = 0) in vec3 fragWorldPos;

layout(push_constant) uniform PointShadowPush {
    mat4 lightViewProj;
    vec4 lightPosAndRadius; // xyz = world pos, w = radius
} push;

void main() {
    float lightDist = length(fragWorldPos - push.lightPosAndRadius.xyz);
    gl_FragDepth = clamp(lightDist / max(push.lightPosAndRadius.w, 0.001), 0.0, 1.0);
}
