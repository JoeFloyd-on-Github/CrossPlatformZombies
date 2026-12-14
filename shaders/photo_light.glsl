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
