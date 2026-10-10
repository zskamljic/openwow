#version 450
#extension GL_GOOGLE_include_directive : require
// ADT terrain: positions are tile-relative; the push constant adds (tile origin - camera).
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;

layout(push_constant) uniform Push {
    vec4 offsetAndLayer;
    ivec4 textures;
} pc;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vDistance;

void main() {
    vec3 p = inPos + pc.offsetAndLayer.xyz;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vNormal = inNormal;
    vUv = inUv;
    vDistance = length(p);
}
