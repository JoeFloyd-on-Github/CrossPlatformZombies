#version 440
// Things on the ground (render::ItemModels): one instance per object of a pile. Must match render::ItemVertex
// (per vertex) and MapRenderer's ItemInstance (per instance).
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colorMat;    // rgb: albedo, a: material (render::ItemMaterial) / 255
layout(location = 3) in vec2 uv;
layout(location = 4) in vec4 posYaw;      // xyz: where the object's origin goes (world metres), w: yaw about z
layout(location = 5) in vec4 tiltScale;   // x: tilt about the model's own x axis (lying on its side), y: scale,
                                          // z: ground height under the pile, w: y scale if > 0 (shadows), else y
layout(location = 6) in vec4 tint;        // Label / cap / fletching colour
layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec3 v_color;
layout(location = 3) flat out int v_mat;
layout(location = 4) out vec2 v_uv;
layout(location = 5) out vec3 v_tint;
layout(location = 6) out float v_height;  // Above the ground under the pile (contact shading)
layout(location = 7) out vec3 v_objN;     // Normal in the model's own frame (patterns that depend on the face)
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
void main() {
    float ct = cos(tiltScale.x), st = sin(tiltScale.x);
    float cy = cos(posYaw.w), sy = sin(posYaw.w);
    vec3 p = position * vec3(tiltScale.y, tiltScale.w > 0.0 ? tiltScale.w : tiltScale.y, tiltScale.y);
    p = vec3(p.x, p.y * ct - p.z * st, p.y * st + p.z * ct);
    vec3 n = vec3(normal.x, normal.y * ct - normal.z * st, normal.y * st + normal.z * ct);
    p = vec3(p.x * cy - p.y * sy, p.x * sy + p.y * cy, p.z);
    n = vec3(n.x * cy - n.y * sy, n.x * sy + n.y * cy, n.z);
    vec3 w = posYaw.xyz + p;
    v_world = w;
    v_normal = n;
    v_color = colorMat.rgb;
    v_mat = int(colorMat.a * 255.0 + 0.5);
    v_uv = uv;
    v_tint = tint.rgb;
    v_height = w.z - tiltScale.z;
    v_objN = normal;
    gl_Position = viewProj * vec4(w, 1.0);
}
