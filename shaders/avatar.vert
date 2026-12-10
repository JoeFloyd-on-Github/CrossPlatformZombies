#version 440
// People's 3D bodies (render/Avatars.h): skinned with up to four bones from the pose palette (one row of 3 x 4
// matrices per figure, written on the CPU each frame), then scaled to the person's height and build, turned to
// their heading and placed on the ground. Inputs must match render::AvatarVertex and MapRenderer::AvatarInstance.
layout(location = 0) in vec3 pos;          // Bind pose, source space (cm)
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 tangent;      // w: handedness
layout(location = 3) in vec2 uv;
layout(location = 4) in vec4 bones;        // Palette indices / 255
layout(location = 5) in vec4 weights;
layout(location = 6) in vec4 info;         // layer low byte, layer high byte, AvatarRegion, AvatarLayerFlags (/ 255)
layout(location = 7) in vec4 posYaw;       // x, y, ground z (m), heading (radians, 0 = +x)
layout(location = 8) in vec4 scale;        // height scale, width scale, palette row, hip height (cm, bind pose)
layout(location = 9) in vec4 top;          // Clothes above the hips: hue turn, saturation, value; grey hair
layout(location = 10) in vec4 bottom;      // Below: hue turn, saturation, value; zombie decay (-1: alive)
layout(location = 11) in vec4 extra;       // x: seed 0..1, y: eye height (cm, bind pose)
layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_tangent;
layout(location = 3) out vec2 v_uv;
layout(location = 4) flat out ivec3 v_info;    // layer, region, flags
layout(location = 5) out vec3 v_bind;          // Bind-pose position (cm): stable places for stains and rot
layout(location = 6) flat out vec4 v_top;
layout(location = 7) flat out vec4 v_bottom;
layout(location = 8) flat out vec4 v_extra;    // seed, eye height, hip height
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
layout(binding = 3) uniform sampler2D palette;   // RGBA32F: row = figure, 3 texels per bone (matrix rows)

void main() {
    int row = int(scale.z + 0.5);
    vec4 p = vec4(pos, 1.0);
    vec3 sp = vec3(0.0), sn = vec3(0.0), st = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        float w = weights[k];
        if (w <= 0.0) continue;
        int b = int(bones[k] * 255.0 + 0.5) * 3;
        vec4 r0 = texelFetch(palette, ivec2(b, row), 0);
        vec4 r1 = texelFetch(palette, ivec2(b + 1, row), 0);
        vec4 r2 = texelFetch(palette, ivec2(b + 2, row), 0);
        sp += w * vec3(dot(r0, p), dot(r1, p), dot(r2, p));
        sn += w * vec3(dot(r0.xyz, normal), dot(r1.xyz, normal), dot(r2.xyz, normal));
        st += w * vec3(dot(r0.xyz, tangent.xyz), dot(r1.xyz, tangent.xyz), dot(r2.xyz, tangent.xyz));
    }
    // Model (metres, facing +x, z up) -> world: build widens x and y, height scales everything.
    vec3 s = vec3(scale.y, scale.y, 1.0) * scale.x;
    float c = cos(posYaw.w), si = sin(posYaw.w);
    mat2 rot = mat2(c, si, -si, c);
    vec3 m = sp * s;
    vec3 world = vec3(rot * m.xy, m.z) + posYaw.xyz;
    vec3 n = sn / vec3(scale.y, scale.y, 1.0);
    vec3 t = st * vec3(scale.y, scale.y, 1.0);
    v_normal = vec3(rot * n.xy, n.z);
    v_tangent = vec4(rot * t.xy, t.z, tangent.w);
    v_world = world;
    v_uv = uv;
    v_info = ivec3(int(info.x * 255.0 + 0.5) + 256 * int(info.y * 255.0 + 0.5), int(info.z * 255.0 + 0.5), int(info.w * 255.0 + 0.5));
    v_bind = pos;
    v_top = top;
    v_bottom = bottom;
    v_extra = vec4(extra.x, extra.y, scale.w, 0.0);
    gl_Position = viewProj * vec4(world, 1.0);
}
