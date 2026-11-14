#version 450
// The interim 2D layer's vertices are already in pixels; one push constant turns them into clip
// space for the current swapchain extent (draw2d.hpp).
layout(push_constant) uniform Push {
    vec2 extent;
} pc;

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec2 inMaskUv;

layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 color;
layout(location = 2) out vec2 maskUv;

void main() {
    // Pixel coordinates to Vulkan's clip space: x right, y down from the top-left (framebuffer
    // space, where +1 is the bottom edge and -1 the top one).
    gl_Position = vec4(inPosition.x / pc.extent.x * 2.0 - 1.0, inPosition.y / pc.extent.y * 2.0 - 1.0, 0.0, 1.0);
    uv = inUv;
    color = inColor;
    maskUv = inMaskUv;
}
