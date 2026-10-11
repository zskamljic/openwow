#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;

layout(push_constant) uniform Push {
    mat4 model;   // camera-relative, includes the placement scale
    ivec4 params; // texture slot, blend mode, material flags
} pc;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vDistance;

void main() {
    vec4 p = pc.model * vec4(inPos, 1.0);
    gl_Position = scene.viewProj * p;
    vNormal = mat3(pc.model) * inNormal; // scale is uniform, so normalising in the fragment shader suffices
    vUv = inUv;
    vDistance = length(p.xyz);
}
