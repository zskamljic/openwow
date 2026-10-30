#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor; // MOCV (BGRA in memory, RGBA here)

layout(push_constant) uniform Push {
    mat4 model;   // camera-relative
    ivec4 params; // texture slot, blend mode, material flags, derived baked-lighting flag
} pc;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out vec4 vColor;
layout(location = 3) out float vDistance;

void main() {
    vec4 p = pc.model * vec4(inPos, 1.0);
    gl_Position = scene.viewProj * p;
    vNormal = mat3(pc.model) * inNormal;
    vUv = inUv;
    vColor = inColor;
    vDistance = length(p.xyz);
}
