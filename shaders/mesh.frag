#version 440
layout(location = 0) in vec3 v_color;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec3 v_world;
layout(location = 3) in vec2 v_wall;
layout(location = 4) flat in int v_windows;
layout(location = 0) out vec4 fragColor;
// ---- shared block: keep identical in every shader (see MapRenderer::Globals)
// Shared uniform block (must match MapRenderer::Globals).
layout(std140, binding = 0) uniform Globals {
    mat4 viewProj;
    vec4 sunDir;     // xyz: direction towards the sun (normalised)
    vec4 camPos;     // xyz: camera position (world metres)
    vec4 params;     // x: interpolation alpha 0..1, y: viewport width px, z: viewport height px, w: proj[1][1]
    vec4 world;      // x: world radius (m), y: fog distance (m), z: ambient, w: animation time (s)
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
    vec3 c = v_color;
    if (v_windows > 0) {
        // Homes: a window in the middle of each bay, one row per floor: glass reflecting the sky, a pale frame
        // with a centre bar, and a sill.
        int bays = v_windows & 15, floors = v_windows >> 4;
        vec2 cell = fract(v_wall), idx = floor(v_wall);
        if (idx.x >= 0.0 && idx.x < float(bays) && idx.y >= 0.0 && idx.y < float(floors)) {
            vec2 px = fwidth(v_wall);   // Antialiasing: one pixel in bay/floor units
            float wx = 0.19, wy0 = 0.3, wy1 = 0.74;   // Half-width (of a bay), bottom and top (of a floor)
            float fx = abs(cell.x - 0.5), fy = cell.y;
            float frame = 0.025;
            float inside = (1.0 - smoothstep(wx - px.x, wx, fx)) * smoothstep(wy0, wy0 + px.y, fy) * (1.0 - smoothstep(wy1 - px.y, wy1, fy));
            float glass = (1.0 - smoothstep(wx - frame - px.x, wx - frame, fx)) * smoothstep(wy0 + frame * 2.0, wy0 + frame * 2.0 + px.y, fy)
                        * (1.0 - smoothstep(wy1 - frame * 2.0 - px.y, wy1 - frame * 2.0, fy)) * smoothstep(0.008, 0.008 + px.x, fx);
            vec3 glassC = mix(vec3(0.16, 0.22, 0.3), skyColor.rgb * 0.8, 0.35 * smoothstep(wy0, wy1, fy));
            c = mix(c, vec3(0.93, 0.92, 0.88), inside);
            c = mix(c, glassC, glass);
            float sill = (1.0 - smoothstep(wx + 0.03 - px.x, wx + 0.03, fx)) * smoothstep(wy0 - 0.05, wy0 - 0.05 + px.y, fy) * (1.0 - smoothstep(wy0 - px.y, wy0, fy));
            c = mix(c, vec3(0.8, 0.79, 0.76), sill);
        }
    }
    fragColor = vec4(Shade(c, v_normal, v_world), 1.0);
}
