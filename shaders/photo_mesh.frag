#version 440
// Photo-realistic surfaces: textured materials with normal maps, windows drawn into walls (glass reflecting the sky,
// frames, glazing bars, sills, shutters, shop fronts, lit at night), lane markings and crossings on roads, wet ground
// after rain, soot on damaged buildings and rubble on ruins.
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

const int WIN_HOUSE = 0, WIN_APARTMENT = 1, WIN_SHOP = 2, WIN_INDUSTRIAL = 3, WIN_CIVIC = 4;

// Keep in step with WindowRect in render/PhotoWorld.cpp.
void WindowRect(int style, int fl, float bayW, float floorH, out float halfW, out float sill, out float head) {
    halfW = 0.0; sill = 0.0; head = 0.0;
    if (style == WIN_HOUSE) { halfW = 0.5; sill = 0.9; head = 2.2; }
    else if (style == WIN_APARTMENT) { halfW = 0.75; sill = 0.9; head = 2.3; }
    else if (style == WIN_SHOP) { if (fl == 0) { halfW = bayW * 0.5 - 0.12; sill = 0.45; head = 3.0; } else { halfW = bayW * 0.5 - 0.35; sill = 1.0; head = 2.8; } }
    else if (style == WIN_INDUSTRIAL) { halfW = bayW * 0.5 - 0.6; sill = floorH - 1.7; head = floorH - 0.5; }
    else if (style == WIN_CIVIC) { halfW = 0.8; sill = 0.9; head = 2.9; }
}

float Band(float x, float lo, float hi, float aa) { return smoothstep(lo - aa, lo + aa, x) * (1.0 - smoothstep(hi - aa, hi + aa, x)); }

