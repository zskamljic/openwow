#version 450
#extension GL_GOOGLE_include_directive : require
// Liquids: positions are relative to the mesh origin (ADT tile or WMO placement); the push constant adds (tile origin - camera).
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in float inDepth; // MH2O depth byte

layout(push_constant) uniform Push {
    vec4 offset;
    ivec4 params; // x: texture slot, y: 1 = water/ocean colouring, z: 1 = WMO water
    vec4 close;   // rgb close colour, a shallow alpha
    vec4 far;     // rgb far colour, a deep alpha
} pc;

layout(location = 0) out vec2 vUv;
layout(location = 1) out float vDepth;
layout(location = 2) out float vDistance;

void main() {
    vec3 p = inPos + pc.offset.xyz;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vUv = inUv;
    vDepth = inDepth;
    vDistance = length(p);
}
