#version 440
// People's 3D bodies: photographed skin, clothes and hair (texture array layers, render/AvatarPack.h) with normal
// maps, varied per person (clothes recoloured above and below the hips, grey hair with age) and, for zombies, the
// same person dead: grey-green mottled skin, veins, rot and open wounds, milky eyes, blood round the mouth and down
// the front, dirty, bloodied and torn clothes and thinning hair, all worse as the zombie decays. Stains are placed
// in the bind pose (v_bind, cm) so they stay put as the body moves.
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec4 v_tangent;
layout(location = 3) in vec2 v_uv;
layout(location = 4) flat in ivec3 v_info;    // layer, region, flags
layout(location = 5) in vec3 v_bind;          // cm: x the figure's left, y up, z forward
layout(location = 6) flat in vec4 v_top;
layout(location = 7) flat in vec4 v_bottom;
layout(location = 8) flat in vec4 v_extra;    // seed, eye height, hip height (cm)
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
layout(binding = 4) uniform sampler2DArray colorTex;    // rgb; a: skin mask (skin layers) or coverage (hair)
layout(binding = 5) uniform sampler2DArray normalTex;   // xy of a tangent-space normal

const int AR_EYE = 1, AR_MOUTH = 2, AR_HAND = 3;
const int AL_SKIN = 1, AL_ALPHA_TEST = 2, AL_HAIR = 4, AL_CLOTHES = 8;

float Hash3(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }
float Noise3(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = mix(mix(Hash3(i), Hash3(i + vec3(1, 0, 0)), f.x), mix(Hash3(i + vec3(0, 1, 0)), Hash3(i + vec3(1, 1, 0)), f.x), f.y);
    float b = mix(mix(Hash3(i + vec3(0, 0, 1)), Hash3(i + vec3(1, 0, 1)), f.x), mix(Hash3(i + vec3(0, 1, 1)), Hash3(i + vec3(1, 1, 1)), f.x), f.y);
    return mix(a, b, f.z);
}
float Fbm(vec3 p) { return 0.55 * Noise3(p) + 0.3 * Noise3(p * 2.03 + 17.0) + 0.15 * Noise3(p * 4.1 + 41.0); }

// Turns the hue (fraction of a circle) about the grey axis, then scales saturation and value.
vec3 Recolor(vec3 c, vec3 hsv) {
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    vec3 g = vec3(l);
    vec3 d = c - g;
    float a = hsv.x * 6.2831853;
    vec3 k = vec3(0.57735);
    d = d * cos(a) + cross(k, d) * sin(a) + k * dot(k, d) * (1.0 - cos(a));
    return max((g + d * hsv.y) * hsv.z, vec3(0.0));
}

