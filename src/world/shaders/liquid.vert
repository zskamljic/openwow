#version 450
#extension GL_GOOGLE_include_directive : require
// Liquids: positions are relative to the mesh origin (ADT tile or WMO placement); the push constant adds (tile origin - camera).
// Water follows the client's vsLiquidWater (Shaders\Vertex\arbvp1_cg12\vsLiquidWater.bls): flat normal, primary =
// ambient + direct * n.l, secondary = Blinn-Phong specular with exponent 6 (0x8A38B0), and the depth ramp's v
// from a per-type table (liquidDepthCoord in liquid.cpp). Magma (vsLiquidMagma) only passes its colour and its
// scrolled texture coordinate on.
#include "scene.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in float inDepth; // MH2O depth byte / MLIQ data byte 0
layout(location = 3) in vec4 inColor;  // white, or an interior WMO liquid's material colour

layout(push_constant) uniform Push {
    vec4 offset;  // xyz: mesh origin - camera, w: depth scale
    ivec4 params; // x: texture slot, y: ramp (0 none, 1 river, 2 ocean, 3 WMO), z: depth table, w: interior
    vec4 close;   // rgb close colour, a shallow alpha
    vec4 far;     // rgb far colour, a deep alpha
    vec4 scroll;  // xy: magma's texture translation (0x8A34B0)
} pc;

layout(location = 0) out vec2 vUv;
layout(location = 1) out float vDepth; // the ramp's v, 0..1
layout(location = 2) out float vDistance;
layout(location = 3) out vec3 vSpecular;
layout(location = 4) out vec4 vColor;

const float kSpecularExponent = 6.0; // c33[3].w = kSkyShapeA (0x009E8CF8)

void main() {
    vec3 p = inPos + pc.offset.xyz;
    gl_Position = scene.viewProj * vec4(p, 1.0);
    vUv = inUv + pc.scroll.xy;
    vColor = inColor;
    // orig: the tables built by 0x79E3C0, then the ramp's texture matrix diag(1, LiquidType float 2)
    vDepth = clamp(min(1.0, inDepth / (pc.params.z == 0 ? 42.0 : 255.0)) * pc.offset.w, 0.0, 1.0);
    vDistance = length(p);
    // Positions are camera-relative, so the eye sits at the origin.
    const vec3 h = normalize(scene.lightDirection.xyz + normalize(-p));
    // Interior WMO liquid is lit by a light with no specular (0x7D4F40).
    vSpecular = pc.params.w != 0 ? vec3(0.0) : pow(max(h.z, 0.0), kSpecularExponent) * scene.specular.rgb;
}
