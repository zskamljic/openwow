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

layout(push_constant) uniform Push {
    mat4 model;
    ivec4 params;
    vec4 color;
    vec4 uvRow0;
    vec4 uvRow1;
} pc;

layout(location = 0) out vec4 outColor;

// The ghost tint of a spirit at the graveyard (M2Renderer::setUnitGhost).
const vec3 kGhostTint = vec3(0.42, 0.52, 0.72);
const float kGhostAlpha = 0.42;

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    int blendMode = pc.params.y;
    int flags = pc.params.z;
    if (blendMode == 1 && tex.a < 0.878) discard; // alpha key: reference 224/255

    vec3 color = tex.rgb * pc.color.rgb;
    if ((flags & 0x1) == 0) { // lit
        // two-sided materials: light back faces with the flipped normal
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing && (flags & 0x4) != 0) n = -n;
        // 0x2000, 0x4000: unit light 0 or 1 (M2Renderer::setUnitOwnLight). The scene's point lights
        // belong to the background M2, so they join only its sceneLight path, not a unit's own set.
        vec3 lit;
        if ((flags & 0x2000) != 0) {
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
    const float alpha = blendMode >= 2 ? tex.a * pc.color.a : ((flags & 0x8000) != 0 ? pc.color.a : 1.0);
    outColor = vec4(color, alpha);
}