void main() {
    int layer = v_info.x, region = v_info.y, flags = v_info.z;
    vec4 tex = texture(colorTex, vec3(v_uv, float(layer)));
    float decay = v_bottom.w;                 // < 0: alive
    bool zombie = decay >= 0.0;
    float dead = zombie ? 0.4 + 0.6 * decay : 0.0;   // Even a fresh zombie is plainly dead
    vec3 seed = vec3(v_extra.x * 97.0, v_extra.x * 57.0, v_extra.x * 31.0);
    vec3 b = v_bind;

    if ((flags & AL_ALPHA_TEST) != 0) {       // Hair and lashes: cut out, thinning on zombies
        float thr = 0.45 + (zombie ? 0.45 * decay * Noise3(b * 0.6 + seed) : 0.0);
        if (tex.a < thr) discard;
    }
    vec3 albedo = tex.rgb;
    float skin = (flags & AL_SKIN) != 0 ? tex.a : 0.0;
    bool hairLayer = (flags & AL_HAIR) != 0;
    // Hair painted on the head's own texture: not skin, above the eyes or at the back of the head.
    float headHair = (flags & (AL_SKIN | AL_CLOTHES)) == AL_SKIN && region == 0
                     ? (1.0 - smoothstep(0.25, 0.5, skin)) * smoothstep(v_extra.y - 4.0, v_extra.y + 2.0, b.y + max(0.0, -b.z) * 0.8) : 0.0;

    // Clothes: recoloured above and below the hips.
    float cloth = (flags & AL_CLOTHES) != 0 ? 1.0 - smoothstep(0.35, 0.65, skin) : 0.0;
    if (cloth > 0.0) {
        float upper = smoothstep(v_extra.z - 5.0, v_extra.z + 5.0, b.y);
        vec3 rc = mix(Recolor(albedo, v_bottom.xyz), Recolor(albedo, v_top.xyz), upper);
        albedo = mix(albedo, rc, cloth);
    }
    // Grey hair with age.
    float hair = hairLayer ? 1.0 : headHair;
    if (hair > 0.0 && v_top.w > 0.0) {
        float l = dot(albedo, vec3(0.299, 0.587, 0.114));
        vec3 grey = vec3(0.32 + 0.75 * l) * vec3(1.0, 0.99, 0.97);
        albedo = mix(albedo, grey, v_top.w * hair * (0.75 + 0.25 * Noise3(b * 1.7)));
    }

    float wet = 0.0;   // Glistening: blood and open flesh
    if (zombie) {
        // Skin: drained grey-green, mottled, veined; rot and open wounds as it decays.
        if (skin > 0.0) {
            float l = dot(albedo, vec3(0.299, 0.587, 0.114));
            vec3 dull = mix(albedo, vec3(l), 0.78) * vec3(0.80, 0.93, 0.74) * (1.08 - 0.2 * dead);
            float mottle = Fbm(b * 0.09 + seed);
            dull = mix(dull, dull * vec3(0.78, 0.68, 0.82), smoothstep(0.45, 0.75, mottle) * 0.6);   // Bruised, livid
            float vein = pow(1.0 - abs(Noise3(b * 0.32 + seed) * 2.0 - 1.0), 14.0);
            dull = mix(dull, vec3(0.22, 0.24, 0.32), vein * 0.45 * dead);
            float rot = smoothstep(0.72 - 0.3 * decay, 0.86 - 0.25 * decay, Fbm(b * 0.05 + seed + 5.0));
            dull = mix(dull, vec3(0.26, 0.21, 0.13), rot * (0.4 + 0.5 * decay));
            float wound = smoothstep(0.83 - 0.22 * decay, 0.88 - 0.2 * decay, Fbm(b * 0.11 + seed + 23.0));
            vec3 flesh = mix(vec3(0.42, 0.06, 0.05), vec3(0.24, 0.03, 0.03), Noise3(b * 1.3));
            dull = mix(dull, flesh, wound);
            wet = max(wet, wound * 0.8);
            albedo = mix(albedo, dull, skin);
        }
        if (region == AR_EYE) albedo = mix(albedo, vec3(0.80, 0.82, 0.76) * (0.85 + 0.15 * Noise3(b * 3.0)), 0.88);   // Milky
        // Blood: round the mouth, down the chin and the front.
        float mouth = region == AR_MOUTH ? 0.9 * smoothstep(0.25, 0.55, Noise3(b * 0.6 + seed)) : 0.0;
        float runLow = max(v_extra.z + 10.0, v_extra.y - 45.0 * Noise3(vec3(b.x * 0.3, 3.0, seed.y)));   // How far it ran
        float drip = (1.0 - smoothstep(-1.0, 3.0, abs(b.x) - 4.0 * Noise3(vec3(b.x * 0.4, 0.0, seed.x)))) * step(0.0, b.z)
                   * (1.0 - smoothstep(v_extra.y - 9.0, v_extra.y - 3.0, b.y)) * smoothstep(v_extra.z + 5.0, runLow, b.y);
        float spatter = smoothstep(0.64, 0.7, Fbm(b * 0.07 + seed + 11.0)) * smoothstep(-4.0, 2.0, b.z) * step(v_extra.z, b.y);
        float blood = max(mouth, max(drip * 0.85, spatter * 0.8)) * (1.0 - hair);
        albedo = mix(albedo, mix(vec3(0.33, 0.03, 0.03), vec3(0.16, 0.02, 0.02), Noise3(b * 0.9)), blood);
        wet = max(wet, blood * 0.6);
        // Clothes: dirt, stains and tears showing grey flesh through.
        if (cloth > 0.0) {
            float dirt = Fbm(b * 0.07 + seed + 3.0);
            albedo = mix(albedo, albedo * vec3(0.55, 0.47, 0.37), cloth * smoothstep(0.3, 0.8, dirt) * (0.45 + 0.5 * decay));
            float stain = smoothstep(0.7, 0.76, Fbm(b * 0.05 + seed + 7.0));   // Old blood, dried brown
            albedo = mix(albedo, vec3(0.24, 0.09, 0.05), cloth * stain * 0.7);
            float tn = Fbm(b * 0.16 + seed + 31.0), edge = 0.82 - 0.2 * decay;
            float tear = smoothstep(edge, edge + 0.02, tn) * step(0.15, decay);       // Rips: grey flesh in shadow,
            float fray = smoothstep(edge - 0.03, edge, tn) * (1.0 - tear) * step(0.15, decay);   // a frayed dark rim
            albedo = mix(albedo, albedo * 0.5, cloth * fray);
            albedo = mix(albedo, vec3(0.2, 0.19, 0.15) * (0.7 + 0.3 * Noise3(b)), cloth * tear);
        }
        if (hair > 0.0) albedo = mix(albedo, albedo * vec3(0.7, 0.68, 0.62), hair * dead * 0.6);   // Matted, dirty
    }

    // Normal mapping.
    vec3 n = normalize(v_normal);
    vec3 t = normalize(v_tangent.xyz - n * dot(n, v_tangent.xyz));
    vec3 bt = cross(n, t) * (v_tangent.w < 0.0 ? -1.0 : 1.0);
    vec2 nm = texture(normalTex, vec3(v_uv, float(layer))).xy * 2.0 - 1.0;
    vec3 nt = vec3(nm * 0.9, sqrt(max(0.0, 1.0 - dot(nm, nm))));
    n = normalize(t * nt.x + bt * nt.y + n * nt.z);
    vec3 V = normalize(camPos.xyz - v_world);
    if (dot(n, V) < 0.0 && hairLayer) n = -n;   // Hair cards are seen from both sides
    vec3 L = sunDir.xyz;

    // Lighting as for the things on the ground (item.frag): hemisphere, sun, a soft highlight; skin a little
    // translucent (light wraps round), wet blood and flesh shinier.
    float wrap = skin * (zombie ? 0.1 : 0.3);
    float ndl = max((dot(n, L) + wrap) / (1.0 + wrap), 0.0);
    float nv = max(dot(n, V), 0.0);
    vec3 sun = vec3(1.0, 0.96, 0.88) * sunLight.rgb;   // Sun by day, moon by night
    vec3 hemi = mix(vec3(0.34, 0.32, 0.28), vec3(0.72, 0.80, 0.88) * 1.08, n.z * 0.5 + 0.5) * ambLight.rgb;
    float rough = mix(mix(0.8, 0.55, skin), 0.2, wet);
    if (hairLayer) rough = 0.45;
    float shininess = exp2(10.0 * (1.0 - rough) + 1.0);
    vec3 H = normalize(L + V);
    float F = 0.04 + 0.96 * pow(1.0 - nv, 5.0);
    float spec = pow(max(dot(n, H), 0.0), shininess) * (shininess + 8.0) / 25.0 * mix(0.25, 1.0, 1.0 - rough);
    float ao = mix(0.72, 1.0, smoothstep(0.0, 40.0, b.y));   // Feet darker where they meet the ground
    vec3 c = albedo * (hemi * world.z * 1.85 * ao + sun * ndl * (1.0 - world.z) * 1.05) + sun * spec * ndl * F * 1.5;
    float fog = 1.0 - exp(-length(v_world - camPos.xyz) / world.y);
    fragColor = vec4(mix(c, skyColor.rgb, clamp(fog, 0.0, 0.85)), 1.0);
}
