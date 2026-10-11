#version 450
#extension GL_GOOGLE_include_directive : require
// Detail doodads (ground clutter), instanced. Mirrors the client's DetailDoodad vertex shader:
// rotate about z, uniform scale, light with the terrain triangle's normal, tint with MCCV.
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 iPositionRotation; // camera-relative position, rotation (radians)
layout(location = 3) in vec4 iNormalScale;
layout(location = 4) in vec4 iColor;            // rgb tint, a = 1 lit / 0 in shadow

layout(push_constant) uniform Push {
    ivec4 params; // x: texture slot
    vec4 fade;    // x: end distance, y: 1 / fade length, z: alpha ref
} pc;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out float vDistance;

void main() {
    float c = cos(iPositionRotation.w), s = sin(iPositionRotation.w);
    vec3 p = vec3(inPos.x * c - inPos.y * s, inPos.x * s + inPos.y * c, inPos.z) * iNormalScale.w + iPositionRotation.xyz;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vUv = inUv;
    vColor = vec4(sceneLight(normalize(iNormalScale.xyz)) * iColor.rgb, iColor.a);
    vDistance = length(p);
}
