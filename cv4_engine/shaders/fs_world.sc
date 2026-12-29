$input v_color0, v_normal

#include <bgfx_shader.sh>

void main()
{
    /* Single fixed light coming from above-front-right. Lambert + flat
     * ambient, no specular, no shadows. Enough to make the heightmap
     * read as 3D. */
    vec3 lightDir = normalize(vec3(0.4, 0.85, 0.35));
    float ndotl   = max(dot(normalize(v_normal), lightDir), 0.0);
    vec3 lit      = v_color0.rgb * (0.35 + 0.65 * ndotl);
    gl_FragColor  = vec4(lit, 1.0);
}
