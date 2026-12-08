#version 450
#extension GL_GOOGLE_include_directive : require
// Detail doodads (ground clutter), instanced. Mirrors the client's DetailDoodad vertex shader:
// the CPU-built model transform (z rotation and scale, or the terrain-aligned matrix of
// GroundEffectDoodad flags & 1; layoutDetailDoodads), light with the terrain triangle's normal,
// tint with MCCV.
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec3 iPosition;  // camera-relative
layout(location = 3) in mat3 iTransform; // locations 3..5, scale included
layout(location = 6) in vec3 iNormal;
layout(location = 7) in vec4 iColor;     // rgb tint, a = 1 lit / 0 in shadow

layout(push_constant) uniform Push {
    ivec4 params; // x: texture slot
    vec4 fade;    // x: end distance, y: 1 / fade length, z: alpha ref
} pc;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out float vDistance;

void main() {
    vec3 p = iTransform * inPos + iPosition;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vUv = inUv;
    vColor = vec4(sceneLight(normalize(iNormal)) * iColor.rgb, iColor.a);
    vDistance = length(p);
}
