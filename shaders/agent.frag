#version 440
// Procedural figures with walk cycles and combat poses (signed distances in "figure units": height 2, feet at
// y = 0, x = +-1.2). Limbs are jointed (hip, knee, shoulder, elbow) and posed from the walk phase, the action
// and the facing on screen: side on, limbs swing forwards and back; seen from the front or back the same swing
// shows as a bob, with the limbs spread to either side. Layers are painted far side first, each with its own
// outline, so arms and legs stay readable over the body.
//   People: shirt in the state colour, trousers, shoes, skin tone and hair varying per person (grey with age,
//   longer for women), crouched when hiding. Fighting: a hand weapon swung overhead (a spear thrust), a gun held
//   out with muzzle flashes, a bow drawn and loosed.
//   Zombies: grey-green skin, torn bloodied clothes, hunched, arms reaching, a dragging leg, red eyes; lunging
//   when about to bite, staggering when knocked back.
//   People indoors are drawn as pale see-through figures (the renderer draws them through the roof).
// A soft shadow sits under each figure outdoors; far away (under ~9 px) a figure becomes a plain dot.
layout(location = 0) in vec2 v_corner;
layout(location = 1) in vec4 v_color;
layout(location = 2) in float v_px;
layout(location = 3) flat in ivec2 v_kind;
layout(location = 4) in vec4 v_pose;
layout(location = 5) in float v_seed;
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

vec3 Shade(vec3 albedo, vec3 n, vec3 worldPos) {
    float diffuse = max(dot(normalize(n), sunDir.xyz), 0.0);
    vec3 c = albedo * (world.z * ambLight.rgb + (1.0 - world.z) * diffuse * sunLight.rgb);
    float fog = 1.0 - exp(-length(worldPos - camPos.xyz) / world.y);
    return mix(c, skyColor.rgb, clamp(fog, 0.0, 0.85));
}
// ----
const int AF_ZOMBIE = 1, AF_INSIDE = 2, AF_HIDING = 4, AF_FEMALE = 8, AF_ELDER = 16, AF_CHILD = 32, AF_FACE = 64, AF_RUN = 128;
const int ACT_NONE = 0, ACT_MELEE = 1, ACT_GUN = 2, ACT_BOW = 3, ACT_BITE = 4, ACT_STUN = 5;
const int MW_BARE = 0, MW_BLADE = 1, MW_BLUNT = 2, MW_AXE = 3, MW_SPEAR = 4;
const float TAU = 6.2831853;

vec2 P;            // Pixel position in figure units
float AA;          // One pixel in figure units
float F;           // Facing on screen: -1 left .. 1 right (0: towards or away from the camera)
float LAT;         // 1 - |F|: how far limbs spread sideways (front view)
vec3 OUTLINE;
vec4 ACC;          // Painted colour and coverage

float capsule(vec2 a, vec2 b, float r) {
    vec2 pa = P - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-8), 0.0, 1.0);
    return length(pa - ba * h) - max(r, AA * 0.6);
}
float disc(vec2 c, float r) { return length(P - c) - r; }
// Direction of a limb at angle a from straight down (positive: forwards, the way the figure faces).
vec2 limb(float a) { return vec2(sin(a) * F, -cos(a)); }

void layer(float d, vec3 c) {
    float cov = 1.0 - smoothstep(0.0, AA * 1.2, d);
    if (cov <= 0.0) return;
    c *= 0.86 + 0.22 * clamp(-P.x * 0.5 + (P.y - 1.0) * 0.35, -0.5, 1.0);   // Light from above-left
    float edge = smoothstep(-AA * 1.7, -AA * 0.2, d);
    ACC.rgb = mix(ACC.rgb, mix(c, OUTLINE, edge * 0.85), cov);
    ACC.a = max(ACC.a, cov);
}

vec3 pick4(float u, vec3 a, vec3 b, vec3 c, vec3 d) { return u < 0.25 ? a : u < 0.5 ? b : u < 0.75 ? c : d; }

