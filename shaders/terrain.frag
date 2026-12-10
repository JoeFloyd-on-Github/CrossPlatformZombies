#version 440
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec3 v_world;
layout(location = 0) out vec4 fragColor;
layout(binding = 1) uniform sampler2D landCover;
// ---- shared block: keep identical in every shader (see MapRenderer::Globals)
// Shared uniform block (must match MapRenderer::Globals).
layout(std140, binding = 0) uniform Globals {
    mat4 viewProj;
    vec4 sunDir;     // xyz: direction towards the sun (normalised)
    vec4 camPos;     // xyz: camera position (world metres)
    vec4 params;     // x: interpolation alpha 0..1, y: viewport width px, z: viewport height px, w: proj[1][1]
    vec4 world;      // x: world radius (m), y: fog distance (m), z: ambient, w: animation time (s)
    vec4 skyColor;    // rgb: sky (background and fog)
    vec4 sunLight;    // rgb: direct light (sun, or moon at night; 1 = full sun), a: lit windows at night 0..1
    vec4 ambLight;    // rgb: ambient light (1 = daylight)
};

vec3 Shade(vec3 albedo, vec3 n, vec3 worldPos) {
    float diffuse = max(dot(normalize(n), sunDir.xyz), 0.0);
    vec3 c = albedo * (world.z * ambLight.rgb + (1.0 - world.z) * diffuse * sunLight.rgb);
    float fog = 1.0 - exp(-length(worldPos - camPos.xyz) / world.y);
    return mix(c, skyColor.rgb, clamp(fog, 0.0, 0.85));
}
// ----
void main() {
    vec3 albedo = texture(landCover, v_uv).rgb;
    fragColor = vec4(Shade(albedo, v_normal, v_world), 1.0);
}
