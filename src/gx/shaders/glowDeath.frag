#version 450
// The ghost's screen effect, pass 3 (orig: FFXDeath, its pass's render 0x007E87B0; docs/re/glow.md):
//   s = scene + blur^2 * glow; L = saturate(luma(s)); out = L + tint * saturate(4 L (1 - L))
// a grey frame tinted pale blue in the mid-tones. glow is the light's glow (the glue screen: 0.15); the tint is the
// pass's quad colour, the bytes (b, g, r) = (0xA8, 0x93, 0x53) in 0x007E87B0.
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 0) uniform sampler2D blurred;
layout(push_constant) uniform Push {
    float glow;
    float blurAmount; // unused: the death pass has no drunk blur
} pc;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

const vec3 kLuma = vec3(0.299, 0.587, 0.144); // FFXDeath.bls's weights (they sum to 1.03)
const vec3 kTint = vec3(0x53, 0x93, 0xA8) / 255.0;

void main() {
    vec3 s = texture(scene, vUv).rgb;
    vec3 b = texture(blurred, vUv).rgb;
    float l = clamp(dot(s + b * b * pc.glow, kLuma), 0.0, 1.0);
    float t = clamp(4.0 * l * (1.0 - l), 0.0, 1.0);
    outColor = vec4(vec3(l) + kTint * t, 1.0);
}
