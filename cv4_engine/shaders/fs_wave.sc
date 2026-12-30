$input v_color0, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe_fs.sh"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_crest, 2);
SAMPLER2D(s_fog, 3);

void main()
{
    GLOBE_SEAM();
    vec4 foam  = texture2D(s_texColor, v_texcoord0);
    vec4 crest = texture2D(s_crest, v_texcoord1);
    vec4 c     = mix(foam, crest, crest.a);
    gl_FragColor = vec4(c.rgb * texture2D(s_fog, v_fogUv).x, c.a * v_color0.a);
}
