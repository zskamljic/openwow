#version 450
#extension GL_GOOGLE_include_directive : require
// ADT terrain: positions are tile-relative; the push constant adds (tile origin - camera).
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
// MCCV vertex colour, R,G,B,A (the vertex build swaps it out of the file's B,G,R,A order).
// Only chunks with an MCCV sub-chunk use it; see the pixel shader and pc.vertexColors.
layout(location = 3) in vec4 inColor;

layout(push_constant) uniform Push {
    vec4 offsetAndLayer;
    ivec4 textures;
    float vertexColors; // 1 = the chunk has MCCV (the client's second terrain vertex-program variant)
} pc;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vDistance;
layout(location = 3) out vec4 vColor;
// Blinn-Phong specular, computed here because the original's terrain vertex program does
// (Shaders\Vertex\arbvp1\Terrain.bls): secondary.xyz = pow(max(N.H, 0), c27.w) * c27.rgb, with
// H = normalize(light direction + direction to the eye). c27 comes from Terrain_SetLightConstants
// (0x007CFBE0): rgb = LightIntBand 9, w = 20. The pixel shader gates it by the specular mask.
layout(location = 4) out vec3 vSpecular;

void main() {
    vec3 p = inPos + pc.offsetAndLayer.xyz;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vNormal = inNormal;
    vUv = inUv;
    vDistance = length(p);
    vColor = inColor;
    // Positions are camera-relative, so the eye sits at the origin.
    const vec3 h = normalize(scene.lightDirection.xyz + normalize(-p));
    vSpecular = pow(max(dot(normalize(inNormal), h), 0.0), scene.specular.w) * scene.specular.rgb;
}
