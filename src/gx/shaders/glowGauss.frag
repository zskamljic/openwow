#version 450
// Glow, pass 2 (orig: FFXGauss4, render 0x008C1C20), run once horizontally and once vertically:
// taps at -2.5, -0.5, +0.5, +2.5 texels weighted 1/8, 3/8, 3/8, 1/8. Each half-texel tap is a
// bilinear average of two texels, so the kernel is (1, 1, 3, 6, 3, 1, 1) / 16 per axis.
layout(set = 0, binding = 0) uniform sampler2D source;
layout(push_constant) uniform Push { vec2 direction; } pc; // (1,0) or (0,1)
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 step = pc.direction / vec2(textureSize(source, 0));
    vec3 c = texture(source, vUv - 2.5 * step).rgb * 0.125 + texture(source, vUv - 0.5 * step).rgb * 0.375 +
             texture(source, vUv + 0.5 * step).rgb * 0.375 + texture(source, vUv + 2.5 * step).rgb * 0.125;
    outColor = vec4(c, 1.0);
}
