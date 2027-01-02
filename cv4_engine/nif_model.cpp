/* NifModel — Civ4 .nif renderer ported from tools/nif_validate.
 *
 * All niflib types live inside this .cpp; the public header exposes only
 * an opaque pointer. State that was global in nif_validate now lives in
 * the per-instance Impl. */

#include "nif_model.h"
#include "platform.h"
#include "nif_release.h"
#include <array>
#include <functional>
#include <set>
#include "effects.h"

#define BGFX_PLATFORM_SUPPORTS_WGSL  0
#define BGFX_PLATFORM_SUPPORTS_ESSL  0
#define BGFX_PLATFORM_SUPPORTS_METAL 0
#define BGFX_PLATFORM_SUPPORTS_DXIL  0
#define BGFX_PLATFORM_SUPPORTS_PSSL  0
#define BGFX_PLATFORM_SUPPORTS_NVN   0

#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <bx/math.h>
#include <bx/allocator.h>
#include <bimg/decode.h>

#include <niflib.h>
#include <obj/NiObject.h>
#include <obj/NiObjectNET.h>
#include <obj/NiAVObject.h>
#include <obj/NiNode.h>
#include <obj/NiBillboardNode.h>
#include <obj/NiTriBasedGeom.h>
#include <obj/NiTriBasedGeomData.h>
#include <obj/NiTriShape.h>
#include <obj/NiTriShapeData.h>
#include <obj/NiTriStrips.h>
#include <obj/NiTriStripsData.h>
#include <obj/NiSkinInstance.h>
#include <obj/NiSkinData.h>
#include <obj/NiExtraData.h>
#include <obj/NiStringExtraData.h>
#include <obj/NiTexturingProperty.h>
#include <obj/NiMaterialProperty.h>
#include <obj/NiAlphaProperty.h>
#include <obj/NiZBufferProperty.h>
#include <obj/NiVertexColorProperty.h>
#include <obj/NiSpecularProperty.h>
#include <obj/NiCamera.h>
#include <obj/NiStencilProperty.h>
#include <obj/NiWireframeProperty.h>
#include <obj/NiDitherProperty.h>
#include <obj/NiFogProperty.h>
#include <obj/NiShadeProperty.h>
#include <obj/NiSourceTexture.h>
#include <obj/NiTextureEffect.h>
#include <obj/NiProperty.h>
#include <obj/NiInterpolator.h>
#include <obj/NiControllerSequence.h>
#include <obj/NiStringPalette.h>
#include <obj/NiTextKeyExtraData.h>
#include <obj/NiTransformInterpolator.h>
#include <obj/NiTransformData.h>
#include <obj/NiBSplineCompTransformInterpolator.h>
#include <obj/NiBoolInterpolator.h>
#include <obj/NiBoolData.h>
#include <obj/NiVisController.h>
#include <obj/NiInterpController.h>
#include <obj/NiKeyframeData.h>
#include <obj/NiKeyframeController.h>
#include <obj/NiSingleInterpController.h>
#include <obj/NiVisData.h>
#include <gen/SkinWeight.h>
#include <gen/TexDesc.h>
#include <gen/ControllerLink.h>
#include <nif_math.h>

#include <algorithm>
#include <map>
#include <set>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <unordered_map>

using namespace Niflib;

bimg::ImageContainer* complete_mips(bimg::ImageContainer* ic, const void* file, size_t size);      /* texture_loader.cpp */
bgfx::TextureHandle unreadable_picture(const void* data, size_t size, const char* name, uint32_t* out_w, uint32_t* out_h);   /* texture_loader.cpp */

namespace cv4engine {

namespace {

/* --- Internal types (was at file-scope in nif_validate). --- */

struct Vertex {
    float    x, y, z;
    float    nx, ny, nz;
    uint32_t abgr;
    float    u, v;
};

struct Submesh {
    uint8_t             sides       = 0;       /* see GeomLeaf */
    float               glow        = 0;       /* light of its own, from a clip */
    uint32_t            indexStart  = 0;
    uint32_t            indexCount  = 0;
    std::string         textureFile;
    std::string         textureDir;
    bgfx::TextureHandle texture     = BGFX_INVALID_HANDLE;
    bool                visible     = true;
    /* True when the authored texture is Civ4's TeamColor placeholder. Those
     * submeshes are the unit's body: the art carries no diffuse for them,
     * only a 2x2 swatch of RGB(230,0,0) that the engine is expected to swap
     * for the owner's player colour. Drawn as-authored they make every unit
     * in the game bright red. */
    bool                teamColor   = false;
    /* The texture's alpha marks where the owner's colour goes: the body is
     * solid, and drawn as mix(team, skin, alpha) like retail's skin shader. */
    bool                teamMask    = false;
    bool                heraldry    = false;   /* Civ4FlagDecal: emblem in player colours */
    bool                zWrite      = true;
    /* NiAlphaProperty flags propagated from GeomLeaf. Bit 0 = alpha-blend
     * enable; bit 9 = alpha-test enable. Drives the per-submesh blend
     * state in NifModel::render so flat ground-plane decals (mana glow,
     * fur dropshadow, spices ground decoration) composite onto terrain
     * instead of rendering as opaque rectangles. */
    uint16_t            alphaFlags  = 0;
    uint8_t             alphaTestThreshold = 0;
    /* Source/dest blend funcs from NiAlphaProperty (niflib BlendFunc enum). */
    uint8_t             srcBlend    = 6;   /* BF_SRC_ALPHA */
    uint8_t             dstBlend    = 7;   /* BF_ONE_MINUS_SRC_ALPHA */
    /* A shape under a NiBillboardNode: 1 = it turns to face the camera, 2 = it turns
     * about its node's own up (an arrow on the string), which is `axis` in the model.
     * Its vertices then hold, as position, how far they are from the node to its
     * right, up and front, and as normal the node's place. vs_nif.sc does the turning. */
    uint8_t             turn        = 0;
    float               axis[3]     = { 0, 1, 0 };
};

/* What a shape's file data says, copied out of the library once: emitLeaf(). */
struct LeafInputs {
    bool made = false, ok = false, skinned = false;
    std::vector<Vector3> v, n;
    std::vector<Triangle> t;
    std::vector<TexCoord> uvs;
    std::vector<Color4> colours;
    std::vector<NiNode*> bones;                      /* the skin's, with their bind matrices and weights */
    std::vector<Matrix44> boneX;
    std::vector<std::vector<SkinWeight>> weights;
    Matrix44 overall;
    NiNode* root = nullptr;
};

struct GeomLeaf {
    NiTriBasedGeom* geom;
    NiNode*         parentNode;
    NiNode*         turnNode = nullptr;     /* the nearest NiBillboardNode above, see Submesh::turn */
    uint8_t         turnMode = 0;
    Matrix44        geomLocal;
    Matrix44        nonSkinParent;
    std::string     prnBone;
    std::string     textureFile;
    bool            textureMissing = false; /* it names a texture and the file is nowhere: drawn purple, as the original does */
    bool            teamMask = false;       /* see Submesh */
    bool            heraldry = false;
    bool            darkMap  = false;       /* a second texture multiplies the first (not drawn here) */
    bool            solid    = false;       /* skin shader: alpha is not opacity */
    uint32_t        leafIndex;
    bool            visible;
    std::string     hiddenBy;               /* shown only if a clip shows this node */
    /* Parsed NIF properties (any subset may be absent). Layout mirrors the
     * fixed-function pipeline Civ4 was authored against. */
    bool            hasMaterial      = false;
    float           matR = 1.0f, matG = 1.0f, matB = 1.0f, matA = 1.0f;
    float           ambR = 1.0f, ambG = 1.0f, ambB = 1.0f;
    float           emiR = 0.0f, emiG = 0.0f, emiB = 0.0f;
    float           specR= 0.0f, specG= 0.0f, specB= 0.0f;
    float           glossiness       = 0.0f;
    /* NiAlphaProperty: bit 0 = blend enable, bit 9 = alpha-test enable. */
    bool            hasAlphaProp     = false;
    uint16_t        alphaFlags       = 0;
    uint8_t         alphaTestThreshold = 0;
    /* Source & destination blend functions, parsed via niflib's accessor
     * so we honor authored modes (e.g. additive glow vs alpha-over decal). */
    uint8_t         srcBlend         = 6;  /* default = BF_SRC_ALPHA */
    uint8_t         dstBlend         = 7;  /* default = BF_ONE_MINUS_SRC_ALPHA */
    /* NiZBufferProperty: bit 0 = z-test enable, bit 1 = z-write enable. */
    bool            hasZProp         = false;
    uint16_t        zFlags           = 3;     /* default: test+write */
    /* NiVertexColorProperty + per-vertex colors from NiGeometryData. */
    bool            hasVertexColorProp = false;
    uint16_t        vcFlags          = 0;
    int             vertexMode       = 0;     /* 0=src ignore, 1=src emi, 2=src amb-dif */
    int             lightingMode     = 0;     /* 0=emissive, 1=emi+amb+diff */
    /* Less impactful for our renderer; stored so we don't lose info. */
    bool            specularOn       = false;
    uint16_t        stencilFlags     = 0;
    uint8_t         sides            = 0;   /* NiStencilProperty: 2 = the back, 3 = both, else the front */
    void*           inside           = nullptr;   /* NiSourceTexture with its picture in the file */
    bool            wireframe        = false;
    bool            dither           = false;
    bool            hasFog           = false;
    /* NiShadeProperty toggle (0=smooth shading on). */
    bool            flatShade        = false;
};

struct AnimTrack {
    std::string                  boneName;
    std::vector<Key<Vector3>>    transKeys;
    std::vector<Key<Quaternion>> rotKeys;
};

struct VisTrack {
    std::string                     boneName;
    std::vector<Key<unsigned char>> keys;
};

static const uint32_t s_palette[] = {
    0xffe0e0e0, 0xffc0a0d0, 0xffa0d0a0, 0xffd0a0a0,
    0xffd0d0a0, 0xffa0c0d0, 0xffe0c0a0, 0xffc0c0c0,
    0xffd06080, 0xff60d080,
};

/* --- Pure math helpers (no per-instance state). --- */

template <typename T>
static T sampleLinear(const std::vector<Key<T>>& keys, float t, T def)
{
    if (keys.empty()) return def;
    if (t <= keys.front().time) return keys.front().data;
    if (t >= keys.back().time)  return keys.back().data;
    for (size_t i = 1; i < keys.size(); ++i) {
        if (t <= keys[i].time) {
            float t0 = keys[i-1].time, t1 = keys[i].time;
            float a  = (t - t0) / (t1 - t0);
            return keys[i-1].data * (1.0f - a) + keys[i].data * a;
        }
    }
    return keys.back().data;
}

static Quaternion slerp(Quaternion q0, Quaternion q1, float t)
{
    float dot = q0.w*q1.w + q0.x*q1.x + q0.y*q1.y + q0.z*q1.z;
    if (dot < 0) { q1.w=-q1.w; q1.x=-q1.x; q1.y=-q1.y; q1.z=-q1.z; dot=-dot; }
    if (dot > 0.9995f) {
        Quaternion r;
        r.w = q0.w + t*(q1.w - q0.w);
        r.x = q0.x + t*(q1.x - q0.x);
        r.y = q0.y + t*(q1.y - q0.y);
        r.z = q0.z + t*(q1.z - q0.z);
        float n = sqrtf(r.w*r.w + r.x*r.x + r.y*r.y + r.z*r.z);
        if (n > 1e-6f) { r.w/=n; r.x/=n; r.y/=n; r.z/=n; }
        return r;
    }
    float theta_0 = acosf(dot);
    float theta   = theta_0 * t;
    float sin_t   = sinf(theta);
    float sin_t0  = sinf(theta_0);
    float s0 = cosf(theta) - dot * sin_t / sin_t0;
    float s1 = sin_t / sin_t0;
    Quaternion r;
    r.w = s0*q0.w + s1*q1.w;
    r.x = s0*q0.x + s1*q1.x;
    r.y = s0*q0.y + s1*q1.y;
    r.z = s0*q0.z + s1*q1.z;
    return r;
}

static Quaternion sampleQuat(const std::vector<Key<Quaternion>>& keys, float t)
{
    Quaternion id; id.w=1; id.x=0; id.y=0; id.z=0;
    if (keys.empty()) return id;
    if (t <= keys.front().time) return keys.front().data;
    if (t >= keys.back().time)  return keys.back().data;
    for (size_t i = 1; i < keys.size(); ++i) {
        if (t <= keys[i].time) {
            float t0 = keys[i-1].time, t1 = keys[i].time;
            float a  = (t - t0) / (t1 - t0);
            return slerp(keys[i-1].data, keys[i].data, a);
        }
    }
    return keys.back().data;
}

static Matrix44 quatTransToMatrix(Quaternion q, Vector3 trans)
{
    float xx=q.x*q.x, yy=q.y*q.y, zz=q.z*q.z;
    float xy=q.x*q.y, xz=q.x*q.z, yz=q.y*q.z;
    float wx=q.w*q.x, wy=q.w*q.y, wz=q.w*q.z;
    Matrix44 m;
    m[0][0] = 1 - 2*(yy + zz); m[0][1] = 2*(xy + wz);     m[0][2] = 2*(xz - wy);     m[0][3] = 0;
    m[1][0] = 2*(xy - wz);     m[1][1] = 1 - 2*(xx + zz); m[1][2] = 2*(yz + wx);     m[1][3] = 0;
    m[2][0] = 2*(xz + wy);     m[2][1] = 2*(yz - wx);     m[2][2] = 1 - 2*(xx + yy); m[2][3] = 0;
    m[3][0] = trans.x;         m[3][1] = trans.y;         m[3][2] = trans.z;         m[3][3] = 1;
    return m;
}

static std::string dirOf(const std::string& path)
{
    size_t s1 = path.find_last_of('/');
    size_t s2 = path.find_last_of('\\');
    size_t s  = (s1 == std::string::npos) ? s2
              : (s2 == std::string::npos) ? s1
              : (s1 > s2 ? s1 : s2);
    return (s == std::string::npos) ? std::string(".") : path.substr(0, s);
}

/* Normalize a path to forward slashes — Win32 accepts both, but mixed-slash
 * paths in logs are confusing and any non-Win32 build would reject them. */
static std::string normSlashes(std::string s)
{
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}

/* Load a DDS from `dir + "/" + filename`. Returns invalid handle on miss
 * silently — caller is expected to try multiple sources and log once if
 * all fail. */
static bgfx::TextureHandle loadDDSFile(const std::string& dir, const std::string& filename)
{
    if (filename.empty()) return BGFX_INVALID_HANDLE;
    std::string full = normSlashes(dir + "/" + filename);
    FILE* fp = fopen(cv4engine::nativePath(full).c_str(), "rb");
    if (!fp) return BGFX_INVALID_HANDLE;
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    std::vector<uint8_t> buf(sz);
    fread(buf.data(), 1, sz, fp);
    fclose(fp);

    static bx::DefaultAllocator alloc;
    bimg::ImageContainer* img = complete_mips(bimg::imageParse(&alloc, buf.data(), (uint32_t)sz), buf.data(), (size_t)sz);
    if (!img) {
        const bgfx::TextureHandle purple = ::unreadable_picture(buf.data(), (size_t)sz, full.c_str(), nullptr, nullptr);
        if (!bgfx::isValid(purple)) fprintf(stderr, "[nif] bimg failed to parse %s\n", full.c_str());
        return purple;
    }
    const bgfx::Memory* mem = bgfx::makeRef(
        img->m_data, img->m_size,
        [](void*, void* user) { bimg::imageFree((bimg::ImageContainer*)user); },
        img);
    return bgfx::createTexture2D(
        (uint16_t)img->m_width, (uint16_t)img->m_height,
        img->m_numMips > 1, (uint16_t)img->m_numLayers,
        bgfx::TextureFormat::Enum(img->m_format),
        BGFX_SAMPLER_NONE, mem);
}

/* Load a texture by name, trying nifDir → extraTextureDirs → finder. If
 * `name` contains slashes, also try the finder with it as a relative path.
 * Returns invalid + logs once if every fallback misses. */
/* Models share their pictures: a mine, its copies in other states and every
 * variant of it name the same few files. */
struct SharedTexture { bgfx::TextureHandle h; int users; };
static std::map<std::string, SharedTexture> s_shared;
static bgfx::TextureHandle loadDDS(const std::string& dir, const std::string& name)
{
    std::string key = dir + "/" + name;
    for (char& c : key) c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    auto it = s_shared.find(key);
    if (it != s_shared.end()) { ++it->second.users; return it->second.h; }
    const bgfx::TextureHandle h = loadDDSFile(dir, name);
    if (bgfx::isValid(h)) s_shared[key] = { h, 1 };
    return h;
}
static void releaseShared(bgfx::TextureHandle h)
{
    if (!bgfx::isValid(h)) return;
    for (auto it = s_shared.begin(); it != s_shared.end(); ++it)
        if (it->second.h.idx == h.idx) {
            if (--it->second.users > 0) return;
            s_shared.erase(it);
            break;
        }
    bgfx::destroy(h);
}

static bgfx::TextureHandle resolveAndLoadTexture(const std::string& nifDir,
    const std::vector<std::string>& extraDirs,
    const NifModel::TextureFinder& finder,
    const std::string& nameRaw)
{
    std::string name = normSlashes(nameRaw);
    /* If the texture path has a directory component, treat the whole thing
     * as a relative path (artDb.resolve() handles it). Otherwise it's a
     * bare filename — try nifDir / extraDirs then look up by basename. */
    bool hasPath = name.find('/') != std::string::npos;

    bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
    if (hasPath && finder) {
        /* The finder uses basename indexing, so this is equivalent to the
         * filename branch below — but try first since the NIF intended a
         * specific relative path. */
        std::string full = finder(name);
        if (!full.empty()) {
            size_t s = full.find_last_of("/\\");
            std::string dir = (s == std::string::npos) ? "." : full.substr(0, s);
            std::string nm  = (s == std::string::npos) ? full : full.substr(s + 1);
            h = loadDDS(dir, nm);
            if (bgfx::isValid(h)) return h;
        }
    }
    /* Bare-filename search path: nifDir → extra dirs. */
    h = loadDDS(nifDir, name);
    if (bgfx::isValid(h)) return h;
    for (const std::string& d : extraDirs) {
        h = loadDDS(d, name);
        if (bgfx::isValid(h)) return h;
    }
    /* Final: global filename index across all asset roots + FPKs. */
    if (finder) {
        std::string full = finder(name);
        if (!full.empty()) {
            size_t s = full.find_last_of("/\\");
            std::string dir = (s == std::string::npos) ? "." : full.substr(0, s);
            std::string nm  = (s == std::string::npos) ? full : full.substr(s + 1);
            h = loadDDS(dir, nm);
            if (bgfx::isValid(h)) return h;
        }
    }
    fprintf(stderr, "[nif] texture not found anywhere: '%s'\n", name.c_str());
    return BGFX_INVALID_HANDLE;
}

static bgfx::VertexLayout s_layout;
static bool               s_layoutInit = false;

/* Submesh-skip diagnostic logging. Off by default — these messages explain
 * WHY a submesh was dropped (selection-glow overlay or no diffuse texture)
 * and fire for almost every NIF, drowning out signal in the log. Toggled
 * by NifModel::setVerboseLogging(true), wired to the --nif-verbose CLI
 * flag at engine startup. */
static bool g_nifVerbose = false;
/* What a part is drawn with when it names a texture that is nowhere to be found, or
 * that cannot be read: purple, as the original shows it, so the fault is seen. */
static bgfx::TextureHandle missingTexture()
{
    static bgfx::TextureHandle t = BGFX_INVALID_HANDLE;
    if (!bgfx::isValid(t)) {
        const uint8_t purple[4] = { 0xff, 0x00, 0xff, 0xff };
        t = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE, bgfx::copy(purple, 4));
    }
    return t;
}
static bool nifVerbose() { return g_nifVerbose; }

} // anonymous namespace

