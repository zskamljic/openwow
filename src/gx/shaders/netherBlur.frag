#version 450
// ffxNetherWorld's blur, pixel stage (orig: FFXNetherBlur.bls; docs/re/glow.md "Nether world"): the mean of the four
// taps the vertex stage spread along the vertex's direction.
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) in vec2 vUv[4];
layout(location = 0) out vec4 outColor;

void main() {
    outColor = 0.25 * (texture(source, vUv[0]) + texture(source, vUv[1]) + texture(source, vUv[2]) +
                       texture(source, vUv[3]));
}
