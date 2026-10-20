#version 450
// Two kinds of texture (draw2d.hpp). The atlas is single-channel (R8): glyph coverage, or 1.0 in the
// opaque texel solid rects sample, and the vertex colour is the text/rectangle colour, so
// alpha = colour.a * coverage. An image (a spell icon) is colour: the vertex colour tints it.
layout(set = 0, binding = 0) uniform sampler2D atlas;

layout(push_constant) uniform Push {
    layout(offset = 8) uint rgba;
} pc;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    const vec4 texel = texture(atlas, uv);
    outColor = pc.rgba != 0u ? color * texel : color * vec4(1.0, 1.0, 1.0, texel.r);
}