/* --- The per-instance state. Methods read/write it; pure helpers above
 * are free functions. --- */

struct NifModel::Impl
{
    /* TeamColor.bmp source block -> the skin the retail EXE substitutes for
     * it. Built once per load; see buildTeamColorSubstitutes. Empty for the
     * NIFs (65 of 531 in AoE) that carry no orphan to substitute. */
    std::map<NiSourceTexture*, std::string> teamColorSub;
    /* Every NiSourceTexture filename in the file, for the name-match
     * fallback below. */
    std::vector<std::string> allTexNames;
    void buildTeamColorSubstitutes(const std::vector<NiObjectRef>& blocks,
                                   const char* nifPath);
    std::string teamColorByGeomName(const std::string& geomName) const;

    /* Config. */
    float        scale       = 1.0f;
    bool         yToZUp      = false;
    bool         paused      = false;

    /* Bind-pose y-shift (computed at first rebuildMesh). */
    float        yShift      = 0.0f;
    NifModel::Eye eye;
    bool         yShiftSet   = false;
    float        modelExtent = 1.0f;

    /* Root and skeleton. */
    NiAVObjectRef                    root;
    std::map<NiNode*, Matrix44>      boneWorld;
    std::map<std::string, Matrix44>  boneByName;
    std::map<std::string, NiNode*>   nodeByName;   /* first in tree order, like Gamebryo */
    std::map<NiNode*, Matrix44>      boneLocalOver;
    std::vector<GeomLeaf>            leaves;
    std::unordered_map<const void*, LeafInputs> leafInputs;     /* by shape */
    std::vector<bgfx::TextureHandle> leafTexture;
    bool poseApplied = false;
    bool drawn = false;          /* since the last update() */
    bool posed = false;          /* at least one update() reached the GPU */
    float sincePose = 0.0f;      /* seconds since the shapes were last built for the pose */

    /* Animation. */
    std::vector<AnimTrack> animTracks;
    std::vector<AnimTrack> animTracksRest;
    std::vector<VisTrack>  visTracks;
    std::vector<ModelChannel> channels;      /* see playSurfaces() */
    std::string surfaceClip;
    bool keepAnimated = false;
    bool effectsApart = false;               /* see setEffectsApart() */
    bool apartAny = false;                   /* shapes left to the effect player, and the box round them */
    float apartLo[3] = { 0, 0, 0 }, apartHi[3] = { 0, 0, 0 };   /* in the file's own space */
    struct SelfTrack { std::vector<AnimTrack> track; ModelChannel clock; };
    std::vector<SelfTrack> selfTracks;
    float selfTime = 0.0f, lastTime = 0.0f;
    std::vector<Note> notes;
    std::map<std::string, int> skipped;      /* kinds of clip channel we cannot play */
    float animDuration = 0.0f;
    float animTime     = 0.0f;
    struct Clip {
        std::string path;
        std::vector<AnimTrack> tracks;
        std::vector<VisTrack>  vis;
        std::vector<Note>      notes;
        float length = 0.0f;
        bool  loops = false;
    };
    std::vector<Clip> clips;     /* see addClip() */
    std::vector<Attached> attached;
    std::vector<std::string> watchNames;
    std::vector<Place> watchPlaces;

    /* Static prop geometry. */
    std::vector<Vertex>             propVerts;
    std::vector<uint32_t>           propIdx;
    std::vector<Submesh>             propSubmeshes;
    std::vector<bgfx::TextureHandle> propTextures;

    /* Per-frame geometry (re-skinned every update). */
    std::vector<Vertex>     verts;
    std::vector<uint8_t>    turnMask;       /* per vertex: belongs to a turning shape */
    std::vector<uint32_t>   idx;
    std::vector<Submesh>    submeshes;

    /* bgfx resources. */
    bgfx::DynamicVertexBufferHandle vbh = BGFX_INVALID_HANDLE;
    bgfx::DynamicIndexBufferHandle  ibh = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle        propVbh = BGFX_INVALID_HANDLE;
    bool                            trees = false;
    std::vector<NifModel::Cut>      treeCuts;
    std::vector<GeomLeaf>           cutLeaves;
    struct Tree { uint32_t first, count; float x, z; };
    std::vector<std::vector<Tree>>  treesOf;        /* per submesh; empty = not trees */
    void findTrees();
    bgfx::IndexBufferHandle         propIbh = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle             whiteTex = BGFX_INVALID_HANDLE;

    std::string nifDir;       /* directory of the primary NIF (texture root) */
    std::vector<std::string> extraTextureDirs;
    NifModel::TextureFinder textureFinder;   /* optional fallback */

    Impl();
    ~Impl();

    /* ---- Scene-graph walk + leaf collection. ---- */
    static std::string findPrnBone(NiAVObjectRef start);
    void buildSkeleton(NiAVObjectRef obj, const Matrix44& parentXform, bool collectLeaves);

    /* ---- Geometry emit (per-frame for skinned). ---- */
    void emitLeaf(const GeomLeaf& gl, bool doSkinning);
    void rebuildMesh(bool doSkin);

    /* ---- Animation. ---- */
    void applyTracksAt(const std::vector<AnimTrack>& tracks, float t);
    void sampleAnimation(float t);
    static std::map<std::string, bool> sampleVisibility(const std::vector<VisTrack>& tracks, float t);
    float loadKfInto(const char* kfPath, std::vector<AnimTrack>& out,
                     std::vector<VisTrack>& vis, bool* loops = nullptr);
    void applyVisibility(const std::vector<VisTrack>& tracks, float t);

    /* ---- Prop walk. ---- */
    void walkProp(NiAVObjectRef obj, const Matrix44& parent, const std::string& srcDir);
};

/* ---- Constants of the bgfx vertex layout (single static). ---- */

