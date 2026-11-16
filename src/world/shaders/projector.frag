#version 450
#extension GL_GOOGLE_include_directive : require
// The circle texture times the ShadowAdd ramp over the box's height (0x007E3E80 binds them as stages 0 and 1, the
// vertex colour white), alpha-blended.
#include "scene.glsl"

layout(location = 0) in vec3 vUv;
layout(location = 1) in float vDistance;

layout(push_constant) uniform Push {
    int circle;
    int shadowAdd;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(textures[pc.circle], vUv.xy) * texture(textures[pc.shadowAdd], vec2(vUv.z, 0.5));
    outColor = vec4(applyFog(c.rgb, vDistance), c.a);
}
