$input v_color0, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe_fs.sh"

/* The game's Water.fx: two layers drifting apart, brighter where the crests of
 * both meet, fading out towards the shore (v_color0.a). */
SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_fog, 3);

void main()
{
    GLOBE_SEAM();
    vec4 a = texture2D(s_texColor, v_texcoord0);
    vec4 b = texture2D(s_texColor, v_texcoord1);
    vec3 rgb = mix(a.rgb, b.rgb, 0.5) + vec3_splat(a.a * b.a * v_color0.a);
    gl_FragColor = vec4(rgb * texture2D(s_fog, v_fogUv).x, 0.5 * v_color0.a);
}