void NifModel::initVertexLayout()
{
    if (s_layoutInit) return;
    s_layout.begin()
        .add(bgfx::Attrib::Position,  3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal,    3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0,    4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .end();
    s_layoutInit = true;
}

const bgfx::VertexLayout& NifModel::vertexLayout()
{
    return s_layout;
}

/* ---- Impl ctor/dtor. ---- */

NifModel::Impl::Impl() = default;

/* ~NiSkinInstance writes to its bones through raw pointers, so a skin must go
 * while the whole tree is alive. Left to the tree's own destruction order, bones
 * can be freed first and the heap is corrupted. */
static void detachSkins(const NiAVObjectRef& obj)
{
    if (!obj) return;
    obj->ClearControllers();   /* NiBoneLODController also owns skins */
    if (NiGeometryRef g = DynamicCast<NiGeometry>(obj)) g->UnbindSkin();
    if (NiNodeRef n = DynamicCast<NiNode>(obj))
        for (const NiAVObjectRef& c : n->GetChildren()) detachSkins(c);
}

NifModel::Impl::~Impl()
{
    detachSkins(root);
    if (bgfx::isValid(vbh))     bgfx::destroy(vbh);
    if (bgfx::isValid(ibh))     bgfx::destroy(ibh);
    if (bgfx::isValid(propVbh)) bgfx::destroy(propVbh);
    if (bgfx::isValid(propIbh)) bgfx::destroy(propIbh);
    if (bgfx::isValid(whiteTex)) bgfx::destroy(whiteTex);
    for (auto h : leafTexture) releaseShared(h);
    for (auto h : propTextures) releaseShared(h);
}

/* ---- Prn extra-data walk. ---- */

std::string NifModel::Impl::findPrnBone(NiAVObjectRef start)
{
    for (NiAVObjectRef cur = start; cur; ) {
        for (Ref<NiExtraData> ed : cur->GetExtraData()) {
            NiStringExtraDataRef sed = DynamicCast<NiStringExtraData>(ed);
            if (sed && sed->GetName() == "Prn") return sed->GetData();
        }
        NiNodeRef par = cur->GetParent();
        cur = par ? StaticCast<NiAVObject>(par) : NiAVObjectRef();
    }
    return std::string();
}

/* ---- Skeleton + leaf collection. ---- */

void NifModel::Impl::buildSkeleton(NiAVObjectRef obj, const Matrix44& parentXform,
                                   bool collectLeaves)
{
    if (!obj) return;
    Matrix44 local;
    if (NiNodeRef nn = DynamicCast<NiNode>(obj)) {
        auto it = boneLocalOver.find(nn);
        local = (it != boneLocalOver.end()) ? it->second : nn->GetLocalTransform();
    } else {
        local = obj->GetLocalTransform();
    }
    Matrix44 world = local * parentXform;
    if (NiNodeRef node = DynamicCast<NiNode>(obj)) {
        boneWorld[node] = world;
        std::string nm = node->GetName();
        if (!nm.empty()) { boneByName[nm] = world; nodeByName.emplace(nm, node); }
        for (NiAVObjectRef child : node->GetChildren())
            buildSkeleton(child, world, collectLeaves);
        return;
    }
    if (!collectLeaves) return;
    if (NiTriBasedGeomRef geom = DynamicCast<NiTriBasedGeom>(obj)) {
        /* Honour NiAVObject's hidden bit (flags & 0x0001 = APP_CULLED).
         *
         * This is the authoritative "do not draw me" signal, and Civ4 art
         * leans on it heavily: skeleton Bone proxies, Biped Object rig
         * helpers, bounding Spheres, shadow proxies, hidden LOD variants
         * and - the visible offender - SelectionBox widgets that retail
         * only shows while a unit is selected. Untextured, they render as
         * flat white or flat material colour and sit on top of the unit.
         *
         * The heuristics below (flat / tiny / no-material) were catching
         * some of these by shape, but a substantial hidden mesh that does
         * carry a material passes all of them and gets drawn in its raw
         * material colour. Reading the flag replaces that guesswork with
         * what the asset actually says. niflib notes flags are "commonly
         * 0x000C or 0x000A" - bit 0 clear - and every hidden mesh observed
         * here reads 0x0011/0x0015/0x0017. */
        /* Fully transparent geometry (material alpha 0) can never be
         * visible. Dropping it here rather than relying on the alpha-blend
         * path means it stays invisible even when the submesh carries no
         * NiAlphaProperty blend bit -- which is how the blueprint quad came
         * out solid. We run no alpha controllers, so nothing animates it
         * back up. */
        /* Does its surface change by itself or by a clip? */
        bool lively = false, body = false;
        if (keepAnimated)
            for (const auto& p : geom->GetProperties())
                for (const auto& c : p->GetControllers()) {
                    const std::string t = c->GetType().GetTypeName();
                    lively |= t == "NiTextureTransformController" || t == "NiAlphaController";
                }
        {
            NiMaterialPropertyRef mp0 = DynamicCast<NiMaterialProperty>(
                geom->GetPropertyByType(NiMaterialProperty::TYPE));
            /* A material's alpha is opacity only where something looks at it: where
             * the shape blends or tests alpha, by its own NiAlphaProperty or the
             * nearest one above it. Without that it is drawn solid whatever the
             * material says: the head and wings of Condatis, the wings of the Blood
             * Dragon, whole castles (one exporter writes alpha 0 into every
             * material). The Great Engineer's blueprint quad blends, and stays out. */
            NiAlphaPropertyRef ap0 = DynamicCast<NiAlphaProperty>(geom->GetPropertyByType(NiAlphaProperty::TYPE));
            for (NiNodeRef up = geom->GetParent(); up && !ap0; up = up->GetParent())
                ap0 = DynamicCast<NiAlphaProperty>(up->GetPropertyByType(NiAlphaProperty::TYPE));
            body = !ap0 || !(ap0->GetFlags() & 0x0201);
            if (!lively && mp0 && mp0->GetTransparency() <= 0.0f && !body) {
                if (nifVerbose())
                    fprintf(stderr,
                            "[nif]   submesh '%s' -> skipped: material alpha 0\n",
                            geom->GetName().c_str());
                return;
            }
        }
        /* A hidden parent hides everything below it: window lights and
         * smoke that only an animation switches on. */
        bool hidden = (geom->GetFlags() & 0x0001) != 0, switched = false;
        std::string hiddenBy = hidden ? geom->GetName() : std::string();
        auto hasSwitch = [](NiObjectNET* o) {
            for (const auto& c : o->GetControllers()) if (c->GetType().GetTypeName() == "NiVisController") return true;
            return false; };
        if (hidden) switched = hasSwitch((NiObjectNET*)(NiTriBasedGeom*)geom);
        for (NiNodeRef up = geom->GetParent(); up && !hidden; up = up->GetParent()) {
            hidden = (up->GetFlags() & 0x0001) != 0;
            if (hidden) { hiddenBy = up->GetName(); switched = hasSwitch((NiObjectNET*)(NiNode*)up); }
        }
        if (hidden && !(keepAnimated && switched)) {
            if (nifVerbose())
                fprintf(stderr,
                        "[nif]   submesh '%s' -> skipped: HIDDEN (avFlags=0x%04x)\n",
                        geom->GetName().c_str(), geom->GetFlags());
            return;
        }
        std::string gn = geom->GetName();
        std::transform(gn.begin(), gn.end(), gn.begin(),
                       [](char c){ return (char)tolower((unsigned char)c); });
        /* Drop Civ4 drop-shadow blob meshes — flat dark quads the original
         * engine projects on the ground. We don't project them, so they'd
         * render as black rectangles. They carry "shadow" as a standalone
         * word, a suffix, or a descriptor head: "shadow", "Drop_Shadow",
         * "*_shadow", "ShadowGeometry", "ShadowNode_01", "shadow_plane*",
         * "*shadowMap", "Lod0_shadowShape", ...
         *
         * The D'Tesh ("Shadow" faction) buildings, however, use "shadow_"
         * as a THEME PREFIX on real geometry that MUST survive:
         *   shadow_quarry (Barrow), shadow_barracks, shadow_library,
         *   shadow_fort, shadow_mana_focus, shadow_stoneconvert.
         * So treat the mesh as a drop-shadow ONLY when "shadow" is not a
         * theme prefix followed by a real (non-shadow-descriptor) noun. */
        if (gn.find("shadow") != std::string::npos) {
            auto startsWith = [](const std::string& s, const char* p) {
                for (size_t i = 0; p[i]; ++i)
                    if (i >= s.size() || s[i] != p[i]) return false;
                return true;
            };
            bool themeGeometry = false;
            if (startsWith(gn, "shadow_") || startsWith(gn, "shadow ")) {
                std::string rest = gn.substr(7);
                static const char* const kShadowDescriptors[] = {
                    "plane", "map", "node", "geom", "shape",
                    "texture", "mesh", "caster", "blob",
                };
                themeGeometry = true;
                for (const char* d : kShadowDescriptors)
                    if (startsWith(rest, d)) { themeGeometry = false; break; }
            }
            if (!themeGeometry) return;
        }
        GeomLeaf gl{};
        gl.geom         = geom;
        gl.parentNode   = obj->GetParent();
        gl.geomLocal    = local;
        gl.nonSkinParent= parentXform;
        gl.prnBone      = findPrnBone(obj);
        gl.leafIndex    = (uint32_t)leaves.size();
        gl.visible      = !hidden;
        gl.hiddenBy     = hiddenBy;
        for (NiNodeRef up = geom->GetParent(); up && !gl.turnNode; up = up->GetParent())
            if (NiBillboardNodeRef b = DynamicCast<NiBillboardNode>(up)) {
                /* The low three bits are the way of turning (Gamebryo keeps a flag above
                 * them): 1 and 5 about its own up, the rest to face the camera. */
                const int way = (int)b->GetBillboardMode() & 7;
                gl.turnNode = (NiNode*)up;
                gl.turnMode = geom->GetSkinInstance() ? 0 : (way == 1 || way == 5) ? 2 : 1;
            }
        /* Walk every NiProperty attached to this geom and extract anything
         * useful. Storage is exhaustive; rendering currently uses material
         * color/alpha + alpha-blend flag, and ignores the rest. */
        /* A shape without a texturing property of its own wears the nearest one above it in the tree, as
         * the original's scene graph hands properties down (a mod's unit whose body had none came out white). */
        std::vector<Ref<NiProperty>> worn;
        for (Ref<NiProperty> p : geom->GetProperties()) worn.push_back(p);
        if (!geom->GetPropertyByType(NiTexturingProperty::TYPE))
            for (NiNodeRef up = geom->GetParent(); up; up = up->GetParent())
                if (Ref<NiProperty> tp = up->GetPropertyByType(NiTexturingProperty::TYPE)) { worn.push_back(tp); break; }
        for (Ref<NiProperty> p : worn) {
            if (!p) continue;
            if (NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(p)) {
                if (tp->HasTexture(DECAL_0_MAP) && tp->GetTexture(DECAL_0_MAP).source) {
                    std::string d = tp->GetTexture(DECAL_0_MAP).source->GetTextureFileName();
                    for (char& ch : d) if (ch >= 'A' && ch <= 'Z') ch += 32;
                    gl.heraldry = d.find("playercolor") != std::string::npos;
                }
                gl.darkMap = tp->HasTexture(DARK_MAP) && tp->GetTexture(DARK_MAP).source;
                if (tp->GetTextureCount() > 0) {
                    TexDesc& base = tp->GetTexture(0);
                    if (!base.source && !gl.heraldry && tp->HasTexture(DETAIL_MAP)
                        && tp->GetTexture(DETAIL_MAP).source) {
                        /* Ships and siege engines (Civ4Mech.fx) keep the skin
                         * in the detail slot, with the same team mask. */
                        gl.textureFile = tp->GetTexture(DETAIL_MAP).source->GetTextureFileName();
                        gl.teamMask = gl.solid = true;
                    }
                    if (!base.source && gl.textureFile.empty() && !gl.heraldry && tp->HasTexture(DECAL_0_MAP)
                        && tp->GetTexture(DECAL_0_MAP).source) {
                        /* The skin where the original's units have it, over a team colour picture that this
                         * model was saved without (a mod's Molemen: their bodies came out white). */
                        gl.textureFile = tp->GetTexture(DECAL_0_MAP).source->GetTextureFileName();
                        gl.teamMask = gl.solid = true;
                    }
                    if (base.source) {
                        gl.textureFile = base.source->GetTextureFileName();
                        /* Such pictures keep the name of a file that was never shipped. */
                        if (!base.source->IsTextureExternal()) {
                            gl.inside = (NiSourceTexture*)base.source;
                            if (gl.textureFile.empty()) gl.textureFile = "(inside)";
                        }
                        /* Swap the TeamColor.bmp marker for the skin the
                         * retail EXE binds in its place, if this NIF carries
                         * one (see buildTeamColorSubstitutes). */
                        /* Normally the skin is the first decal on the same
                         * property, which GetTextureCount() does not cover. */
                        std::string lower = gl.textureFile;
                        for (char& ch : lower) if (ch >= 'A' && ch <= 'Z') ch += 32;
                        NiSourceTextureRef skin;
                        if (lower.find("teamcolor") != std::string::npos && tp->HasTexture(DECAL_0_MAP))
                            skin = tp->GetTexture(DECAL_0_MAP).source;
                        auto sub = teamColorSub.find(base.source);
                        if (skin) {
                            gl.textureFile = skin->GetTextureFileName();
                            gl.teamMask = gl.solid = true;
                        } else if (sub != teamColorSub.end()) {
                            gl.textureFile = sub->second;
                        } else {
                            std::string tf = gl.textureFile;
                            for (char& ch : tf) if (ch >= 'A' && ch <= 'Z') ch += 32;
                            size_t sl = tf.find_last_of("/\\");
                            std::string bn = (sl == std::string::npos) ? tf : tf.substr(sl + 1);
                            if (bn.compare(0, 9, "teamcolor") == 0) {
                                std::string byName =
                                    teamColorByGeomName(geom->GetName());
                                if (!byName.empty()) {
                                    gl.textureFile = byName;
                                    if (nifVerbose())
                                        fprintf(stderr, "[nif]   teamcolor substitute: "
                                                "'%s' (name match on geom '%s')\n",
                                                byName.c_str(), geom->GetName().c_str());
                                }
                            }
                        }
                    }
                }
                /* Slot inventory. Civ4 puts the team-colour placeholder in a
                 * slot ABOVE the base map on the very same NiTexturingProperty
                 * (base NIFs only; the _FX twin drops it), so "which slot" is
                 * the whole question when reproducing team colouring. Dumped
                 * rather than acted on: nothing downstream reads slots > 0
                 * yet. */
                if (nifVerbose()) {
                    for (int si = 0; si < (int)tp->GetTextureCount(); ++si) {
                        TexDesc& td = tp->GetTexture(si);
                        if (!td.source) continue;
                        fprintf(stderr, "[nif]     texslot %d: '%s' uvSet=%u\n",
                                si, td.source->GetTextureFileName().c_str(),
                                (unsigned)td.uvSet);
                    }
                }
            } else if (NiMaterialPropertyRef mp = DynamicCast<NiMaterialProperty>(p)) {
                Color3 d = mp->GetDiffuseColor();
                Color3 a = mp->GetAmbientColor();
                Color3 e = mp->GetEmissiveColor();
                Color3 s = mp->GetSpecularColor();
                gl.matR = d.r; gl.matG = d.g; gl.matB = d.b;
                gl.ambR = a.r; gl.ambG = a.g; gl.ambB = a.b;
                gl.emiR = e.r; gl.emiG = e.g; gl.emiB = e.b;
                gl.specR= s.r; gl.specG= s.g; gl.specB= s.b;
                gl.glossiness = mp->GetGlossiness();
                gl.matA = mp->GetTransparency();   /* opacity (1=opaque) — name lies */
                if (body && gl.matA <= 0.0f) gl.matA = 1.0f;
                gl.hasMaterial = true;
            } else if (NiAlphaPropertyRef ap = DynamicCast<NiAlphaProperty>(p)) {
                gl.alphaFlags = ap->GetFlags();
                gl.alphaTestThreshold = ap->GetTestThreshold();
                gl.srcBlend  = (uint8_t)ap->GetSourceBlendFunc();
                gl.dstBlend  = (uint8_t)ap->GetDestBlendFunc();
                gl.hasAlphaProp = true;
            } else if (NiZBufferPropertyRef zp = DynamicCast<NiZBufferProperty>(p)) {
                gl.zFlags = zp->GetFlags();
                gl.hasZProp = true;
            } else if (NiVertexColorPropertyRef vp = DynamicCast<NiVertexColorProperty>(p)) {
                gl.vcFlags    = vp->GetFlags();
                gl.vertexMode = (int)vp->GetVertexMode();
                gl.lightingMode = (int)vp->GetLightingMode();
                gl.hasVertexColorProp = true;
            } else if (NiSpecularPropertyRef sp = DynamicCast<NiSpecularProperty>(p)) {
                gl.specularOn = sp->GetSpecularState();
            } else if (NiStencilPropertyRef stp = DynamicCast<NiStencilProperty>(p)) {
                gl.stencilFlags = stp->GetFlags();
                gl.sides = (uint8_t)stp->GetFaceDrawMode();
            } else if (DynamicCast<NiWireframeProperty>(p)) {
                gl.wireframe = true;
            } else if (DynamicCast<NiDitherProperty>(p)) {
                gl.dither = true;
            } else if (DynamicCast<NiFogProperty>(p)) {
                gl.hasFog = true;
            } else if (DynamicCast<NiShadeProperty>(p)) {
                gl.flatShade = true;
            }
        }
        /* The exporter hangs "zMode10" (test, do not write) on the billboard node,
         * not on its shape: without it each cloud sheet would hide the ones behind. */
        if (gl.turnNode && !gl.hasZProp)
            for (NiNodeRef up = geom->GetParent(); up && !gl.hasZProp; up = up->GetParent())
                if (NiZBufferPropertyRef zp = DynamicCast<NiZBufferProperty>(up->GetPropertyByType(NiZBufferProperty::TYPE))) {
                    gl.zFlags = zp->GetFlags();
                    gl.hasZProp = true;
                }
        if (geom->HasShader()) {
            const std::string sh = geom->GetShader();
            if (sh.compare(0, 13, "TCiv4Skinning") == 0) {
                /* The version without team colour (SkinningPS_11) hands the skin's
                 * alpha on, and the model's own blending applies: the sand
                 * around a Sand Wyrm fades out. It still hides what is behind. */
                gl.teamMask = sh.find("NoTeam") == std::string::npos;
                gl.solid    = gl.teamMask || !(gl.alphaFlags & 0x0001);
                if (!gl.solid) gl.alphaFlags |= 0x0200;
            }
        }
        /* Compute AABB to detect flat billboard/highlight geometry. Civ4
         * bonus NIFs all ship with a tiny selection-marker quad (the green
         * rhomboid on top of every resource model) authored against a
         * NiBillboardNode + alpha-gradient texture pipeline we don't
         * implement. Such quads have 4 vertices coplanar on one axis;
         * real 3D geometry has volume on every axis. */
        float bbMinX=1e30f, bbMaxX=-1e30f;
        float bbMinY=1e30f, bbMaxY=-1e30f;
        float bbMinZ=1e30f, bbMaxZ=-1e30f;
        int vertCount = 0, triCount = 0;
        if (Ref<NiGeometryData> gd = geom->GetData()) {
            if (NiTriBasedGeomDataRef td = DynamicCast<NiTriBasedGeomData>(gd)) {
                std::vector<Vector3> vv = td->GetVertices();
                vertCount = (int)vv.size();
                triCount  = (int)td->GetTriangles().size();
                for (const Vector3& vt : vv) {
                    if (vt.x < bbMinX) bbMinX = vt.x; if (vt.x > bbMaxX) bbMaxX = vt.x;
                    if (vt.y < bbMinY) bbMinY = vt.y; if (vt.y > bbMaxY) bbMaxY = vt.y;
                    if (vt.z < bbMinZ) bbMinZ = vt.z; if (vt.z > bbMaxZ) bbMaxZ = vt.z;
                }
            }
        }
        float rx = vertCount ? bbMaxX - bbMinX : 0.0f;
        float ry = vertCount ? bbMaxY - bbMinY : 0.0f;
        float rz = vertCount ? bbMaxZ - bbMinZ : 0.0f;
        float maxR = std::max({rx, ry, rz});
        float minR = std::min({rx, ry, rz});
        /* "Flat" = degenerate plane (effectively zero thickness on one axis),
         * not just "thin geometry". Civ4 authors flat decals at exactly Z=0;
         * thin-but-real model parts (e.g. Spices leaves at Z=0.69 NIF units)
         * have non-zero minimum extent and should survive. Both conditions
         * must hold: tiny ratio AND tiny absolute extent. */
        bool  isFlat = (maxR > 0.001f) && (minR / maxR < 0.05f) && (minR < 0.5f);
        bool  alphaBlend = (gl.alphaFlags & 0x0001) != 0;

        fprintf(stderr,
                "[nif]   submesh '%s' verts=%d tris=%d aabb=%.2fx%.2fx%.2f"
                " tex='%s' alphaFlags=0x%04x mat=%s(%.2f,%.2f,%.2f,%.2f)"
                " flat=%d avFlags=0x%04x%s\n",
                geom->GetName().c_str(), vertCount, triCount, rx, ry, rz,
                gl.textureFile.c_str(), gl.alphaFlags,
                gl.hasMaterial ? "yes" : "no",
                gl.matR, gl.matG, gl.matB, gl.matA,
                isFlat ? 1 : 0,
                geom->GetFlags(),
                (geom->GetFlags() & 0x0001) ? " HIDDEN" : "");

        /* Glows (flat sheets that add their light: the blue shine of mana, a
         * shrine's halo) and surfaces that the art itself animates are part of the
         * model and always shown. A unit's are played by the effect player, which
         * runs their controllers and second textures (see setEffectsApart); for
         * everything else they are drawn here like any other shape. (They were once
         * taken for selection marks and left out: drawn without turning to the
         * camera and without their own blending they were coloured rectangles.) */
        if (effectsApart && NifModel::playedApart((NiTriBasedGeom*)geom)) {
            if (nifVerbose()) fprintf(stderr,
                    "[nif]   -> left to the effect player: blends src=%u dst=%u, %s\n",
                    gl.srcBlend, gl.dstBlend, isFlat ? "flat" : "animated surface");
            if (vertCount) {
                for (int c = 0; c < 8; ++c) {
                    const Vector3 p = world * Vector3(c & 1 ? bbMaxX : bbMinX, c & 2 ? bbMaxY : bbMinY, c & 4 ? bbMaxZ : bbMinZ);
                    const float q[3] = { p.x, p.y, p.z };
                    for (int k = 0; k < 3; ++k) {
                        apartLo[k] = apartAny ? std::min(apartLo[k], q[k]) : q[k];
                        apartHi[k] = apartAny ? std::max(apartHi[k], q[k]) : q[k];
                    }
                    apartAny = true;
                }
            }
            return;
        }
        /* A glow whose outline is in its second texture (a round halo cut out of a
         * plain sheet of light) would be a bright rectangle here, where only the
         * first is drawn. Left out until this renderer has a second texture stage;
         * the effect player has one, see EffectModel::paint(). */
        if (isFlat && (gl.alphaFlags & 0x0001) && !(gl.srcBlend == 6 && gl.dstBlend == 7) && gl.darkMap && !geom->GetSkinInstance()) {
            if (nifVerbose()) fprintf(stderr, "[nif]   -> skipped: glow sheet shaped by a second texture\n");
            return;
        }
        if (gn.compare(0, 7, "treecut") == 0) { cutLeaves.push_back(gl); return; }
        if (gl.textureFile.empty()) {
            /* Drop a submesh as a marker if any of these hold:
             *   - isFlat: coplanar-in-one-axis geometry is always a decal /
             *     footprint marker (e.g. tribal village's blue rhomboid).
             *   - tiny: ≤16 verts / ≤24 tris is the selection-marker
             *     octahedron or similar widget anchor.
             *   - !hasMaterial: bounds-sphere / collision dummy with no
             *     color information at all.
             * Otherwise keep — it's a substantial flat-shaded material-
             * colored mesh (Barrow's shadowquarry.nif, etc). emitLeaf
             * bakes the material RGBA into vertex color. */
            const bool tinyMarker = (vertCount <= 16 && triCount <= 24);
            if (isFlat || tinyMarker || !gl.hasMaterial) {
                const char* reason = isFlat ? "FLAT MARKER"
                                  : tinyMarker ? "WIDGET MARKER"
                                  : "NO TEXTURE";
                if (nifVerbose()) fprintf(stderr,
                        "[nif]   -> skipped: %s (verts=%d, tris=%d, isFlat=%d, mat=%d)\n",
                        reason, vertCount, triCount, isFlat ? 1 : 0, gl.hasMaterial ? 1 : 0);
                return;
            }
        }
        leaves.push_back(gl);
    }
}

/* Sorts each submesh's triangles by tree. A tree is what hangs together; the
 * crossed quads of one trunk share a centre and so are cut together. */
void NifModel::Impl::findTrees()
{
    treesOf.assign(submeshes.size(), {});
    for (size_t s = 0; s < submeshes.size(); ++s) {
        const Submesh& sm = submeshes[s];
        const uint32_t a = sm.indexStart, n = sm.indexCount / 3;
        if (n < 2) continue;
        std::map<std::array<float, 3>, uint32_t> spot;
        std::vector<uint32_t> up;
        std::function<uint32_t(uint32_t)> top = [&](uint32_t i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; };
        std::vector<uint32_t> at(sm.indexCount);
        for (uint32_t i = 0; i < sm.indexCount; ++i) {
            const Vertex& v = verts[idx[a + i]];
            auto it = spot.emplace(std::array<float, 3>{ v.x, v.y, v.z }, (uint32_t)up.size());
            if (it.second) up.push_back((uint32_t)up.size());
            at[i] = it.first->second;
        }
        for (uint32_t t = 0; t < n; ++t) { up[top(at[t*3+1])] = top(at[t*3]); up[top(at[t*3+2])] = top(at[t*3]); }
        std::map<uint32_t, std::vector<uint32_t>> parts;
        for (uint32_t t = 0; t < n; ++t) parts[top(at[t*3])].push_back(t);
        const std::vector<uint32_t> old(idx.begin() + a, idx.begin() + a + sm.indexCount);
        uint32_t to = a;
        for (const auto& p : parts) {
            Tree tr{ to, (uint32_t)p.second.size() * 3, 0, 0 };
            float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
            for (uint32_t t : p.second)
                for (int k = 0; k < 3; ++k) {
                    const uint32_t i = old[t*3 + k];
                    const Vertex& v = verts[i];
                    lo[0] = std::min(lo[0], v.x); hi[0] = std::max(hi[0], v.x);
                    lo[1] = std::min(lo[1], v.z); hi[1] = std::max(hi[1], v.z);
                    idx[to++] = i;
                }
            tr.x = 0.5f * (lo[0] + hi[0]); tr.z = 0.5f * (lo[1] + hi[1]);
            treesOf[s].push_back(tr);
        }
    }
}

/* ---- Per-leaf emit (skinned or non-skinned). ---- */

void NifModel::Impl::emitLeaf(const GeomLeaf& gl, bool doSkinning)
{
    NiTriBasedGeom* geom = gl.geom;
    /* What the file says about this shape does not change while the model lives, and the
     * library hands out a copy at each asking: taken once (see LeafInputs). This function
     * runs for every shape of every moving model in every frame. */
    LeafInputs& in = leafInputs[geom];
    if (!in.made) {
        in.made = true;
        Ref<NiGeometryData> gdata = geom->GetData();
        NiTriBasedGeomDataRef data = DynamicCast<NiTriBasedGeomData>(gdata);
        if (data) {
            in.ok = true;
            in.v = data->GetVertices(); in.n = data->GetNormals(); in.t = data->GetTriangles();
            if (data->GetUVSetCount() > 0) in.uvs = data->GetUVSet(0);
            in.colours = data->GetColors();
            NiSkinInstanceRef skin = geom->GetSkinInstance();
            if (skin && skin->GetSkinData()) {
                NiSkinDataRef sdata = skin->GetSkinData();
                in.skinned = true;
                in.overall = sdata->GetOverallTransform();
                NiNodeRef rootRef = skin->GetSkeletonRoot();
                in.root = (NiNode*)rootRef;
                const std::vector<NiNodeRef> bones = skin->GetBones();
                const unsigned bcnt = sdata->GetBoneCount();
                for (unsigned b = 0; b < bcnt && b < bones.size(); ++b) {
                    in.bones.push_back((NiNode*)bones[b]);
                    in.boneX.push_back(sdata->GetBoneTransform(b));
                    in.weights.push_back(sdata->GetBoneWeights(b));
                }
            }
        }
    }
    if (!in.ok) return;
    const std::vector<Vector3>&  v = in.v;
    const std::vector<Vector3>&  n = in.n;
    const std::vector<Triangle>& t = in.t;
    const std::vector<TexCoord>& uvs = in.uvs;
    /* Per-vertex colors, if present. Only honor them when the geom has a
     * NiVertexColorProperty pointing them at the diffuse channel (or no
     * vertex-color property at all but colors are present — common in
     * Civ4 effect NIFs). */
    std::vector<Color4> vcols;
    if (!gl.hasVertexColorProp ||
        gl.vertexMode == 2 /* VERT_MODE_SRC_AMB_DIF */) {
        vcols = in.colours;
    }
    /* Vertex color encoding (ABGR uint8) — matches nif_validate exactly:
     * white when a diffuse texture is bound (texture provides the hue),
     * palette colour when the submesh is untextured (keeps leaves visually
     * distinguishable). NiMaterialProperty values are still parsed onto
     * GeomLeaf in case we want to consume them later, but they don't
     * override the vertex color here. */
    auto packAbgr = [](float r, float g, float b, float a) -> uint32_t {
        auto cl = [](float v) -> uint32_t {
            int x = (int)(v * 255.0f + 0.5f);
            if (x < 0) x = 0; if (x > 255) x = 255; return (uint32_t)x;
        };
        return (cl(a) << 24) | (cl(b) << 16) | (cl(g) << 8) | cl(r);
    };
    /* Vertex color selection:
     *   textured:        white (texture provides the hue)
     *   material-only:   NiMaterialProperty diffuse RGBA (flat-shaded mesh)
     *   palette fallback: deterministic per-leaf color (debug aid for
     *                    geometry without texture OR material) */
    uint32_t color;
    if (gl.textureMissing) {
        /* The original shows what has lost its texture in purple, so that the fault
         * is seen and found. Solid, whatever the material says. */
        color = 0xFFFF00FFu;
    } else if (!gl.textureFile.empty()) {
        /* White RGB (the texture supplies the hue) but keep the material's
         * ALPHA. Forcing 0xff here drew fully-transparent geometry opaque:
         * the Great Engineer's blueprint quad (GE_plans.dds, a 4-vertex
         * billboard authored at alpha 0.00) rendered as a big white slab in
         * front of the unit. */
        color = packAbgr(1.0f, 1.0f, 1.0f, gl.hasMaterial ? gl.matA : 1.0f);
    } else if (gl.hasMaterial) {
        color = packAbgr(gl.matR, gl.matG, gl.matB, gl.matA);
    } else {
        color = s_palette[gl.leafIndex % (sizeof(s_palette)/sizeof(s_palette[0]))];
    }
    (void)packAbgr;

    bool skinned = doSkinning && in.skinned;

    Matrix44 effectiveParent = gl.nonSkinParent;
    if (!gl.prnBone.empty()) {
        auto it = boneByName.find(gl.prnBone);
        if (it != boneByName.end()) effectiveParent = it->second;
    }
    Matrix44 nonSkinXform = gl.geomLocal * effectiveParent;

    std::vector<Vector3> finalPos(v.size(), Vector3(0,0,0));
    std::vector<Vector3> finalNrm(v.size(), Vector3(0,0,0));
    std::vector<float>   totalW (v.size(), 0.0f);

    if (skinned) {
        const std::vector<NiNode*>& bones = in.bones;
        const unsigned bcnt = (unsigned)bones.size();
        /* Full chain: bone, then back out of the skeleton root into the
         * mesh's own space, then the mesh node's transform. For most models
         * the tail cancels to identity, but artists resize or hide a skinned
         * part by scaling its node (the -Hyapon horses, the nuckelavee), and
         * without it the nuckelavee comes out 38 plots wide. overall and the
         * mesh transform belong together: overall alone sinks the body. */
        Matrix44 tail = Matrix44::IDENTITY;
        {
            Matrix44 rootW = Matrix44::IDENTITY;
            auto rit = boneWorld.find(in.root);
            if (rit != boneWorld.end()) rootW = rit->second;
            if (std::fabs(rootW.Determinant()) > 1e-12f)
                tail = rootW.Inverse() * in.overall
                     * (gl.geomLocal * gl.nonSkinParent);
        }
        for (unsigned b = 0; b < bcnt && b < bones.size(); ++b) {
            NiNode* boneRaw = bones[b];
            auto it = boneWorld.find(boneRaw);
            if (it == boneWorld.end()) continue;
            Matrix44 boneW = it->second;
            const Matrix44& sX = in.boneX[b];
            Matrix44 total = sX * boneW * tail;
            const std::vector<SkinWeight>& ws = in.weights[b];
            for (const SkinWeight& w : ws) {
                if (w.index >= v.size()) continue;
                Vector3 vw = total * v[w.index];
                finalPos[w.index] = finalPos[w.index] + (vw * w.weight);
                totalW[w.index] += w.weight;
                if (w.index < n.size()) {
                    Vector3 origin = total * Vector3(0,0,0);
                    Vector3 nw     = total * n[w.index];
                    Vector3 nrot{ nw.x-origin.x, nw.y-origin.y, nw.z-origin.z };
                    finalNrm[w.index] = finalNrm[w.index] + (nrot * w.weight);
                }
            }
        }
        for (size_t i = 0; i < v.size(); ++i) {
            if (totalW[i] <= 0.001f) {
                finalPos[i] = nonSkinXform * v[i];
                if (i < n.size()) {
                    Vector3 origin = nonSkinXform * Vector3(0,0,0);
                    Vector3 nw     = nonSkinXform * n[i];
                    finalNrm[i] = Vector3{ nw.x-origin.x, nw.y-origin.y, nw.z-origin.z };
                }
            }
        }
    } else {
        for (size_t i = 0; i < v.size(); ++i) {
            finalPos[i] = nonSkinXform * v[i];
            if (i < n.size()) {
                Vector3 origin = nonSkinXform * Vector3(0,0,0);
                Vector3 nw     = nonSkinXform * n[i];
                finalNrm[i] = Vector3{ nw.x-origin.x, nw.y-origin.y, nw.z-origin.z };
            }
        }
    }

    /* A shape that turns to the camera: measured from its node, along the node's axes. */
    std::vector<uint32_t> turnColour;
    Vector3 turnAxis(0, 1, 0);
    bool turns = false;
    if (gl.turnMode && !skinned) {
        auto it = boneWorld.find(gl.turnNode);
        if (it != boneWorld.end()) {
            const Matrix44& B = it->second;
            const Vector3 at(B[3][0], B[3][1], B[3][2]);
            Vector3 ax[3];
            bool sound = true;
            for (int r = 0; r < 3; ++r) {
                ax[r] = Vector3(B[r][0], B[r][1], B[r][2]);
                const float l = sqrtf(ax[r].x*ax[r].x + ax[r].y*ax[r].y + ax[r].z*ax[r].z);
                if (l < 1e-6f) { sound = false; break; }
                ax[r] = ax[r] * (1.0f / l);
            }
            if (sound) {
                turns = true;
                turnAxis = ax[1];
                for (size_t i = 0; i < v.size(); ++i) {
                    const Vector3 p = nonSkinXform * v[i];
                    const Vector3 d(p.x - at.x, p.y - at.y, p.z - at.z);
                    finalPos[i] = Vector3(d.x*ax[0].x + d.y*ax[0].y + d.z*ax[0].z, d.x*ax[1].x + d.y*ax[1].y + d.z*ax[1].z,
                                          d.x*ax[2].x + d.y*ax[2].y + d.z*ax[2].z);
                    finalNrm[i] = at;
                }
                /* Not lit by the sun as it turns (a cloud would darken with the view):
                 * its own glow and a middling daylight, as the effects are drawn. */
                const bool own = gl.hasVertexColorProp && gl.vertexMode == 2 && !vcols.empty();
                turnColour.resize(v.size());
                for (size_t i = 0; i < v.size(); ++i) {
                    float r = gl.hasMaterial ? gl.matR : 1.0f, g = gl.hasMaterial ? gl.matG : 1.0f, b = gl.hasMaterial ? gl.matB : 1.0f;
                    float a = gl.hasMaterial ? gl.matA : 1.0f;
                    if (own && i < vcols.size()) { r = vcols[i].r; g = vcols[i].g; b = vcols[i].b; a = vcols[i].a; }
                    else if (i < vcols.size() && gl.hasVertexColorProp && gl.vertexMode != 0) { r *= vcols[i].r; g *= vcols[i].g; b *= vcols[i].b; a *= vcols[i].a; }
                    turnColour[i] = packAbgr(std::min(1.0f, gl.emiR + 0.9f * r), std::min(1.0f, gl.emiG + 0.9f * g),
                                             std::min(1.0f, gl.emiB + 0.9f * b), a);
                }
            }
        }
    }

    Submesh sm;
    sm.sides              = gl.sides;
    sm.textureFile        = gl.textureFile;
    if (turns) { sm.turn = gl.turnMode; sm.sides = 3; sm.axis[0] = turnAxis.x; sm.axis[1] = turnAxis.y; sm.axis[2] = turnAxis.z; }
    /* Civ4's team-colour placeholder. Matched on basename so it catches the
     * case variants the art uses ("TeamColor.bmp" and "teamcolor.bmp") and
     * any directory it is referenced through. */
    {
        std::string tf = gl.textureFile;
        for (char& ch : tf) if (ch >= 'A' && ch <= 'Z') ch += 32;
        size_t slash = tf.find_last_of("/\\");
        std::string base = (slash == std::string::npos) ? tf : tf.substr(slash + 1);
        sm.teamColor = (base.compare(0, 9, "teamcolor") == 0);
    }
    sm.visible            = gl.visible;
    sm.indexStart         = (uint32_t)idx.size();
    sm.alphaFlags         = gl.alphaFlags;
    sm.alphaTestThreshold = gl.alphaTestThreshold;
    sm.zWrite             = (gl.zFlags & 0x0002) != 0;
    sm.heraldry           = gl.heraldry;
    if (gl.solid && gl.matA > 0.99f) {
        sm.teamMask   = gl.teamMask;
        sm.alphaFlags = 0;
    }
    sm.srcBlend           = gl.srcBlend;
    sm.dstBlend           = gl.dstBlend;
    uint32_t base  = (uint32_t)verts.size();
    turnMask.resize(verts.size(), 0);
    for (size_t i = 0; i < v.size(); ++i) {
        Vertex vv{};
        vv.x = finalPos[i].x; vv.y = finalPos[i].y; vv.z = finalPos[i].z;
        vv.nx = finalNrm[i].x; vv.ny = finalNrm[i].y; vv.nz = finalNrm[i].z;
        vv.abgr = turns && !gl.textureFile.empty() ? turnColour[i] : color;
        if (i < uvs.size()) { vv.u = uvs[i].u; vv.v = uvs[i].v; }
        verts.push_back(vv);
        turnMask.push_back(turns ? 1 : 0);
    }
    for (const Triangle& tr : t) {
        idx.push_back(base + tr.v1);
        idx.push_back(base + tr.v2);
        idx.push_back(base + tr.v3);
    }
    sm.indexCount = (uint32_t)idx.size() - sm.indexStart;
    submeshes.push_back(sm);
}

void NifModel::Impl::rebuildMesh(bool doSkin)
{
    verts.clear(); turnMask.clear(); idx.clear(); submeshes.clear();
    for (GeomLeaf& gl : leaves) {
        if (gl.parentNode) {
            auto it = boneWorld.find(gl.parentNode);
            if (it != boneWorld.end()) gl.nonSkinParent = it->second;
        }
    }
    for (GeomLeaf& gl : leaves) {
        const size_t from = verts.size();
        const float opacity = gl.matA;
        const size_t parts = submeshes.size();
        float glow = 0;
        float uv[5] = { 0, 0, 0, 1, 1 };
        bool slides = false, old = false;
        for (const ModelChannel& c : channels) {
            if (c.geom != (void*)gl.geom) continue;
            const float v = c.at(c.clip ? animTime : selfTime);
            if (c.what == 5) gl.matA = std::max(0.0f, std::min(1.0f, v));
            else if (c.what == 6) glow = std::max(0.0f, v);
            else { uv[c.what] = v; slides = true; old = c.old; }
        }
        emitLeaf(gl, doSkin);
        for (size_t i = parts; i < submeshes.size(); ++i) submeshes[i].glow = glow;
        gl.matA = opacity;
        if (!slides) continue;
        /* The same convention as the effects (effects.cpp). */
        const float mid = old ? 0.0f : 0.5f, down = old ? -1.0f : 1.0f, cs = cosf(uv[2]), sn = sinf(uv[2]);
        for (size_t i = from; i < verts.size(); ++i) {
            const float a = (verts[i].u - mid) * uv[3], b = (verts[i].v - mid) * uv[4];
            verts[i].u = a * cs - b * sn + mid + uv[0];
            verts[i].v = a * sn + b * cs + mid + down * uv[1];
        }
    }
    for (size_t i = 0; i < leaves.size() && i < submeshes.size(); ++i) {
        if (i < leafTexture.size()) submeshes[i].texture = leafTexture[i];
    }
    /* Axis swap + scale. NIF space is right-handed (x east, y north, z up);
     * our world is left-handed (x east, y up, z north), so this must be a
     * plain y/z swap. Negating one of them makes it a rotation instead, and
     * every model comes out as its mirror image. Keep in step with loadProp. */
    /* A turning shape (Submesh::turn) keeps its own measures, which are not places in
     * the model; its normal is one, the node's. */
    turnMask.resize(verts.size(), 0);
    for (size_t i = 0; i < verts.size(); ++i) {
        Vertex& vv = verts[i];
        if (turnMask[i]) {
            if (yToZUp) std::swap(vv.ny, vv.nz);
            vv.nx *= scale; vv.ny *= scale; vv.nz *= scale;
        } else if (yToZUp) {
            std::swap(vv.y,  vv.z);
            std::swap(vv.ny, vv.nz);
        }
        vv.x *= scale; vv.y *= scale; vv.z *= scale;
    }
    if (yToZUp) for (Submesh& sm : submeshes) if (sm.turn) std::swap(sm.axis[1], sm.axis[2]);
    if (!yShiftSet) {
        float minY = 1e30f, maxY=-1e30f, minX=1e30f, maxX=-1e30f, minZ=1e30f, maxZ=-1e30f;
        bool any = false;
        for (size_t i = 0; i < verts.size(); ++i) {
            /* Of a turning shape, where its node is. */
            const Vertex& q = verts[i];
            const float x = turnMask[i] ? q.nx : q.x, y = turnMask[i] ? q.ny : q.y, z = turnMask[i] ? q.nz : q.z;
            any = true;
            if (y<minY) minY=y; if (y>maxY) maxY=y;
            if (x<minX) minX=x; if (x>maxX) maxX=x;
            if (z<minZ) minZ=z; if (z>maxZ) maxZ=z;
        }
        yShift = any ? -minY : 0.0f;
        yShiftSet = true;
        modelExtent = any ? std::max({maxX-minX, maxY-minY+yShift, maxZ-minZ}) : 0.0f;
    }
    for (size_t i = 0; i < verts.size(); ++i) (turnMask[i] ? verts[i].ny : verts[i].y) += yShift;
}

/* ---- Animation. ---- */

void NifModel::Impl::applyTracksAt(const std::vector<AnimTrack>& tracks, float t)
{
    for (const AnimTrack& at : tracks) {
        if (at.rotKeys.empty() && at.transKeys.empty()) continue;
        auto it = nodeByName.find(at.boneName);
        if (it == nodeByName.end()) continue;
        NiNode* node = it->second;
        Vector3 bindT{ node->GetLocalTransform()[3][0],
                       node->GetLocalTransform()[3][1],
                       node->GetLocalTransform()[3][2] };
        Vector3    T = at.transKeys.empty() ? bindT
                                            : sampleLinear<Vector3>(at.transKeys, t, bindT);
        Quaternion R = sampleQuat(at.rotKeys, t);
        if (at.rotKeys.empty()) {
            Matrix44 ml = node->GetLocalTransform();
            ml[3][0] = T.x; ml[3][1] = T.y; ml[3][2] = T.z;
            boneLocalOver[node] = ml;
        } else {
            /* Rotation/translation keys leave the node's own scale alone.
             * Losing it blew up the Chimar heads (bone 0.001, mesh 1200). */
            Matrix44 ml = quatTransToMatrix(R, T);
            const float s = node->GetLocalScale();
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) ml[r][c] *= s;
            boneLocalOver[node] = ml;
        }
    }
}

