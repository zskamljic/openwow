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
    int groupFlags = pc.params.w;
    if (blendMode == 1 && tex.a < 0.878) discard; // alpha key: reference 224/255

    vec3 color = tex.rgb;
    if ((materialFlags & 0x1) == 0) { // lit
        // Baked lighting only where the group has vertex colours (MOGP 0x4) and is neither
        // exterior (0x8) nor exterior-lit (0x40); the client tests the same 0x48 mask to pick
        // interior lighting (orig 0x793D20). Groups like Stormwind's (interior | exterior-lit, no
        // MOCV) use the zone light; Stormwind's exterior canal group 283 has an all-black MOCV.
        bool baked = (groupFlags & 0x4) != 0 && (groupFlags & 0x48) == 0;
        color *= baked ? vColor.rgb * 2.0 : sceneLight(normalize(vNormal));
    }
    outColor = vec4(applyFog(color, vDistance), blendMode >= 2 ? tex.a : 1.0);
}
