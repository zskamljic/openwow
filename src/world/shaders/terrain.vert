#version 450
// ADT terrain: positions are tile-relative; the push constant adds (tile origin - camera).
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;

layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 offsetAndLayer;
    ivec4 textures;
} pc;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vDistance;

void main() {
    vec3 p = inPos + pc.offsetAndLayer.xyz; // camera-relative world position
    gl_Position = pc.viewProj * vec4(p, 1.0);
    vNormal = inNormal;
    vUv = inUv;
    vDistance = length(p);
}
