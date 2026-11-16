#version 450
#extension GL_GOOGLE_include_directive : require
// The ground circle under a ground spell's targeting cursor (ow::world::SpellShadowRenderer): the world's own
// triangles, camera-relative, with the projector's texture coordinates worked out on the CPU.
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inUv;

layout(location = 0) out vec3 vUv;
layout(location = 1) out float vDistance;

// The client's projector sets render state 0 (polygon offset) to 0.4 * 2 * 0x00A41170 (0x007E3E80, with 0x004F8A40's
// 0.4 at 0x009F98D8), so the circle wins against the surface it lies on; applied here towards the camera.
const float kDepthOffset = 0.8 * uintBitsToFloat(0x38000080u);

void main() {
    gl_Position = scene.viewProj * vec4(inPos, 1.0);
    gl_Position.z -= kDepthOffset * gl_Position.w;
    vUv = inUv;
    vDistance = length(inPos);
}
