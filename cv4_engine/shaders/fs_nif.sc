$input v_normal, v_color0, v_texcoord0, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe_fs.sh"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_team, 2);
SAMPLER2D(s_fog, 3);     /* fog of war, see fog_of_war.h */

/* x: 1 = paint the owner's colour where the skin's alpha is low
 * y: discard texels with alpha below this; z: 1 = alpha is not opacity, below 0 = strength of its own glow
 * w: 1 = flag or shield: s_team holds the emblem (Civ4FlagDecal.fx)
 *    2 = effect: s_team multiplies the base, at the place v_normal.xy gives */
uniform vec4 u_material;
uniform vec4 u_colour1;
uniform vec4 u_colour2;
uniform vec4 u_ground;   /* z: 0 = sunlit prop, 1 = unit, 2 = unlit. w: 1 = under fog of war, 2 = opaque part of a picture */

void main()
{
    GLOBE_SEAM();
    vec4 tex = texture2D(s_texColor, v_texcoord0);
    if (u_material.w > 1.5) {
        /* A dark map changes the colour only; how solid it is comes from the base. */
        tex.rgb *= texture2D(s_team, v_normal.xy).rgb;
    } else if (u_material.w > 0.5) {
        vec4 emblem = texture2D(s_team, v_texcoord0);
        tex.rgb *= mix(emblem.rgb * u_colour1.rgb, u_colour2.rgb, emblem.a);
    } else if (u_material.z > 0.5) {
        if (u_material.x > 0.5) tex.rgb = mix(texture2D(s_team, vec2(0.5, 0.5)).rgb, tex.rgb, tex.a);
        tex.a = 1.0;
    }
    if (tex.a * v_color0.a < u_material.y) discard;
    vec3 n   = normalize(v_normal);

    /* Colours and directions are the retail NIF lights (unitlight.nif,
     * sunlight.nif), measured in a retail trace. The unit light comes from the
     * camera's side at a low angle, which is what makes figures stand out. */
    vec3 light = vec3(1.0, 1.0, 1.0);
    if (u_ground.z < 0.5) {
        float ndl = max(dot(n, vec3(0.567, 0.700, -0.434)), 0.0);
        light = vec3(0.45, 0.45, 0.48) + ndl * vec3(0.75, 0.74, 0.68);
    } else if (u_ground.z < 1.5) {
        float ndl = max(dot(n, vec3(0.378, 0.280, -0.882)), 0.0);
        light = vec3(0.431, 0.431, 0.353) + ndl * vec3(0.8, 0.8, 0.69);
    }
    if (u_ground.w > 0.5 && u_ground.w < 1.5) light *= texture2D(s_fog, v_fogUv).x;
    light += vec3_splat(max(-u_material.z, 0.0));
    gl_FragColor = vec4(tex.rgb * v_color0.rgb * light, u_ground.w > 1.5 ? 1.0 : tex.a * v_color0.a);
}
