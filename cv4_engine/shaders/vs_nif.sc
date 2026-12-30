$input  a_position, a_normal, a_color0, a_texcoord0
$output v_normal, v_color0, v_texcoord0, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe.sh"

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
/* w > 0.5: a shape that turns to the camera (it hangs under a NiBillboardNode). a_normal is
 * then the node's place in the model, and a_position how far the vertex is from it to the
 * right, up and towards the viewer. w > 1.5: it only turns about its own up, xyz in the model. */
uniform vec4 u_turn;

void main()
{
    vec3 world = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    vec3 normal = mul(u_model[0], vec4(a_normal, 0.0)).xyz;
    vec2 foot = world.xz;
    if (u_turn.w > 0.5) {
        vec3 pivot = mul(u_model[0], vec4(a_normal, 1.0)).xyz;
        float size = length(mul(u_model[0], vec4(1.0, 0.0, 0.0, 0.0)).xyz);
        vec3 right = normalize(mul(u_invView, vec4(1.0, 0.0, 0.0, 0.0)).xyz);
        vec3 up    = normalize(mul(u_invView, vec4(0.0, 1.0, 0.0, 0.0)).xyz);
        vec3 back  = -normalize(mul(u_invView, vec4(0.0, 0.0, 1.0, 0.0)).xyz);
        if (u_turn.w > 1.5) {
            float hand = dot(cross(up, back), right) < 0.0 ? -1.0 : 1.0;
            up = normalize(mul(u_model[0], vec4(u_turn.xyz, 0.0)).xyz);
            vec3 to = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - pivot;
            back = normalize(to - up * dot(to, up) + back * 0.0001);
            right = hand * cross(up, back);
        }
        world = pivot + size * (right * a_position.x + up * a_position.y + back * a_position.z);
        normal = back;
        foot = pivot.xz;
    }
    v_fogUv = (world.xz - u_fogMap.xy) * u_fogMap.zw;
    if (u_ground.x > 0.5) {
        vec2 uv = ((foot - u_groundMap.xy) * u_groundMap.z + 0.5) / u_groundSize.xy;
        /* Not below the water (height 0): what stands on a sea plot stands on the water,
         * not on the sea floor, where it would show through as a dark patch. */
        world.y += max(texture2DLod(s_height, uv, 0.0).x, 0.0);
    }
    /* A model belongs to one copy of the round world as a whole; a mesh of many things, which
     * has no place of its own, vertex by vertex. */
    vec2 place = mul(u_model[0], vec4(0.0, 0.0, 0.0, 1.0)).xz;
    float own = dot(place, place) > 0.0 ? 1.0 : 0.0;
    world = globeBend(world, own > 0.5 ? place : world.xz, own, v_seam);
    if (u_ground.y > 0.0) {
        vec3 eye = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
        world += normalize(eye - world) * u_ground.y;
    }
    gl_Position  = mul(u_viewProj, vec4(world, 1.0));
    /* WORLD space, not view space: a fixed light direction in view
     * space would swing around with the camera. */
    v_normal     = normal;
    v_color0     = a_color0;
    v_texcoord0  = a_texcoord0;
}
