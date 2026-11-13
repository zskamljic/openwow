// Shared by the world shaders: set 0 = scene uniforms, set 1 = bindless textures.
// Mirrors world::SceneUniformData (src/world/include/ow/world/world.hpp).
layout(set = 0, binding = 0) uniform Scene {
    mat4 viewProj;     // camera at the origin: positions are camera-relative
    mat4 invViewProj;
    vec4 sunDirection;   // towards the sun disc (sky)
    vec4 lightDirection; // towards the world light
    vec4 directColor;
    vec4 ambientColor;
    vec4 fogColor;
    vec4 fogRange;     // x start, y end
    vec4 sky[5];       // top, middle, band1, band2, smog
    vec4 sunColor;
    vec4 sunHaloColor;
    vec4 specular;     // rgb: specular colour (LightIntBand 9), w: exponent (20)
    vec4 unitLightDirection[2]; // the units' own lights (World::setUnitLight)
    vec4 unitDirectColor[2];
    vec4 unitAmbientColor[2];
} scene;

layout(set = 1, binding = 0) uniform sampler2D textures[4096];

vec3 applyFog(vec3 color, float distance) {
    float f = clamp((distance - scene.fogRange.x) / (scene.fogRange.y - scene.fogRange.x), 0.0, 1.0);
    return mix(color, scene.fogColor.rgb, f);
}

// Diffuse lighting with the zone light: ambient + direct * max(n.l, 0), clamped to 1 per channel
// like the original's D3D9 fixed-function lighting (no overbright).
vec3 sceneLight(vec3 n) {
    return min(scene.ambientColor.rgb + scene.directColor.rgb * max(dot(n, scene.lightDirection.xyz), 0.0), vec3(1.0));
}

// The same with the light of the units that have their own (World::setUnitOwnLight).
vec3 unitLight(vec3 n, int slot) {
    return min(scene.unitAmbientColor[slot].rgb +
                   scene.unitDirectColor[slot].rgb * max(dot(n, scene.unitLightDirection[slot].xyz), 0.0),
               vec3(1.0));
}