void NifModel::Impl::sampleAnimation(float t)
{
    boneLocalOver.clear();
    if (!animTracksRest.empty()) applyTracksAt(animTracksRest, 0.0f);
    for (const SelfTrack& s : selfTracks) applyTracksAt(s.track, s.clock.at(selfTime));
    applyTracksAt(animTracks, t);
}

std::map<std::string, bool> NifModel::Impl::sampleVisibility(const std::vector<VisTrack>& tracks, float t)
{
    std::map<std::string, bool> out;
    for (const VisTrack& vt : tracks) {
        if (vt.keys.empty()) continue;
        unsigned char val = vt.keys.back().data;
        for (size_t i = 0; i < vt.keys.size(); ++i) {
            if (vt.keys[i].time > t) { val = vt.keys[i>0 ? i-1 : 0].data; break; }
        }
        out[vt.boneName] = (val != 0);
    }
    return out;
}

/* A channel that does not move is stored as one value on the interpolator, not
 * as keys. Skipping those left most of the body in its modelling pose, with
 * arms and legs spread. Unset values are -FLT_MAX. */
static void addConstantPose(AnimTrack& at, const Vector3& t, const Quaternion& r)
{
    auto set = [](float f) { return f == f && fabsf(f) < 1e30f; };
    if (at.transKeys.empty() && set(t.x) && set(t.y) && set(t.z)) {
        Key<Vector3> k; k.time = 0.0f; k.data = t; at.transKeys.push_back(k);
    }
    const float len = r.w*r.w + r.x*r.x + r.y*r.y + r.z*r.z;
    if (at.rotKeys.empty() && set(r.w) && set(r.x) && set(r.y) && set(r.z) && len > 0.5f) {
        Key<Quaternion> k; k.time = 0.0f; k.data = r; at.rotKeys.push_back(k);
    }
}

/* Rotation stored as three separate angle curves (x, then y, then z). */
template <class D> static void eulerToQuatKeys(const D& d, std::vector<Key<Quaternion>>& out)
{
    const auto x = d->GetXRotateKeys(), y = d->GetYRotateKeys(), z = d->GetZRotateKeys();
    std::vector<float> times;
    for (const auto* c : { &x, &y, &z }) for (const auto& k : *c) times.push_back(k.time);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    /* A wheel turns full circle between two keys, which as quaternions are the
     * same: put enough steps in between, at most 45 degrees apart. */
    for (size_t i = 1, n = times.size(); i < n; ++i) {
        const float a = times[i-1], b = times[i];
        float most = 0.0f;
        for (const auto* c : { &x, &y, &z })
            most = std::max(most, fabsf(sampleLinear<float>(*c, b, 0.0f) - sampleLinear<float>(*c, a, 0.0f)));
        const int steps = std::min(256, (int)ceilf(most / 0.7854f));
        for (int s = 1; s < steps; ++s) times.push_back(a + (b - a) * s / steps);
    }
    std::sort(times.begin(), times.end());
    auto axis = [](float a, int i) {
        Quaternion q; q.w = cosf(a * 0.5f); q.x = q.y = q.z = 0.0f;
        (i == 0 ? q.x : i == 1 ? q.y : q.z) = sinf(a * 0.5f); return q; };
    auto mul = [](const Quaternion& a, const Quaternion& b) {
        Quaternion q;
        q.w = a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z;
        q.x = a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y;
        q.y = a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x;
        q.z = a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w; return q; };
    for (float t : times) {
        Key<Quaternion> k; k.time = t;
        k.data = mul(axis(sampleLinear<float>(z, t, 0.0f), 2),
                 mul(axis(sampleLinear<float>(y, t, 0.0f), 1),
                     axis(sampleLinear<float>(x, t, 0.0f), 0)));
        out.push_back(k);
    }
}

