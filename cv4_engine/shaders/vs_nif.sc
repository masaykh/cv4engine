$input  a_position, a_normal, a_color0, a_texcoord0
$output v_normal, v_color0, v_texcoord0, v_fogUv

#include <bgfx_shader.sh>

SAMPLER2D(s_height, 1);

/* x: 1 = lift each vertex by the ground height under it (roads, trees, decals)
 * y: pull towards the camera, in plots. It moves along the view ray, so nothing
 *    shifts on screen; it only wins depth fights with the ground below.
 * z: light, see fs_nif */
uniform vec4 u_ground;
/* xy: world position of height texel (0,0); z: texels per plot */
uniform vec4 u_groundMap;
/* xy: world position of the map's corner; zw: 1 / map size in plots */
uniform vec4 u_fogMap;
uniform vec4 u_groundSize;   /* xy: height texture size */

void main()
{
    vec3 world = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    v_fogUv = (world.xz - u_fogMap.xy) * u_fogMap.zw;
    if (u_ground.x > 0.5) {
        vec2 uv = ((world.xz - u_groundMap.xy) * u_groundMap.z + 0.5) / u_groundSize.xy;
        /* Not below the water (height 0): what stands on a sea plot stands on the water,
         * not on the sea floor, where it would show through as a dark patch. */
        world.y += max(texture2DLod(s_height, uv, 0.0).x, 0.0);
    }
    if (u_ground.y > 0.0) {
        vec3 eye = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
        world += normalize(eye - world) * u_ground.y;
    }
    gl_Position  = mul(u_viewProj, vec4(world, 1.0));
    /* WORLD space, not view space: a fixed light direction in view
     * space would swing around with the camera. */
    v_normal     = mul(u_model[0], vec4(a_normal, 0.0)).xyz;
    v_color0     = a_color0;
    v_texcoord0  = a_texcoord0;
}
