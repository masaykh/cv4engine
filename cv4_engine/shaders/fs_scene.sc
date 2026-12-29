$input v_normal, v_color0, v_texcoord0, v_world

#include <bgfx_shader.sh>

/* See religion_scene.h. */
SAMPLER2D(s_base, 0);
SAMPLER2D(s_bumps, 1);
SAMPLER2D(s_gloss, 2);
SAMPLER2D(s_mirror, 3);
SAMPLER2D(s_mirrorMask, 4);
uniform vec4 u_lights[10];   /* 0-2 places, 3-5 colours, 6-8 gloss colours, 9 ambient */
uniform vec4 u_part[2];      /* lit with the maps, mirrors, shine, gloss strength; alpha test, drift */

void main()
{
    vec4 base = texture2D(s_base, v_texcoord0 + vec2(u_part[1].y, 0.0));
    float alpha = base.a * v_color0.a;
    if (alpha < u_part[1].x) discard;
    vec3 n   = normalize(v_normal);
    vec3 eye = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_world);
    vec3 colour = base.rgb * v_color0.rgb;
    if (u_part[0].x > 0.5) {
        /* The bumps lie along the picture's own axes on the surface. */
        vec3 px = dFdx(v_world), py = dFdy(v_world);
        vec2 tx = dFdx(v_texcoord0), ty = dFdy(v_texcoord0);
        vec3 a = cross(py, n), b = cross(n, px);
        vec3 t = a * tx.x + b * ty.x, s = a * tx.y + b * ty.y;
        /* Which way round the screen's axes go differs between systems. */
        float side = dot(a, px) < 0.0 ? -1.0 : 1.0;
        float k = side / sqrt(max(max(dot(t, t), dot(s, s)), 1e-20));
        vec3 bump = texture2D(s_bumps, v_texcoord0).xyz * 2.0 - 1.0;
        n = normalize(t * k * bump.x - s * k * bump.y + n * bump.z);

        vec3 light = u_lights[9].rgb, shine = vec3_splat(0.0);
        for (int i = 0; i < 3; ++i) {
            vec3 to = normalize(u_lights[i].xyz - v_world);
            light += max(dot(n, to), 0.0) * u_lights[i + 3].rgb;
            shine += pow(max(dot(n, normalize(to + eye)), 0.0), max(u_part[0].z, 1.0)) * u_lights[i + 6].rgb;
        }
        colour = base.rgb * v_color0.rgb * light + shine * u_part[0].w * texture2D(s_gloss, v_texcoord0).rgb;
    }
    if (u_part[0].y > 0.5) {
        /* A picture of the surroundings as seen in a ball. */
        vec3 r = normalize(mul(u_view, vec4(reflect(-eye, n), 0.0)).xyz);
        float q = 2.0 * sqrt(r.x * r.x + r.y * r.y + (1.0 - r.z) * (1.0 - r.z));
        vec2 uv = vec2(r.x, -r.y) / max(q, 1e-4) + 0.5;
        colour += texture2D(s_mirror, uv).rgb * texture2D(s_mirrorMask, v_texcoord0).rgb;
    }
    gl_FragColor = vec4(colour, alpha);
}