float NifModel::Impl::loadKfInto(const char* kfPath, std::vector<AnimTrack>& out,
                                 std::vector<VisTrack>& vis, bool* loops)
{
    NifInfo info;
    NiObjectRef rootObj = ReadNifTree(kfPath, &info);
    NiControllerSequenceRef seq = DynamicCast<NiControllerSequence>(rootObj);
    if (!seq) { fprintf(stderr, "[nif] kf root not NiControllerSequence: %s\n", kfPath); return 0.0f; }
    NiStringPaletteRef pal = seq->GetStringPalette();
    auto blocks = seq->GetControllerData();
    if (loops) *loops = seq->GetCycleType() == CYCLE_LOOP;
    float maxTime = 0.0f;
    for (const ControllerLink& cl : blocks) {
        std::string name = cl.nodeName;
        if (name.empty() && pal && cl.nodeNameOffset != (unsigned)-1)
            name = pal->GetSubStr((short)cl.nodeNameOffset);
        std::string ctype = cl.controllerType;
        if (ctype.empty() && pal && cl.controllerTypeOffset != (unsigned)-1)
            ctype = pal->GetSubStr((short)cl.controllerTypeOffset);

        if (NiTransformInterpolatorRef ti = DynamicCast<NiTransformInterpolator>(cl.interpolator)) {
            AnimTrack at;
            at.boneName  = name;
            if (NiTransformDataRef td = ti->GetData()) {
                at.transKeys = td->GetTranslateKeys();
                at.rotKeys   = td->GetQuatRotateKeys();
                if (at.rotKeys.empty()) eulerToQuatKeys(td, at.rotKeys);
            }
            addConstantPose(at, ti->GetTranslation(), ti->GetRotation());
            for (const auto& k : at.transKeys) if (k.time > maxTime) maxTime = k.time;
            for (const auto& k : at.rotKeys)   if (k.time > maxTime) maxTime = k.time;
            out.push_back(std::move(at));
        }
        else if (NiBSplineCompTransformInterpolatorRef bi =
                 DynamicCast<NiBSplineCompTransformInterpolator>(cl.interpolator)) {
            int npoints = std::max(8, (int)(seq->GetFrequency() * 60.0f));
            AnimTrack at;
            at.boneName = name;
            try {
                at.transKeys = bi->SampleTranslateKeys(npoints, 3);
                at.rotKeys   = bi->SampleQuatRotateKeys(npoints, 3);
            } catch (...) {}
            addConstantPose(at, bi->GetTranslation(), bi->GetRotation());
            for (const auto& k : at.transKeys) if (k.time > maxTime) maxTime = k.time;
            for (const auto& k : at.rotKeys)   if (k.time > maxTime) maxTime = k.time;
            out.push_back(std::move(at));
        }
        else if (NiBoolInterpolatorRef vi = DynamicCast<NiBoolInterpolator>(cl.interpolator)) {
            if (ctype != "NiVisController") { ++skipped[ctype]; continue; }
            VisTrack vt;
            vt.boneName = name;
            if (vi->GetData()) vt.keys = vi->GetData()->GetKeys();
            if (vt.keys.empty()) {
                /* Shown or hidden throughout: one value, no keys (2 = unset).
                 * This is how a worker's clip picks one of its tools. */
                Key<unsigned char> k; k.time = 0.0f; k.data = vi->GetBoolValue() ? 1 : 0;
                vt.keys.push_back(k);
            }
            for (const auto& k : vt.keys) if (k.time > maxTime) maxTime = k.time;
            vis.push_back(std::move(vt));
        }
        else if (cl.interpolator) ++skipped[ctype + "/" + cl.interpolator->GetType().GetTypeName()];
    }
    return maxTime;
}

/* ---- Static prop walking. ---- */

void NifModel::Impl::walkProp(NiAVObjectRef obj, const Matrix44& parent, const std::string& srcDir)
{
    if (!obj) return;
    Matrix44 local = obj->GetLocalTransform();
    Matrix44 world = local * parent;
    if (NiNodeRef n = DynamicCast<NiNode>(obj)) {
        for (NiAVObjectRef c : n->GetChildren()) walkProp(c, world, srcDir);
        return;
    }
    NiTriBasedGeomRef geom = DynamicCast<NiTriBasedGeom>(obj);
    if (!geom) return;
    {
        std::string gn = geom->GetName();
        std::transform(gn.begin(), gn.end(), gn.begin(),
                       [](char c){ return (char)tolower((unsigned char)c); });
        /* Drop Civ4 drop-shadow blob meshes — flat dark quads the original
         * engine projects on the ground. We don't project them, so they'd
         * render as black rectangles. They carry "shadow" as a standalone
         * word, a suffix, or a descriptor head: "shadow", "Drop_Shadow",
         * "*_shadow", "ShadowGeometry", "ShadowNode_01", "shadow_plane*",
         * "*shadowMap", "Lod0_shadowShape", ...
         *
         * The D'Tesh ("Shadow" faction) buildings, however, use "shadow_"
         * as a THEME PREFIX on real geometry that MUST survive:
         *   shadow_quarry (Barrow), shadow_barracks, shadow_library,
         *   shadow_fort, shadow_mana_focus, shadow_stoneconvert.
         * So treat the mesh as a drop-shadow ONLY when "shadow" is not a
         * theme prefix followed by a real (non-shadow-descriptor) noun. */
        if (gn.find("shadow") != std::string::npos) {
            auto startsWith = [](const std::string& s, const char* p) {
                for (size_t i = 0; p[i]; ++i)
                    if (i >= s.size() || s[i] != p[i]) return false;
                return true;
            };
            bool themeGeometry = false;
            if (startsWith(gn, "shadow_") || startsWith(gn, "shadow ")) {
                std::string rest = gn.substr(7);
                static const char* const kShadowDescriptors[] = {
                    "plane", "map", "node", "geom", "shape",
                    "texture", "mesh", "caster", "blob",
                };
                themeGeometry = true;
                for (const char* d : kShadowDescriptors)
                    if (startsWith(rest, d)) { themeGeometry = false; break; }
            }
            if (!themeGeometry) return;
        }
    }
    Ref<NiGeometryData> gd = geom->GetData();
    NiTriBasedGeomDataRef data = DynamicCast<NiTriBasedGeomData>(gd);
    if (!data) return;
    std::vector<Vector3>  v = data->GetVertices();
    std::vector<Vector3>  nrms = data->GetNormals();
    std::vector<Triangle> tris = data->GetTriangles();
    std::vector<TexCoord> uvs;
    if (data->GetUVSetCount() > 0) uvs = data->GetUVSet(0);
    std::string texFile;
    bool  hasMat = false;
    float matR = 1.0f, matG = 1.0f, matB = 1.0f, matA = 1.0f;
    bool  hasVcProp = false; int vertexMode = 0;
    uint16_t alphaFlags = 0;
    uint8_t  srcBlend = 6, dstBlend = 7;   /* default = standard alpha-over */
    for (Ref<NiProperty> p : geom->GetProperties()) {
        if (!p) continue;
        if (NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(p)) {
            if (tp->GetTextureCount() > 0) {
                TexDesc& base = tp->GetTexture(0);
                if (base.source) texFile = base.source->GetTextureFileName();
            }
        } else if (NiMaterialPropertyRef mp = DynamicCast<NiMaterialProperty>(p)) {
            Color3 d = mp->GetDiffuseColor();
            matR = d.r; matG = d.g; matB = d.b;
            matA = mp->GetTransparency();   /* opacity, NOT 1-opacity — see GeomLeaf comment */
            hasMat = true;
        } else if (NiVertexColorPropertyRef vp = DynamicCast<NiVertexColorProperty>(p)) {
            hasVcProp  = true;
            vertexMode = (int)vp->GetVertexMode();
        } else if (NiAlphaPropertyRef ap = DynamicCast<NiAlphaProperty>(p)) {
            alphaFlags = ap->GetFlags();
            srcBlend   = (uint8_t)ap->GetSourceBlendFunc();
            dstBlend   = (uint8_t)ap->GetDestBlendFunc();
        }
    }
    /* AABB-based flat-geometry skip — same rule as the skeleton-leaf
     * path. See that comment for rationale. */
    std::vector<Vector3> vv = data->GetVertices();
    float bbMinX=1e30f, bbMaxX=-1e30f;
    float bbMinY=1e30f, bbMaxY=-1e30f;
    float bbMinZ=1e30f, bbMaxZ=-1e30f;
    for (const Vector3& vt : vv) {
        if (vt.x < bbMinX) bbMinX = vt.x; if (vt.x > bbMaxX) bbMaxX = vt.x;
        if (vt.y < bbMinY) bbMinY = vt.y; if (vt.y > bbMaxY) bbMaxY = vt.y;
        if (vt.z < bbMinZ) bbMinZ = vt.z; if (vt.z > bbMaxZ) bbMaxZ = vt.z;
    }
    float rx = vv.empty() ? 0.0f : bbMaxX - bbMinX;
    float ry = vv.empty() ? 0.0f : bbMaxY - bbMinY;
    float rz = vv.empty() ? 0.0f : bbMaxZ - bbMinZ;
    float maxR = std::max({rx, ry, rz});
    float minR = std::min({rx, ry, rz});
    bool  isFlat = (maxR > 0.001f) && (minR / maxR < 0.05f) && (minR < 0.5f);
    fprintf(stderr,
            "[nif]   prop '%s' verts=%zu tris=%zu aabb=%.2fx%.2fx%.2f"
            " tex='%s' alphaFlags=0x%04x flat=%d\n",
            geom->GetName().c_str(), vv.size(), tris.size(), rx, ry, rz,
            texFile.c_str(), alphaFlags, isFlat ? 1 : 0);
    /* Same selection-glow skip as the skeleton-leaf path. */
    {
        const bool stdAlphaOver = (srcBlend == 6 && dstBlend == 7);
        if (isFlat && !stdAlphaOver) {
            if (nifVerbose()) fprintf(stderr,
                    "[nif]   -> skipped: SELECTION GLOW — prop flat with non-alpha-over\n"
                    "                    blend (src=%u dst=%u).\n", srcBlend, dstBlend);
            return;
        }
    }
    if (texFile.empty()) {
        if (nifVerbose()) fprintf(stderr,
                "[nif]   -> skipped: NO TEXTURE — prop geom has no diffuse DDS\n"
                "                    (verts=%zu tris=%zu alphaFlags=0x%04x). Bounds/selection\n"
                "                    marker — see comment in buildSkeleton.\n",
                vv.size(), tris.size(), alphaFlags);
        return;
    }
    std::vector<Color4> vcols;
    if (!hasVcProp || vertexMode == 2) vcols = data->GetColors();
    Submesh sm;
    sm.indexStart  = (uint32_t)propIdx.size();
    sm.textureFile = texFile;
    sm.textureDir  = srcDir;
    sm.visible     = true;
    sm.alphaFlags  = alphaFlags;
    sm.srcBlend    = srcBlend;
    sm.dstBlend    = dstBlend;
    uint32_t base  = (uint32_t)propVerts.size();
    for (size_t i = 0; i < v.size(); ++i) {
        Vector3 vw = world * v[i];
        Vector3 origin = world * Vector3(0,0,0);
        Vector3 nw = i < nrms.size() ? world * nrms[i] : Vector3(0,1,0);
        Vertex vv{};
        vv.x = vw.x; vv.y = vw.y; vv.z = vw.z;
        vv.nx = nw.x-origin.x; vv.ny = nw.y-origin.y; vv.nz = nw.z-origin.z;
        vv.abgr = texFile.empty() ? 0xffa0c0a0 : 0xffffffff;
        if (i < uvs.size()) { vv.u = uvs[i].u; vv.v = uvs[i].v; }
        propVerts.push_back(vv);
    }
    (void)hasMat; (void)matR; (void)matG; (void)matB; (void)matA; (void)vcols;
    for (const Triangle& tr : tris) {
        propIdx.push_back(base + tr.v1);
        propIdx.push_back(base + tr.v2);
        propIdx.push_back(base + tr.v3);
    }
    sm.indexCount = (uint32_t)propIdx.size() - sm.indexStart;
    propSubmeshes.push_back(sm);
}

/* ===== Public class facade ===== */

NifModel::NifModel() : m(new Impl) {}
NifModel::~NifModel() { delete m; }

void NifModel::setScale(float s)     { m->scale = s; }
float NifModel::scale() const        { return m->scale; }
void NifModel::setUpAxis(bool y)     { m->yToZUp = y; }
void NifModel::setKeepAnimated(bool k) { m->keepAnimated = k; }
void NifModel::setEffectsApart(bool a) { m->effectsApart = a; }

bool NifModel::playedApart(void* shape)
{
    NiTriBasedGeom* g = (NiTriBasedGeom*)shape;
    if (!g || g->GetSkinInstance()) return false;
    NiAlphaPropertyRef ap = DynamicCast<NiAlphaProperty>(g->GetPropertyByType(NiAlphaProperty::TYPE));
    if (!ap || !(ap->GetFlags() & 0x0001)) return false;
    if ((int)ap->GetSourceBlendFunc() == 6 && (int)ap->GetDestBlendFunc() == 7) return false;      /* plain alpha-over */
    NiTriBasedGeomDataRef d = DynamicCast<NiTriBasedGeomData>(g->GetData());
    if (!d) return false;
    const std::vector<Vector3> v = d->GetVertices();
    if (v.empty()) return false;
    Vector3 lo = v[0], hi = v[0];
    for (const Vector3& p : v) {
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    }
    const float e[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z };
    const float least = std::min({ e[0], e[1], e[2] }), most = std::max({ e[0], e[1], e[2] });
    if (most > 0.001f && least / most < 0.05f && least < 0.5f) return true;                    /* a flat glow */
    /* A surface the art moves or fades by itself. */
    for (const auto& c : g->GetControllers())
        if (c->GetType().GetTypeName() == "NiUVController") return true;
    for (const auto& p : g->GetProperties()) {
        if (!p) continue;
        for (const auto& c : p->GetControllers()) {
            const std::string t = c->GetType().GetTypeName();
            if (t == "NiTextureTransformController" || t == "NiFlipController" || t == "NiAlphaController"
                || t == "NiMaterialColorController") return true;
        }
    }
    return false;
}
void NifModel::pauseAnim(bool p)     { m->paused = p; }
void NifModel::addTextureSearchDir(const std::string& dir)
{
    if (!dir.empty()) m->extraTextureDirs.push_back(dir);
}
void NifModel::setTextureFinder(NifModel::TextureFinder finder)
{
    m->textureFinder = std::move(finder);
}
void NifModel::setVerboseLogging(bool enabled)
{
    g_nifVerbose = enabled;
}

/* Work out what the retail EXE binds where the art says "TeamColor.bmp".
 *
 * TeamColor.bmp ships on no disk anywhere in a Civ4 install. Retail's loader
 * manufactures a 2x2 0xE60000 dummy for the missing file, and an apitrace of
 * BTS+AoE shows that dummy is never once bound to a texture stage across
 * 13,042,992 calls, while unit bodies bind ordinary *_128.dds skins with a
 * white material and no tint of any kind. So the placeholder is a marker,
 * and the substitute has to come from somewhere in the art.
 *
 * It is in the NIF. A base NIF that team-colours its body also carries the
 * real skin as an ORPHAN NiSourceTexture: a block present in the file that
 * no geometry slot and no NiTextureEffect points at. Maceman_Middle_East
 * keeps Warlord_MiddleAge.dds that way; the Sheaim Duskbringer keeps
 * Great_Engineer_128.dds. Both are exactly the skin their _FX twin (where
 * one exists) binds in slot 0.
 *
 * Pairing, when a file has several of each: the substitute for a TeamColor
 * block is the first orphan at a HIGHER block index. Verified against the
 * multi-body cases - chariot_celtic.nif pairs [58]->59 and [112]->114 across
 * intervening used blocks, HeavyCavalry.nif pairs [105]->107 while ignoring
 * the PlayerColor0N.tga orphans that sit far earlier at 49/50.
 *
 * Of 531 AoE unit NIFs carrying the placeholder, 65 have no orphan at all;
 * those get no entry here and fall back to being painted in the player
 * colour, which is worse than a skin but far better than a missing body. */
void NifModel::Impl::buildTeamColorSubstitutes(
    const std::vector<NiObjectRef>& blocks, const char* nifPath)
{
    teamColorSub.clear();
    allTexNames.clear();

    /* Every NiSourceTexture any geometry or texture effect actually uses. */
    std::set<NiSourceTexture*> used;
    for (const NiObjectRef& o : blocks) {
        if (NiGeometryRef g = DynamicCast<NiGeometry>(o)) {
            for (Ref<NiProperty> p : g->GetProperties()) {
                NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(p);
                if (!tp) continue;
                for (int s = 0; s < (int)tp->GetTextureCount(); ++s)
                    if (tp->GetTexture(s).source)
                        used.insert(tp->GetTexture(s).source);
                for (int s = 0; s < (int)tp->GetShaderTextureCount(); ++s)
                    if (tp->GetShaderTexture(s).source)
                        used.insert(tp->GetShaderTexture(s).source);
            }
        }
        if (NiTextureEffectRef te = DynamicCast<NiTextureEffect>(o))
            if (te->GetSourceTexture()) used.insert(te->GetSourceTexture());
    }

    /* Walk in block order, remembering the most recent unmatched TeamColor
     * block; the next orphan closes it. */
    NiSourceTexture* pendingTeamColor = nullptr;
    for (const NiObjectRef& o : blocks) {
        NiSourceTextureRef st = DynamicCast<NiSourceTexture>(o);
        if (!st) continue;
        std::string f = st->GetTextureFileName();
        for (char& ch : f) if (ch >= 'A' && ch <= 'Z') ch += 32;
        size_t slash = f.find_last_of("/\\");
        std::string base = (slash == std::string::npos) ? f : f.substr(slash + 1);

        allTexNames.push_back(st->GetTextureFileName());
        if (base.compare(0, 9, "teamcolor") == 0) { pendingTeamColor = st; continue; }
        if (!pendingTeamColor) continue;
        if (used.count(st)) continue;                 /* referenced: not a substitute */
        teamColorSub[pendingTeamColor] = st->GetTextureFileName();
        if (nifVerbose())
            fprintf(stderr, "[nif]   teamcolor substitute: '%s' (orphan) for %s\n",
                    st->GetTextureFileName().c_str(), nifPath);
        pendingTeamColor = nullptr;
    }
}

