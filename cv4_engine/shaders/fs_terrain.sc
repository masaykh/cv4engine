$input v_normal, v_color1, v_color2, v_color3, v_texcoord0, v_texcoord1, v_fogUv, v_seam

#include <bgfx_shader.sh>
#include "globe_fs.sh"

/* Civ4 mask-piece terrain blend.
 *
 * Empirically verified:
 *   - <Path> DDS (the "mask atlas") is 4-col × 8-row × 128px DXT5. RGB is the
 *     pre-tinted terrain color (green for grass, sand for desert, etc.);
 *     A is the corner-mask shape.
 *   - <Detail> DDS is 512×512 DXT1 grayscale (~120/255). It modulates the
 *     blend color, adding surface micro-variation.
 *
 * Algorithm per intersection (4-corner meeting point of 4 plots):
 *   1. Collect the unique terrains among the 4 corners (1..4 unique).
 *   2. Sort ascending by per-terrain LayerOrder.
 *   3. BASE LAYER = blend(baseTerrain, piecePattern15) — the full-coverage
 *      piece for the lowest-LO terrain. RGB is the tinted color, alpha = 1.
 *   4. For each higher-LO terrain T:
 *        - Compute its 4-bit corner pattern P.
 *        - Look up blend[T][P] → piece index 1..32.
 *        - Atlas layout: piece N → col=(N-1)%4, row=(N-1)/4, sampled at
 *          intersection-local UV.
 *        - alpha-over result with blend.rgb at blend.alpha.
 *   5. Modulate by detail(baseTerrain) × 2.0 — keeps average brightness
 *      (detail is centered around 0.5) while adding micro-detail.
 */

#define MAX_TERRAINS 64

SAMPLER2DARRAY(s_masks,   0);
SAMPLER2DARRAY(s_details, 1);
SAMPLER2D(s_fog,          3);     /* fog of war, see fog_of_war.h */

uniform vec4 u_terrainBlend[MAX_TERRAINS * 4];
uniform vec4 u_terrainLO[MAX_TERRAINS / 4];
uniform vec4 u_terrainTint[MAX_TERRAINS];
uniform vec4 u_terrainAtlasRows[MAX_TERRAINS / 4];
uniform vec4 u_raised;   /* x: hill layer, y: peak layer */

float terrainLayerOrder(int t)
{
    int q = t / 4;
    int r = t - q * 4;
    return u_terrainLO[q][r];
}

/* Most atlases are 4 cols × 8 rows of 128×128 pieces. Peak/Hill are
 * 4 cols × 4 rows of 256×256 pieces (1024×1024 DDS). cols is fixed at 4. */
float terrainAtlasRows(int t)
{
    int q = t / 4;
    int r = t - q * 4;
    float v = u_terrainAtlasRows[q][r];
    return v > 0.0 ? v : 8.0;
}

/* Rotate sub-UV `m` by `rot` × 90° CCW around (0.5, 0.5). Used to bring
 * a single-corner mask piece (e.g. piece 1 with mask in SE) onto a
 * different corner. Sampling at the inverse-rotated UV yields a CCW image
 * rotation; that matches AoE's TextureBlend rotation convention. */
vec2 rotMuv(vec2 m, int rot)
{
    if (rot == 1) return vec2(m.y,       1.0 - m.x);  /*  90° */
    if (rot == 2) return vec2(1.0 - m.x, 1.0 - m.y);  /* 180° */
    if (rot == 3) return vec2(1.0 - m.y, m.x);        /* 270° */
    return m;
}

/* Sample blend atlas for terrain `t` at piece index `piece` (1..32), with
 * sub-UV `muv` in [0,1] across the piece, rotated CCW by `rot`*90°.
 * Returns RGBA — RGB pre-tinted, A = corner mask alpha. */
vec4 sampleBlendPiece(int t, int piece, int rot, vec2 muv)
{
    float rowsF = terrainAtlasRows(t);
    int   rows  = int(rowsF + 0.5);
    int p   = piece - 1;
    int col = p - (p / 4) * 4;
    int row = p / 4;
    /* Stay inside the piece: filtering across its edge drew hairlines. */
    vec2 rmuv    = clamp(rotMuv(muv, rot), vec2_splat(0.006), vec2_splat(0.994));
    vec2 atlasUV = (vec2(float(col), float(row)) + rmuv)
                 * vec2(1.0 / 4.0, 1.0 / rowsF);
    return texture2DArray(s_masks, vec3(atlasUV, float(t)));
}

/* Lay the rock of raised plots over the ground. */
vec3 overlayRaised(vec3 ground, float piece255, int t, vec2 muv, vec2 wuv)
{
    int enc   = int(piece255 * 255.0 + 0.5);
    int piece = enc / 4;
    if (piece < 1 || piece > 32) return ground;
    vec4 rock = sampleBlendPiece(t, piece, enc - piece * 4, muv);
    vec3 det  = texture2DArray(s_details, vec3(wuv, float(t))).rgb;
    return mix(ground, rock.rgb * det * 2.0, rock.a);
}

