#version 450
#extension GL_GOOGLE_include_directive : require
// Up to four texture layers per chunk, blended in order with the chunk's alpha maps
// (equivalent to the original's multi-pass blending), lit by sun + ambient, darkened by
// the baked MCSH shadow, then fogged. Textures repeat 8 times across a chunk.
#include "scene.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vDistance;

layout(set = 2, binding = 0) uniform sampler2DArray alphaMaps;

layout(push_constant) uniform Push {
    vec4 offsetAndLayer;
    ivec4 textures;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 tileUv = vUv * 8.0;
    vec4 a = texture(alphaMaps, vec3(vUv, pc.offsetAndLayer.w));
    vec3 color = texture(textures[pc.textures.x], tileUv).rgb;
    if (pc.textures.y >= 0) color = mix(color, texture(textures[pc.textures.y], tileUv).rgb, a.r);
    if (pc.textures.z >= 0) color = mix(color, texture(textures[pc.textures.z], tileUv).rgb, a.g);
    if (pc.textures.w >= 0) color = mix(color, texture(textures[pc.textures.w], tileUv).rgb, a.b);

    // MCSH shadow removes the direct term (the original darkens shadowed texels to ambient).
    vec3 n = normalize(vNormal);
    float direct = max(dot(n, scene.sunDirection.xyz), 0.0) * (1.0 - a.a);
    color *= scene.ambientColor.rgb + scene.directColor.rgb * direct;
    outColor = vec4(applyFog(color, vDistance), 1.0);
}