// A two-part limb (upper, lower) from joint j; returns the end point.
vec2 arm(vec2 j, float upper, float elbow, float l1, float l2, float r, vec3 c1, vec3 c2) {
    vec2 e = j + l1 * limb(upper);
    vec2 h = e + l2 * limb(upper + elbow);
    layer(capsule(j, e, r), c1);
    layer(capsule(e, h, r * 0.9), c2);
    return h;
}
vec2 leg(vec2 j, float thigh, float knee, float l1, float l2, float r, vec3 c, vec3 shoe) {
    vec2 k = j + l1 * limb(thigh);
    vec2 f = k + l2 * limb(thigh - knee);
    layer(capsule(j, k, r), c);
    layer(capsule(k, f, r * 0.88), c);
    layer(capsule(f, f + vec2(0.11 * F, 0.0), 0.055), shoe);
    return f;
}

void human(int flags, int action, int weapon, float ph, bool moving) {
    float t = world.w;
    float s1 = fract(v_seed * 13.7), s2 = fract(v_seed * 31.3), s3 = fract(v_seed * 57.1);
    bool run = moving && (flags & AF_RUN) != 0;
    bool hiding = (flags & AF_HIDING) != 0;
    bool child = (flags & AF_CHILD) != 0;
    bool elder = (flags & AF_ELDER) != 0;
    vec3 skin = s1 < 0.2 ? vec3(0.96, 0.84, 0.72) : s1 < 0.45 ? vec3(0.9, 0.74, 0.6) : s1 < 0.65 ? vec3(0.78, 0.6, 0.44)
              : s1 < 0.85 ? vec3(0.6, 0.43, 0.3) : vec3(0.42, 0.3, 0.2);
    vec3 hair = elder ? vec3(0.75, 0.75, 0.74) : s2 < 0.35 ? vec3(0.08, 0.07, 0.06) : s2 < 0.6 ? vec3(0.24, 0.15, 0.08)
              : s2 < 0.8 ? vec3(0.42, 0.27, 0.14) : s2 < 0.93 ? vec3(0.86, 0.72, 0.42) : vec3(0.62, 0.27, 0.1);
    vec3 pants = pick4(s3, vec3(0.2, 0.27, 0.42), vec3(0.55, 0.5, 0.37), vec3(0.13, 0.13, 0.15), vec3(0.36, 0.37, 0.4));
    vec3 shirt = v_color.rgb, shoe = vec3(0.1);
    vec3 farShade = vec3(0.78);

    // Gait
    float amp = run ? 0.8 : 0.45;
    float swing = moving ? amp * sin(ph) : 0.06;
    float kneeK = run ? 1.4 : 0.55;
    float kneeA = moving ? kneeK * max(0.0, cos(ph)) : 0.0, kneeB = moving ? kneeK * max(0.0, -cos(ph)) : 0.0;
    float bob = moving ? (run ? 0.06 : 0.03) * abs(sin(ph)) : 0.006 * sin(t * 2.0 + v_seed * TAU);   // Breathing
    float lean = run ? 0.22 : moving ? 0.06 : 0.0;
    if (elder) lean += 0.1;
    float legA = swing, legB = -swing;
    float armA = -(run ? 1.0 : 0.7) * legA, armB = -(run ? 1.0 : 0.7) * legB;
    float elbA = run ? 1.5 : 0.25, elbB = elbA;
    vec2 hip = vec2(0.0, 0.93 + bob);
    if (action != ACT_NONE && !moving) { legA = 0.3; legB = -0.22; kneeA = 0.15; kneeB = 0.0; }   // Fighting stance
    if (hiding) {   // Crouched low, arms round the knees
        hip = vec2(-0.12 * F, 0.5); lean = 0.5;
        legA = 1.45; kneeA = 1.75; legB = 1.35; kneeB = 1.65;
        armA = 0.7; elbA = 0.9; armB = 0.6; elbB = 0.9;
    }
    vec2 sh = hip + 0.5 * vec2(sin(lean) * F, cos(lean));
    vec2 head = sh + vec2(0.04 * F + 0.08 * sin(lean) * F, 0.27);
    float headR = child ? 0.22 : 0.19;
    float lw = 0.13 * LAT, aw = 0.27 * LAT;

    // Weapon and arm poses
    float u = fract(t * (action == ACT_BOW ? 0.32 : 1.5) + v_seed);
    float recoil = 0.0, pull = 0.0;
    if (action == ACT_MELEE) {
        if (weapon == MW_SPEAR) { float th = smoothstep(0.55, 0.65, u) * (1.0 - smoothstep(0.75, 1.0, u)); armA = 1.45; elbA = 1.1 * (1.0 - th); }
        else {
            armA = u < 0.55 ? mix(0.8, -2.5, smoothstep(0.0, 0.55, u)) : u < 0.7 ? mix(-2.5, 1.3, (u - 0.55) / 0.15) : mix(1.3, 0.8, (u - 0.7) / 0.3);
            elbA = 0.2;
        }
        armB = 0.9; elbB = 1.4;
    } else if (action == ACT_GUN) {
        recoil = fract(t * 1.2 + v_seed) < 0.08 ? 1.0 : 0.0;
        armA = 1.5 + 0.15 * recoil; elbA = 0.0; armB = 1.4 + 0.15 * recoil; elbB = 0.15;
    } else if (action == ACT_BOW) {
        pull = u < 0.8 ? smoothstep(0.0, 0.7, u) : 0.0;
        armA = 1.57; elbA = 0.0;
    }

    // Far side: arm, leg (darker)
    vec2 handB;
    if (action == ACT_BOW) {   // Drawing hand pulls the string back to the cheek
        vec2 handA0 = sh + vec2(-aw, -0.02) + 0.58 * limb(1.57);
        handB = mix(handA0 - vec2(0.05 * F, 0.0), sh + vec2(0.06 * F, 0.04), pull);
        vec2 elbow = sh + vec2(-aw, -0.02) + vec2(mix(0.2, -0.2, pull) * F, -0.06);
        layer(capsule(sh + vec2(-aw, -0.02), elbow, 0.07), shirt * farShade);
        layer(capsule(elbow, handB, 0.065), skin * farShade);
    } else handB = arm(sh + vec2(-aw, -0.02), armB, elbB, 0.3, 0.28, 0.07, shirt * farShade, skin * farShade);
    leg(hip + vec2(-lw, 0.0), legB, kneeB, 0.46, 0.44, 0.085, pants * farShade, shoe);

    // Hair behind the head (long), body, head
    if ((flags & AF_FEMALE) != 0) layer(capsule(head + vec2(-0.08 * F, 0.02), head + vec2(-0.12 * F, -0.3), 0.11 + 0.06 * LAT), hair * 0.85);
    layer(capsule(hip + vec2(0.0, -0.04), hip + vec2(0.0, 0.12), 0.2), pants);
    layer(capsule(hip + vec2(0.0, 0.12), sh, mix(0.19, 0.24, LAT)), shirt);
    layer(disc(head, headR), skin);
    layer(max(disc(head + vec2(-0.03 * F, 0.04), headR * 1.02), -(P.y - head.y - 0.02 - 0.3 * (P.x - head.x) * F)), hair);   // Lower at the back

    // Near side: leg, arm, weapon
    leg(hip + vec2(lw, 0.0), legA, kneeA, 0.46, 0.44, 0.085, pants, shoe);
    vec2 sA = sh + vec2(aw, -0.02);
    vec2 handA = arm(sA, armA, elbA, 0.3, 0.28, 0.07, shirt * 0.92, skin);
    vec3 wood = vec3(0.45, 0.3, 0.16), metal = vec3(0.25, 0.26, 0.28);
    if (action == ACT_MELEE && weapon != MW_BARE) {
        vec2 fore = handA - (sA + 0.3 * limb(armA));
        vec2 d = length(fore) > 1e-4 ? fore / length(fore) : vec2(F >= 0.0 ? 1.0 : -1.0, 0.0);
        if (weapon == MW_SPEAR) {
            layer(capsule(handA - 0.45 * d, handA + 0.75 * d, 0.03), wood);
            layer(capsule(handA + 0.72 * d, handA + 0.9 * d, 0.045), metal);
        } else {
            float len = weapon == MW_BLADE ? 0.4 : weapon == MW_AXE ? 0.62 : 0.55;
            layer(capsule(handA, handA + len * d, weapon == MW_BLUNT ? 0.045 : 0.03), weapon == MW_BLADE ? vec3(0.72, 0.74, 0.78) : wood);
            if (weapon == MW_AXE) { vec2 n = vec2(-d.y, d.x); layer(capsule(handA + len * d - 0.02 * n, handA + len * d + 0.16 * n, 0.07), metal); }
        }
    } else if (action == ACT_GUN) {
        vec2 d = limb(armA);
        vec2 muzzle = handA + 0.42 * d;
        layer(capsule(handA - 0.08 * d, muzzle, 0.04), metal * 0.6);
        if (recoil > 0.5) layer(min(disc(muzzle + 0.1 * d, 0.1), min(capsule(muzzle, muzzle + 0.32 * d, 0.025),
                                    capsule(muzzle + 0.1 * d + vec2(0.0, 0.12), muzzle + 0.1 * d - vec2(0.0, 0.12), 0.02))), vec3(1.0, 0.85, 0.35));
    } else if (action == ACT_BOW) {
        // Bow: an arc bulging forwards at the outstretched hand; string to the drawing hand; arrow on the string.
        vec2 c = handA - vec2(0.3 * F, 0.0);
        float ring = abs(length(P - c) - 0.36) - 0.03;
        float fwd = (P.x - c.x) * (F >= 0.0 ? 1.0 : -1.0) - 0.16;
        layer(max(ring, -fwd), wood);
        vec2 tipT = c + vec2(0.16 * F, 0.32), tipB = c + vec2(0.16 * F, -0.32);
        layer(min(capsule(tipT, handB, 0.012), capsule(handB, tipB, 0.012)), vec3(0.9));
        if (pull > 0.05) layer(capsule(handB, handA + vec2(0.18 * F, 0.0), 0.018), vec3(0.55, 0.45, 0.3));
    }
}

