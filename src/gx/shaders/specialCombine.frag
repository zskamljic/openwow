#version 450
// ffxSpecial's combine (orig: FFXFogCombine.bls, its pass's render 0x007E9670; docs/re/glow.md "The special effect"):
//   g = (s.r + s.g + s.b) / 3; a = s + sat(c0) (g - s); b = a + sat(c1) (1 - a); out = mix(b, fog.rgb, fog.a)
// the scene desaturated by c0, brightened towards white by c1, under the fog.
layout(set = 0, binding = 0) uniform sampler2D fog;
layout(set = 1, binding = 0) uniform sampler2D scene;
layout(push_constant) uniform Push {
    float desaturate; // c0
    float brighten;   // c1
} pc;
layout(location = 0) in vec2 vScene;
layout(location = 1) in vec2 vFog;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 s = texture(scene, vScene).rgb;
    float g = dot(s, vec3(0.333333)); // the shader's 0.33333299
    vec3 a = s + clamp(pc.desaturate, 0.0, 1.0) * (g - s);
    vec3 b = a + clamp(pc.brighten, 0.0, 1.0) * (1.0 - a);
    vec4 f = texture(fog, vFog);
    outColor = vec4(mix(b, f.rgb, f.a), 1.0);
}
