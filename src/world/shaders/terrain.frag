#version 450
#extension GL_GOOGLE_include_directive : require
// Up to four texture layers per chunk, each lerped over the ones below it by its alpha map
// (as the original's terrain pixel shader does), lit by sun + ambient, scaled by the MCCV vertex
// colour where the chunk has one, darkened by the baked MCSH shadow, highlighted by the specular
// term, then fogged. Textures repeat 8 times across a chunk.
#include "scene.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vDistance;
layout(location = 3) in vec4 vColor;
layout(location = 4) in vec3 vSpecular;

layout(set = 2, binding = 0) uniform sampler2DArray alphaMaps;

layout(push_constant) uniform Push {
    vec4 offsetAndLayer;
    ivec4 textures;
    float vertexColors; // 1 = the chunk has MCCV (see below)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    // Layer blending as the original's terrain pixel shader does it (Shaders\Pixel\arbfp1\Terrain3.bls,
    // the four-layer program): each layer is lerped over what the layers below it left,
    //   c = mix(mix(mix(t0, t1, a1), t2, a2), t3, a3)
    // Not a weighted sum: neighbouring chunks often list the same textures in a different slot
    // order with alpha values that only line up under this rule (the Northshire road, T-0045).
    //
    // The specular mask is those same textures' alpha blended by the same weights, so the four
    // layers are sampled once and both channels are accumulated together.
    vec2 tileUv = vUv * 8.0;
    vec4 a = texture(alphaMaps, vec3(vUv, pc.offsetAndLayer.w));
    vec4 t = texture(textures[pc.textures.x], tileUv);
    vec3 color = t.rgb;
    float specularMask = t.a;
    if (pc.textures.y >= 0) {
        t = texture(textures[pc.textures.y], tileUv);
        color = mix(color, t.rgb, a.r);
        specularMask = mix(specularMask, t.a, a.r);
    }
    if (pc.textures.z >= 0) {
        t = texture(textures[pc.textures.z], tileUv);
        color = mix(color, t.rgb, a.g);
        specularMask = mix(specularMask, t.a, a.g);
    }
    if (pc.textures.w >= 0) {
        t = texture(textures[pc.textures.w], tileUv);
        color = mix(color, t.rgb, a.b);
        specularMask = mix(specularMask, t.a, a.b);
    }

    // Lighting is clamped to 1 like D3D9 fixed-function vertex lighting; MCSH-shadowed texels
    // are scaled by 0xB2/256 (0x007B88D0 bakes the same factor into the client's alpha texture).
    vec3 lit = sceneLight(normalize(vNormal));
    // MCCV: the original ships two terrain vertex-program variants, one multiplying the lit colour by
    // the vertex colour, the other by exactly 0.5, and the pixel shader doubles the result. Chunks
    // without MCCV take the second one, so they stay exactly 1.0 - interpolating a 0x7F "neutral"
    // would darken every tile by 0.4% (T-0106).
    if (pc.vertexColors > 0.5) lit *= vColor.rgb * 2.0;
    color *= lit;
    color *= mix(1.0, 178.0 / 256.0, a.a);

    // Specular, as the original's pixel program adds it:
    //   out = primary * blendedRGB * shadow * 2 + shadowMask * blendedTexAlpha * secondary
    // The mask is the raw 0/1 MCSH bit (a.a), not the softened shadow the diffuse term uses, and the
    // term is zeroed with the rest of the uniform when the specular CVar is off. The highlight also
    // comes back through fog, like every other colour term.
    color += a.a * specularMask * vSpecular;

    outColor = vec4(applyFog(color, vDistance), 1.0);
}
