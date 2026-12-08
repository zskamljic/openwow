#version 450
#extension GL_GOOGLE_include_directive : require
// M2 doodads: one texture layer times the batch colour (colour/transparency tracks), sun + ambient
// lighting (approximation of the original's M2 lighting; TODO: verify against captures), alpha key
// for blend mode 1.
#include "scene.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vDistance;
layout(location = 3) in vec3 vViewPosition;
layout(location = 4) in vec2 vUv1;

layout(push_constant) uniform Push {
    mat4 model;
    ivec4 params; // x/y carry the packed slots and combiner (see m2.cpp's PushConstants)
    vec4 color;
    vec4 uvRow0;
    vec4 uvRow1;
} pc;

layout(location = 0) out vec4 outColor;

// The frame's bone matrices (m2.vert); a matrix there may hold an instance's own light instead (mapLight).
layout(set = 2, binding = 0, std430) readonly buffer Bones {
    mat4 bones[];
};

// A game object standing in an interior WMO group (M2Renderer::setUnitMapLight, World::linkMapEntity): the light
// written as one matrix, columns towards / direct / ambient, the same shading as the scene's.
vec3 mapLight(vec3 n, uint record) {
    mat4 light = bones[record];
    return min(light[2].rgb + light[1].rgb * max(dot(n, light[0].xyz), 0.0), vec3(1.0));
}

// The ghost tint of a spirit at the graveyard (M2Renderer::setUnitGhost).
const vec3 kGhostTint = vec3(0.42, 0.52, 0.72);
const float kGhostAlpha = 0.42;

void main() {
    const int texture0 = int(uint(pc.params.x) & 0xffffu);
    const int texture1 = int((uint(pc.params.x) >> 16) & 0xffffu);
    const int combiner = int((uint(pc.params.y) >> 16) & 0xffffu);
    const int blendMode = pc.params.y & 0xffff;
    const int flags = pc.params.z;
    vec4 tex = texture(textures[texture0], vUv);
    if (blendMode == 1 && tex.a < 0.878) discard; // alpha key: reference 224/255

    vec3 color = tex.rgb * pc.color.rgb;
    // Two-texture BLS programs sample uv0/uv1. Their exact per-pair multiplication and alpha factors are below;
    // only evidenced pairs with an untransformed second layer are selected (docs/re/m2-combiners.md, T-0552).
    float alpha = blendMode >= 2 ? tex.a * pc.color.a : ((flags & 0x8000) != 0 ? pc.color.a : 1.0);
    if (combiner >= 1 && combiner <= 5 && texture1 != 0xffff) {
        const vec4 tex1 = texture(textures[texture1], vUv1);
        float factor = 1.0;
        if (combiner == 1 || combiner == 3) factor = 2.0;
        if (combiner == 4) factor = 4.0;
        color = tex.rgb * tex1.rgb * pc.color.rgb * factor;
        alpha = combiner == 5 ? tex.a * pc.color.a : tex1.a * pc.color.a;
        if (combiner != 3 && combiner != 5) alpha *= tex.a;
        alpha *= factor;
    }
    if ((flags & 0x1) == 0) { // lit
        // two-sided materials: light back faces with the flipped normal
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing && (flags & 0x4) != 0) n = -n;
        // Bits 16 and up: 1 + the matrix of the instance's own interior light (M2Renderer::setUnitMapLight), which
        // replaces the other lights as the client's 0x007C1730 does. 0x2000/0x4000: unit light 0/1
        // (M2Renderer::setUnitOwnLight). The scene's point lights belong to the background M2, so they join only
        // its sceneLight path, not a unit's own set.
        const uint mapRecord = uint(flags) >> 16;
        vec3 lit;
        if (mapRecord != 0u) {
            lit = mapLight(n, mapRecord - 1u);
        } else if ((flags & 0x2000) != 0) {
            lit = unitLight(n, 0);
        } else if ((flags & 0x4000) != 0) {
            lit = unitLight(n, 1);
        } else {
            lit = min(sceneLight(n) + pointLights(n, vViewPosition), vec3(1.0));
        }
        color *= lit;
    }
    if ((flags & 0x2) == 0) color = applyFog(color, vDistance); // 0x2 = unfogged
    if ((flags & 0x1000) != 0) {
        // A spirit at the graveyard (see M2Renderer::setUnitGhost): the character's own model, drawn
        // in the client's ghost blue and translucent, in the alpha pass whatever its material says.
        outColor = vec4(mix(color, kGhostTint, 0.75) * (0.5 + 0.5 * tex.a), kGhostAlpha);
        return;
    }
    // 0x8000: a translucent unit (M2Renderer::setUnitTint): its opaque batches blend by the tint's alpha too.
    outColor = vec4(color, alpha);
}
