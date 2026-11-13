#version 450
// ffxSpecial's fog propagation (orig: FFXPropagateFog.bls, its pass's render 0x007E9080; docs/re/glow.md "The special
// effect"): each texel becomes the mean of the four below it, (x-1, y+1), (x, y+1), (x+1, y+1) and (x, y+2) (the
// offsets at 0x00D38154; the sampler clamps), and its alpha loses `decay`. So the fog moves one row towards row 0 a
// frame. The original reads and writes the same texture; we read last frame's image and write the other.
layout(set = 0, binding = 0) uniform sampler2D fog;
layout(push_constant) uniform Push {
    float decay;
} pc;
layout(location = 0) out vec4 outColor;

vec4 tap(ivec2 p) {
    return texelFetch(fog, clamp(p, ivec2(0), textureSize(fog, 0) - 1), 0);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 sum = tap(p + ivec2(-1, 1)) + tap(p + ivec2(0, 1)) + tap(p + ivec2(1, 1)) + tap(p + ivec2(0, 2));
    vec4 r = sum * 0.25;
    outColor = vec4(r.rgb, r.a - pc.decay);
}
