#version 450
#extension GL_GOOGLE_include_directive : require
// WMO batches. Approximation of the original's fixed-function lighting (TODO: verify against
// captures): groups with baked vertex colours (MOCV, not exterior-lit) use them, others the
// zone light like terrain; unlit materials (flag 0x1) show the texture as is.
// Blend mode 1 = alpha key (alpha test), 2+ = alpha blended (separate pipeline).
#include "scene.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in vec4 vColor;
layout(location = 3) in float vDistance;

layout(push_constant) uniform Push {
    mat4 model;
    ivec4 params;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    int blendMode = pc.params.y;
    int materialFlags = pc.params.z;
    bool bakedLighting = pc.params.w != 0;
    if (blendMode == 1 && tex.a < 0.878) discard; // alpha key: reference 224/255

    vec3 color = tex.rgb;
    if ((materialFlags & 0x1) == 0) { // lit
        // Baked lighting only where the group has vertex colours and is neither exterior nor
        // exterior-lit; the client tests the same mask to pick interior lighting (orig 0x793D20).
        // Groups like Stormwind's (interior | exterior-lit, no
        // MOCV) use the zone light; Stormwind's exterior canal group 283 has an all-black MOCV.
        // The client halves/fixes MOCV at load (wowdev's FixColorVertexAlpha) and its batch shaders
        // scale that back up, so the unfixed MOCV we upload is used as stored: no extra x2.
        // The x2 in CMapObjGroup_ColorAt (0x007C7FE0) is for entity link colours, not batches.
        color *= bakedLighting ? vColor.rgb : sceneLight(normalize(vNormal));
    }
    outColor = vec4(applyFog(color, vDistance), blendMode >= 2 ? tex.a : 1.0);
}
