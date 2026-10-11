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
    // Layer blending as the original computes it (0x007B8B80): a weighted sum where the base
    // layer gets what the other layers leave, 1 - (a1 + a2 + a3).
    vec2 tileUv = vUv * 8.0;
    vec4 a = texture(alphaMaps, vec3(vUv, pc.offsetAndLayer.w));
    vec3 color = vec3(0.0);
    float baseWeight = 1.0;
    if (pc.textures.y >= 0) { color += texture(textures[pc.textures.y], tileUv).rgb * a.r; baseWeight -= a.r; }
    if (pc.textures.z >= 0) { color += texture(textures[pc.textures.z], tileUv).rgb * a.g; baseWeight -= a.g; }
    if (pc.textures.w >= 0) { color += texture(textures[pc.textures.w], tileUv).rgb * a.b; baseWeight -= a.b; }
    color += texture(textures[pc.textures.x], tileUv).rgb * max(baseWeight, 0.0);

    // Lighting is clamped to 1 like D3D9 fixed-function vertex lighting; MCSH-shadowed texels
    // are scaled by 0xB2/256 (0x007B8B80).
    color *= sceneLight(normalize(vNormal));
    color *= mix(1.0, 178.0 / 256.0, a.a);
    outColor = vec4(applyFog(color, vDistance), 1.0);
}
