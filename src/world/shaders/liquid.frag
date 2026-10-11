#version 450
#extension GL_GOOGLE_include_directive : require
// ADT and WMO liquids. Water/ocean: the zone light's close/far colour and LightParams' shallow/deep alpha,
// blended by depth, lit like the vsLiquidWater program (ambient + direct * n.l, flat normal), with
// the animated ripple texture added on top. Magma/slime: the texture alone, opaque.
// TODO(T-0035): the depth -> blend scale is tuned by eye; the client's (CChunkGeomFactory) isn't RE'd.
#include "scene.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDepth;
layout(location = 2) in float vDistance;

layout(push_constant) uniform Push {
    vec4 offset;
    ivec4 params;
    vec4 close;
    vec4 far;
} pc;

layout(location = 0) out vec4 outColor;

const float kDeepAt = 32.0;    // depth byte where the far colour / deep alpha is reached
const float kRippleGain = 1.6; // ripple texture alpha -> highlight/opacity
const float kVeil = 0.55;      // opacity between ripples, relative to LightParams' water alpha
const float kWmoRipple = 0.45; // ripple highlight strength on WMO water

void main() {
    vec4 tex = texture(textures[pc.params.x], vUv);
    if (pc.params.y == 0) {
        outColor = vec4(applyFog(tex.rgb * sceneLight(vec3(0.0, 0.0, 1.0)), vDistance), 1.0);
        return;
    }
    // psLiquidWater makes the animated ripples (texture alpha) carry the opacity and adds a
    // reflection term on top; between ripples the water is a thin depth-tinted veil. The reflection
    // is approximated with a pale sun-tinted highlight until the procedural depth/reflection textures
    // are reverse-engineered (docs/re/liquids.md).
    float f = clamp(vDepth / kDeepAt, 0.0, 1.0);
    vec4 water = mix(pc.close, pc.far, f);
    float ripple = clamp(tex.a * kRippleGain, 0.0, 1.0);
    vec3 base = water.rgb * sceneLight(vec3(0.0, 0.0, 1.0));
    vec3 highlight = mix(scene.sunColor.rgb, vec3(1.0), 0.5) * 0.8; // pale, like the original's specular
    vec3 color = mix(base, highlight, ripple);
    float alpha = mix(water.a * kVeil, 1.0, ripple);
    if (pc.params.z != 0) {
        // WMO water (canals, fountains): the original draws it opaque with faint ripples. Its depth
        // comes through a per-type table we haven't reverse-engineered, so use the far colour.
        color = mix(pc.far.rgb * sceneLight(vec3(0.0, 0.0, 1.0)), highlight, ripple * kWmoRipple);
        alpha = pc.far.a;
    }
    outColor = vec4(applyFog(color, vDistance), alpha);
}
