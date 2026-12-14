#version 440
// Materials of the things on the ground (render::ItemMaterial), lit by the sun and a sky/ground hemisphere, with
// sun highlights and sky reflections (metal, plastic, wet-looking bottles), procedural surface detail (wood grain,
// card fibre, printed labels, stencils, feathers) and darkening where objects meet the ground.
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec3 v_color;
layout(location = 3) flat in int v_mat;
layout(location = 4) in vec2 v_uv;
layout(location = 5) in vec3 v_tint;
layout(location = 6) in float v_height;
layout(location = 7) in vec3 v_objN;
layout(location = 0) out vec4 fragColor;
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
// ----

const int MAT_MATTE = 0, MAT_PLASTIC = 1, MAT_METAL = 2, MAT_WATER = 3, MAT_LABEL = 4, MAT_CARDBOARD = 5, MAT_WOOD = 6,
          MAT_BRASS = 7, MAT_SHADOW = 8, MAT_FLETCH = 9, MAT_PAINTED = 10, MAT_WATER_PACK = 11, MAT_BLADE = 12,
          MAT_CORD = 13, MAT_CAP = 14, MAT_CARTON = 15, MAT_LAMP = 16, MAT_GLOW = 17, MAT_CHAINLINK = 18, MAT_SANDBAG = 19,
          MAT_CONCRETE = 20, MAT_CORRUGATED = 21;

float Hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float Noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash(i), Hash(i + vec2(1.0, 0.0)), f.x), mix(Hash(i + vec2(0.0, 1.0)), Hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
float Box(vec2 p, vec2 lo, vec2 hi) { return step(lo.x, p.x) * step(lo.y, p.y) * step(p.x, hi.x) * step(p.y, hi.y); }

// What a shiny surface reflects: sky above the horizon, sunlit ground below, and the sun itself.
vec3 Environment(vec3 r) {
    vec3 horizon = mix(skyColor.rgb, vec3(1.0), 0.3);
    vec3 zenith = skyColor.rgb * vec3(0.72, 0.84, 1.08);
    vec3 ground = vec3(0.36, 0.34, 0.30);
    vec3 c = r.z > 0.0 ? mix(horizon, zenith, smoothstep(0.0, 0.7, r.z)) : mix(ground * 1.15, ground * 0.8, smoothstep(0.0, -0.5, r.z));
    return c + vec3(1.0, 0.94, 0.82) * sunLight.rgb * pow(max(dot(r, sunDir.xyz), 0.0), 600.0) * 8.0;
}

// Printed card or paper: a tinted background, a white panel with lines of "text", and a darker title bar.
vec3 Print(vec2 uv, vec3 base, float repeats) {
    vec3 c = base;
    vec2 q = vec2(fract(uv.x * repeats), uv.y);   // Twice round a can, once across a box face
    float panel = Box(q, vec2(0.08, 0.22), vec2(0.62, 0.78));
    c = mix(c, vec3(0.94, 0.93, 0.89), panel);
    float title = Box(q, vec2(0.12, 0.6), vec2(0.58, 0.72));
    c = mix(c, base * 0.55, title);
    float lines = Box(q, vec2(0.12, 0.28), vec2(0.5, 0.55)) * step(0.55, fract(q.y * 14.0)) * step(0.35, Noise(vec2(q.x * 40.0, floor(q.y * 14.0) * 7.0)));
    c = mix(c, vec3(0.15), lines * 0.8);
    float logo = smoothstep(0.075, 0.065, length(q - vec2(0.8, 0.5)));   // Brand roundel
    c = mix(c, mix(base, vec3(1.0), 0.6), logo);
    float trim = step(abs(q.y - 0.1), 0.012) + step(abs(q.y - 0.9), 0.012);
    return mix(c, vec3(0.82, 0.68, 0.3), clamp(trim, 0.0, 1.0) * 0.8);
}

void main() {
    if (v_mat == MAT_SHADOW) {   // Soft contact shadow under an object (an ellipse round its footprint)
        float r = v_uv.x;
        fragColor = vec4(0.0, 0.0, 0.0, 0.5 * (1.0 - smoothstep(0.5, 1.0, r)));
        return;
    }
    if (v_mat == MAT_GLOW) {     // Lamp light on the ground: bright under the lamp, fading out
        float r = v_uv.x;
        float a = pow(1.0 - clamp(r, 0.0, 1.0), 1.6) * 0.55;
        fragColor = vec4(v_tint, a);
        return;
    }
    if (v_mat == MAT_LAMP && max(v_tint.r, max(v_tint.g, v_tint.b)) > 0.6) {   // A lit lamp
        fragColor = vec4(v_tint * 1.6, 1.0);
        return;
    }
    if (v_mat == MAT_CHAINLINK) {   // Diamond mesh: wires, holes cut out
        float s = (v_world.x + v_world.y) * 0.7071;
        vec2 q = vec2(s + v_world.z, s - v_world.z) * 16.0;
        vec2 f = abs(fract(q) - 0.5);
        if (min(f.x, f.y) > 0.11) discard;
    }
    vec3 n = normalize(v_normal);
    vec3 V = normalize(camPos.xyz - v_world);
    if (dot(n, V) < 0.0) n = -n;   // Thin parts (vanes, blades, strings) are lit from the side seen
    vec3 L = sunDir.xyz;
    vec3 albedo = v_color;
    float rough = 0.85, metal = 0.0, f0 = 0.04, glow = 0.0;
    vec2 uv = v_uv;

    if (v_mat == MAT_PLASTIC) { rough = 0.38; f0 = 0.05; albedo *= 0.92 + 0.08 * Noise(uv * vec2(90.0, 90.0)); }
    else if (v_mat == MAT_METAL) {
        metal = 0.85; rough = 0.32;
        albedo *= 0.85 + 0.25 * Noise(vec2(uv.x * 4.0, uv.y * 160.0));   // Brushed
    }
    else if (v_mat == MAT_BRASS) { metal = 1.0; rough = 0.22; albedo = vec3(0.86, 0.66, 0.32) * (0.9 + 0.1 * Noise(uv * 50.0)); }
    else if (v_mat == MAT_WATER) {
        // Clear plastic full of water: mostly reflection and light passing through, with moulded ribs.
        rough = 0.06; f0 = 0.06;
        albedo = v_color * (0.78 + 0.1 * sin(uv.y * 90.0));
        glow = 0.35 * max(dot(-n, L), 0.0) + 0.12;   // Sunlight through the bottle
    }
    else if (v_mat == MAT_LABEL) { albedo = Print(uv, v_tint, 2.0); rough = 0.5; }
    else if (v_mat == MAT_CARTON) { albedo = Print(uv, v_tint, 1.0); rough = 0.55; }
    else if (v_mat == MAT_CAP) { albedo = v_tint * (0.88 + 0.12 * step(0.5, fract(uv.x * 36.0))); rough = 0.35; f0 = 0.05; }
    else if (v_mat == MAT_CARDBOARD) {
        albedo *= 0.82 + 0.22 * Noise(uv * vec2(140.0, 18.0)) + 0.06 * Noise(uv * 400.0);
        if (abs(v_objN.z) < 0.5) {   // Sides: a printed band with a white panel
            float band = Box(uv, vec2(0.0, 0.36), vec2(1.0, 0.64));
            albedo = mix(albedo, v_tint * 0.9, band);
            albedo = mix(albedo, vec3(0.92, 0.9, 0.85), Box(uv, vec2(0.08, 0.4), vec2(0.32, 0.6)));
            albedo = mix(albedo, vec3(0.1), Box(uv, vec2(0.38, 0.47), vec2(0.86, 0.53)) * step(0.5, fract(uv.x * 30.0)) * 0.7);
        } else if (v_objN.z > 0.5) {   // Top: packing tape along the seam
            float tape = Box(uv, vec2(0.0, 0.44), vec2(1.0, 0.56));
            albedo = mix(albedo, albedo * 1.15 + vec3(0.04), tape);
            rough = mix(rough, 0.25, tape);
            albedo = mix(albedo, albedo * 0.6, smoothstep(0.006, 0.0, abs(uv.y - 0.5)));
        }
        rough = min(rough, 0.92);
    }
    else if (v_mat == MAT_WOOD) {
        float grain = Noise(vec2(uv.x * 6.0, uv.y * 70.0));
        float rings = sin((uv.x * 3.0 + grain * 1.6 + uv.y * 2.0) * 18.0) * 0.5 + 0.5;
        albedo *= 0.78 + 0.18 * rings + 0.12 * grain;
        rough = 0.5; f0 = 0.045;   // Oiled / varnished
    }
    else if (v_mat == MAT_FLETCH) { albedo = v_tint * (0.85 + 0.15 * sin(uv.x * 260.0)); rough = 0.65; }
    else if (v_mat == MAT_PAINTED) {
        rough = 0.5; f0 = 0.05;
        float edge = 1.0 - smoothstep(0.0, 0.05, min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y)));
        albedo = mix(albedo, vec3(0.45, 0.45, 0.43), edge * 0.45 * Noise(uv * 60.0));   // Worn edges
        if (abs(v_objN.y) > 0.5 && abs(v_objN.z) < 0.5) {   // Stencilled markings on the long sides
            vec2 g = floor(vec2(uv.x * 26.0, uv.y * 7.0));
            float text = Box(uv, vec2(0.1, 0.42), vec2(0.9, 0.7)) * step(0.42, Hash(g)) * step(0.2, fract(uv.x * 26.0)) * step(0.25, fract(uv.y * 7.0));
            albedo = mix(albedo, vec3(0.86, 0.76, 0.22), text * 0.9);
        }
    }
    else if (v_mat == MAT_WATER_PACK) {
        // Shrink-wrapped bottles: columns of bottles round the sides, caps on top, a printed band.
        rough = 0.12; f0 = 0.06;
        if (abs(v_objN.z) < 0.5) {
            float count = abs(v_objN.y) > 0.5 ? 6.0 : 4.0;
            float x = fract(uv.x * count) - 0.5;
            vec3 t = normalize(cross(vec3(0.0, 0.0, 1.0), n));
            n = normalize(n + t * x * 1.8);                       // Each bottle's curve
            albedo = v_color * (0.75 + 0.1 * sin(uv.y * 60.0)) * (1.0 - 0.45 * smoothstep(0.38, 0.5, abs(x)));
            float band = Box(uv, vec2(0.0, 0.42), vec2(1.0, 0.62));
            albedo = mix(albedo, mix(v_tint, vec3(0.95), step(0.5, fract(uv.x * count + 0.25)) * 0.6), band);
            glow = 0.12;
        } else if (v_objN.z > 0.5) {
            vec2 cell = fract(uv * vec2(6.0, 4.0)) - 0.5;
            float cap = smoothstep(0.27, 0.23, length(cell));
            albedo = mix(v_color * 0.7, v_tint, cap);
            glow = 0.1 * (1.0 - cap);
        }
    }
    else if (v_mat == MAT_BLADE) {
        metal = 0.9; rough = 0.2;
        albedo *= 0.85 + 0.2 * Noise(vec2(uv.x * 220.0, uv.y * 6.0));
        float edge = 1.0 - smoothstep(0.04, 0.22, uv.y);           // Honed edge, brighter
        albedo = mix(albedo, vec3(0.86, 0.87, 0.9), edge * 0.7);
        rough = mix(rough, 0.1, edge);
    }
    else if (v_mat == MAT_LAMP) { albedo = vec3(0.55); rough = 0.2; }
    else if (v_mat == MAT_CHAINLINK) { metal = 0.7; rough = 0.45; }
    else if (v_mat == MAT_SANDBAG) {
        albedo *= 0.82 + 0.18 * step(0.5, fract(v_world.z * 90.0 + step(0.5, fract((v_world.x + v_world.y) * 90.0)) * 0.5)) + 0.12 * Noise(v_world.xy * 7.0 + v_world.z);
        rough = 0.95;
    }
    else if (v_mat == MAT_CONCRETE) { albedo *= 0.85 + 0.2 * Noise((v_world.xy + v_world.z) * 6.0) - 0.08 * Noise(v_world.xy * 40.0); rough = 0.9; }
    else if (v_mat == MAT_CORRUGATED) {
        float s = (v_world.x + v_world.y) * 0.7071;
        if (abs(v_objN.z) < 0.5) {
            vec3 t = normalize(cross(vec3(0.0, 0.0, 1.0), n));
            n = normalize(n + t * 0.5 * sin(s * 82.0));
        }
        albedo *= 0.8 + 0.3 * Noise(vec2(s * 3.0, v_world.z * 2.0));   // Weathering
        metal = 0.55; rough = 0.5;
    }
    else if (v_mat == MAT_CORD) { albedo *= 0.7 + 0.3 * (sin((uv.y * 140.0 + uv.x * 6.2832 * 2.0)) * 0.5 + 0.5); rough = 0.95; }
    else { rough = 0.85; }

    // Lighting: sky/ground hemisphere and sun, Blinn-Phong highlight, Fresnel-weighted reflection.
    float ndl = max(dot(n, L), 0.0);
    float nv = max(dot(n, V), 0.0);
    float ao = mix(0.6, 1.0, smoothstep(0.0, 0.09, v_height));     // Where it meets the ground
    vec3 sun = vec3(1.0, 0.96, 0.88) * sunLight.rgb;   // Sun by day, moon by night
    vec3 hemi = mix(vec3(0.34, 0.32, 0.28), vec3(0.72, 0.80, 0.88) * 1.08, n.z * 0.5 + 0.5) * ambLight.rgb;
    vec3 F0 = mix(vec3(f0), albedo, metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - nv, 5.0);
    float shininess = exp2(10.0 * (1.0 - rough) + 1.0);
    vec3 H = normalize(L + V);
    float spec = pow(max(dot(n, H), 0.0), shininess) * (shininess + 8.0) / 25.0;
    vec3 diffuse = albedo * (1.0 - metal) * (hemi * world.z * 1.85 * ao + sun * ndl * (1.0 - world.z) * 1.05);
    vec3 c = diffuse + F * sun * spec * ndl + Environment(reflect(-V, n)) * F * mix(0.12, 1.0, (1.0 - rough) * (1.0 - rough)) * ao;
    c += albedo * glow;
    float fog = 1.0 - exp(-length(v_world - camPos.xyz) / world.y);
    fragColor = vec4(mix(c, skyColor.rgb, clamp(fog, 0.0, 0.85)), 1.0);
}
