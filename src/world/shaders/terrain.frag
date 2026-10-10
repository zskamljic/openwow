#version 450
// Up to four texture layers per chunk, blended in order with the chunk's alpha maps
// (equivalent to the original's multi-pass blending), lit by sun + ambient, darkened by
// the baked MCSH shadow, then fogged. Textures repeat 8 times across a chunk.
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vDistance;

layout(set = 0, binding = 0) uniform Lighting {
    vec4 sunDirection;
    vec4 sunColor;
    vec4 ambientColor;
    vec4 fogColor;
    vec4 fogRange;
} light;
layout(set = 1, binding = 0) uniform sampler2D textures[64];
layout(set = 1, binding = 1) uniform sampler2DArray alphaMaps;

layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 offsetAndLayer;
    ivec4 textures;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 tileUv = vUv * 8.0;
    vec4 a = texture(alphaMaps, vec3(vUv, pc.offsetAndLayer.w));
    vec3 color = texture(textures[pc.textures.x], tileUv).rgb;
    if (pc.textures.y >= 0) color = mix(color, texture(textures[pc.textures.y], tileUv).rgb, a.r);
    if (pc.textures.z >= 0) color = mix(color, texture(textures[pc.textures.z], tileUv).rgb, a.g);
    if (pc.textures.w >= 0) color = mix(color, texture(textures[pc.textures.w], tileUv).rgb, a.b);

    vec3 n = normalize(vNormal);
    float sun = max(dot(n, light.sunDirection.xyz), 0.0) * (1.0 - 0.5 * a.a);
    color *= light.ambientColor.rgb + light.sunColor.rgb * sun;

    float fog = clamp((vDistance - light.fogRange.x) / (light.fogRange.y - light.fogRange.x), 0.0, 1.0);
    outColor = vec4(mix(color, light.fogColor.rgb, fog), 1.0);
}
