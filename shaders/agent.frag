#version 440
layout(location = 0) in vec2 v_corner;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 fragColor;
void main() {
    float r = length(v_corner);
    if (r > 1.0) discard;
    vec3 c = r > 0.72 ? v_color.rgb * 0.35 : v_color.rgb;   // Dark rim keeps dots readable on any background
    fragColor = vec4(c, 1.0);
}
