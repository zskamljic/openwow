#version 450
// Glow, pass 1 (orig: FFXBox4, render 0x008C2040): average a 4x4 block of the source into one texel
// of the quarter-size target, as four bilinear taps one source texel off the block centre.
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 texel = 1.0 / vec2(textureSize(source, 0));
    vec3 sum = texture(source, vUv + vec2(-1.0, -1.0) * texel).rgb + texture(source, vUv + vec2(1.0, -1.0) * texel).rgb +
               texture(source, vUv + vec2(-1.0, 1.0) * texel).rgb + texture(source, vUv + vec2(1.0, 1.0) * texel).rgb;
    outColor = vec4(sum * 0.25, 1.0);
}
