#version 450
// The atlas is single-channel (R8): glyph coverage, or 1.0 in the opaque texel solid rects sample.
// The vertex colour is the text/rectangle colour, so alpha = colour.a * coverage.
layout(set = 0, binding = 0) uniform sampler2D atlas;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = color * vec4(1.0, 1.0, 1.0, texture(atlas, uv).r);
}
