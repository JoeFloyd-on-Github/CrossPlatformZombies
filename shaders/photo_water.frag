#version 440
// Lakes, ponds and rivers: two scrolling ripple normal maps, Fresnel mix of sky reflection and dark, slightly
// green water, sun glitter (in shadow, none), shallow edges a little brighter.
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) flat in int v_mat;
layout(location = 4) flat in int v_mode;
layout(location = 5) in vec4 v_prm;
layout(location = 6) in vec3 v_tint;
layout(location = 7) flat in int v_status;
layout(location = 8) flat in float v_bid;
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
// ---- photo light ----
// ==== PHOTO LIGHT: master copy for fragment shaders (tools/sync_shader_common.py pastes it between the "photo light"
// markers). Needs PHOTO COMMON above it.
layout(binding = 1) uniform sampler2DArray albedoTex;
layout(binding = 2) uniform sampler2DArray surfaceTex;
layout(binding = 4) uniform sampler2DShadow shadowMap;

// Sun visibility 0..1 from the shadow map (5 x 5 percentage-closer filter), fading out at the map's edge.
float Shadow(vec3 wpos, vec3 n) {
    if (photo.x < 0.5) return 1.0;
    float texel = photo.y;
    vec3 L = sunDir.xyz;
    float slope = clamp(1.0 - dot(n, L), 0.0, 1.0);
    vec4 sp = shadowMat * vec4(wpos + n * (0.6 + 1.5 * slope) * texel * 2.0 * detail.w, 1.0);   // Normal offset ~ a texel
    vec3 s = sp.xyz / sp.w;
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
    float sum = 0.0;
    for (int i = -2; i <= 2; ++i)
        for (int j = -2; j <= 2; ++j) sum += texture(shadowMap, vec3(s.xy + vec2(i, j) * texel, s.z - 0.0001));
    float sh = sum / 25.0;
    vec2 e = min(s.xy, 1.0 - s.xy);
    return mix(1.0, sh, smoothstep(0.0, 0.06, min(e.x, e.y)));
}

// Material maps at (uv) in texture repeats: albedo (sRGB) and the surface map (normal xy, roughness, occlusion).
vec4 Albedo(int m, vec2 uv) { return texture(albedoTex, vec3(uv, float(m))); }
vec4 Surface(int m, vec2 uv) { return texture(surfaceTex, vec3(uv, float(m))); }

// Tangent-space normal from a surface map texel; tangent frame from the geometric normal (u along walls, x on the ground).
vec3 PerturbNormal(vec3 n, vec4 surf, float strength) {
    vec3 t = abs(n.z) > 0.7 ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 0.0, 1.0), n));
    vec3 b = normalize(cross(n, t));
    vec2 xy = (surf.xy * 2.0 - 1.0) * strength;
    float z = sqrt(max(0.0, 1.0 - dot(xy, xy)));
    return normalize(t * xy.x + b * xy.y + n * z);
}

// Lit colour (linear): sun (with shadow), sky and ground light, specular highlight and sky reflection.
vec3 Light(vec3 albedo, vec3 n, vec3 wpos, float rough, float metal, float ao, float shadow) {
    vec3 V = normalize(camPos.xyz - wpos);
    vec3 L = sunDir.xyz;
    float ndl = max(dot(n, L), 0.0), ndv = max(dot(n, V), 1e-3);
    vec3 H = normalize(L + V);
    float ndh = max(dot(n, H), 0.0), vdh = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.03), a2 = a * a;
    float dd = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (3.14159 * dd * dd);
    float k = a * 0.5;
    float Vis = 1.0 / ((ndl * (1.0 - k) + k) * (ndv * (1.0 - k) + k) * 4.0);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
    vec3 sun = sunColor.rgb * shadow * ndl;
    vec3 diffuse = albedo * (1.0 - metal) * (sun / 3.14159 * 3.14159 * 0.32);
    vec3 spec = D * Vis * F * sun * 0.32;
    // Hemisphere: sky from above, sunlit ground bounce from below.
    float up = n.z * 0.5 + 0.5;
    vec3 groundBounce = vec3(0.30, 0.28, 0.24) * (sunColor.rgb * 0.18 + ambient.rgb * 0.25);
    vec3 amb = mix(groundBounce, ambient.rgb, up) * ao;
    diffuse += albedo * (1.0 - metal) * amb;
    vec3 Fe = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - ndv, 5.0);
    vec3 env = SkyRadiance(reflect(-V, n)) * Fe * ao * (1.0 - rough * 0.85) * mix(0.35, 1.0, shadow);
    return diffuse + spec + env;
}
// ==== END PHOTO LIGHT
// ---- end photo light ----

void main() {
    float t = photo.z;
    vec2 p = v_world.xy;
    vec4 s1 = Surface(PM_WATER, p / 9.0 + vec2(0.021, 0.013) * t);
    vec4 s2 = Surface(PM_WATER, mat2(0.8, -0.6, 0.6, 0.8) * p / 3.7 - vec2(0.017, 0.029) * t);
    vec4 s3 = Surface(PM_WATER, p / 37.0 + vec2(-0.006, 0.004) * t);
    vec2 slope = (s1.xy * 2.0 - 1.0) * 0.6 + (s2.xy * 2.0 - 1.0) * 0.4 + (s3.xy * 2.0 - 1.0) * 0.5;
    float calm = 1.0 - 0.5 * detail.y;
    vec3 n = normalize(vec3(slope * 0.35 * (0.6 + 0.8 * detail.y) * calm + slope * 0.05, 1.0));
    vec3 V = normalize(camPos.xyz - v_world);
    float ndv = max(dot(n, V), 0.0);
    float fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    vec3 refl = SkyRadiance(reflect(-V, n));
    float sh = Shadow(v_world, vec3(0.0, 0.0, 1.0));
    vec3 H = normalize(sunDir.xyz + V);
    float glint = pow(max(dot(n, H), 0.0), 900.0) * 60.0 + pow(max(dot(n, H), 0.0), 120.0) * 1.5;
    vec3 deep = ToLinear(vec3(0.03, 0.09, 0.10)) * (ambient.rgb + sunColor.rgb * 0.15 * sh);
    // Rain rings
    if (detail.y > 0.0) {
        vec2 cell = floor(p * 1.5), f = fract(p * 1.5) - 0.5;
        float ph = fract(t * 0.8 + Hash12(cell));
        float ring = smoothstep(0.03, 0.0, abs(length(f) - ph * 0.5)) * (1.0 - ph) * detail.y;
        refl *= 1.0 + ring;
    }
    vec3 c = mix(deep, refl, fres) + sunColor.rgb * glint * sh * (1.0 - sunColor.a * 0.8);
    fragColor = vec4(ToneMap(Fog(c, v_world)), 1.0);
}
