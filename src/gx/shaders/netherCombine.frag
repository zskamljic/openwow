#version 450
// ffxNetherWorld's combine (orig: FFXNetherCombine.bls, its pass's render 0x007E8C80; docs/re/glow.md "Nether world"):
//   r = 0.5 s + b; w = (r.r + r.g + r.b) / 6; out = mix(s, (0.5 r + w) * tint, alpha)
// with s the scene, b the twice-blurred quarter image, tint (0.6, 0.6, 0.78) (0x00AF4940) and alpha fading in to 0.75.
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 0) uniform sampler2D blurred;
layout(push_constant) uniform Push {
    float alpha;
} pc;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

const vec3 kTint = vec3(0.6, 0.6, 0.78);

void main() {
    vec3 s = texture(scene, vUv).rgb;
    vec3 r = 0.5 * s + texture(blurred, vUv).rgb;
    float w = dot(r, vec3(0.16666649)); // the shader's constant
    outColor = vec4(mix(s, (0.5 * r + w) * kTint, pc.alpha), 1.0);
}