void zombie(int flags, int action, float ph, bool moving) {
    float t = world.w;
    float s1 = fract(v_seed * 13.7), s3 = fract(v_seed * 57.1);
    vec3 skin = mix(vec3(0.5, 0.63, 0.42), vec3(0.55, 0.57, 0.52), s1);
    vec3 cloth = v_color.rgb, pants = mix(vec3(0.2, 0.18, 0.15), vec3(0.24, 0.26, 0.32), s3);
    float bob = moving ? 0.035 * abs(sin(ph)) : 0.0;
    vec2 hip = vec2(0.0, 0.86 + bob);
    float lean = 0.42 + 0.06 * sin(t * 1.1 + v_seed * TAU);
    float legA = moving ? 0.32 * sin(ph) : 0.05, legB = moving ? -0.14 * sin(ph) - 0.05 : -0.06;   // B drags
    float kneeA = moving ? 0.5 * max(0.0, cos(ph)) : 0.05, kneeB = 0.12;
    float armA = 1.35 + 0.12 * sin(t * 1.7 + v_seed * 5.0), armB = 1.22 + 0.12 * sin(t * 1.5 + 1.3);
    float elbA = 0.15, elbB = 0.2;
    float headFwd = 0.16;
    if (action == ACT_BITE) {   // Lunging and grabbing
        float l = 0.5 + 0.5 * sin(t * 5.0 + v_seed * TAU);
        lean += 0.35 * l; armA = 1.75 - 0.5 * l; armB = 1.6 - 0.45 * l; headFwd += 0.12 * l;
        legA = 0.35; legB = -0.3;
    } else if (action == ACT_STUN) {   // Knocked back: staggering, arms flailing
        lean = -0.25 + 0.12 * sin(t * 7.0);
        hip.x += 0.08 * sin(t * 5.0 + v_seed * TAU);
        armA = 2.3 + 0.6 * sin(t * 8.0); armB = -1.4 + 0.6 * sin(t * 7.0 + 1.0);
        legA = 0.25 * sin(t * 6.0); legB = -0.25;
    }
    vec2 sh = hip + 0.48 * vec2(sin(lean) * F, cos(lean));
    vec2 head = sh + vec2(headFwd * F, 0.17);
    float lw = 0.13 * LAT, aw = 0.27 * LAT;
    vec3 far = vec3(0.78);
    arm(sh + vec2(-aw, -0.02), armB, elbB, 0.31, 0.3, 0.07, cloth * far, skin * far);
    leg(hip + vec2(-lw, 0.0), legB, kneeB, 0.45, 0.43, 0.085, pants * far, vec3(0.12));
    // Torn, bloodied clothes: dark tears across the body.
    float torso = capsule(hip + vec2(0.0, 0.1), sh, mix(0.2, 0.25, LAT));
    vec3 tc = cloth;
    if (fract(P.y * 7.0 + P.x * 3.0 + v_seed * 5.0) < 0.22) tc *= 0.55;
    if (disc(sh + vec2(0.05 * F, -0.12), 0.1 + 0.05 * s1) < 0.0) tc = vec3(0.35, 0.03, 0.03);
    layer(capsule(hip + vec2(0.0, -0.04), hip + vec2(0.0, 0.12), 0.2), pants);
    layer(torso, tc);
    layer(disc(head, 0.19), skin);
    if (v_pose.w < 0.5) {   // Red eyes, when it faces the camera
        vec2 e = head + vec2(0.07 * F, 0.03);
        layer(min(disc(e + vec2(0.06 * LAT, 0.0), 0.04), disc(e - vec2(0.06 * LAT + 0.05 * abs(F), 0.0), 0.04)), vec3(0.95, 0.08, 0.05));
    }
    layer(disc(head + vec2(0.12 * F, -0.1), 0.05), vec3(0.3, 0.04, 0.04));   // Bloody mouth
    leg(hip + vec2(lw, 0.0), legA, kneeA, 0.45, 0.43, 0.085, pants, vec3(0.12));
    arm(sh + vec2(aw, -0.02), armA, elbA, 0.31, 0.3, 0.07, cloth * 0.9, skin);
}

