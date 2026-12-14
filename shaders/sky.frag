#version 440
// Sky: horizon haze to zenith blue, the sun's disc and glow, drifting clouds (thicker in rain), stars at night.
layout(location = 0) in vec2 v_ndc;
layout(location = 0) out vec4 fragColor;
// ---- photo common ----
// ==== PHOTO COMMON: master copy. tools/sync_shader_common.py pastes this between the "photo common" markers of every
// photo shader (qsb has no #include). Edit here, then run the script.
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
// Photo-realistic view (must match PhotoRenderer::PhotoGlobals).
layout(std140, binding = 3) uniform PhotoGlobals {
    mat4 shadowMat;      // World -> shadow map: xy texture coordinates, z depth
    mat4 lightViewProj;  // World -> the shadow pass's clip space
    mat4 invViewProj;    // Clip -> world (sky rays)
    vec4 photo;          // x: shadows on, y: shadow texel (uv), z: time (s), w: ground wetness 0..1
    vec4 skyZenith;      // rgb (sRGB)
    vec4 skyHorizon;     // rgb (sRGB)
    vec4 sunColor;       // rgb: direct light (linear, sun or moon), a: cloud cover 0..1
    vec4 detail;         // x: radius of the detailed world (m), y: rain 0..1, z: night 0..1, w: shadow reach (m)
    vec4 ambient;        // rgb: sky light (linear), a: exposure
    vec4 tiles[8];       // Metres one texture repeat covers, by PhotoMaterial (4 per vec4)
};

const int PM_ASPHALT = 0, PM_CONCRETE = 1, PM_GRASS = 2, PM_FOREST_FLOOR = 3, PM_DIRT = 4, PM_SAND = 5, PM_ROCK = 6, PM_BRICK = 7,
          PM_SIDING = 8, PM_STUCCO = 9, PM_SHINGLES = 10, PM_ROOF_FLAT = 11, PM_PANEL = 12, PM_METAL = 13, PM_PLYWOOD = 14,
          PM_PLANKS = 15, PM_SANDBAG = 16, PM_BARK = 17, PM_LEAVES = 18, PM_CONIFER = 19, PM_MUD = 20, PM_CLAY_TILE = 21,
          PM_CHAINLINK = 22, PM_WATER = 23, PM_STONE = 24, PM_GRAVEL = 25, PM_PAINT = 26, PM_CANOPY = 27;
const int PMODE_PLAIN = 0, PMODE_WALL = 1, PMODE_ROAD = 2, PMODE_CUTOUT = 3, PMODE_FOLIAGE = 4;

float TileOf(int m) { return tiles[m >> 2][m & 3]; }
vec3 ToLinear(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 ToneMap(vec3 c) {   // ACES (Narkowicz fit), then display gamma
    c *= ambient.a;
    c = clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
    return pow(c, vec3(1.0 / 2.2));
}
float Hash12(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
float Noise2(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash12(i), Hash12(i + vec2(1.0, 0.0)), f.x), mix(Hash12(i + vec2(0.0, 1.0)), Hash12(i + vec2(1.0, 1.0)), f.x), f.y);
}
// Sky seen along a direction (linear): gradient from the hazy horizon to the zenith, the sun's glow.
vec3 SkyRadiance(vec3 d) {
    vec3 zen = ToLinear(skyZenith.rgb), hor = ToLinear(skyHorizon.rgb);
    float up = clamp(d.z, -1.0, 1.0);
    vec3 c = up >= 0.0 ? mix(hor, zen, pow(up, 0.45)) : mix(hor, hor * 0.35, smoothstep(0.0, -0.3, up));
    float s = max(dot(d, sunDir.xyz), 0.0);
    c += sunColor.rgb * (0.08 * pow(s, 8.0) + 0.25 * pow(s, 64.0)) * (1.0 - 0.7 * sunColor.a);
    return c;
}
// Aerial perspective: distant things fade into the horizon haze.
vec3 Fog(vec3 c, vec3 wpos) {
    vec3 d = wpos - camPos.xyz;
    float dist = length(d);
    float f = 1.0 - exp(-dist / (world.y * (1.0 - 0.5 * detail.y)));
    vec3 haze = SkyRadiance(normalize(vec3(d.xy, max(d.z, 0.0) * 0.2 + 0.02)));
    return mix(c, haze, clamp(f, 0.0, 0.9));
}
// ==== END PHOTO COMMON
// ---- end photo common ----

float Fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; ++i) { s += a * Noise2(p); p = mat2(1.6, 1.2, -1.2, 1.6) * p; a *= 0.5; }
    return s;
}

void main() {
    vec4 w = invViewProj * vec4(v_ndc, 1.0, 1.0);
    vec3 d = normalize(w.xyz / w.w - camPos.xyz);
    vec3 c = SkyRadiance(d);
    float s = dot(d, sunDir.xyz);
    float day = 1.0 - detail.z;
    c += sunColor.rgb * smoothstep(0.99985, 0.99993, s) * 40.0 * day * (1.0 - 0.95 * sunColor.a);   // Sun disc
    if (detail.z > 0.0 && d.z > 0.0) {   // Stars
        vec2 g = floor(vec2(atan(d.y, d.x) * 300.0, d.z * 300.0));
        float h = Hash12(g);
        c += vec3(step(0.997, h) * (h - 0.997) * 300.0) * detail.z * (1.0 - sunColor.a) * smoothstep(0.0, 0.2, d.z);
    }
    if (d.z > 0.01) {   // Clouds on a layer 1.5 km up
        vec2 p = camPos.xy * 0.0003 + d.xy / d.z * 0.45 + vec2(photo.z * 0.004, photo.z * 0.0015);
        float cover = 0.25 + 0.65 * sunColor.a;
        float dens = smoothstep(1.0 - cover, 1.2 - cover * 0.5, Fbm(p * 1.3));
        float lit = 0.7 + 0.3 * Fbm(p * 1.3 + sunDir.xy * 0.05);
        vec3 cloud = mix(ambient.rgb * 1.1, sunColor.rgb * 0.45 + ambient.rgb, lit * (1.0 - 0.6 * sunColor.a)) * mix(1.0, 0.55, sunColor.a);
        float fadeH = smoothstep(0.01, 0.15, d.z);
        c = mix(c, cloud, dens * fadeH * 0.95);
    }
    fragColor = vec4(ToneMap(c), 1.0);
}
