#version 440
// Procedural figures (signed distances in "figure units": height 2, feet at y = 0).
//   People: clothing in the state colour, skin-toned head, arms and legs, dark outline.
//   Zombies: grey-green skin, torn dark clothes tinted by decay, arms reaching forward, red eyes, hunched.
// A soft shadow sits under each figure; far away (under ~9 px) a figure becomes a plain outlined dot.
layout(location = 0) in vec2 v_corner;
layout(location = 1) in vec4 v_color;
layout(location = 2) in float v_px;
layout(location = 0) out vec4 fragColor;

float capsule(vec2 p, vec2 a, vec2 b, float r) {
    vec2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0);
    return length(pa - ba * h) - r;
}

void main() {
    bool zombie = v_color.a < 0.75;
    float aspect = zombie ? 0.55 : 0.36;
    vec2 p = vec2(v_corner.x * aspect * 2.0, v_corner.y + 1.0);   // x: +-aspect*2, y: 0..2
    float aa = 2.0 / max(v_px, 1.0);                               // One pixel in figure units

    if (v_px < 9.0) {   // Too small for a figure: outlined dot
        float r = length(p - vec2(0.0, 1.0)) / min(aspect * 2.0, 1.0);
        if (r > 1.0) discard;
        fragColor = vec4(r > 0.68 ? v_color.rgb * 0.3 : v_color.rgb, 1.0);
        return;
    }

    float body, head, limbs;
    vec3 skin, cloth;
    vec2 headC;
    if (!zombie) {
        headC = vec2(0.0, 1.72);
        head = length(p - headC) - 0.24;
        body = capsule(p, vec2(0.0, 0.78), vec2(0.0, 1.32), 0.25);
        limbs = min(min(capsule(p, vec2(-0.11, 0.08), vec2(-0.11, 0.7), 0.1), capsule(p, vec2(0.11, 0.08), vec2(0.11, 0.7), 0.1)),
                    min(capsule(p, vec2(-0.3, 1.3), vec2(-0.38, 0.78), 0.08), capsule(p, vec2(0.3, 1.3), vec2(0.38, 0.78), 0.08)));
        skin = vec3(0.93, 0.78, 0.65);
        cloth = v_color.rgb;
    } else {
        headC = vec2(0.12, 1.58);                                  // Hunched forward
        head = length(p - headC) - 0.23;
        body = capsule(p, vec2(0.0, 0.75), vec2(0.06, 1.25), 0.26);
        limbs = min(min(capsule(p, vec2(-0.13, 0.08), vec2(-0.08, 0.68), 0.1), capsule(p, vec2(0.14, 0.08), vec2(0.1, 0.68), 0.1)),
                    min(capsule(p, vec2(-0.2, 1.22), vec2(-0.95, 1.3), 0.085), capsule(p, vec2(0.25, 1.24), vec2(1.0, 1.18), 0.085)));
        skin = vec3(0.52, 0.66, 0.42);
        cloth = v_color.rgb;
    }
    float d = min(min(body, head), limbs);
    float shadow = length((p - vec2(0.0, 0.03)) * vec2(1.0, 4.0)) - 0.45;

    if (d > aa * 1.5) {   // Outside the figure: shadow or nothing
        if (shadow > 0.0) discard;
        fragColor = vec4(0.0, 0.0, 0.0, 0.28 * smoothstep(0.0, -0.15, shadow));
        return;
    }
    vec3 c = (head <= min(body, limbs)) ? skin : (limbs < body ? (zombie ? skin * 0.85 : cloth * 0.75) : cloth);
    if (zombie) {
        // Red eyes, and torn clothes: darker stripes across the body.
        if (length(p - (headC + vec2(0.1, 0.03))) < 0.05 || length(p - (headC + vec2(-0.04, 0.03))) < 0.05) c = vec3(0.9, 0.05, 0.05);
        else if (body <= min(head, limbs) && fract(p.y * 6.0 + p.x * 3.0) < 0.25) c *= 0.6;
    }
    // Light from above-left, dark outline.
    c *= 0.85 + 0.25 * clamp(-p.x * 0.6 + (p.y - 1.0) * 0.3, -0.5, 1.0);
    float outline = smoothstep(-aa * 1.5, 0.0, d);
    c = mix(c, vec3(0.08), outline);
    float alpha = 1.0 - smoothstep(0.0, aa * 1.5, d);
    fragColor = vec4(c, alpha);
}
