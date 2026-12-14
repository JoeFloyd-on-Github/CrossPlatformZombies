#version 440
// Shadow pass: depth only; leaf cards and wire mesh are cut out as when drawn.
layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in int v_mat;
layout(location = 2) flat in int v_mode;
layout(binding = 1) uniform sampler2DArray albedoTex;
void main() {
    if ((v_mode == 3 || v_mode == 4) && texture(albedoTex, vec3(v_uv, float(v_mat))).a < 0.5) discard;
}
