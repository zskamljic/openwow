#version 450
// Bootstrap test triangle: positions and colours are generated from the vertex index.
layout(push_constant) uniform Push { float time; } pc;
layout(location = 0) out vec3 vColor;

const vec2 kPositions[3] = vec2[](vec2(0.0, -0.6), vec2(0.55, 0.45), vec2(-0.55, 0.45));
const vec3 kColors[3] = vec3[](vec3(1.0, 0.2, 0.2), vec3(0.2, 1.0, 0.2), vec3(0.2, 0.4, 1.0));

void main() {
    float a = pc.time * 0.6;
    mat2 rot = mat2(cos(a), sin(a), -sin(a), cos(a));
    gl_Position = vec4(rot * kPositions[gl_VertexIndex], 0.0, 1.0);
    vColor = kColors[gl_VertexIndex];
}