void main() {
    int m = v_mat;
    vec3 n = normalize(v_normal);
    vec3 V = normalize(camPos.xyz - v_world);
    if (dot(n, V) < 0.0 && v_mode != PMODE_WALL) n = -n;   // Thin parts are lit from the side seen
    float tile = TileOf(m);
    vec2 uv = v_uv / tile;
    vec4 alb = Albedo(m, uv);
    if (v_mode == PMODE_CUTOUT && alb.a < 0.5) discard;
    vec4 surf = Surface(m, uv);
    vec3 albedo = alb.rgb * v_tint;
    float rough = surf.b, ao = surf.a, metal = (m == PM_METAL) ? 0.75 * (1.0 - smoothstep(0.6, 0.9, rough)) : 0.0;
    float bump = 1.0;
    vec3 emit = vec3(0.0);
    int code = v_status >= 0 ? (v_status & 3) : 0;

    if (v_mode == PMODE_ROAD) {
        // Asphalt is sampled at world x, y (u, v); markings use across / along / width / past-junction from v_prm.
        float across = v_prm.x, along = v_prm.y, width = v_prm.z, past = v_prm.w;
        int type = int(v_tint.r * 255.0 + 0.5);
        bool walks = v_tint.g > 0.5;
        albedo = alb.rgb;
        // Tyre tracks: slightly darker, smoother bands where wheels run
        if (across >= 0.0 && width > 4.0) {
            float lane = width > 9.0 ? width * 0.25 : width * 0.5;
            float k = abs(mod(across, lane) - lane * 0.5);
            float track = Band(k, 0.55, 1.1, 0.2);
            albedo *= 1.0 - 0.10 * track; rough -= 0.12 * track;
        }
        float paint = 0.0;
        vec3 paintC = vec3(0.92, 0.92, 0.88);
        float aa = fwidth(across) * 0.75 + 0.01, aaL = fwidth(along) * 0.75 + 0.01;
        if (across >= 0.0 && past >= 0.0) {
            float c = across - width * 0.5;
            if (walks && past < 3.0) {   // Zebra crossing at the junction mouth
                float bar = Band(fract(across / 0.9), 0.0, 0.55, aa / 0.9) * Band(across, 0.4, width - 0.4, aa);
                paint = max(paint, bar * Band(past, 0.4, 2.8, aaL));
                if (type >= 3) paint = max(paint, Band(past, 3.2, 3.6, aaL) * step(0.0, c));   // Stop line
            } else if (type == 2) {     // Tertiary: dashed yellow centre line
                paint = Band(c, -0.06, 0.06, aa) * Band(fract(along / 12.0), 0.0, 0.35, aaL / 12.0);
                paintC = vec3(0.86, 0.68, 0.18);
            } else if (type == 3 || type == 4 || type == 5) {   // Secondary, primary, trunk: double yellow, edge lines
                float dy = Band(abs(c), 0.06, 0.17, aa);
                if (dy > 0.0) { paint = dy; paintC = vec3(0.86, 0.68, 0.18); }
                paint = max(paint, Band(across, 0.3, 0.42, aa) + Band(across, width - 0.42, width - 0.3, aa));
                if (type >= 4) paint = max(paint, Band(abs(abs(c) - width * 0.25), -0.06, 0.06, aa) * Band(fract(along / 12.0), 0.0, 0.33, aaL / 12.0));
            } else if (type == 6) {     // Interstate carriageway: yellow left edge, white right edge, dashed lanes
                float y = Band(across, 0.6, 0.75, aa);
                if (y > 0.0) { paint = y; paintC = vec3(0.86, 0.68, 0.18); }
                paint = max(paint, Band(across, width - 0.75, width - 0.6, aa));
                float lanePos = mod(across - 0.6, 3.6);
                if (across > 2.0 && across < width - 2.0) paint = max(paint, Band(lanePos, -0.07, 0.07, aa) * Band(fract(along / 12.0), 0.0, 0.25, aaL / 12.0));
            }
        }
        float wear = 0.65 + 0.35 * Noise2(v_world.xy * 1.7);
        albedo = mix(albedo, paintC, paint * wear);
        rough = mix(rough, 0.6, paint);
        bump = mix(1.0, 0.3, paint);
    }

    if (v_mode == PMODE_WALL) {
        // Foundation band at the foot of the wall
        float found = 1.0 - smoothstep(0.3, 0.33, v_uv.y);
        if (found > 0.0) {
            vec4 ca = Albedo(PM_CONCRETE, v_uv / 3.0);
            albedo = mix(albedo, ca.rgb * vec3(0.78, 0.77, 0.75), found);
            rough = mix(rough, 0.9, found);
        }
        int code0 = int(v_prm.x + 0.5);
        int bays = code0 & 63, floors = code0 >> 6;
        int style = int(v_prm.w + 0.5) & 7;
        bool shutters = ((int(v_prm.w + 0.5) >> 3) & 1) == 1;
        float floorH = float(int(v_prm.w + 0.5) >> 4) * 0.1;
        float bayW = v_prm.z;
        if (bays > 0 && floors > 0 && floorH > 0.5) {
            float fx = (v_uv.x - v_prm.y) / bayW;
            float bi = floor(fx), fi = floor(v_uv.y / floorH);
            if (bi >= 0.0 && bi < float(bays) && fi >= 0.0 && fi < float(floors)) {
                float halfW, sill, head;
                WindowRect(style, int(fi), bayW, floorH, halfW, sill, head);
                float x = (fract(fx) - 0.5) * bayW, y = v_uv.y - fi * floorH;
                float ax = abs(x);
                vec2 pw = fwidth(v_uv) * 0.75 + 0.002;
                float key = Hash12(vec2(bi, fi) + v_bid * 1.37);
                float frameW = style == WIN_SHOP && fi < 0.5 ? 0.06 : 0.07;
                float outer = Band(ax, -1.0, halfW, pw.x) * Band(y, sill, head, pw.y);
                float glass = Band(ax, -1.0, halfW - frameW, pw.x) * Band(y, sill + frameW, head - frameW, pw.y);
                if (outer > 0.0) {
                    vec3 trim = vec3(0.92, 0.91, 0.88);
                    if (style == WIN_SHOP || style == WIN_INDUSTRIAL) trim = vec3(0.22, 0.23, 0.25);
                    if (style == WIN_CIVIC) trim = vec3(0.85, 0.84, 0.80);
                    albedo = mix(albedo, trim, outer); rough = mix(rough, 0.45, outer); bump = mix(bump, 0.2, outer);
                    // Glazing bars: houses have divided lights in two sashes, civic tall windows a cross
                    float bars = 0.0;
                    if (style == WIN_HOUSE) {
                        float mid = (sill + head) * 0.5;
                        bars = max(Band(abs(y - mid), -1.0, 0.035, pw.y), Band(ax, -1.0, 0.018, pw.x));
                        bars = max(bars, Band(abs(y - (sill + mid) * 0.5), -1.0, 0.012, pw.y) + Band(abs(y - (mid + head) * 0.5), -1.0, 0.012, pw.y));
                    } else if (style == WIN_CIVIC) bars = max(Band(ax, -1.0, 0.025, pw.x), Band(abs(y - (sill + (head - sill) * 0.65)), -1.0, 0.025, pw.y));
                    else if (style == WIN_APARTMENT) bars = Band(abs(x - halfW * 0.1), -1.0, 0.025, pw.x);
                    else if (style == WIN_SHOP) bars = Band(abs(ax - halfW * 0.5), -1.0, 0.03, pw.x) * (fi < 0.5 ? 1.0 : 0.0) + Band(abs(y - 2.5), -1.0, 0.03, pw.y) * (fi < 0.5 ? 1.0 : 0.0);
                    float g = glass * (1.0 - clamp(bars, 0.0, 1.0));
                    // Glass: the sky mirrored over a dim room (curtains, blinds), each window its own
                    vec3 R = reflect(-V, n);
                    vec3 refl = SkyRadiance(R);
                    vec3 room = mix(vec3(0.05, 0.05, 0.05), vec3(0.20, 0.17, 0.14), key) * (0.6 + 0.4 * smoothstep(sill, head, y));
                    if (key > 0.7 && style != WIN_SHOP && style != WIN_INDUSTRIAL) room = mix(room, vec3(0.65, 0.6, 0.52), 0.7 * Band(y, head - 0.35 - 0.6 * fract(key * 7.0), head, 0.02));   // Blind half down
                    bool broken = code == 1 && key < 0.35;
                    if (broken) room = vec3(0.02);
                    float fres = 0.04 + 0.96 * pow(1.0 - max(dot(n, V), 0.0), 5.0);
                    vec3 glassC = room;
                    albedo = mix(albedo, glassC, g);
                    rough = mix(rough, 0.05, g); metal = mix(metal, 0.0, g); bump = mix(bump, 0.0, g);
                    ao = mix(ao, 1.0, g);
                    emit += g * refl * mix(0.08, 1.0, fres) * (broken ? 0.1 : 1.0);
                    if (sunLight.a > 0.0 && key < 0.45 && !broken && ((v_status >> 8) & 1) != 0) emit += g * sunLight.a * mix(vec3(1.0, 0.70, 0.36), vec3(1.0, 0.86, 0.60), key * 2.0) * 1.4;
                    // Sill below
                    float sillB = Band(ax, -1.0, halfW + 0.06, pw.x) * Band(y, sill - 0.07, sill, pw.y);
                    albedo = mix(albedo, vec3(0.80, 0.79, 0.76), sillB);
                }
                if (shutters && style == WIN_HOUSE) {   // Louvred shutters either side
                    float sh = Band(ax, halfW + 0.03, halfW + 0.45, pw.x) * Band(y, sill, head, pw.y);
                    if (sh > 0.0) {
                        int k = int(fract(v_bid * 0.618) * 5.0);
                        vec3 sc = k == 0 ? vec3(0.04, 0.04, 0.045) : k == 1 ? vec3(0.06, 0.13, 0.08) : k == 2 ? vec3(0.06, 0.08, 0.16) : k == 3 ? vec3(0.22, 0.06, 0.06) : vec3(0.85, 0.85, 0.82);
                        float louvre = 0.75 + 0.25 * smoothstep(0.3, 0.7, fract(y / 0.06));
                        albedo = mix(albedo, sc * louvre, sh); rough = mix(rough, 0.5, sh); bump = mix(bump, 0.2, sh);
                    }
                }
                if (style == WIN_SHOP && fi < 0.5) {   // Fascia / sign band above the shop front
                    float sign = Band(y, head + 0.1, head + 0.6, pw.y);
                    vec3 sc = mix(vec3(0.15, 0.2, 0.35), vec3(0.55, 0.12, 0.10), fract(v_bid * 0.37));
                    albedo = mix(albedo, sc, sign * 0.85); rough = mix(rough, 0.4, sign);
                }
            }
        }
        if (code == 1) {   // Siege damage: soot and grime streaks
            float soot = smoothstep(0.45, 0.8, Noise2(v_world.xy * 0.4 + v_world.z * 0.3) * 0.7 + Noise2(vec2(v_world.x + v_world.y, v_world.z) * 1.3) * 0.3);
            albedo *= 1.0 - 0.6 * soot;
        }
    }

    if (code == 2) {   // Ruin: broken masonry and dust
        vec4 r1 = Albedo(PM_ROCK, v_world.xy / 3.0), r2 = Albedo(PM_BRICK, v_world.xy / 1.7 + v_world.z);
        albedo = mix(r1.rgb, r2.rgb, step(0.55, Noise2(v_world.xy * 0.7))) * 0.75;
        rough = 0.95; metal = 0.0; emit = vec3(0.0);
    }

    // Ground wet after rain: darker and glossier on open horizontal surfaces, puddles on roads
    float wet = photo.w * smoothstep(0.6, 0.9, n.z);
    if (wet > 0.0 && m != PM_WATER) {
        float puddle = v_mode == PMODE_ROAD ? smoothstep(0.55, 0.7, Noise2(v_world.xy * 0.12) * 0.7 + Noise2(v_world.xy * 0.5) * 0.3) : 0.0;
        albedo *= mix(1.0, 0.55, wet);
        rough = mix(rough, 0.18, wet * 0.8);
        rough = mix(rough, 0.02, puddle * wet);
        bump = mix(bump, 0.0, puddle * wet);
    }

    vec3 nn = PerturbNormal(n, surf, bump);
    vec3 lin = ToLinear(albedo);
    float sh = Shadow(v_world, n);
    vec3 c = Light(lin, nn, v_world, clamp(rough, 0.02, 1.0), metal, ao, sh) + emit;
    fragColor = vec4(ToneMap(Fog(c, v_world)), 1.0);
}
