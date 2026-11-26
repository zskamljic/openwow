#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in uvec4 inBones;
layout(location = 4) in vec4 inWeights;
layout(location = 5) in vec2 inUv1; // second UV set, used by the two-texture combiner (T-0299)

layout(push_constant) uniform Push {
    mat4 model;   // camera-relative, includes the placement scale
    ivec4 params; // packed texture slots/combiner, blend mode, material flags, first bone matrix
    vec4 color;
    vec4 uvRow0;  // texture transform
    vec4 uvRow1;
} pc;

// Model-space bone matrices for this frame (M2Renderer::prepare).
layout(set = 2, binding = 0, std430) readonly buffer Bones {
    mat4 bones[];
};

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vDistance;
layout(location = 3) out vec3 vViewPosition; // camera-relative, for the scene's point lights
layout(location = 4) out vec2 vUv1;          // untransformed second UV set (only used without a layer-2 anim)

void main() {
    vec4 pos = vec4(inPos, 1.0);
    vec3 normal = inNormal;
    if (pc.params.w >= 0) {
        int base = pc.params.w;
        mat4 skin = bones[base + int(inBones.x)] * inWeights.x + bones[base + int(inBones.y)] * inWeights.y +
                    bones[base + int(inBones.z)] * inWeights.z + bones[base + int(inBones.w)] * inWeights.w;
        pos = skin * pos;
        normal = mat3(skin) * normal;
    }
    vec4 p = pc.model * pos;
    gl_Position = scene.viewProj * p;
    vNormal = mat3(pc.model) * normal; // normalised in the fragment shader
    vec3 uv = vec3(inUv, 1.0);
    vUv = vec2(dot(pc.uvRow0.xyz, uv), dot(pc.uvRow1.xyz, uv));
    vUv1 = inUv1;
    vDistance = length(p.xyz);
    vViewPosition = p.xyz;
}
