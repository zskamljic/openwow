#version 450
// ffxSpecial's first pass (orig: its render 0x007E92A0; docs/re/glow.md "The special effect"): into the fog image,
// row 124 gets one row of the noise texture modulated by the row's colour (GxRs MatDiffuse), row 127 the colour
// alone (an untextured quad). The pass is drawn with the scissor over rows 124..127; the rows between are kept.
layout(set = 0, binding = 0) uniform sampler2D noise; // R: the noise texel's alpha (its colour is white)
layout(push_constant) uniform Push {
    vec4 color;
    uint noiseRow;
} pc;
layout(location = 0) out vec4 outColor;

const int kNoiseRow = 124; // the textured quad's y 3..4 in the pass's y-up ortho
const int kColorRow = 127; // the untextured quad's y 0..1

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (p.y == kNoiseRow) {
        // v = (row + 0.5) / 256 with the sampler clamped: row 256 reads row 255.
        float a = texelFetch(noise, ivec2(p.x, min(int(pc.noiseRow), 255)), 0).r;
        outColor = vec4(pc.color.rgb, pc.color.a * a);
    } else if (p.y == kColorRow) {
        outColor = pc.color;
    } else {
        discard;
    }
}