/* Second-tier substitute, for a TeamColor block with no orphan after it.
 *
 * These are files where the body's skin IS referenced by some other piece of
 * the same model, so it is not an orphan and the rule above cannot see it -
 * the Chislev horsearcher keeps DogSoldier_128.dds on its 'feathers' geom
 * while the rider body carries the placeholder. Matching the geometry's own
 * name against the texture names in the file recovers those: 'Dog_Soldier'
 * -> 'DogSoldier_128.dds', 'Archer_Body' -> 'Archer_128.dds'.
 *
 * This is a heuristic, unlike the orphan rule, so it is deliberately the
 * fallback and not the primary, it requires the match to be UNIQUE, and it
 * logs itself differently so a wrong skin is traceable to this rule rather
 * than mistaken for evidence. It closes 44 of the 102 blocks the orphan rule
 * leaves; the remaining 58 have nothing in the file to match and keep the
 * player-colour paint. */
std::string NifModel::Impl::teamColorByGeomName(const std::string& geomName) const
{
    /* Compare on letters and digits only, with a trailing size suffix
     * dropped: "Dog_Soldier" and "DogSoldier_128.dds" both reduce to
     * "dogsoldier". */
    auto reduce = [](const std::string& s, bool isFile) {
        std::string t = s;
        if (isFile) {
            size_t slash = t.find_last_of("/\\");
            if (slash != std::string::npos) t = t.substr(slash + 1);
            size_t dot = t.find_last_of('.');
            if (dot != std::string::npos) t = t.substr(0, dot);
            /* trailing _123 / 123 resolution suffix */
            size_t e = t.size();
            while (e > 0 && t[e-1] >= '0' && t[e-1] <= '9') --e;
            if (e > 0 && e < t.size() && t[e-1] == '_') --e;
            if (e > 0) t = t.substr(0, e);
        }
        std::string out;
        for (char c : t) {
            if (c >= 'A' && c <= 'Z') out += (char)(c + 32);
            else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += c;
        }
        return out;
    };

    const std::string g = reduce(geomName, false);
    if (g.empty()) return std::string();

    std::string found;
    for (const std::string& n : allTexNames) {
        const std::string t = reduce(n, true);
        if (t.empty() || t.compare(0, 9, "teamcolor") == 0) continue;
        /* Either name may carry the extra word ("Archer_Body" vs "Archer",
         * "Dog_Soldier" vs "DogSoldier"). */
        if (g.compare(0, t.size(), t) != 0 && t.compare(0, g.size(), g) != 0) continue;
        if (!found.empty() && found != n) return std::string();   /* ambiguous */
        found = n;
    }
    return found;
}

static NifModel::TeamColorMode g_teamColorMode = NifModel::TeamColorMode::Paint;
void NifModel::setTeamColorMode(TeamColorMode mode) { g_teamColorMode = mode; }
NifModel::TeamColorMode NifModel::teamColorMode()   { return g_teamColorMode; }

void NifModel::overrideDiffuseTexture(bgfx::TextureHandle tex)
{
    /* Replace every submesh's diffuse texture binding. The original handles
     * are still owned by m->leafTexture / m->propTextures and will be
     * destroyed normally; we're only overriding the *reference* used at
     * render time. */
    for (auto& sm : m->submeshes)     sm.texture = tex;
    for (auto& sm : m->propSubmeshes) sm.texture = tex;
}
float NifModel::yShift() const       { return m->yShift; }
const NifModel::Eye& NifModel::eye() const { return m->eye; }
void NifModel::bodiesHide()
{
    for (GeomLeaf& gl : m->leaves) {
        NiTriBasedGeomDataRef d = DynamicCast<NiTriBasedGeomData>(gl.geom->GetData());
        if (d && d->GetVertexCount() >= 500 && (gl.alphaFlags & 0x0001) && gl.srcBlend == 6 && gl.dstBlend == 7) gl.alphaFlags |= 0x0200;
    }
    m->rebuildMesh(/*doSkin=*/true);
}
float NifModel::extent() const       { return m->modelExtent; }
float NifModel::poseExtent() const
{
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    auto grow = [&](const std::vector<Vertex>& vs) {
        for (size_t i = 0; i < vs.size(); ++i) {
            const Vertex& v = vs[i];
            const bool turned = &vs == &m->verts && i < m->turnMask.size() && m->turnMask[i];
            const float p[3] = { turned ? v.nx : v.x, turned ? v.ny : v.y, turned ? v.nz : v.z };
            /* A sheet that turns to the camera reaches as far from its node as its corner is. */
            const float r = turned ? sqrtf(v.x * v.x + v.y * v.y + v.z * v.z) : 0.0f;
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k] - r); hi[k] = std::max(hi[k], p[k] + r); }
        }
    };
    grow(m->verts); grow(m->propVerts);
    return std::max({hi[0]-lo[0], hi[1]-lo[1], hi[2]-lo[2], 0.0f});
}
bool  NifModel::hasGeom() const      { return !m->verts.empty() || m->apartAny; }
bool  NifModel::bounds(float lo[3], float hi[3], bool body, bool flat) const
{
    if (m->verts.empty() && m->propVerts.empty() && m->apartAny) {
        /* All of it is played by the effect player: the box round that. */
        for (int k = 0; k < 3; ++k) {
            const int f = m->yToZUp ? (k == 1 ? 2 : k == 2 ? 1 : 0) : k;
            lo[k] = m->apartLo[f] * m->scale + (k == 1 ? m->yShift : 0.0f);
            hi[k] = m->apartHi[f] * m->scale + (k == 1 ? m->yShift : 0.0f);
        }
        return true;
    }
    std::vector<float> at[3];
    auto add = [&](const std::vector<Vertex>& v, const std::vector<uint32_t>& ix, const std::vector<Submesh>& parts) {
        for (const Submesh& s : parts) {
            if (!s.visible || (body && (s.alphaFlags & 0x0201) == 0x0001 && (flat || !(s.alphaFlags & 0x01e0)))) continue;
            if (!flat && (s.alphaFlags & 1) && !s.turn) {
                float a = 1e30f, b = -1e30f;
                for (uint32_t i = s.indexStart; i < s.indexStart + s.indexCount && i < ix.size(); ++i)
                    if (ix[i] < v.size()) { a = std::min(a, v[ix[i]].y); b = std::max(b, v[ix[i]].y); }
                if (b - a < 0.02f) continue;
            }
            for (uint32_t i = s.indexStart; i < s.indexStart + s.indexCount && i < ix.size(); ++i) {
                if (ix[i] >= v.size()) continue;
                const Vertex& q = v[ix[i]];
                if (s.turn) { at[0].push_back(q.nx); at[1].push_back(q.ny); at[2].push_back(q.nz); continue; }   /* its node */
                at[0].push_back(q.x); at[1].push_back(q.y); at[2].push_back(q.z);
            }
        }
    };
    add(m->verts, m->idx, m->submeshes);
    add(m->propVerts, m->propIdx, m->propSubmeshes);
    if (at[0].empty()) return !flat ? bounds(lo, hi, body) : body ? bounds(lo, hi, false) : false;
    for (int k = 0; k < 3; ++k) {
        std::sort(at[k].begin(), at[k].end());
        const size_t cut = body ? at[k].size() * 3 / 100 : 0;
        lo[k] = at[k][cut]; hi[k] = at[k][at[k].size() - 1 - cut];
    }
    return true;
}

static uint16_t s_view = 0;
static bool     s_picture = false;
void     NifModel::setView(uint16_t view, bool picture) { s_view = view; s_picture = picture; }
uint16_t NifModel::view()    { return s_view; }
bool     NifModel::picture() { return s_picture; }

bool NifModel::load(const char* nifPath)
{
    initVertexLayout();
    NifInfo info;
    /* List, not tree: the substitute skin for a TeamColor.bmp body is an
     * ORPHAN NiSourceTexture — present in the file, referenced by no
     * geometry — so it is unreachable from the root and ReadNifTree would
     * never hand it to us. Reading the block list gives both the root and
     * the orphans from one parse, which also keeps the NiSourceTexture
     * pointers identical to the ones the geometry walk sees. */
    std::vector<NiObjectRef> blocks = ReadNifList(nifPath, &info);
    NiAVObjectRef rootAV;
    for (const NiObjectRef& o : blocks) {
        NiAVObjectRef av = DynamicCast<NiAVObject>(o);
        if (av && !av->GetParent()) { rootAV = av; break; }
    }
    if (!rootAV) { fprintf(stderr, "[nif] load: root not NiAVObject: %s\n", nifPath); return false; }
    m->root = rootAV;
    m->nifDir = dirOf(nifPath);
    m->buildTeamColorSubstitutes(blocks, nifPath);
    for (const NiObjectRef& o : blocks) {
        NiStringExtraDataRef x = DynamicCast<NiStringExtraData>(o);
        if (!x) continue;
        std::istringstream lines(x->GetData());
        for (std::string s; std::getline(lines, s); ) {
            while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
            const size_t b = s.compare(0, 7, "ATTACH:") == 0 ? s.find(':', 7) : std::string::npos;
            if (b != std::string::npos) m->attached.push_back({ s.substr(7, b - 7), s.substr(b + 1) });
        }
    }

    m->boneWorld.clear(); m->boneByName.clear(); m->nodeByName.clear();
    m->leaves.clear();    m->submeshes.clear();    m->leafInputs.clear();
    m->apartAny = false;
    m->buildSkeleton(rootAV, Matrix44::IDENTITY, /*collectLeaves=*/true);

    /* Drop missing textures so palette fallback kicks in cleanly. Resolve
     * via nifDir → extraTextureDirs → global ArtDb texture index. Texture
     * paths with backslashes get normalized to forward slashes; paths with
     * directory components are treated as relative paths (not basenames). */
    for (GeomLeaf& gl : m->leaves) {
        if (gl.textureFile.empty() || gl.inside) continue;
        gl.textureFile = normSlashes(gl.textureFile);
        bool found = false;
        std::string name = gl.textureFile;
        auto exists = [](const std::string& p) {
            FILE* fp = fopen(cv4engine::nativePath(p).c_str(), "rb");
            if (fp) { fclose(fp); return true; }
            return false;
        };
        if (exists(normSlashes(m->nifDir + "/" + name))) found = true;
        else for (const std::string& d : m->extraTextureDirs)
            if (exists(normSlashes(d + "/" + name))) { found = true; break; }
        if (!found && m->textureFinder)
            found = !m->textureFinder(name).empty();
        /* For tests: textures whose name holds this count as missing. */
        static const char* lost = getenv("CV4_MISSING_TEXTURE");
        if (lost && *lost && name.find(lost) != std::string::npos) found = false;
        if (!found) {
            /* Said once for each file: it is the mod's art that lacks it (or our search). */
            static std::set<std::string> said;
            if (said.insert(std::string(nifPath) + "|" + name).second)
                fprintf(stderr, "[nif] missing texture %s for %s: drawn purple\n", name.c_str(), nifPath);
            gl.textureFile.clear(); gl.textureMissing = true;
        }
    }
    /* "_Independant" duplicate-hide heuristic. */
    const std::string indep = "_Independant";
    for (GeomLeaf& gl : m->leaves) {
        if (!gl.parentNode) continue;
        std::string pn = gl.parentNode->GetName();
        if (pn.size() <= indep.size()) continue;
        if (pn.compare(pn.size()-indep.size(), indep.size(), indep) != 0) continue;
        std::string base = pn.substr(0, pn.size()-indep.size());
        if (m->boneByName.find(base) != m->boneByName.end()) gl.visible = false;
    }

    /* Initial rebuild → known yShift. */
    m->rebuildMesh(/*doSkin=*/true);
    m->eye = Eye();
    for (const NiObjectRef& o : blocks) {
        NiCamera* c = dynamic_cast<NiCamera*>((NiObject*)o);
        if (!c || c->GetFrustumTop() < 0.01f) continue;
        const Matrix44 w = c->GetWorldTransform();
        for (int k = 0; k < 3; ++k) {              /* it looks along its own x, y is up */
            const int f = k == 1 ? 2 : k == 2 ? 1 : 0;
            m->eye.at[k] = w[3][f] * m->scale + (k == 1 ? m->yShift : 0.0f);
            m->eye.to[k] = m->eye.at[k] + w[0][f];
            m->eye.up[k] = w[1][f];
        }
        m->eye.half = c->GetFrustumTop(); m->eye.ok = true;
        break;
    }
    /* The clearing shapes go through the same transforms, then leave again. */
    m->treeCuts.clear();
    for (const GeomLeaf& gl : m->cutLeaves) {
        const size_t v0 = m->verts.size(), i0 = m->idx.size(), s0 = m->submeshes.size();
        m->emitLeaf(gl, false);
        float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
        for (size_t i = v0; i < m->verts.size(); ++i) {
            /* Fresh from the file; rebuildMesh scales only its own. */
            const float x = m->verts[i].x * m->scale, z = (m->yToZUp ? m->verts[i].y : m->verts[i].z) * m->scale;
            lo[0] = std::min(lo[0], x); hi[0] = std::max(hi[0], x);
            lo[1] = std::min(lo[1], z); hi[1] = std::max(hi[1], z);
        }
        if (m->verts.size() > v0)
            m->treeCuts.push_back({ 0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.25f * (hi[0] - lo[0] + hi[1] - lo[1]) });
        m->verts.resize(v0); m->turnMask.resize(v0); m->idx.resize(i0); m->submeshes.resize(s0);
    }
    if (m->trees) m->findTrees();
    /* Lift props by same yShift (loaded later if any). */

    /* bgfx buffers. */
    if (!bgfx::isValid(m->vbh)) {
        m->vbh = bgfx::createDynamicVertexBuffer(
            (uint32_t)m->verts.size(), vertexLayout(),
            BGFX_BUFFER_ALLOW_RESIZE);
        m->ibh = bgfx::createDynamicIndexBuffer(
            (uint32_t)m->idx.size(),
            BGFX_BUFFER_ALLOW_RESIZE | BGFX_BUFFER_INDEX32);
    }
    bgfx::update(m->vbh, 0, bgfx::copy(m->verts.data(),
                 (uint32_t)(m->verts.size()*sizeof(Vertex))));
    bgfx::update(m->ibh, 0, bgfx::copy(m->idx.data(),
                 (uint32_t)(m->idx.size()*sizeof(uint32_t))));

    /* Textures + 1x1 white fallback. */
    if (!bgfx::isValid(m->whiteTex)) {
        const uint8_t whitePixel[4] = {0xff,0xff,0xff,0xff};
        m->whiteTex = bgfx::createTexture2D(
            1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE,
            bgfx::copy(whitePixel, 4));
    }
    /* A weapon often shares the body's skin without naming the skin shader
     * (the Warrior's club). The alpha means the same thing there. */
    auto lowerName = [](std::string f) {
        for (char& c : f) if (c >= 'A' && c <= 'Z') c += 32;
        return f; };
    for (size_t i = 0; i < m->leaves.size() && i < m->submeshes.size(); ++i) {
        GeomLeaf& a = m->leaves[i];
        if (a.solid || a.textureFile.empty() || a.matA <= 0.99f) continue;
        for (const GeomLeaf& b : m->leaves)
            if (b.solid && b.teamMask && lowerName(a.textureFile) == lowerName(b.textureFile)) {
                a.solid = a.teamMask = true;
                m->submeshes[i].teamMask   = true;
                m->submeshes[i].alphaFlags = 0;
                break;
            }
    }
    m->leafTexture.assign(m->leaves.size(), BGFX_INVALID_HANDLE);
    for (size_t i = 0; i < m->leaves.size(); ++i) {
        const std::string& f = m->leaves[i].textureFile;
        if (f.empty()) continue;
        if (m->leaves[i].inside) { m->leafTexture[i] = embeddedTexture(m->leaves[i].inside, nifPath); continue; }
        m->leafTexture[i] = resolveAndLoadTexture(
            m->nifDir, m->extraTextureDirs, m->textureFinder, f);
    }
    for (size_t i = 0; i < m->leaves.size() && i < m->submeshes.size(); ++i) {
        m->submeshes[i].texture = m->leafTexture[i];
    }
    return true;
}

bool NifModel::loadProp(const char* nifPath)
{
    NifInfo info;
    NiObjectRef rootObj = ReadNifTree(nifPath, &info);
    NiAVObjectRef rootAV = DynamicCast<NiAVObject>(rootObj);
    if (!rootAV) { fprintf(stderr, "[nif] prop root not NiAVObject: %s\n", nifPath); return false; }
    size_t vBefore = m->propVerts.size();
    m->walkProp(rootAV, Matrix44::IDENTITY, dirOf(nifPath));
    detachSkins(rootAV);
    for (size_t i = vBefore; i < m->propVerts.size(); ++i) {
        Vertex& v = m->propVerts[i];
        if (m->yToZUp) {
            std::swap(v.y,  v.z);    /* see rebuildMesh */
            std::swap(v.ny, v.nz);
        }
        v.x *= m->scale; v.y *= m->scale; v.z *= m->scale;
        if (m->yShiftSet) v.y += m->yShift;
    }
    /* (Re)build static prop VBO/IBO. */
    if (bgfx::isValid(m->propVbh)) bgfx::destroy(m->propVbh);
    if (bgfx::isValid(m->propIbh)) bgfx::destroy(m->propIbh);
    m->propVbh = bgfx::createVertexBuffer(
        bgfx::copy(m->propVerts.data(),
                   (uint32_t)(m->propVerts.size()*sizeof(Vertex))),
        vertexLayout());
    m->propIbh = bgfx::createIndexBuffer(
        bgfx::copy(m->propIdx.data(),
                   (uint32_t)(m->propIdx.size()*sizeof(uint32_t))),
        BGFX_BUFFER_INDEX32);
    /* Load each new prop submesh's texture from its source dir. */
    m->propTextures.assign(m->propSubmeshes.size(), BGFX_INVALID_HANDLE);
    for (size_t i = 0; i < m->propSubmeshes.size(); ++i) {
        Submesh& s = m->propSubmeshes[i];
        if (s.textureFile.empty()) continue;
        std::vector<std::string> dirs = m->extraTextureDirs;
        if (!s.textureDir.empty()) dirs.insert(dirs.begin(), s.textureDir);
        static const char* lost = getenv("CV4_MISSING_TEXTURE");      /* for tests, as in load() */
        if (!(lost && *lost && s.textureFile.find(lost) != std::string::npos))
            m->propTextures[i] = resolveAndLoadTexture(
                m->nifDir, dirs, m->textureFinder, s.textureFile);
        s.texture = m->propTextures[i];
        if (!bgfx::isValid(s.texture)) {
            static std::set<std::string> said;
            if (said.insert(std::string(nifPath) + "|" + s.textureFile).second)
                fprintf(stderr, "[nif] missing texture %s for %s: drawn purple\n", s.textureFile.c_str(), nifPath);
        }
    }
    return true;
}

