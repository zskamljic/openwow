#version 450
// ffxNetherWorld's blur, vertex stage (orig: FFXNetherBlur vertex shader, its pass's render 0x007E9B10;
// docs/re/glow.md "Nether world"). A 6x6 grid over the target (0x008C0740; triangles (i, i+7, i+6), (i, i+1, i+7) as
// 0x008C0F00's indices). Each vertex carries a byte c of the drifting random field; its blur direction is the angle
//   a = 3 (2c - 1) + base
// and the four taps are uv + k * step * (cos a, sin a), k = 0..3, interpolated across the triangles.
layout(push_constant) uniform Push {
    uvec4 grid[3];  // the 36 vertex bytes, four per uint, row by row from the top (3 x uvec4 = 9 uints used)
    vec2 step;      // one tap in uv: 8 scene pixels
    float baseAngle; // c0.x: the camera's angle plus 0.5 cos T
} pc;
layout(location = 0) out vec2 vUv[4];

const int kGrid = 6;

void main() {
    // Two triangles per cell, as the original's index buffer orders them.
    const int corner[6] = int[6](0, kGrid + 1, kGrid, 0, 1, kGrid + 1);
    int cell = gl_VertexIndex / 6;
    int cx = cell % (kGrid - 1);
    int cy = cell / (kGrid - 1);
    int v = cy * kGrid + cx + corner[gl_VertexIndex % 6];
    vec2 uv = vec2(v % kGrid, v / kGrid) / float(kGrid - 1);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);

    uint word = pc.grid[v / 16][(v / 4) % 4];
    float c = float((word >> (8 * (v % 4))) & 0xFFu) / 255.0;
    float a = 3.0 * (2.0 * c - 1.0) + pc.baseAngle;
    vec2 dir = vec2(cos(a), sin(a)) * pc.step;
    for (int k = 0; k < 4; ++k) {
        vUv[k] = uv + float(k) * dir;
    }
}
