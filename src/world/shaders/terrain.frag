#version 450
#extension GL_GOOGLE_include_directive : require
// Up to four texture layers per chunk, each lerped over the ones below it by its alpha map
// (as the original's terrain pixel shader does), lit by sun + ambient, darkened by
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
    // Layer blending as the original's terrain pixel shader does it (Shaders\Pixel\arbfp1\Terrain3.bls,
    // the four-layer program): each layer is lerped over what the layers below it left,
    //   c = mix(mix(mix(t0, t1, a1), t2, a2), t3, a3)
    // Not a weighted sum: neighbouring chunks often list the same textures in a different slot
    // order with alpha values that only line up under this rule (the Northshire road, T-0045).
    vec2 tileUv = vUv * 8.0;
    vec4 a = texture(alphaMaps, vec3(vUv, pc.offsetAndLayer.w));
    vec3 color = texture(textures[pc.textures.x], tileUv).rgb;
    if (pc.textures.y >= 0) color = mix(color, texture(textures[pc.textures.y], tileUv).rgb, a.r);
    if (pc.textures.z >= 0) color = mix(color, texture(textures[pc.textures.z], tileUv).rgb, a.g);
    if (pc.textures.w >= 0) color = mix(color, texture(textures[pc.textures.w], tileUv).rgb, a.b);

    // Lighting is clamped to 1 like D3D9 fixed-function vertex lighting; MCSH-shadowed texels
    // are scaled by 0xB2/256 (0x007B88D0 bakes the same factor into the client's alpha texture).
    color *= sceneLight(normalize(vNormal));
    color *= mix(1.0, 178.0 / 256.0, a.a);
    outColor = vec4(applyFog(color, vDistance), 1.0);
}
