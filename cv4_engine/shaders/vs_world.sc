$input  a_position, a_color0, a_normal
$output v_color0, v_normal, v_seam

#include <bgfx_shader.sh>
#include "globe.sh"

void main()
{
    vec3 world = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    world = globeBend(world, world.xz, 0.0, v_seam);
    if (u_globe[0].x < 0.5) gl_Position = mul(u_modelViewProj, vec4(a_position, 1.0));
    else gl_Position = mul(u_viewProj, vec4(world, 1.0));
    v_color0    = a_color0;
    v_normal    = mul(u_model[0], vec4(a_normal, 0.0)).xyz;
}
