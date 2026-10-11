#version 450
#extension GL_GOOGLE_include_directive : require
// Detail doodads: texture * lit tint, darkened to 70% in terrain shadow, alpha-tested at the
// client's alpha ref, and faded out over the last 15% of groundEffectDist (DetailDoodad.bls).
#include "scene.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vDistance;

layout(push_constant) uniform Push {
    ivec4 params;
    vec4 fade;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    float fade = clamp((pc.fade.x - vDistance) * pc.fade.y, 0.0, 1.0);
    if (tex.a * fade < pc.fade.z) discard;
    vec3 color = tex.rgb * vColor.rgb * (vColor.a * 0.3 + 0.7);
    outColor = vec4(applyFog(color, vDistance), 1.0);
}
