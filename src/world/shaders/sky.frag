#version 450
#extension GL_GOOGLE_include_directive : require
// Sky gradient from the zone light's five sky colours by elevation, plus the sun and moon sprites
// where the original places them (Sky_UpdateSunMoonPosition, docs/re/lighting.md): each is a square
// of side `size` at 12 units from the camera, facing it. The second moon uses moon02.blp and its own
// 1.7-day clock (T-0109). The elevation stops approximate the original's sky dome bands
// (TODO: verify against captures).
#include "scene.glsl"

layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform Push {
    vec4 sun;   // xyz towards the sun, w sprite size
    vec4 moon;  // xyz towards the moon, w sprite size
    vec4 moon2; // xyz towards the second moon, w sprite size
    ivec4 sprites; // texture slots: sun, moon, moon2
} pc;

const float kDistance = 12.0; // orig: the sun/moon distance constant of 0x007EECC0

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

// The sprite seen along `dir`: the ray's hit on the plane at kDistance along `towards`, in the
// sprite's square (up is the sky's up where possible). Transparent outside the square or behind.
vec4 sprite(vec3 dir, vec3 towards, float size, int slot) {
    float d = dot(dir, towards);
    if (d <= 0.0) return vec4(0.0);
    vec3 right = normalize(abs(towards.z) < 0.999 ? cross(towards, vec3(0.0, 0.0, 1.0)) : vec3(1.0, 0.0, 0.0));
    vec3 up = cross(right, towards);
    vec3 hit = dir * (kDistance / d);
    vec2 uv = vec2(dot(hit, right), -dot(hit, up)) / size + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);
    return texture(textures[slot], uv);
}

void main() {
    vec4 far = scene.invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(far.xyz / far.w);
    vec3 color = skyColor(dir.z);
    float s = max(dot(dir, scene.sunDirection.xyz), 0.0);
    color += scene.sunHaloColor.rgb * pow(s, 64.0) * 0.6; // halo
    vec4 moon = sprite(dir, normalize(pc.moon.xyz), pc.moon.w, pc.sprites.y);
    color = mix(color, moon.rgb, moon.a);
    vec4 moon2 = sprite(dir, normalize(pc.moon2.xyz), pc.moon2.w, pc.sprites.z);
    color = mix(color, moon2.rgb, moon2.a);
    vec4 sun = sprite(dir, normalize(pc.sun.xyz), pc.sun.w, pc.sprites.x);
    color += sun.rgb * sun.a * scene.sunColor.rgb;
    outColor = vec4(color, 1.0);
}
