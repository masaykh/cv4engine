/* globe.sh - the far view's globe: the flat world rolled into part of a barrel.
 * The sums, and what each number is, are in view_math.h (struct Globe). With
 * u_globe[0].x = 0 (always, nearer than 6400 units) a position comes back untouched.
 *
 * The world goes round: each thing is drawn in the copy of the world nearest to the point
 * looked at. `ref` says which thing: the model's own place, or (own = 0, for meshes that
 * hold many things) the vertex itself. Triangles of such a mesh that lie across the line
 * where one copy ends would stretch right round the globe: `seam` lets the fragment shader
 * drop them (globe_fs.sh). It also drops the strip the terrain draws beyond the map's edge. */
uniform vec4 u_globe[7];

vec3 globeBend(vec3 world, vec2 ref, float own, out vec2 seam)
{
    seam = vec2(0.0, 1.0);
    if (u_globe[0].x < 0.5) return world;
    bool turned = u_globe[0].x > 1.5;
    float wide = 2.0 * u_globe[2].x;
    float place = turned ? ref.y : ref.x;
    float rel = place - u_globe[4].w;
    float shift = -wide * floor(rel / wide + 0.5);
    if (own < 0.5) {
        float v = (rel + shift) / wide;
        seam = abs(place) > u_globe[2].x + 0.001 ? vec2(0.0, -1.0) : vec2(v, cos(6.2831853 * v));
    }
    float across = (turned ? world.z : world.x) + shift + u_globe[2].x;
    float along  = (turned ? world.x : world.z) + u_globe[2].y;
    float a = across * u_globe[0].y, b = along * u_globe[1].x - u_globe[1].w;
    float sa = sin(a), ca = cos(a), sb = sin(b), cb = cos(b), hf = sin(0.5 * a);
    float dr = u_globe[0].w * (cb - u_globe[1].y) + world.y * cb;
    vec3 g = vec3((u_globe[0].z + dr) * sa,
                  dr * ca - 2.0 * u_globe[0].z * hf * hf,
                  u_globe[0].w * (sb + u_globe[1].z) + world.y * sb) - u_globe[3].xyz;
    float e = u_globe[4].w + dot(g, u_globe[4].xyz);
    float n = u_globe[6].w + dot(g, u_globe[6].xyz);
    float y = dot(g, u_globe[5].xyz);
    return turned ? vec3(n, y, e) : vec3(e, y, n);
}
