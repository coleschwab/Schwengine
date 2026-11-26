#version 450
#extension GL_EXT_nonuniform_qualifier : enable

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) in vec3 fragPos;

layout(binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 projection;
    vec4 cameraPos;
    mat4 lightSpaceMatrix;
} ubo;

layout(binding = 1) uniform sampler2D texSamplers[1024];

struct LocalLight {
    vec4 positionAndType;      // xyz = world pos, w = 0.0: point, 1.0: spot
    vec4 colorAndIntensity;    // rgb = color, a = intensity
    vec4 directionAndInnerCone; // xyz = spot dir (light -> scene), w = cos(innerAngle)
    vec4 params;               // x = radius, y = cos(outerAngle), zw = reserved
};

layout(std140, set = 0, binding = 2) uniform LightBufferObject {
    LocalLight lights[100];
    int activeLightCount;
    int _pad0;
    int _pad1;
    int _pad2;
} lightUBO;

layout(push_constant) uniform PushConstants {
    mat4 model;
    uint textureIndex;
    uint emissiveIndex;
    uint aoIndex;
    uint normalIndex;
    uint metallicRoughnessIndex;
    float metallicFactor;
    float roughnessFactor;
    uint alphaMode;    // 0 = OPAQUE, 1 = MASK, 2 = BLEND
    float alphaCutoff;
} push;

layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 4) uniform samplerCube irradianceMap;
layout(set = 0, binding = 5) uniform samplerCube prefilterMap;
layout(set = 0, binding = 6) uniform sampler2D   brdfLUT;
layout(set = 0, binding = 7) uniform sampler2DShadow shadowMap;
layout(set = 0, binding = 8) uniform samplerCubeArray pointShadowMaps;

const float PI = 3.14159265359;

float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a  = roughness * roughness;
    float a2 = a * a;
    float NdotH  = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom  = (NdotH2 * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 0.0000001);
}

float geometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 0.0000001);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 acesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 evalCookTorrance(vec3 N, vec3 V, vec3 L, vec3 albedo, vec3 F0, float metallic, float roughness, vec3 radiance) {
    float NdotL = abs(dot(N, L));
    float NdotV = max(dot(N, V), 0.0);
    if (NdotL <= 0.0 || NdotV <= 0.0) return vec3(0.0);

    vec3 H = normalize(V + L);
    float NDF = distributionGGX(N, H, roughness);
    float G   = geometrySmith(N, V, L, roughness);
    vec3  F   = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 numerator    = NDF * G * F;
    float denominator = 4.0 * NdotV * NdotL + 0.0001;
    vec3 specular     = numerator / denominator;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);

    return (kD * albedo / PI + specular) * radiance * NdotL;
}

float calcDirectionalShadowPCF(vec3 worldPos, vec3 N, vec3 L) {
    vec4 lightClip = ubo.lightSpaceMatrix * vec4(worldPos, 1.0);
    if (lightClip.w <= 0.0001) return 1.0;

    vec3 projCoords = lightClip.xyz / lightClip.w;
    vec2 shadowUV = projCoords.xy * 0.5 + 0.5;

    if (shadowUV.x < 0.0 || shadowUV.x > 1.0 || shadowUV.y < 0.0 || shadowUV.y > 1.0 ||
        projCoords.z < 0.0 || projCoords.z > 1.0) {
        return 1.0;
    }

    float NdotL = max(dot(N, L), 0.0);
    float bias = max(0.004 * (1.0 - NdotL), 0.0008);
    float currentDepth = projCoords.z - bias;

    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
    const vec2 kernel[16] = vec2[](
        vec2(-1.5, -1.5), vec2(-0.5, -1.5), vec2( 0.5, -1.5), vec2( 1.5, -1.5),
        vec2(-1.5, -0.5), vec2(-0.5, -0.5), vec2( 0.5, -0.5), vec2( 1.5, -0.5),
        vec2(-1.5,  0.5), vec2(-0.5,  0.5), vec2( 0.5,  0.5), vec2( 1.5,  0.5),
        vec2(-1.5,  1.5), vec2(-0.5,  1.5), vec2( 0.5,  1.5), vec2( 1.5,  1.5)
    );

    float shadowSum = 0.0;
    for (int i = 0; i < 16; ++i) {
        shadowSum += texture(shadowMap, vec3(shadowUV + kernel[i] * texelSize * 1.25, currentDepth));
    }

    float rawShadow = shadowSum / 16.0;
    return mix(0.18, 1.0, rawShadow);
}

