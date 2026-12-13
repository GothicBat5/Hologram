#version 450

layout(location = 0) in float vGlow;
layout(location = 1) in float vBand;
layout(location = 0) out vec4 outColor;

void main() {
    // Same look as the terminal renderer: cyan that blooms toward white.
    float v  = clamp(vGlow * 0.55 * vBand, 0.0, 1.5);
    float w3 = v * v * v;
    vec3 col = vec3(0.0, 0.78, 1.0) * v + vec3(1.0) * (0.8 * w3);
    outColor = vec4(col, 1.0);                   // additive blending sums overlapping light
}
