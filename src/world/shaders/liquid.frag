#version 450
#extension GL_GOOGLE_include_directive : require
// ADT and WMO liquids. Water/ocean is the client's psLiquidWater (Shaders\Pixel\arbfp1\psLiquidWater.bls):
//   rgb = primary * tex0.rgb + tex1.rgb + tex1.a * (specular + 0.25),  a = primary.a * tex0.a
// where tex0 is the procedural depth ramp (LiquidType texture 1, stage 0x15) and tex1 the animated ripple
// texture (texture 0, stage 0x16); see docs/re/liquids.md. Primary is the lit vertex colour; interior WMO liquid is
// lit by a white light straight down with no ambient (0x7D4F40), so its primary is the vertex colour itself.
// Magma/slime is psLiquidMagma: rgb = primary * tex0.rgb, a = 1, with primary the unlit vertex colour.
#include "scene.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDepth;
layout(location = 2) in float vDistance;
layout(location = 3) in vec3 vSpecular;
layout(location = 4) in vec4 vColor;

layout(push_constant) uniform Push {
    vec4 offset;
    ivec4 params;
    vec4 close;
    vec4 far;
    vec4 scroll;
} pc;

layout(location = 0) out vec4 outColor;

const int kRampNone = 0;
const int kRampOcean = 2;
const int kRampWmo = 3;
const float kRows = 64.0;

// One row of the 64-row ramp; mirrors liquidRampRow (liquid.cpp, orig 0x8A2BF0).
vec4 rampRow(float row) {
    vec4 c = mix(pc.close, pc.far, row / kRows);
    if (pc.params.y == kRampOcean && row == kRows - 1.0) return vec4(c.rgb * 0.9, 1.0);
    return c;
}

// The ramp sampled at v = depth with linear filtering, clamped at its edges.
vec4 ramp(float v) {
    if (pc.params.y == kRampWmo) {
        // proceduralWmoWaterTex (0x8A2AC0): the river's far colour in the left half of every row, white in the right
        // half, alpha from shallow to deep. Exterior liquid reads it at u = 0, interior at u = 1 (0x793D20).
        float row = clamp(v * kRows - 0.5, 0.0, kRows - 1.0);
        return vec4(pc.params.w != 0 ? vec3(1.0) : pc.far.rgb, mix(pc.close.a, pc.far.a, row / kRows));
    }
    float y = clamp(v * kRows - 0.5, 0.0, kRows - 1.0);
    float y0 = floor(y);
    return mix(rampRow(y0), rampRow(min(y0 + 1.0, kRows - 1.0)), y - y0);
}

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    if (pc.params.y == kRampNone) {
        outColor = vec4(applyFog(vColor.rgb * tex.rgb, vDistance), 1.0);
        return;
    }
    vec4 depth = ramp(vDepth);
    vec3 primary = pc.params.w != 0 ? vColor.rgb : sceneLight(vec3(0.0, 0.0, 1.0)) * vColor.rgb;
    vec3 color = primary * depth.rgb + tex.rgb + tex.a * (vSpecular + 0.25);
    outColor = vec4(applyFog(min(color, vec3(1.0)), vDistance), vColor.a * depth.a);
}
