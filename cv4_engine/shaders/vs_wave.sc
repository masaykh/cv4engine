$input  a_position, a_color0, a_texcoord0
$output v_color0, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe.sh"

uniform vec4 u_fogMap;   /* see vs_nif */
SAMPLER2D(s_height, 1);

uniform vec4 u_ground;       /* these three: see vs_nif */
uniform vec4 u_groundMap;
uniform vec4 u_groundSize;
uniform vec4 u_water;    /* x: foam slide, y: crest slide, z: crest repeats, w: crest shift */

/* The game's Civ4Wave.fx, with the picture matrices of its wave models. */
void main()
{
    vec4 at     = mul(u_model[0], vec4(a_position, 1.0));
    /* The wave runs up the beach: over the sand as well as over the water. */
    at.y += texture2DLod(s_height, ((at.xz - u_groundMap.xy) * u_groundMap.z + 0.5) / u_groundSize.xy, 0.0).x;
    v_fogUv     = (at.xz - u_fogMap.xy) * u_fogMap.zw;
    at.xyz = globeBend(at.xyz, mul(u_model[0], vec4(0.0, 0.0, 0.0, 1.0)).xz, 1.0, v_seam);
    vec3 eye = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
    at.xyz += normalize(eye - at.xyz) * u_ground.y;
    v_texcoord0 = vec2(a_texcoord0.x - u_water.x, a_texcoord0.y * 4.0 - 1.5);
    v_texcoord1 = vec2((a_texcoord0.y - 0.5) * u_water.z + 0.5 + u_water.w, 1.0 + u_water.y - a_texcoord0.x);
    v_color0    = a_color0;
    gl_Position = mul(u_viewProj, at);
}
