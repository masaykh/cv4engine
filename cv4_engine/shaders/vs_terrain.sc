$input  a_position, a_normal, a_color1, a_color2, a_color3, a_texcoord0, a_texcoord1
$output v_normal, v_color1, v_color2, v_color3, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe.sh"

uniform vec4 u_fogMap;   /* see vs_nif */

void main()
{
    v_fogUv      = (a_position.xz - u_fogMap.xy) * u_fogMap.zw;
    gl_Position  = mul(u_modelViewProj, vec4(globeBend(a_position, a_position.xz, 0.0, v_seam), 1.0));
    /* World space. Its length is the sun visibility (1 = lit, 0 = in shade). */
    v_normal     = a_normal;
    /* Corner-plot terrain indices (NW, NE, SE, SW), normalized uint8. Flat
     * varying — each fragment reads from the provoking vertex. */
    v_color1     = a_color1;
    v_color2     = a_color2;      /* each corner's atlas piece */
    v_color3     = a_color3;      /* x: hill piece, y: peak piece */
    v_texcoord0  = a_texcoord0;   /* intersection-local UV [0,1] */
    v_texcoord1  = a_texcoord1;   /* world-space UV for detail tiling */
}