void main()
{
    GLOBE_SEAM();
    int t0 = int(floor(v_color1.x * 255.0 + 0.5));   /* NW */
    int t1 = int(floor(v_color1.y * 255.0 + 0.5));   /* NE */
    int t2 = int(floor(v_color1.z * 255.0 + 0.5));   /* SE */
    int t3 = int(floor(v_color1.w * 255.0 + 0.5));   /* SW */

    ivec4 raised = ivec4(t0 / 64, t1 / 64, t2 / 64, t3 / 64);
    t0 = t0 - raised.x * 64; t1 = t1 - raised.y * 64;
    t2 = t2 - raised.z * 64; t3 = t3 - raised.w * 64;

    t0 = (t0 < MAX_TERRAINS) ? t0 : 0;
    t1 = (t1 < MAX_TERRAINS) ? t1 : 0;
    t2 = (t2 < MAX_TERRAINS) ? t2 : 0;
    t3 = (t3 < MAX_TERRAINS) ? t3 : 0;

    int c0 = t0, c1 = t1, c2 = t2, c3 = t3;

    /* Unique terrains among 4 corners. */
    int u0 = c0;
    int u1 = (c1 == u0)                         ? -1 : c1;
    int u2 = (c2 == u0 || c2 == u1)             ? -1 : c2;
    int u3 = (c3 == u0 || c3 == u1 || c3 == u2) ? -1 : c3;

    int sorted[4];
    sorted[0] = u0;
    sorted[1] = u1;
    sorted[2] = u2;
    sorted[3] = u3;
    int nU = 0;
    for (int ic = 0; ic < 4; ++ic) {
        if (sorted[ic] >= 0) {
            sorted[nU] = sorted[ic];
            ++nU;
        }
    }
    for (int ip = nU; ip < 4; ++ip) sorted[ip] = -1;

    /* Sort first nU entries by LayerOrder ASC (insertion sort). */
    for (int is = 1; is < 4; ++is) {
        if (is >= nU) break;
        int   x  = sorted[is];
        float lx = terrainLayerOrder(x);
        int   j  = is - 1;
        for (int k = 0; k < 4; ++k) {
            if (j < 0) break;
            if (terrainLayerOrder(sorted[j]) <= lx) break;
            sorted[j + 1] = sorted[j];
            j = j - 1;
        }
        sorted[j + 1] = x;
    }

    vec2 muv = v_texcoord0;
    vec2 wuv = v_texcoord1;

    /* BASE: the pattern-15 (all-corners-same-terrain) piece carries the
     * full-coverage tinted color. Each terrain maps pattern 15 → a different
     * atlas piece via TextureBlend15: grass/ice use piece 15 (col=2 row=3);
     * ocean/coast use piece 29 (col=0 row=7). The blend table is encoded
     * `(piece << 2) | rot`. */
    int   baseT     = sorted[0];
    vec4  encs      = floor(v_color2 * 255.0 + vec4_splat(0.5));
    int   baseEnc   = int(baseT == c0 ? encs.x : baseT == c1 ? encs.y : baseT == c2 ? encs.z : encs.w);
    int   basePc    = baseEnc / 4;
    int   baseRot   = baseEnc - basePc * 4;
    if (basePc < 1 || basePc > 32) { basePc = 15; baseRot = 0; }
    vec4  basePiece = sampleBlendPiece(baseT, basePc, baseRot, muv);
    vec3  baseDet   = texture2DArray(s_details, vec3(wuv, float(baseT))).rgb;
    vec3  result    = basePiece.rgb * baseDet * 2.0;

    /* OVERLAYS: higher-LO terrains. The mask atlas piece's RGB carries
     * the pre-tinted terrain color; alpha is the corner-mask shape. We
     * compose color from atlas RGB (× detail × 2) and mix using alpha so
     * raised plots (Hill LO=79, Peak LO=80) actually show the rocky
     * texture from HillBlend/PeakBlend instead of an averaged grey. */
    for (int id = 1; id < 4; ++id) {
        if (id >= nU) break;
        int t = sorted[id];

        int pattern = 0;
        if (c0 == t) pattern = pattern + 1;
        if (c1 == t) pattern = pattern + 2;
        if (c2 == t) pattern = pattern + 4;
        if (c3 == t) pattern = pattern + 8;
        if (pattern == 0) continue;

        int enc   = int(t == c0 ? encs.x : t == c1 ? encs.y : t == c2 ? encs.z : encs.w);
        int piece = enc / 4;
        int rot   = enc - piece * 4;
        if (piece < 1 || piece > 32) continue;
        vec4  ovPiece = sampleBlendPiece(t, piece, rot, muv);
        vec3  ovDet   = texture2DArray(s_details, vec3(wuv, float(t))).rgb;
        vec3  ovColor = ovPiece.rgb * ovDet * 2.0;
        result = mix(result, ovColor, ovPiece.a);
    }

    result = overlayRaised(result, v_color3.x, int(u_raised.x + 0.5), muv, wuv);
    result = overlayRaised(result, v_color3.y, int(u_raised.y + 0.5), muv, wuv);

    /* Retail adds a relief lightmap that is neutral on flat ground, so only
     * slopes and shaded ground change. Same here, computed from the mesh. */
    float vis   = clamp(length(v_normal), 0.0, 1.0);
    vec3  nrm   = v_normal / max(length(v_normal), 0.001);
    float sun   = max(dot(nrm, vec3(0.567, 0.700, -0.434)), 0.0) * vis;
    float relief = (sun - 0.700) * 0.85;
    /* Partly multiply, partly add: keeps rock contrast without washing out. */
    result = result * (1.0 + 0.9 * relief) + result * 0.12 + vec3_splat(relief * 0.10);
    gl_FragColor = vec4(clamp(result, 0.0, 1.0) * texture2D(s_fog, v_fogUv).x, 1.0);
}
