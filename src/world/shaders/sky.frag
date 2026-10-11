#version 450
#extension GL_GOOGLE_include_directive : require
// Sky gradient from the zone light's five sky colours by elevation, plus sun disc and halo.
// The elevation stops approximate the original's sky dome bands (TODO: verify against captures).
#include "scene.glsl"

layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 outColor;

vec3 skyColor(float elevation) { // elevation = sin(angle above the horizon)
    const float stops[5] = float[](1.0, 0.45, 0.18, 0.07, 0.0); // top, middle, band1, band2, smog
    if (elevation <= 0.0) return scene.sky[4].rgb;
    for (int i = 0; i < 4; ++i) {
        if (elevation >= stops[i + 1]) {
            float t = (elevation - stops[i + 1]) / (stops[i] - stops[i + 1]);
            return mix(scene.sky[i + 1].rgb, scene.sky[i].rgb, t);
        }
    }
    return scene.sky[4].rgb;
}

void main() {
    vec4 far = scene.invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(far.xyz / far.w);
    vec3 color = skyColor(dir.z);
    float s = max(dot(dir, scene.sunDirection.xyz), 0.0);
    color += scene.sunHaloColor.rgb * pow(s, 64.0) * 0.6;            // halo
    color = mix(color, scene.sunColor.rgb, smoothstep(0.9993, 0.9996, s)); // disc
    outColor = vec4(color, 1.0);
}
