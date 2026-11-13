#version 450
// ffxSpecial's combine grid (orig: 0x007E8410 builds it, 0x007E8600 its indices; docs/re/glow.md "The special
// effect"): 32x32 cells over the screen, each two triangles (BR, TL, BL), (BR, TR, TL). A vertex at screen (u, v)
// (v down) looks up the fog image in polar coordinates (0x007E8380): x = sqrt2 (u - 0.5), y = sqrt2 (v - 0.5),
// r = |(x, y)| -> the fog's v, acos(y / r) / pi -> the fog's u (r = 0: 0), each plus half a fog texel; interpolated
// across the triangles like the original's vertices.
layout(push_constant) uniform Push {
    layout(offset = 8) vec2 fogTexel; // 1 / the fog image's size
} pc;
layout(location = 0) out vec2 vScene;
layout(location = 1) out vec2 vFog;

const int kCells = 32;
const ivec2 kCorner[6] = ivec2[6](ivec2(1, 1), ivec2(0, 0), ivec2(0, 1), ivec2(1, 1), ivec2(1, 0), ivec2(0, 0));

void main() {
    int cell = gl_VertexIndex / 6;
    ivec2 c = ivec2(cell % kCells, cell / kCells) + kCorner[gl_VertexIndex % 6];
    vec2 uv = vec2(c) / float(kCells);
    vec2 d = 1.41421354 * (uv - 0.5); // 0x00A417F4
    float r = length(d);
    float a = r == 0.0 ? 0.0 : acos(clamp(d.y / r, -1.0, 1.0)) * 0.318309873; // 0x00A1E8D4
    vScene = uv;
    vFog = vec2(a, r) + 0.5 * pc.fogTexel;
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