float calcPointShadow(vec3 worldPos, vec3 lightPos, float radius, float shadowSlot) {
    if (shadowSlot < 0.0) return 1.0;

    vec3 fragToLight = worldPos - lightPos;
    float currentDist = length(fragToLight);
    float currentDepth = currentDist / max(radius, 0.001);
    if (currentDepth >= 1.0) return 1.0;

    float bias = 0.006;
    float diskRadius = 0.015;
    const vec3 offsets[12] = vec3[](
        vec3( 1,  1,  0), vec3( 1, -1,  0), vec3(-1, -1,  0), vec3(-1,  1,  0),
        vec3( 1,  0,  1), vec3( 1,  0, -1), vec3(-1,  0, -1), vec3(-1,  0,  1),
        vec3( 0,  1,  1), vec3( 0,  1, -1), vec3( 0, -1, -1), vec3( 0, -1,  1)
    );

    float lit = 0.0;
    for (int i = 0; i < 12; ++i) {
        vec3 sampleDir = normalize(fragToLight) + offsets[i] * diskRadius;
        float closestDepth = texture(pointShadowMaps, vec4(sampleDir, shadowSlot)).r;
        lit += (currentDepth - bias <= closestDepth) ? 1.0 : 0.0;
    }
    return mix(0.25, 1.0, lit / 12.0);
}

vec3 calcLocalLights(vec3 worldPos, vec3 N, vec3 V, vec3 albedo, vec3 F0, float metallic, float roughness) {
    vec3 totalLocal = vec3(0.0);
    int count = min(lightUBO.activeLightCount, 100);

    for (int i = 0; i < count; ++i) {
        LocalLight lgt = lightUBO.lights[i];
        vec3 toLight = lgt.positionAndType.xyz - worldPos;
        float dist = length(toLight);
        float radius = max(lgt.params.x, 0.001);

        if (dist >= radius) continue;

        vec3 L = toLight / max(dist, 0.0001);

        float attenRaw = 1.0 / (dist * dist + 1.5);
        float window = clamp(1.0 - pow(dist / radius, 3.0), 0.0, 1.0);
        float attenuation = attenRaw * (window * window);

        float spotFactor = 1.0;
        if (lgt.positionAndType.w >= 0.5) {
            vec3 spotDir = normalize(lgt.directionAndInnerCone.xyz);
            float cosTheta = dot(-L, spotDir);
            float cosInner = lgt.directionAndInnerCone.w;
            float cosOuter = lgt.params.y;
            spotFactor = smoothstep(cosOuter, cosInner, cosTheta);
        }

        float pointShadow = calcPointShadow(worldPos, lgt.positionAndType.xyz, radius, lgt.params.z);
        vec3 radiance = lgt.colorAndIntensity.rgb * lgt.colorAndIntensity.a * attenuation * spotFactor * pointShadow;
        totalLocal += evalCookTorrance(N, V, L, albedo, F0, metallic, roughness, radiance);
    }

    return totalLocal;
}

