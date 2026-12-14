#version 440
// Ground materials blended between land-use texels (grass lawns, fields, forest floor seen as canopy from afar, sand,
// rock, wetland mud, gravel yards, parking asphalt), each sampled at two scales so the repeats don't show.
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 0) out vec4 fragColor;
layout(binding = 6) uniform sampler2D landType;   // r: TerrainType, g: vegetation density, b: water, a: road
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

const int FIELD = 0, FOREST = 1, WATER = 2, GRASS = 3, WETLAND = 4, SAND = 5, ROCK = 6, URBAN = 7, T_RESIDENTIAL = 8,
          T_COMMERCIAL = 9, T_INDUSTRIAL = 10, T_CEMETERY = 11, T_PARKING = 12;

void MaterialFor(int type, float veg, bool water, float dist, out int m, out vec3 tint) {
    tint = vec3(1.0);
    if (water) { m = PM_MUD; tint = vec3(0.6); return; }
    if (type == FOREST) { m = dist > 900.0 ? PM_CANOPY : PM_FOREST_FLOOR; return; }
    if (type == GRASS || type == T_CEMETERY) { m = PM_GRASS; tint = vec3(0.95, 1.05, 0.9); return; }
    if (type == T_RESIDENTIAL || type == URBAN) { m = PM_GRASS; tint = vec3(1.0, 1.08, 0.92); return; }
    if (type == FIELD) { m = PM_GRASS; tint = mix(vec3(1.25, 1.12, 0.75), vec3(1.0), veg); return; }
    if (type == WETLAND) { m = PM_MUD; return; }
    if (type == SAND) { m = PM_SAND; return; }
    if (type == ROCK) { m = PM_ROCK; return; }
    if (type == T_COMMERCIAL || type == T_PARKING) { m = PM_ASPHALT; tint = vec3(1.15); return; }
    if (type == T_INDUSTRIAL) { m = PM_GRAVEL; return; }
    m = PM_GRASS;
}

void main() {
    int size = textureSize(landType, 0).x;
    vec2 t = (v_world.xy + world.x) / (2.0 * world.x) * float(size) - 0.5;
    ivec2 i0 = ivec2(floor(t));
    vec2 f = t - vec2(i0);
    // Wobble the blend so texel edges don't show as straight lines
    f = clamp(f + (vec2(Noise2(v_world.xy * 0.08), Noise2(v_world.yx * 0.08 + 17.0)) - 0.5) * 0.7, 0.0, 1.0);
    float dist = length(v_world - camPos.xyz);
    vec3 albedo = vec3(0.0);
    vec4 surf = vec4(0.0);
    float wsum = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        vec4 lt = texelFetch(landType, clamp(i0 + o, ivec2(0), ivec2(size - 1)), 0);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        if (w < 0.001) continue;
        int m; vec3 tint;
        MaterialFor(int(lt.r * 255.0 + 0.5), lt.g, lt.b > 0.5, dist, m, tint);
        float tile = TileOf(m);
        vec2 uv = v_world.xy / tile;
        vec4 a1 = Albedo(m, uv), a2 = Albedo(m, mat2(0.8, 0.6, -0.6, 0.8) * uv * 0.23 + 0.37);
        vec4 s1 = Surface(m, uv);
        albedo += mix(a1.rgb, a2.rgb, 0.35) * tint * w;
        surf += s1 * w;
        wsum += w;
    }
    albedo /= max(wsum, 1e-4);
    surf /= max(wsum, 1e-4);
    // Large-scale variation: patches of richer / drier ground
    albedo *= 0.85 + 0.3 * Noise2(v_world.xy * 0.013) * (0.7 + 0.3 * Noise2(v_world.xy * 0.05));
    float rough = surf.b;
    float wet = photo.w;
    albedo *= mix(1.0, 0.65, wet);
    rough = mix(rough, 0.35, wet * 0.6);
    vec3 n = normalize(v_normal);
    vec3 nn = PerturbNormal(n, surf, 1.0 - smoothstep(300.0, 1500.0, dist) * 0.8);
    float sh = Shadow(v_world, n);
    vec3 c = Light(ToLinear(albedo), nn, v_world, rough, 0.0, surf.a, sh);
    fragColor = vec4(ToneMap(Fog(c, v_world)), 1.0);
}