bool NifModel::loadAnimation(const char* kfPath, bool isRest)
{
    auto& dst = isRest ? m->animTracksRest : m->animTracks;
    size_t visBefore = m->visTracks.size();
    float dur = m->loadKfInto(kfPath, dst, m->visTracks);
    if (isRest) {
        /* Discard rest's visibility — only main KF drives per-frame vis. */
        m->visTracks.resize(visBefore);
    } else {
        m->animDuration = dur;
        m->animTime = 0.0f;
        m->notes = readNotes(kfPath);
    }
    return dur > 0.0f || !dst.empty();
}

void NifModel::Impl::applyVisibility(const std::vector<VisTrack>& tracks, float t)
{
    auto visMap = sampleVisibility(tracks, t);
    for (size_t li = 0; li < leaves.size() && li < submeshes.size(); ++li) {
        bool vis = leaves[li].visible;
        if (!leaves[li].hiddenBy.empty()) {
            auto it = visMap.find(leaves[li].hiddenBy);
            submeshes[li].visible = it != visMap.end() && it->second;
            continue;
        }
        for (NiNode* p = leaves[li].parentNode; p; p = p->GetParent()) {
            auto it = visMap.find(p->GetName());
            if (it != visMap.end()) { vis = it->second; break; }
        }
        submeshes[li].visible = vis;
    }
}

int NifModel::addClip(const char* kfPath)
{
    for (size_t i = 0; i < m->clips.size(); ++i)
        if (m->clips[i].path == kfPath) return m->clips[i].tracks.empty() ? -1 : (int)i;
    Impl::Clip c;
    c.path = kfPath;
    try { c.length = m->loadKfInto(kfPath, c.tracks, c.vis, &c.loops); }
    catch (const std::exception& e) { fprintf(stderr, "[nif] clip %s: %s\n", kfPath, e.what()); c.tracks.clear(); }
    c.notes = readNotes(kfPath);
    m->clips.push_back(std::move(c));
    return m->clips.back().tracks.empty() ? -1 : (int)m->clips.size() - 1;
}

const std::vector<NifModel::Note>& NifModel::clipNotes(int clip) const
{
    static const std::vector<Note> none;
    return clip >= 0 && (size_t)clip < m->clips.size() ? m->clips[(size_t)clip].notes : none;
}

bool NifModel::clipLoops(int clip) const
{
    return clip < 0 || (size_t)clip >= m->clips.size() || m->clips[(size_t)clip].loops;
}

std::vector<NifModel::Note> NifModel::readNotes(const char* kfPath)
{
    std::vector<Note> out;
    try {
        for (const NiObjectRef& o : ReadNifList(kfPath)) {
            NiTextKeyExtraDataRef k = DynamicCast<NiTextKeyExtraData>(o);
            if (!k) continue;
            for (const auto& key : k->GetKeys()) {
                std::string s = key.data;
                std::string low = s;
                for (char& c : low) c = (char)tolower((unsigned char)c);
                if (low.compare(0, 6, "sound:") == 0) {
                    for (size_t i = 6; i < s.size(); ) {
                        while (i < s.size() && !isalnum((unsigned char)s[i])) ++i;
                        size_t e = i;
                        while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_')) ++e;
                        size_t c = s.find(',', e);
                        if (c == std::string::npos) c = s.size();
                        Note n;
                        n.time = key.time; n.chance = 100;
                        n.effect = s.substr(i, e - i);
                        for (char& ch : n.effect) ch = (char)toupper((unsigned char)ch);
                        /* "@33?", " 33?" or, in some files, "033?": one time in three. */
                        if (s.find('?', i) < c) {
                            size_t d = s.find('?', i), b = d;
                            while (b > i && d - b < 2 && isdigit((unsigned char)s[b - 1])) --b;
                            if (b < d) n.chance = atoi(s.c_str() + b);
                            if (e > b) n.effect.resize(b - i);
                            while (!n.effect.empty() && (n.effect.back() == '_' || n.effect.back() == '0')) n.effect.pop_back();
                        }
                        if (n.effect.compare(0, 2, "AS") == 0) out.push_back(n);
                        i = c;
                    }
                    continue;
                }
                if (low.compare(0, 7, "effect:") != 0) continue;
                const size_t b = s.find(':', 7);
                if (b == std::string::npos) continue;
                Note n;
                n.time = key.time;
                n.node = s.substr(7, b - 7);
                n.effect = s.substr(b + 1);
                auto trim = [](std::string& t) {
                    while (!t.empty() && (unsigned char)t.back() <= ' ') t.pop_back();
                    while (!t.empty() && (unsigned char)t.front() <= ' ') t.erase(0, 1); };
                trim(n.node); trim(n.effect);
                for (char& c : n.effect) c = (char)toupper((unsigned char)c);
                out.push_back(n);
            }
        }
    } catch (const std::exception&) {}
    return out;
}

bool NifModel::nodePlace(const std::string& name, float pos[3], float axis[3][3]) const
{
    auto it = m->nodeByName.find(name);
    if (it == m->nodeByName.end()) {       /* notes are not strict about case */
        for (it = m->nodeByName.begin(); it != m->nodeByName.end(); ++it)
            if (it->first.size() == name.size() && std::equal(name.begin(), name.end(), it->first.begin(),
                    [](char a, char b) { return tolower((unsigned char)a) == tolower((unsigned char)b); })) break;
    }
    if (it == m->nodeByName.end()) return false;
    auto w = m->boneWorld.find(it->second);
    if (w == m->boneWorld.end()) return false;
    const Matrix44& M = w->second;
    pos[0] = M[3][0] * m->scale; pos[1] = M[3][2] * m->scale + m->yShift; pos[2] = M[3][1] * m->scale;
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) axis[r][c] = M[r][c] * m->scale;
    return true;
}

const std::vector<NifModel::Attached>& NifModel::attached() const { return m->attached; }
const std::vector<std::string>& NifModel::watchNames() const { return m->watchNames; }
const std::vector<NifModel::Place>& NifModel::watched() const { return m->watchPlaces; }

void NifModel::watch(const std::vector<std::string>& names)
{
    m->watchNames = names;
    m->watchPlaces.assign(names.size(), Place());
    for (size_t i = 0; i < names.size(); ++i)
        m->watchPlaces[i].ok = nodePlace(names[i], m->watchPlaces[i].pos, m->watchPlaces[i].axis);
    /* A clip puts a fire out by hiding the node it burns on. */
    const auto shown = Impl::sampleVisibility(m->visTracks, m->animTime);
    if (shown.empty()) return;
    for (size_t i = 0; i < names.size(); ++i) {
        auto it = m->nodeByName.find(names[i]);
        for (NiNode* p = it == m->nodeByName.end() ? nullptr : (NiNode*)it->second; p; p = p->GetParent()) {
            auto v = shown.find(p->GetName());
            if (v != shown.end()) { m->watchPlaces[i].ok = m->watchPlaces[i].ok && v->second; break; }
        }
    }
}

const std::string& NifModel::surfaceClip() const { return m->surfaceClip; }

void NifModel::playSurfaces(const char* kf)
{
    if (!m->root) return;
    m->channels = readChannels((NiAVObject*)m->root, kf);
    m->surfaceClip = kf ? kf : "";
    if (kf && *kf) m->notes = readNotes(kf);
    if (getenv("CV4_LAND_AUDIT"))
        for (const auto& c : m->channels) {
            float lo = 1e30f, hi = -1e30f;
            for (const auto& k : c.keys) { lo = std::min(lo, k.second); hi = std::max(hi, k.second); }
            const GeomLeaf* leaf = nullptr;
            for (const GeomLeaf& g : m->leaves) if ((void*)g.geom == c.geom) leaf = &g;
            fprintf(stderr, "[channel] %s '%s' what %d %s keys %zu %.3f..%.3f time %.2f..%.2f %s\n", kf ? kf + std::string(kf).find_last_of("/\\") + 1 : "",
                    ((NiTriBasedGeom*)c.geom)->GetName().c_str(), c.what, c.clip ? "clip" : "self", c.keys.size(), lo, hi, c.start, c.stop,
                    !leaf ? "NOT DRAWN" : leaf->visible ? "drawn" : "hidden");
        }
    std::set<std::string> byClip;
    for (const AnimTrack& t : m->animTracks) byClip.insert(t.boneName);
    std::function<void(NiNode*)> walk = [&](NiNode* n) {
        for (const auto& c : n->GetControllers()) {
            NiKeyframeControllerRef k = DynamicCast<NiKeyframeController>(c);
            if (!k || byClip.count(n->GetName())) continue;
            NiKeyframeDataRef d = k->GetData();
            AnimTrack at; at.boneName = n->GetName();
            if (NiTransformInterpolatorRef ip = DynamicCast<NiTransformInterpolator>(k->GetInterpolator())) {
                if (ip->GetData()) d = StaticCast<NiKeyframeData>(ip->GetData());
                addConstantPose(at, ip->GetTranslation(), ip->GetRotation());
            }
            if (d) {
                if (!d->GetTranslateKeys().empty()) at.transKeys = d->GetTranslateKeys();
                std::vector<Key<Quaternion>> r = d->GetQuatRotateKeys();
                if (r.empty()) eulerToQuatKeys(d, r);
                if (!r.empty()) at.rotKeys = r;
            }
            if (at.transKeys.size() + at.rotKeys.size() < 2) continue;
            Impl::SelfTrack s;
            s.track.push_back(at);
            s.clock.start = k->GetStartTime(); s.clock.stop = k->GetStopTime(); s.clock.phase = k->GetPhase();
            s.clock.freq = k->GetFrequency() > 0 ? k->GetFrequency() : 1.0f;
            s.clock.cycle = (k->GetFlags() >> 1) & 3;
            m->selfTracks.push_back(s);
        }
        for (NiAVObjectRef c : n->GetChildren()) if (NiNodeRef q = DynamicCast<NiNode>(c)) walk(q);
    };
    if (NiNodeRef r = DynamicCast<NiNode>(StaticCast<NiObject>(m->root))) walk(r);
    /* ModelChannel::at() wants a key; the tracks only use its clock. */
    for (auto& s : m->selfTracks) s.clock.keys = { { s.clock.start, s.clock.start }, { s.clock.stop, s.clock.stop } };
}

std::vector<NifModel::Note> NifModel::due() const
{
    std::vector<Note> out;
    for (const Note& n : m->notes)
        if (m->animTime >= m->lastTime ? n.time > m->lastTime && n.time <= m->animTime
                                       : n.time > m->lastTime || n.time <= m->animTime) out.push_back(n);
    return out;
}

NifModel::Motion NifModel::measure()
{
    Motion r;
    r.length = m->animDuration;
    for (const auto& c : m->channels)   r.length = std::max(r.length, c.stop);
    for (const auto& s : m->selfTracks) r.length = std::max(r.length, s.clock.stop);
    const float wasAt = m->animTime, wasSelf = m->selfTime;
    r.tracks = (int)m->animTracks.size();
    for (const AnimTrack& t : m->animTracks) r.found += m->nodeByName.count(t.boneName) ? 1 : 0;
    std::vector<Vertex> first;
    std::vector<bool> shown;
    for (int k = 0; m->root && k <= 16; ++k) {
        const float t = 0.999f * r.length * k / 16;
        m->animTime = m->selfTime = t;
        m->sampleAnimation(t);
        m->buildSkeleton(m->root, Matrix44::IDENTITY, false);
        m->rebuildMesh(true);
        m->applyVisibility(m->visTracks, t);
        if (k == 0) { first = m->verts; for (auto& s : m->submeshes) shown.push_back(s.visible); continue; }
        for (size_t i = 0; i < first.size() && i < m->verts.size(); ++i)
            r.slid = std::max({ r.slid, fabsf(first[i].u - m->verts[i].u), fabsf(first[i].v - m->verts[i].v) }),
            r.faded = std::max(r.faded, fabsf((float)(first[i].abgr >> 24) - (float)(m->verts[i].abgr >> 24))),
            r.moved = std::max({ r.moved, fabsf(first[i].x - m->verts[i].x), fabsf(first[i].y - m->verts[i].y), fabsf(first[i].z - m->verts[i].z) });
        for (size_t i = 0; i < shown.size(); ++i) if (shown[i] != m->submeshes[i].visible) { ++r.flips; shown[i] = !shown[i]; }
    }
    m->animTime = wasAt; m->selfTime = wasSelf;
    for (auto& kv : m->skipped) r.skipped += kv.first + " x" + std::to_string(kv.second) + " ";
    /* Controllers that run by themselves, without a clip. */
    std::map<std::string, int> self;
    std::function<void(NiAVObjectRef)> walk = [&](NiAVObjectRef o) {
        if (!o) return;
        auto note = [&](NiObjectNET* n) {
            for (const auto& c : n->GetControllers()) {
                const std::string t = c->GetType().GetTypeName();
                if (t.find("PSys") != std::string::npos || t == "NiMultiTargetTransformController" || t == "NiControllerManager") continue;
                NiSingleInterpControllerRef s = DynamicCast<NiSingleInterpController>(c);
                const std::string i = s && s->GetInterpolator() ? s->GetInterpolator()->GetType().GetTypeName() : std::string("-");
                if (i.find("Blend") != std::string::npos) continue;      /* waits for a clip */
                ++self[t + "/" + i];
            }
        };
        note(o);
        for (const auto& p : o->GetProperties()) note(p);
        if (NiNodeRef n = DynamicCast<NiNode>(o)) for (NiAVObjectRef c : n->GetChildren()) walk(c);
    };
    if (m->root) walk(StaticCast<NiAVObject>(m->root));
    for (auto& kv : self) r.self += kv.first + " x" + std::to_string(kv.second) + " ";
    return r;
}

float NifModel::clipLength(int clip) const
{
    if (clip < 0) return m->animDuration;
    return (size_t)clip < m->clips.size() ? m->clips[(size_t)clip].length : 0.0f;
}

float NifModel::idleTime() const { return m->animTime; }
bool  NifModel::idleEnded() const { return m->animDuration > 0.0f && m->animTime < m->lastTime; }

void NifModel::setPose(Pose& p, int clip, float t, int from, float fromT, float blend, float opacity)
{
    if (!m->root) return;
    /* The model's own state is left as update() made it. */
    std::vector<Submesh> keep = m->submeshes;

    /* Clips often leave some bones alone; those keep the idle stance. */
    auto sample = [&](int c, float at) -> float {
        const bool own = c < 0 || (size_t)c >= m->clips.size();
        const float len = clipLength(own ? -1 : c);
        if (own || m->clips[(size_t)c].loops) at = len > 0.0f ? fmodf(at, len) : 0.0f;
        else at = std::min(at, len);
        m->sampleAnimation(own ? at : 0.0f);
        if (!own) m->applyTracksAt(m->clips[(size_t)c].tracks, at);
        return at;
    };
    if (blend < 1.0f) {
        sample(from, fromT);
        const std::map<NiNode*, Matrix44> a = m->boneLocalOver;
        t = sample(clip, t);
        for (auto& kv : m->boneLocalOver) {
            auto it = a.find(kv.first);
            const Matrix44 A = it != a.end() ? it->second : kv.first->GetLocalTransform();
            Matrix44& M = kv.second;
            /* A tenth of a second: mix the axes and put their lengths right. */
            for (int r = 0; r < 4; ++r) {
                float want = 0, got = 0;
                for (int c = 0; c < 3; ++c) {
                    const float b = M[r][c];
                    want += b * b;
                    M[r][c] = A[r][c] + (b - A[r][c]) * blend;
                    got += M[r][c] * M[r][c];
                }
                if (r < 3 && got > 1e-12f) {
                    const float k = sqrtf(want / got);
                    for (int c = 0; c < 3; ++c) M[r][c] *= k;
                }
            }
        }
    } else {
        t = sample(clip, t);
    }
    m->buildSkeleton(m->root, Matrix44::IDENTITY, /*collectLeaves=*/false);
    m->rebuildMesh(/*doSkin=*/true);
    m->applyVisibility(clip >= 0 && (size_t)clip < m->clips.size() ? m->clips[(size_t)clip].vis : m->visTracks, t);
    p.visible.resize(m->submeshes.size());
    for (size_t i = 0; i < m->submeshes.size(); ++i) p.visible[i] = m->submeshes[i].visible;
    p.turnAxis.clear();
    for (const Submesh& s : m->submeshes) if (s.turn == 2) { p.turnAxis.resize(m->submeshes.size() * 3, 0.0f); break; }
    for (size_t i = 0; i * 3 < p.turnAxis.size(); ++i) for (int k = 0; k < 3; ++k) p.turnAxis[i * 3 + k] = m->submeshes[i].axis[k];
    p.opacity = opacity;
    if (opacity < 1.0f)
        for (Vertex& v : m->verts)
            v.abgr = (v.abgr & 0x00ffffffu) | ((uint32_t)((float)(v.abgr >> 24) * std::max(0.0f, opacity)) << 24);
    m->submeshes.swap(keep);
    if (m->verts.empty()) return;
    if (!bgfx::isValid(p.vbh))
        p.vbh = bgfx::createDynamicVertexBuffer((uint32_t)m->verts.size(), vertexLayout());
    bgfx::update(p.vbh, 0, bgfx::copy(m->verts.data(), (uint32_t)(m->verts.size() * sizeof(Vertex))));
}

static float s_poseStep = 1.0f / 30.0f;
void NifModel::setPoseRate(float timesASecond) { s_poseStep = timesASecond > 0.0f ? 1.0f / timesASecond : 0.0f; }

void NifModel::update(float dt)
{
    if (!m->root) return;
    const bool alive = !m->channels.empty() || !m->selfTracks.empty();
    if (m->animTracks.empty() && m->animTracksRest.empty() && !alive) return;
    /* A clip with no length is a fixed pose: apply it once. */
    if (m->animDuration <= 0.0f && !alive) {
        if (m->poseApplied) return;
        m->poseApplied = true;
    }
    m->lastTime = m->animTime;
    if (!m->paused) { m->animTime += dt; m->selfTime += dt; }
    if (m->animDuration > 0.0f && m->animTime >= m->animDuration)
        m->animTime = fmodf(m->animTime, m->animDuration);
    if (m->posed && !m->drawn) return;
    /* A standing figure need not be built anew more often than its animation is worth:
     * at most s_poseStep apart (NifModel::setPoseRate). The clock above runs on all the same. */
    m->sincePose += dt;
    if (m->posed && dt > 0.0f && m->sincePose < s_poseStep) return;
    m->sincePose = 0.0f;
    m->drawn = false;
    m->posed = true;
    m->sampleAnimation(m->animTime);
    m->buildSkeleton(m->root, Matrix44::IDENTITY, /*collectLeaves=*/false);
    m->rebuildMesh(/*doSkin=*/true);
    if (!m->watchNames.empty()) watch(std::vector<std::string>(m->watchNames));
    /* Re-apply visibility from KF (main only) atop static-NIF baseline. */
    m->applyVisibility(m->visTracks, m->animTime);
    bgfx::update(m->vbh, 0, bgfx::copy(m->verts.data(),
                 (uint32_t)(m->verts.size()*sizeof(Vertex))));
    if (!m->propVerts.empty() && !m->yShiftSet) {
        /* yShift wasn't known when props loaded — patch now. */
        for (Vertex& v : m->propVerts) v.y += m->yShift;
    }
}

