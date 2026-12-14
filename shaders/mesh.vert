#version 440
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in float bid;     // Building index, or -1 (roads)
layout(location = 4) in vec2 wall;     // Homes' walls: window bays along, floors up (see render::Vertex)
layout(binding = 2) uniform sampler2D buildingStatus;   // 1024 wide, red = BUILDING_* code
layout(location = 0) out vec3 v_color;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec3 v_world;
layout(location = 3) out vec2 v_wall;
layout(location = 4) flat out int v_windows;   // Bays + 16 x floors, 0: no windows
layout(location = 5) flat out int v_lit;       // Lights on inside (BuildingLights, the status texture's alpha)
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
float Hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }

void main() {
    v_color = color.rgb;
    vec3 pos = position;
    vec2 wallCoord = wall;
    int windows = int(color.a * 255.0 + 0.5);
    v_lit = 0;
    if (bid >= 0.0) {
        int i = int(bid + 0.5);
        vec4 st = texelFetch(buildingStatus, ivec2(i % 1024, i / 1024), 0);
        v_lit = int(st.a * 255.0 + 0.5) & 1;
        int status = int(st.r * 255.0 + 0.5) & 3;   // Low 2 bits: BuildingStatusCode (the rest: flags, fortification level)
        if (status == 1) v_color = mix(v_color, vec3(0.85, 0.25, 0.15), 0.45);        // Damaged by a siege
        else if (status == 2) {                                                          // Destroyed: a low, uneven heap
            float base = (floor(st.g * 255.0 + 0.5) * 256.0 + floor(st.b * 255.0 + 0.5)) * 0.1 - 100.0;
            float rough = Hash(floor(pos.xy * 0.5));
            v_color = vec3(0.22, 0.20, 0.19) * (0.8 + 0.4 * rough);
            if (st.g + st.b > 0.0) pos.z = base + min(pos.z - base, 1.0 + 1.5 * rough);
            windows = 0; wallCoord = vec2(-1.0);                                         // No windows or door left
        }
        else if (status == 3) v_color = mix(v_color, vec3(0.20, 0.70, 0.30), 0.70);    // Fortified
    }
    v_wall = wallCoord;
    v_windows = windows;
    v_normal = normal;
    v_world = pos;
    gl_Position = viewProj * vec4(pos, 1.0);
}
