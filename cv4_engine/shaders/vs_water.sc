$input  a_position, a_color0
$output v_color0, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe.sh"

uniform vec4 u_fogMap;   /* see vs_nif */
uniform vec4 u_water;    /* xy: how far the two layers have drifted, z: texture repeats per plot */

void main()
{
    v_fogUv     = (a_position.xz - u_fogMap.xy) * u_fogMap.zw;
    v_texcoord0 = vec2( a_position.x, -a_position.z) * u_water.z + vec2(u_water.x, -u_water.y);
    v_texcoord1 = vec2(-a_position.x, -a_position.z) * u_water.z + vec2(u_water.x,  u_water.y);
    v_color0    = a_color0;
    gl_Position = mul(u_viewProj, vec4(globeBend(a_position, a_position.xz, 0.0, v_seam), 1.0));
}