static struct {
    bgfx::UniformHandle mode = BGFX_INVALID_HANDLE, map = BGFX_INVALID_HANDLE,
                        size = BGFX_INVALID_HANDLE, tex = BGFX_INVALID_HANDLE,
                        material = BGFX_INVALID_HANDLE, team = BGFX_INVALID_HANDLE,
                        colour1 = BGFX_INVALID_HANDLE, colour2 = BGFX_INVALID_HANDLE,
                        fogTex = BGFX_INVALID_HANDLE, fogMap = BGFX_INVALID_HANDLE,
                        turn = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle fog = BGFX_INVALID_HANDLE;     /* not owned */
    bgfx::TextureHandle noFog = BGFX_INVALID_HANDLE;   /* 1x1 white */
    float fogV[4] = {0, 0, 0, 0};
    bgfx::TextureHandle height = BGFX_INVALID_HANDLE;
    float mapV[4] = {0, 0, 1, 0}, sizeV[4] = {1, 1, 0, 0};
    bgfx::UniformHandle globe = BGFX_INVALID_HANDLE;
    float globeV[28] = {};
} s_ground;

void NifModel::render(const float* worldMtx,
                      bgfx::ProgramHandle prog,
                      bgfx::UniformHandle texSampler,
                      bgfx::TextureHandle teamTex,
                      const Ground* ground,
                      const Pose* pose)
{
    const Ground g = ground ? *ground : Ground();
    if (!bgfx::isValid(prog)) return;
    if (pose && !bgfx::isValid(pose->vbh)) return;
    if (!pose) m->drawn = true;
    /* Per-submesh state. Opaque baseline matches nif_validate; submeshes
     * carrying NiAlphaProperty's blend bit (0x0001) switch to a blend
     * mode built from the NIF's actual source/dest blend funcs — Civ4
     * authors decals with varied modes (alpha-over for soft shadows,
     * additive for glows, etc.) and a fixed BGFX_STATE_BLEND_ALPHA would
     * render opaque-alpha glow textures as full rectangles. Depth-write
     * is dropped for blended draws so decals don't reject each other.
     * NIF-authored submesh order is preserved (3-D first, decals last). */
    auto nifBlendToBgfx = [](uint8_t f) -> uint64_t {
        /* Maps niflib BlendFunc enum to bgfx blend constant. */
        switch (f) {
            case 0:  return BGFX_STATE_BLEND_ONE;
            case 1:  return BGFX_STATE_BLEND_ZERO;
            case 2:  return BGFX_STATE_BLEND_SRC_COLOR;
            case 3:  return BGFX_STATE_BLEND_INV_SRC_COLOR;
            case 4:  return BGFX_STATE_BLEND_DST_COLOR;
            case 5:  return BGFX_STATE_BLEND_INV_DST_COLOR;
            case 6:  return BGFX_STATE_BLEND_SRC_ALPHA;
            case 7:  return BGFX_STATE_BLEND_INV_SRC_ALPHA;
            case 8:  return BGFX_STATE_BLEND_DST_ALPHA;
            case 9:  return BGFX_STATE_BLEND_INV_DST_ALPHA;
            case 10: return BGFX_STATE_BLEND_SRC_ALPHA_SAT;
            default: return BGFX_STATE_BLEND_ONE;
        }
    };
    auto stateFor = [&](const Submesh& sm) -> uint64_t {
        /* Only the side that faces the camera, unless the model wants more.
         * Sails and capes have a back of their own in the very same place. */
        const uint64_t cull = sm.sides == 3 ? 0 : sm.sides == 2 ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
        const uint64_t opaque = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A
                              | BGFX_STATE_WRITE_Z   | BGFX_STATE_DEPTH_TEST_LESS
                              | BGFX_STATE_MSAA;
        if (sm.alphaFlags & 0x0001) {
            uint64_t src = nifBlendToBgfx(sm.srcBlend);
            uint64_t dst = nifBlendToBgfx(sm.dstBlend);
            /* Cut-outs (alpha test on) hide what is behind them; glows do not. */
            const bool cutout = (sm.alphaFlags & 0x0200) && sm.zWrite
                              && sm.srcBlend == 6 && sm.dstBlend == 7;
            const uint64_t cover = dst == BGFX_STATE_BLEND_INV_SRC_ALPHA
                ? BGFX_STATE_BLEND_FUNC_SEPARATE(src, dst, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA)
                : BGFX_STATE_BLEND_FUNC_SEPARATE(src, dst, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE);
            /* The reference value does nothing by itself here (the shader cuts), but bgfx
             * draws translucent things that carry one after those that do not: after the
             * sea. Drawn before it, a model's faint rim that writes depth (a whirlpool's
             * disc) cut the sea away and left the dark sea floor as a "shadow". */
            return BGFX_STATE_WRITE_RGB | (s_picture ? 0 : BGFX_STATE_ALPHA_REF(1))
                 | (cutout ? BGFX_STATE_WRITE_Z : 0)
                 | BGFX_STATE_DEPTH_TEST_LESS
                 | (s_picture ? cover | BGFX_STATE_WRITE_A : BGFX_STATE_BLEND_FUNC(src, dst))
                 | BGFX_STATE_MSAA | cull;
        }
        return opaque | cull;
    };

    /* A skin's alpha is not opacity; in a picture it would let the background in. */
    auto solid = [&] {
        const float mode[4] = { 0.0f, g.pull, (float)g.light, 2.0f };
        bgfx::setUniform(s_ground.mode, mode);
    };
    auto bindMaterial = [&](const Submesh& sm) {
        const bool team = sm.teamMask && bgfx::isValid(teamTex);
        /* Never below 0.1: near-invisible texels must not write depth. */
        const float ref = (sm.alphaFlags & 0x0200)
            ? std::max(sm.alphaTestThreshold / 255.0f, 0.1f) : 0.0f;
        const bool flag = sm.heraldry && bgfx::isValid(g.emblem);
        const float mat[4] = { team ? 1.0f : 0.0f, ref, sm.teamMask ? 1.0f : -sm.glow, flag ? 1.0f : 0.0f };
        bgfx::setUniform(s_ground.material, mat);
        if (team) bgfx::setTexture(2, s_ground.team, teamTex);
        if (flag) {
            bgfx::setTexture(2, s_ground.team, g.emblem);
            bgfx::setUniform(s_ground.colour1, g.primary);
            bgfx::setUniform(s_ground.colour2, g.secondary);
        }
    };

    /* Animated model. */
    for (size_t si = 0; si < m->submeshes.size(); ++si) {
        Submesh sm = m->submeshes[si];
        if (pose) sm.visible = si < pose->visible.size() && pose->visible[si];
        if (sm.indexCount == 0 || !sm.visible) continue;
        if (pose && pose->opacity < 1.0f && !(sm.alphaFlags & 0x0001)) {   /* fading away */
            sm.alphaFlags |= 0x0001; sm.srcBlend = 6; sm.dstBlend = 7;
        }
        if (sm.teamColor && g_teamColorMode == TeamColorMode::Skip) continue;
        std::vector<std::pair<uint32_t, uint32_t>> runs{ { sm.indexStart, sm.indexCount } };
        if (g.cuts && !g.cuts->empty() && worldMtx && si < m->treesOf.size() && !m->treesOf[si].empty()) {
            runs.clear();
            for (const Impl::Tree& t : m->treesOf[si]) {
                const float x = t.x * worldMtx[0] + t.z * worldMtx[8] + worldMtx[12];
                const float z = t.x * worldMtx[2] + t.z * worldMtx[10] + worldMtx[14];
                bool cut = false;
                for (const Cut& c : *g.cuts) if ((c.x - x) * (c.x - x) + (c.z - z) * (c.z - z) < c.r * c.r) { cut = true; break; }
                if (cut) continue;
                if (!runs.empty() && runs.back().first + runs.back().second == t.first) runs.back().second += t.count;
                else runs.push_back({ t.first, t.count });
            }
        }
        for (const auto& run : runs) {
        if (worldMtx) bgfx::setTransform(worldMtx);
        if (pose) bgfx::setVertexBuffer(0, pose->vbh);
        else      bgfx::setVertexBuffer(0, m->vbh);
        bgfx::setIndexBuffer(m->ibh, run.first, run.second);
        bgfx::setTexture(0, texSampler,
            (sm.teamColor && bgfx::isValid(teamTex)) ? teamTex
            : (bgfx::isValid(sm.texture) ? sm.texture : sm.textureFile.empty() ? m->whiteTex : missingTexture()));
        bgfx::setState(stateFor(sm));
        if (sm.turn) {
            /* Not lit by the sun: see emitLeaf. And soft to its edge: it hides nothing
             * behind it unless it is a cut-out, so faint texels may stay. */
            Ground gt = g; gt.light = LightNone;
            bindGround(gt);
            bindMaterial(sm);
            const bool cutout = (sm.alphaFlags & 0x0200) && sm.zWrite;
            if ((sm.alphaFlags & 0x0201) == 0x0201 && !cutout) {
                const float soft[4] = { 0.0f, std::max(sm.alphaTestThreshold / 255.0f, 0.02f), 0.0f, 0.0f };
                bgfx::setUniform(s_ground.material, soft);
            }
            const float* ax = pose && (si + 1) * 3 <= pose->turnAxis.size() ? &pose->turnAxis[si * 3] : sm.axis;
            const float turn[4] = { ax[0], ax[1], ax[2], (float)sm.turn };
            bgfx::setUniform(s_ground.turn, turn);
            bgfx::submit(s_view, prog);
            continue;
        }
        /* A sheet that multiplies what is under it (a wall's shadow on the ground)
         * carries its own darkness: lit by the sun it would brighten the land, and
         * under the fog of war darken it twice. */
        if ((sm.alphaFlags & 0x0001) && ((sm.srcBlend == 1 && sm.dstBlend == 2) || (sm.srcBlend == 4 && sm.dstBlend == 1))) {
            Ground gm = g; gm.light = LightNone; gm.fog = false;
            bindGround(gm);
        } else bindGround(g);
        if (s_picture && !(sm.alphaFlags & 0x0001)) solid();
        bindMaterial(sm);
        bgfx::submit(s_view, prog);
        }
    }
    /* Props. */
    if (bgfx::isValid(m->propVbh)) {
        for (const Submesh& sm : m->propSubmeshes) {
            if (sm.indexCount == 0 || !sm.visible) continue;
            if (sm.teamColor && g_teamColorMode == TeamColorMode::Skip) continue;
            if (worldMtx) bgfx::setTransform(worldMtx);
            bgfx::setVertexBuffer(0, m->propVbh);
            bgfx::setIndexBuffer(m->propIbh, sm.indexStart, sm.indexCount);
            bgfx::setTexture(0, texSampler,
                (sm.teamColor && bgfx::isValid(teamTex)) ? teamTex
            : (bgfx::isValid(sm.texture) ? sm.texture : sm.textureFile.empty() ? m->whiteTex : missingTexture()));
            bgfx::setState(stateFor(sm));
            bindGround(g);
            if (s_picture && !(sm.alphaFlags & 0x0001)) solid();
            bindMaterial(sm);
            bgfx::submit(s_view, prog);
        }
    }
}

/* ---- Ground state shared by every NIF-program draw. ---- */


void NifModel::setTrees(bool on) { m->trees = on; }
const std::vector<NifModel::Cut>& NifModel::treeCuts() const { return m->treeCuts; }

void NifModel::initGround()
{
    s_ground.mode = bgfx::createUniform("u_ground",     bgfx::UniformType::Vec4);
    s_ground.map  = bgfx::createUniform("u_groundMap",  bgfx::UniformType::Vec4);
    s_ground.size = bgfx::createUniform("u_groundSize", bgfx::UniformType::Vec4);
    s_ground.tex  = bgfx::createUniform("s_height",     bgfx::UniformType::Sampler);
    s_ground.material = bgfx::createUniform("u_material", bgfx::UniformType::Vec4);
    s_ground.fogTex   = bgfx::createUniform("s_fog", bgfx::UniformType::Sampler);
    s_ground.fogMap   = bgfx::createUniform("u_fogMap", bgfx::UniformType::Vec4);
    {
        const bgfx::Memory* mem = bgfx::alloc(1);
        mem->data[0] = 255;
        s_ground.noFog = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R8, 0, mem);
    }
    s_ground.colour1  = bgfx::createUniform("u_colour1", bgfx::UniformType::Vec4);
    s_ground.colour2  = bgfx::createUniform("u_colour2", bgfx::UniformType::Vec4);
    s_ground.team     = bgfx::createUniform("s_team",     bgfx::UniformType::Sampler);
    s_ground.globe    = bgfx::createUniform("u_globe",    bgfx::UniformType::Vec4, 7);
    s_ground.turn     = bgfx::createUniform("u_turn",     bgfx::UniformType::Vec4);
}

void NifModel::releaseGround()
{
    for (bgfx::UniformHandle* u : { &s_ground.mode, &s_ground.map, &s_ground.size, &s_ground.tex,
                                     &s_ground.material, &s_ground.team,
                                     &s_ground.colour1, &s_ground.colour2,
                                     &s_ground.fogTex, &s_ground.fogMap, &s_ground.globe, &s_ground.turn }) {
        if (bgfx::isValid(*u)) bgfx::destroy(*u);
        *u = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(s_ground.noFog)) bgfx::destroy(s_ground.noFog);
    s_ground.noFog = s_ground.fog = BGFX_INVALID_HANDLE;
    s_ground.height = BGFX_INVALID_HANDLE;   /* owned by the terrain renderer */
}

void NifModel::setGroundMap(bgfx::TextureHandle height, float originX, float originZ,
                            float texelsPerPlot, int texW, int texH)
{
    s_ground.height = height;
    s_ground.mapV[0] = originX; s_ground.mapV[1] = originZ; s_ground.mapV[2] = texelsPerPlot;
    s_ground.sizeV[0] = (float)texW; s_ground.sizeV[1] = (float)texH;
}

void NifModel::setFog(bgfx::TextureHandle fog, float originX, float originZ, float plotsX, float plotsZ)
{
    s_ground.fog = fog;
    s_ground.fogV[0] = originX; s_ground.fogV[1] = originZ;
    s_ground.fogV[2] = plotsX > 0.0f ? 1.0f / plotsX : 0.0f;
    s_ground.fogV[3] = plotsZ > 0.0f ? 1.0f / plotsZ : 0.0f;
}

void NifModel::setGlobe(const float* globe)
{
    if (globe) memcpy(s_ground.globeV, globe, sizeof s_ground.globeV);
    else memset(s_ground.globeV, 0, sizeof s_ground.globeV);
}

bool NifModel::bindFog()
{
    if (!bgfx::isValid(s_ground.fogTex)) return false;
    static const float flat[28] = {};
    bgfx::setUniform(s_ground.globe, s_view == 0 ? s_ground.globeV : flat, 7);
    bgfx::setUniform(s_ground.fogMap, s_ground.fogV);
    bgfx::setTexture(3, s_ground.fogTex, bgfx::isValid(s_ground.fog) ? s_ground.fog : s_ground.noFog);
    return true;
}

void NifModel::bindGround(const Ground& g)
{
    const bool fog = bindFog() && g.fog;
    const bool have = bgfx::isValid(s_ground.height);
    const float mode[4] = { (g.conform && have) ? 1.0f : 0.0f, g.pull, (float)g.light, fog ? 1.0f : 0.0f };
    bgfx::setUniform(s_ground.mode, mode);
    const bool over = bgfx::isValid(g.over);
    const float plain[4] = { 0, g.alphaRef, 0, over ? 2.0f : 0.0f };
    bgfx::setUniform(s_ground.material, plain);
    if (over) bgfx::setTexture(2, s_ground.team, g.over);
    bgfx::setUniform(s_ground.map,  s_ground.mapV);
    bgfx::setUniform(s_ground.size, s_ground.sizeV);
    if (have) bgfx::setTexture(1, s_ground.tex, s_ground.height);
    /* Nothing turns unless render() says so after this. */
    static const float still[4] = { 0, 0, 0, 0 };
    if (bgfx::isValid(s_ground.turn)) bgfx::setUniform(s_ground.turn, still);
}

bool NifModel::readFlatQuad(const char* nifPath, FlatQuad& out)
{
    try {
        std::vector<NiObjectRef> blocks = ReadNifList(nifPath);
        const NifRelease release(blocks);
        for (const NiObjectRef& o : blocks) {
            NiTriBasedGeomRef g = DynamicCast<NiTriBasedGeom>(o);
            if (!g || !g->GetData() || g->GetData()->GetVertexCount() != 4) continue;
            NiTriBasedGeomDataRef d = DynamicCast<NiTriBasedGeomData>(g->GetData());
            NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(
                g->GetPropertyByType(NiTexturingProperty::TYPE));
            if (!d || d->GetUVSetCount() < 1 || !tp || !tp->HasTexture(BASE_MAP)) continue;
            NiSourceTextureRef st = tp->GetTexture(BASE_MAP).source;
            if (!st) continue;
            out.texture = st->GetTextureFileName();
            const Matrix44 w = g->GetWorldTransform();
            const std::vector<Vector3> p = d->GetVertices();
            const std::vector<TexCoord> t = d->GetUVSet(0);
            /* Put the corners in ring order so two triangles cover the quad. */
            std::vector<int> ord = {0, 1, 2, 3};
            Vector3 q[4], c(0, 0, 0);
            for (int i = 0; i < 4; ++i) { q[i] = w * p[i]; c = c + q[i] * 0.25f; }
            std::sort(ord.begin(), ord.end(), [&](int a, int b) {
                return atan2f(q[a].y - c.y, q[a].x - c.x) < atan2f(q[b].y - c.y, q[b].x - c.x); });
            for (int i = 0; i < 4; ++i) {
                const int k = ord[i];
                out.x[i] = q[k].x; out.y[i] = q[k].y; out.u[i] = t[k].u; out.v[i] = t[k].v;
            }
            return true;
        }
    } catch (const std::exception& e) {
        fprintf(stderr, "[nif] shadow quad %s: %s\n", nifPath, e.what());
    }
    return false;
}

} // namespace cv4engine
