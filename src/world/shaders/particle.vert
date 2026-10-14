#version 450
#extension GL_GOOGLE_include_directive : require
// M2 particles: quads built on the CPU (ow::world::ParticleSystem), already camera-relative.
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out float vDistance;

void main() {
    gl_Position = scene.viewProj * vec4(inPos, 1.0);
    vUv = inUv;
    vColor = inColor;
    vDistance = length(inPos);
}
