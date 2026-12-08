#version 450
#extension GL_GOOGLE_include_directive : require
// M2 particles and ribbons: texture (a cell of the sprite sheet) times the vertex colour, unlit.
// Alpha-blended particles fade into the fog colour; additive ones fade out (adding fog colour would
// brighten them).
#include "scene.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vDistance;

layout(push_constant) uniform Push {
    int texture;
    int blendMode;
    int flags; // bit 0: no fog (a ribbon material's unfogged flag)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(textures[pc.texture], vUv) * vColor;
    if (pc.blendMode == 1 && c.a < 0.878) discard; // alpha key, as for M2 batches
    float fog = (pc.flags & 1) != 0
        ? 0.0
        : clamp((vDistance - scene.fogRange.x) / (scene.fogRange.y - scene.fogRange.x), 0.0, 1.0);
    if (pc.blendMode == 3 || pc.blendMode == 4)
        c.rgb *= 1.0 - fog;
    else
        c.rgb = mix(c.rgb, scene.fogColor.rgb, fog);
    outColor = c;
}
