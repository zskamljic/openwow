#version 450
#extension GL_GOOGLE_include_directive : require
// ADT and WMO liquids. Water/ocean is the client's psLiquidWater (Shaders\Pixel\arbfp1\psLiquidWater.bls):
//   rgb = primary * tex0.rgb + tex1.rgb + tex1.a * (specular + 0.25),  a = primary.a * tex0.a
// where tex0 is the procedural depth ramp (LiquidType texture 1, stage 0x15) and tex1 the animated ripple
// texture (texture 0, stage 0x16); see docs/re/liquids.md. Primary is the lit white vertex colour.
// Magma/slime: the texture alone, opaque (CMaterialMagma is not reverse-engineered yet).
#include "scene.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDepth;
layout(location = 2) in float vDistance;
layout(location = 3) in vec3 vSpecular;

layout(push_constant) uniform Push {
    vec4 offset;
    ivec4 params;
    vec4 close;
    vec4 far;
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
        // proceduralWmoWaterTex (0x8A2AC0): the river's far colour in every row, alpha from shallow to deep.
        float row = clamp(v * kRows - 0.5, 0.0, kRows - 1.0);
        return vec4(pc.far.rgb, mix(pc.close.a, pc.far.a, row / kRows));
    }
    float y = clamp(v * kRows - 0.5, 0.0, kRows - 1.0);
    float y0 = floor(y);
    return mix(rampRow(y0), rampRow(min(y0 + 1.0, kRows - 1.0)), y - y0);
}

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    if (pc.params.y == kRampNone) {
        outColor = vec4(applyFog(tex.rgb * sceneLight(vec3(0.0, 0.0, 1.0)), vDistance), 1.0);
        return;
    }
    vec4 depth = ramp(vDepth);
    vec3 color = sceneLight(vec3(0.0, 0.0, 1.0)) * depth.rgb + tex.rgb + tex.a * (vSpecular + 0.25);
    outColor = vec4(applyFog(min(color, vec3(1.0)), vDistance), depth.a);
}