void main() {
    int flags = v_kind.x;
    int action = v_kind.y & 15, weapon = v_kind.y >> 4;
    bool isZombie = (flags & AF_ZOMBIE) != 0, inside = (flags & AF_INSIDE) != 0;
    const float aspect = 0.6;
    P = vec2(v_corner.x * aspect * 2.0, v_corner.y + 1.0);
    AA = 2.0 / max(v_px, 1.0);

    if (v_px < 9.0) {   // Too small for a figure: outlined dot (a ring for people indoors)
        float r = length(P - vec2(0.0, 1.0)) / 0.8;
        if (r > 1.0 || (inside && r < 0.6)) discard;
        fragColor = vec4(r > 0.68 ? v_color.rgb * 0.3 : v_color.rgb, inside ? 0.7 : 1.0);
        return;
    }

    F = clamp(v_pose.z, -1.0, 1.0);
    LAT = 1.0 - abs(F);
    OUTLINE = inside ? vec3(0.92, 0.97, 1.0) : vec3(0.08);
    ACC = vec4(0.0);
    float ph = v_pose.x * TAU;
    bool moving = v_pose.y > 0.5;
    if (isZombie) zombie(flags, action, ph, moving);
    else human(flags, action, weapon, ph, moving);

    if (inside) {   // Seen through the walls: pale, see-through, no shadow
        if (ACC.a <= 0.0) discard;
        fragColor = vec4(mix(ACC.rgb, vec3(0.72, 0.88, 1.0), 0.5), ACC.a * 0.55);
        return;
    }
    float shadow = length((P - vec2(0.0, 0.03)) * vec2(1.0, 4.0)) - 0.45;
    float sh = 0.28 * smoothstep(0.0, -0.15, shadow);
    float a = ACC.a + sh * (1.0 - ACC.a);
    if (a <= 0.003) discard;
    vec3 lit = mix(ambLight.rgb + sunLight.rgb * 0.4, vec3(1.0), 0.45);   // Dimmer at night, but still easy to make out
    fragColor = vec4(ACC.rgb * min(lit, vec3(1.0)) * ACC.a / a, a);
}
