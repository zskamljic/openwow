// Shared by the world shaders: set 0 = scene uniforms, set 1 = bindless textures.
layout(set = 0, binding = 0) uniform Scene {
    mat4 viewProj; // camera at the origin: positions are camera-relative
    vec4 sunDirection;
    vec4 sunColor;
    vec4 ambientColor;
    vec4 fogColor;
    vec4 fogRange; // x start, y end
} scene;

layout(set = 1, binding = 0) uniform sampler2D textures[4096];

vec3 applyFog(vec3 color, float distance) {
    float f = clamp((distance - scene.fogRange.x) / (scene.fogRange.y - scene.fogRange.x), 0.0, 1.0);
    return mix(color, scene.fogColor.rgb, f);
}
