#version 450
// Glow, pass 3 (orig: FFXGlow, PassGlow render 0x008C27B0):
//   out = mix(scene, blur, blurAmount) + blur^2 * glow
// glow is the zone's LightParams glow; blurAmount is the drunk blur (0 when sober).
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 0) uniform sampler2D blurred;
layout(push_constant) uniform Push {
    float glow;
    float blurAmount;
} pc;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 s = texture(scene, vUv).rgb;
    vec3 b = texture(blurred, vUv).rgb;
    outColor = vec4(mix(s, b, pc.blurAmount) + b * b * pc.glow, 1.0);
}
