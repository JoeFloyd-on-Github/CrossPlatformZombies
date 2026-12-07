#version 440
// One instance per human/zombie. Positions of the previous and latest sim step are both uploaded and
// blended here, so motion stays smooth between steps without any per-frame CPU work.
layout(location = 0) in vec2 corner;        // Quad corner, -1..1
layout(location = 1) in vec4 prevCur;       // prev x, prev y, cur x, cur y (metres)
layout(location = 2) in vec4 heightSize;    // prev z, cur z, size (m), minimum size (px)
layout(location = 3) in vec4 color;
layout(location = 0) out vec2 v_corner;
layout(location = 1) out vec4 v_color;
layout(location = 2) out float v_px;      // Figure height on screen (pixels)
// ---- shared block: keep identical in every shader (see MapRenderer::Globals)
// Shared uniform block (must match MapRenderer::Globals).
layout(std140, binding = 0) uniform Globals {
    mat4 viewProj;
    vec4 sunDir;     // xyz: direction towards the sun (normalised)
    vec4 camPos;     // xyz: camera position (world metres)
    vec4 params;     // x: interpolation alpha 0..1, y: viewport width px, z: viewport height px, w: proj[1][1]
    vec4 world;      // x: world radius (m), y: fog distance (m), z: ambient, w: unused
    vec4 skyColor;
};

vec3 Shade(vec3 albedo, vec3 n, vec3 worldPos) {
    float diffuse = max(dot(normalize(n), sunDir.xyz), 0.0);
    vec3 c = albedo * (world.z + (1.0 - world.z) * diffuse);
    float fog = 1.0 - exp(-length(worldPos - camPos.xyz) / world.y);
    return mix(c, skyColor.rgb, clamp(fog, 0.0, 0.85));
}
// ----
void main() {
    // Standing billboard: feet on the ground, facing the camera. heightSize.z = figure height (m),
    // heightSize.w = minimum height on screen (px). color.a < 0.75 marks a zombie (wider: arms reach forward).
    float a = params.x;
    vec3 ground = vec3(mix(prevCur.xy, prevCur.zw, a), mix(heightSize.x, heightSize.y, a));
    vec4 clip = viewProj * vec4(ground, 1.0);
    float w = max(clip.w, 1e-3);
    float hPx = max(heightSize.w, heightSize.z * params.w * 0.5 * params.z / w);
    bool zombie = color.a < 0.75;
    float aspect = zombie ? 0.55 : 0.36;                 // Half-width / height
    clip.x += corner.x * hPx * aspect * 2.0 / params.y * clip.w;
    clip.y += (corner.y + 1.0) * 0.5 * hPx * 2.0 / params.z * clip.w;
    clip.z -= 0.002 * clip.w;                          // Never lost in the road surface
    v_corner = corner;
    v_color = color;
    v_px = hPx;
    gl_Position = clip;
}
