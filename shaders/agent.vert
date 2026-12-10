#version 440
// One instance per human/zombie. The previous and latest sim positions and up to two corners turned in between
// are uploaded; the figure walks along that path by the interpolation alpha, so motion stays smooth (and goes
// round buildings) between steps without any per-frame CPU work. The fragment shader draws the pose.
layout(location = 0) in vec2 corner;        // Quad corner, -1..1
layout(location = 1) in vec4 prevCur;       // prev x, prev y, cur x, cur y (metres)
layout(location = 2) in vec4 via;           // corner 1 x, y, corner 2 x, y (copies of prev/cur when it went straight)
layout(location = 3) in vec4 heightSize;    // prev z, cur z, size (m), minimum size (px)
layout(location = 4) in vec4 color;         // clothing
layout(location = 5) in vec4 anim;          // x: AF_* flags, y: action + 16 x hand weapon, z: facing angle (2 pi), w: seed
layout(location = 0) out vec2 v_corner;
layout(location = 1) out vec4 v_color;
layout(location = 2) out float v_px;      // Figure height on screen (pixels)
layout(location = 3) flat out ivec2 v_kind;   // flags, action byte
layout(location = 4) out vec4 v_pose;     // x: walk phase 0..1, y: moving (0/1), z: facing on screen (-1 left .. 1 right), w: walking away (0/1)
layout(location = 5) out float v_seed;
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
const int AF_ZOMBIE = 1, AF_INSIDE = 2, AF_FACE = 64, AF_RUN = 128;

void main() {
    // Where along prev -> corner 1 -> corner 2 -> cur the figure is now, and which way it is going.
    float a = params.x;
    vec2 p0 = prevCur.xy, p1 = via.xy, p2 = via.zw, p3 = prevCur.zw;
    float l1 = length(p1 - p0), l2 = length(p2 - p1), l3 = length(p3 - p2), total = l1 + l2 + l3;
    float s = a * total;
    vec2 pos = p3, dir = vec2(0.0);
    if (total > 1e-4) {
        if (s <= l1) { pos = mix(p0, p1, l1 > 1e-6 ? s / l1 : 1.0); dir = p1 - p0; }
        else if (s <= l1 + l2) { pos = mix(p1, p2, l2 > 1e-6 ? (s - l1) / l2 : 1.0); dir = p2 - p1; }
        else { pos = mix(p2, p3, l3 > 1e-6 ? (s - l1 - l2) / l3 : 1.0); dir = p3 - p2; }
    }
    float z = mix(heightSize.x, heightSize.y, total > 1e-4 ? s / total : 1.0);
    int flags = int(anim.x * 255.0 + 0.5);
    bool moving = total > 0.05 && a < 0.999;
    if ((flags & AF_FACE) != 0 || length(dir) < 1e-4) {
        float ang = anim.z * 6.2831853;
        dir = (flags & AF_FACE) != 0 ? vec2(cos(ang), sin(ang)) : vec2(0.0);
    }

    vec3 ground = vec3(pos, z);
    vec4 clip = viewProj * vec4(ground, 1.0);
    float w = max(clip.w, 1e-3);
    // Facing on screen: project a metre along the heading.
    float side = 0.0, away = 0.0;
    if (length(dir) > 1e-6) {
        vec4 c2 = viewProj * vec4(ground + vec3(normalize(dir), 0.0), 1.0);
        vec2 sd = (c2.xy / max(c2.w, 1e-3) - clip.xy / w) * params.yz;
        float sl = length(sd);
        if (sl > 1e-6) { side = sd.x / sl; away = sd.y > 0.0 ? 1.0 : 0.0; }
    }

    // Sizes are exaggerated (x1.6) to read at a distance; close up, where 3D bodies take over, back to true size.
    float px = heightSize.z * params.w * 0.5 * params.z / w;
    float hPx = max(heightSize.w, px * mix(1.0, 1.0 / 1.6, smoothstep(12.0, 26.0, px / 1.6)));
    const float aspect = 0.6;                          // Half-width / height: room for reaching arms and weapons
    clip.x += corner.x * hPx * aspect * 2.0 / params.y * clip.w;
    clip.y += (corner.y + 1.0) * 0.5 * hPx * 2.0 / params.z * clip.w;
    // Never lost in the road surface; people indoors are drawn through the roof (no depth test) a little behind.
    clip.z -= 0.002 * clip.w;
    v_corner = corner;
    v_color = color;
    v_px = hPx;
    v_kind = ivec2(flags, int(anim.y * 255.0 + 0.5));
    bool run = (flags & AF_RUN) != 0;
    float cycle = (flags & AF_ZOMBIE) != 0 ? (run ? 0.8 : 0.55) : (run ? 1.45 : 0.95);   // Strides per second (hunting zombies hurry)
    v_pose = vec4(fract(world.w * cycle + anim.w), moving ? 1.0 : 0.0, side, away);
    v_seed = anim.w;
    gl_Position = clip;
}