void main() {
    uint texIdx   = push.textureIndex >= 1024 ? 0 : push.textureIndex;
    uint emissIdx = push.emissiveIndex >= 1024 ? 0 : push.emissiveIndex;
    uint aoIdx    = push.aoIndex >= 1024 ? 0 : push.aoIndex;
    uint normIdx  = push.normalIndex >= 1024 ? 0 : push.normalIndex;
    uint mrIdx    = push.metallicRoughnessIndex >= 1024 ? 0 : push.metallicRoughnessIndex;

    vec4 baseColor = texture(texSamplers[nonuniformEXT(texIdx)], fragTexCoord);
    if (texIdx == 0) baseColor *= fragColor;

    float finalAlpha = baseColor.a;
    if (push.alphaMode == 1u) {
        float cutoff = push.alphaCutoff > 0.0 ? push.alphaCutoff : 0.5;
        if (baseColor.a < cutoff) discard;
    } else if (push.alphaMode == 2u) {
        float edgeSoft = smoothstep(0.05, 0.35, baseColor.a);
        finalAlpha = baseColor.a * edgeSoft;
        if (finalAlpha <= 0.005) discard;
    }

    vec3 albedo = baseColor.rgb;

    float metallic  = push.metallicFactor;
    float roughness = push.roughnessFactor;
    if (mrIdx != 0) {
        vec4 mrSample = texture(texSamplers[nonuniformEXT(mrIdx)], fragTexCoord);
        roughness *= mrSample.g;
        metallic  *= mrSample.b;
    }
    roughness = clamp(roughness, 0.04, 1.0);
    metallic  = clamp(metallic,  0.0,  1.0);

    float ao = 1.0;
    if (aoIdx != 0) {
        ao = texture(texSamplers[nonuniformEXT(aoIdx)], fragTexCoord).r;
    }

    vec3 N = normalize(fragNormal);
    if (!gl_FrontFacing) N = -N;

    if (normIdx != 0) {
        vec2 nmXY = texture(texSamplers[nonuniformEXT(normIdx)], fragTexCoord).rg * 2.0 - 1.0;
        vec3 mapNormal = vec3(nmXY, sqrt(max(0.0, 1.0 - dot(nmXY, nmXY))));
        vec3 dp1  = dFdx(fragPos);
        vec3 dp2  = dFdy(fragPos);
        vec2 duv1 = dFdx(fragTexCoord);
        vec2 duv2 = dFdy(fragTexCoord);

        vec3 dp2perp = cross(dp2, N);
        vec3 dp1perp = cross(N, dp1);
        vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
        vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;

        float maxLenSq = max(dot(T, T), dot(B, B));
        if (maxLenSq > 1e-8) {
            float invmax = inversesqrt(maxLenSq);
            vec3 mappedN = mat3(T * invmax, B * invmax, N) * mapNormal;
            if (dot(mappedN, mappedN) > 1e-8) {
                N = normalize(mappedN);
            }
        }
    }

    vec3 emission = vec3(0.0);
    if (emissIdx != 0) {
        emission = texture(texSamplers[nonuniformEXT(emissIdx)], fragTexCoord).rgb * 2.5;
    }

    vec3 V = normalize(ubo.cameraPos.xyz - fragPos);
    vec3 L = normalize(vec3(0.15, 1.0, 0.10));
    vec3 radiance = vec3(6.0, 5.6, 5.0); // Stronger sun for real shadow contrast
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    float shadow = calcDirectionalShadowPCF(fragPos, N, L);
    vec3 Lo = evalCookTorrance(N, V, L, albedo, F0, metallic, roughness, radiance * shadow);
    Lo += calcLocalLights(fragPos, N, V, albedo, F0, metallic, roughness) * 0.25; // Dial back until point shadows are added

    vec3  R     = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.0);

    vec3 F_ibl  = fresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kS_ibl = F_ibl;
    vec3 kD_ibl = (1.0 - kS_ibl) * (1.0 - metallic);

    vec3 irradiance = texture(irradianceMap, N).rgb;
    vec3 diffuseIBL = irradiance * albedo;

    const float MAX_REFLECTION_LOD = 4.0;
    vec3 prefilteredColor = textureLod(prefilterMap, R, roughness * MAX_REFLECTION_LOD).rgb;
    vec2 brdf             = texture(brdfLUT, vec2(NdotV, roughness)).rg;
    vec3 specularIBL      = prefilteredColor * (F_ibl * brdf.x + brdf.y);

    vec3 ambient = (kD_ibl * diffuseIBL + specularIBL) * ao * 0.25; // Keep shadowed areas dark enough for contrast
    vec3 color   = acesToneMap(ambient + Lo + emission);

    outColor = vec4(color, finalAlpha);
    }