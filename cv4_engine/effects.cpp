#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <list>
#include <sstream>
#include <stdexcept>
#include "effects.h"
#include "map_layers.h"
#include "nif_model.h"
#include "view_math.h"

/* niflib reads the particle blocks but has no accessors for their fields. */
#define protected public
#define private public
#include <niflib.h>
#include <obj/NiObject.h>
#include <obj/NiExtraData.h>
#include <obj/NiTimeController.h>
#include <obj/NiCollisionObject.h>
#include <obj/NiDynamicEffect.h>
#include <obj/NiObjectNET.h>
#include <obj/NiNode.h>
#include <obj/NiBillboardNode.h>
#include <obj/NiSkinInstance.h>
#include <obj/NiSkinData.h>
#include <obj/NiSkinPartition.h>
#include <obj/NiTriBasedGeom.h>
#include <obj/NiTriBasedGeomData.h>
#include <obj/NiProperty.h>
#include <obj/NiTexturingProperty.h>
#include <obj/NiSourceTexture.h>
#include <obj/NiPixelData.h>
#include <obj/NiPalette.h>
#include <obj/NiMaterialProperty.h>
#include <obj/NiAlphaProperty.h>
#include <obj/NiVertexColorProperty.h>
#include <obj/NiZBufferProperty.h>
#include <obj/NiInterpolator.h>
#include <obj/NiFloatInterpolator.h>
#include <obj/NiSingleInterpController.h>
#include <obj/NiBSplineCompFloatInterpolator.h>
#include <obj/NiBoolInterpolator.h>
#include <obj/NiPoint3Interpolator.h>
#include <obj/NiTransformInterpolator.h>
#include <obj/NiFloatData.h>
#include <obj/NiBoolData.h>
#include <obj/NiPosData.h>
#include <obj/NiColorData.h>
#include <obj/NiVisData.h>
#include <obj/NiUVData.h>
#include <obj/NiMorphData.h>
#include <obj/NiKeyframeData.h>
#include <obj/NiTransformData.h>
#include <obj/NiInterpController.h>
#include <obj/NiKeyframeController.h>
#include <obj/NiVisController.h>
#include <obj/NiAlphaController.h>
#include <obj/NiMaterialColorController.h>
#include <obj/NiUVController.h>
#include <obj/NiStringExtraData.h>
#include <obj/NiTextureTransformController.h>
#include <obj/NiGeomMorpherController.h>
#include <obj/NiFlipController.h>
#include <obj/NiPathController.h>
#include <obj/NiControllerManager.h>
#include <obj/NiStringPalette.h>
#include <obj/NiTextKeyExtraData.h>
#include <obj/NiControllerSequence.h>
#include <obj/NiParticleSystem.h>
#include <obj/NiParticlesData.h>
#include <obj/NiPSysData.h>
#include <obj/NiPSysModifier.h>
#include <obj/NiPSysEmitterCtlrData.h>
#include <obj/NiPSysEmitterCtlr.h>
#include <obj/NiPSysBoxEmitter.h>
#include <obj/NiPSysCylinderEmitter.h>
#include <obj/NiPSysSphereEmitter.h>
#include <obj/NiPSysGrowFadeModifier.h>
#include <obj/NiPSysColorModifier.h>
#include <obj/NiPSysGravityModifier.h>
#include <obj/NiPSysRotationModifier.h>
#include <obj/NiPSysDragModifier.h>
#include <obj/NiParticleModifier.h>
#include <obj/NiParticleSystemController.h>
#include <obj/NiParticleGrowFade.h>
#include <obj/NiParticleColorModifier.h>
#include <obj/NiParticleRotation.h>
#include <obj/NiGravity.h>
#undef protected
#include "nif_release.h"
#undef private

using namespace Niflib;

namespace cv4engine {

namespace {

const float kPlot = kUnitsPerPlot;
const float kLongest = 5.0f;            /* seconds; some effects loop for ever */
const size_t kMostParticles = 160;      /* per system */
const size_t kMostLive = 160;
const size_t kLargeShape = 200;         /* vertices */
const size_t kMostLarge = 250000;       /* vertices of large shapes in one frame; the frame has room for 700000 of everything */
const size_t kMostHeld = 1500;         /* a far view of a land all mist or haunted holds some 500; what gives
                                        * out first is the frame's room for vertices, see flush() in draw() */

inline bool fine(float f) { return f == f && fabsf(f) < 1e30f; }
inline Vector3 mix(const Vector3& a, const Vector3& b, float u) { return a + (b - a) * u; }
inline float   mix(float a, float b, float u) { return a + (b - a) * u; }
inline Color4  mix(const Color4& a, const Color4& b, float u)
{
    return Color4(mix(a.r, b.r, u), mix(a.g, b.g, u), mix(a.b, b.b, u), mix(a.a, b.a, u));
}
Quaternion mix(const Quaternion& a, Quaternion b, float u)
{
    if (a.w*b.w + a.x*b.x + a.y*b.y + a.z*b.z < 0) { b.w = -b.w; b.x = -b.x; b.y = -b.y; b.z = -b.z; }
    Quaternion q;
    q.w = mix(a.w, b.w, u); q.x = mix(a.x, b.x, u); q.y = mix(a.y, b.y, u); q.z = mix(a.z, b.z, u);
    const float l = sqrtf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (l > 1e-6f) { q.w /= l; q.x /= l; q.y /= l; q.z /= l; }
    return q;
}

template <class T> T sample(const std::vector<Key<T>>& k, float t)
{
    if (t <= k.front().time) return k.front().data;
    for (size_t i = 1; i < k.size(); ++i)
        if (t < k[i].time) {
            const float d = k[i].time - k[i-1].time;
            return mix(k[i-1].data, k[i].data, d > 1e-6f ? (t - k[i-1].time) / d : 1.0f);
        }
    return k.back().data;
}

/* A controller's clock: when it runs, and what happens after its end. */
struct Clock {
    float start = 0, stop = 0, freq = 1, phase = 0;
    int cycle = CYCLE_CLAMP;
    float at(float t) const
    {
        t = t * freq + phase;
        const float len = stop - start;
        if (len <= 1e-5f) return start;
        if (cycle == CYCLE_LOOP) { t = fmodf(t - start, len); if (t < 0) t += len; return start + t; }
        if (cycle == CYCLE_REVERSE) { t = fmodf(fabsf(t - start), 2 * len); return start + (t > len ? 2 * len - t : t); }
        return std::max(start, std::min(stop, t));
    }
    bool running(float t) const { t = t * freq + phase; return cycle != CYCLE_CLAMP || (t >= start && t <= stop); }
    float span() const { return (stop - phase) / std::max(0.01f, freq); }
};

/* A value that may change over time. */
template <class T> struct Channel {
    std::vector<Key<T>> keys;
    Clock clock;
    bool on() const { return !keys.empty(); }
    T at(float t) const { return sample(keys, clock.at(t)); }
    void constant(const T& v) { Key<T> k; k.time = 0; k.data = v; keys.assign(1, k); }
};
struct Switch {
    std::vector<Key<unsigned char>> keys;
    Clock clock;
    bool on(float t) const
    {
        if (keys.empty()) return true;
        t = clock.at(t);
        unsigned char v = keys.front().data;
        for (const auto& k : keys) if (k.time <= t + 1e-4f) v = k.data;
        return v != 0;
    }
};

struct Bone {
    int parent = -1;
    std::string name;
    Vector3 pos; Matrix33 rot; float scale = 1;
    int billboard = -1;
    int anchor = -1;                   /* in EffectModel::anchors: placed by the unit's skeleton */
    bool node = false;
    Channel<Vector3> move; Channel<Quaternion> turn; Channel<float> grow;
    Channel<Vector3> path; Channel<float> along;
    Switch seen;
};

/* How a surface is painted. */
struct Paint {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE, over = BGFX_INVALID_HANDLE;
    int   overUv = 0;                  /* its uv set */
    bool  blend = false, writeZ = false;
    bool  zTest = true;                /* NiZBufferProperty: false = the art draws it over whatever is there */
    int   src = 6, dst = 7;
    float alphaRef = 0;
    Color4 colour = Color4(1, 1, 1, 1);
    /* The vertex colours stand in for the material's ambient and diffuse (and
     * its alpha): only its glow still counts. */
    bool   vertexLit = false;
    Color3 glow = Color3(0, 0, 0);
    Channel<float> alpha; Channel<Vector3> tint;
    Channel<float> uv[2][5];           /* base, over: move u, move v, turn, scale u, scale v */
    std::vector<bgfx::TextureHandle> film; Channel<float> frame; float perFrame = 0;   /* flip-book */
    bgfx::TextureHandle shown(float t) const
    {
        if (film.empty()) return texture;
        const float f = frame.on() ? frame.at(t) : perFrame > 0 ? t / perFrame : t * 15.0f;
        return film[(size_t)std::max(0.0f, f) % film.size()];
    }
    bool  uvOld = false;               /* NiUVController: about the corner */
};

struct Mesh {
    int bone = 0;
    bool turned = false;               /* under a node that faces the camera */
    Paint paint;
    std::vector<Vector3> pos;
    std::vector<TexCoord> uv, uv2;
    std::vector<Color4> col;
    std::vector<uint16_t> idx;
    struct Morph { std::vector<Vector3> add; Channel<float> weight; };
    std::vector<Morph> morphs;
};

struct System {
    int bone = 0, emitter = 0;
    Paint paint;
    bool world = true;
    enum { Point, Box, Cylinder, Sphere } shape = Point;
    Vector3 size;                      /* box: whole edges; else radius, height */
    float speed = 0, speedVar = 0, dec = 0, decVar = 0, pan = 0, panVar = 0;
    float radius = 1, radiusVar = 0, life = 1, lifeVar = 0;
    Color4 colour = Color4(1, 1, 1, 1);
    Channel<float> rate; Switch emits;
    float from = -1e9f, to = 1e9f;       /* old style systems: emission window */
    /* Sizes and speeds are measured in the system's own space, places in the
     * emitter's. How much larger the system's node is than its emitter, as the art
     * stands: a candle's flame under a node scaled 80 times is a Pyre Zombie's
     * fire, 80 times as large and as fast. Mostly 1. */
    float sized = 1.0f;
    float grow = 0, fade = 0;
    std::vector<Key<Color4>> colours;  /* over a particle's life, 0..1 */
    float spin = 0, spinVar = 0, angle = 0, angleVar = 0; bool spinSign = false;
    struct Force { int bone; bool point; Vector3 axis; float strength; };
    std::vector<Force> forces;
    float drag = 0;
    size_t most = 40;
};

uint32_t packed(const Color4& c)
{
    auto b = [](float f) { return (uint32_t)(255.0f * std::max(0.0f, std::min(1.0f, f)) + 0.5f); };
    return b(c.a) << 24 | b(c.b) << 16 | b(c.g) << 8 | b(c.r);
}

struct GV { float x, y, z, nx, ny, nz; uint32_t abgr; float u, v; };   /* NifModel's layout */

uint64_t blendFactor(int n)
{
    static const uint64_t f[11] = {
        BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_SRC_COLOR, BGFX_STATE_BLEND_INV_SRC_COLOR,
        BGFX_STATE_BLEND_DST_COLOR, BGFX_STATE_BLEND_INV_DST_COLOR, BGFX_STATE_BLEND_SRC_ALPHA,
        BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_DST_ALPHA, BGFX_STATE_BLEND_INV_DST_ALPHA,
        BGFX_STATE_BLEND_SRC_ALPHA_SAT };
    return f[n >= 0 && n < 11 ? n : 0];
}

Clock clockOf(const NiTimeController* c)
{
    Clock k;
    k.start = fine(c->startTime) ? c->startTime : 0; k.stop = fine(c->stopTime) ? c->stopTime : 0;
    k.freq = c->frequency > 0 ? c->frequency : 1; k.phase = fine(c->phase) ? c->phase : 0;
    k.cycle = (c->flags >> 1) & 3;
    return k;
}

Vector3 direction(float dec, float pan)
{
    return Vector3(cosf(pan) * sinf(dec), sinf(pan) * sinf(dec), cosf(dec));
}
inline Vector3 turned(const Matrix44& m, const Vector3& v)
{
    return Vector3(v.x*m[0][0] + v.y*m[1][0] + v.z*m[2][0], v.x*m[0][1] + v.y*m[1][1] + v.z*m[2][1],
                   v.x*m[0][2] + v.y*m[1][2] + v.z*m[2][2]);
}
inline Vector3 placed(const Matrix44& m, const Vector3& v)
{
    Vector3 r = turned(m, v); r.x += m[3][0]; r.y += m[3][1]; r.z += m[3][2]; return r;
}
inline float scaleOf(const Matrix44& m) { return sqrtf(m[0][0]*m[0][0] + m[0][1]*m[0][1] + m[0][2]*m[0][2]); }
inline float length(const Vector3& v) { return sqrtf(v.x*v.x + v.y*v.y + v.z*v.z); }

} // namespace

/* ---- An effect's NIF as plain data. ---- */

bgfx::TextureHandle embeddedTexture(void* source, const char* nif)
{
    NiPixelData* d = dynamic_cast<NiPixelData*>((ATextureRenderData*)((NiSourceTexture*)source)->pixelData);
    if (!d) return BGFX_INVALID_HANDLE;
    bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
    const int w = d->GetWidth(), t = d->GetHeight();
    std::vector<unsigned char> raw;
    for (const auto& face : d->pixelData) { raw.insert(raw.end(), face.begin(), face.end()); break; }
    if (w > 0 && t > 0 && !d->mipmaps.empty()) {
        const size_t at = d->mipmaps[0].offset, n = (size_t)w * t;
        const int f = d->pixelFormat;
        if (f >= PX_FMT_DXT1) {
            const size_t need = (size_t)((w + 3) / 4) * ((t + 3) / 4) * (f == PX_FMT_DXT1 ? 8 : 16);
            if (at + need <= raw.size())
                h = bgfx::createTexture2D((uint16_t)w, (uint16_t)t, false, 1, f == PX_FMT_DXT1 ? bgfx::TextureFormat::BC1 : bgfx::TextureFormat::BC3,
                                          0, bgfx::copy(raw.data() + at, (uint32_t)need));
        } else {
            const size_t per = f == PX_FMT_RGB8 ? 3 : f == PX_FMT_RGBA8 ? 4 : 1;
            if (at + n * per <= raw.size()) {
                const bgfx::Memory* m = bgfx::alloc((uint32_t)n * 4);
                std::vector<Color4> pal;
                if (per == 1 && d->palette) pal = d->palette->GetPalette();
                for (size_t i = 0; i < n; ++i) {
                    const unsigned char* q = raw.data() + at + i * per;
                    unsigned char* o = m->data + i * 4;
                    if (per == 1) {
                        const Color4 c = *q < pal.size() ? pal[*q] : Color4(1, 1, 1, 1);
                        o[0] = (unsigned char)(c.r * 255); o[1] = (unsigned char)(c.g * 255); o[2] = (unsigned char)(c.b * 255); o[3] = (unsigned char)(c.a * 255);
                    } else { o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; o[3] = per == 4 ? q[3] : 255; }
                }
                h = bgfx::createTexture2D((uint16_t)w, (uint16_t)t, false, 1, bgfx::TextureFormat::RGBA8, 0, m);
            }
        }
    }
    if (!bgfx::isValid(h)) fprintf(stderr, "[fx] %s: picture inside is unreadable (%dx%d, format %d)\n", nif, w, t, (int)d->pixelFormat);
    return h;
}

float ModelChannel::at(float t) const
{
    Clock k; k.start = start; k.stop = stop; k.freq = freq; k.phase = phase; k.cycle = cycle;
    t = k.at(t);
    if (t <= keys.front().first) return keys.front().second;
    for (size_t i = 1; i < keys.size(); ++i)
        if (t < keys[i].first) {
            const float d = keys[i].first - keys[i-1].first;
            return keys[i-1].second + (keys[i].second - keys[i-1].second) * (d > 1e-6f ? (t - keys[i-1].first) / d : 1.0f);
        }
    return keys.back().second;
}

std::vector<ModelChannel> readChannels(void* root, const char* kf)
{
    struct Link { std::string node, type, detail; NiInterpolatorRef ip; };
    std::vector<Link> links;
    ModelChannel clip; clip.clip = true;
    if (kf && *kf) {
        NifInfo info;
        NiControllerSequenceRef seq = DynamicCast<NiControllerSequence>(ReadNifTree(kf, &info));
        if (seq) {
            NiStringPaletteRef pal = seq->GetStringPalette();
            auto text = [&](const std::string& s, unsigned at) {
                return !s.empty() || !pal || at == (unsigned)-1 ? s : pal->GetSubStr((short)at); };
            for (const ControllerLink& c : seq->GetControllerData())
                links.push_back({ text(c.nodeName, c.nodeNameOffset), text(c.controllerType, c.controllerTypeOffset),
                                  text(c.variable1, c.variable1Offset), c.interpolator });
            clip.stop = seq->GetStopTime(); clip.start = seq->GetStartTime(); clip.cycle = seq->GetCycleType();
            if (seq->frequency > 0) clip.freq = seq->frequency;
        }
    }
    std::vector<ModelChannel> out;
    auto numbers = [](NiInterpolator* ip, std::vector<std::pair<float, float>>& keys) {
        std::vector<Key<float>> k;
        if (NiFloatInterpolator* f = dynamic_cast<NiFloatInterpolator*>(ip)) {
            if (f->GetData()) k = f->GetData()->GetKeys();
            if (k.empty() && fine(f->GetFloatValue())) keys.push_back({ 0.0f, f->GetFloatValue() });
        } else if (NiBSplineCompFloatInterpolator* b = dynamic_cast<NiBSplineCompFloatInterpolator*>(ip)) {
            try { k = b->SampleKeys(64, 3); } catch (...) {}
            if (k.empty() && fine(b->base)) keys.push_back({ 0.0f, b->base });
        } else if (NiPoint3Interpolator* q = dynamic_cast<NiPoint3Interpolator*>(ip)) {
            if (q->GetData()) for (const auto& e : q->GetData()->GetKeys())
                keys.push_back({ e.time, (e.data.x + e.data.y + e.data.z) / 3 });
        }
        for (const auto& e : k) keys.push_back({ e.time, e.data });
    };
    auto add = [&](NiTriBasedGeom* g, const std::vector<std::string>& owners, NiTimeController* c, int what,
                   const char* detail, NiFloatData* old) {
        ModelChannel m;
        for (const Link& l : links) {
            if (l.type != c->GetType().GetTypeName() || std::find(owners.begin(), owners.end(), l.node) == owners.end()) continue;
            if (detail && !l.detail.empty() && l.detail != detail) continue;
            m = clip; numbers(l.ip, m.keys);
            break;
        }
        if (m.keys.empty()) {
            m = ModelChannel();
            const Clock k = clockOf(c);
            m.start = k.start; m.stop = k.stop; m.freq = k.freq; m.phase = k.phase; m.cycle = k.cycle;
            if (NiSingleInterpController* s = dynamic_cast<NiSingleInterpController*>(c)) numbers(s->interpolator, m.keys);
            if (m.keys.empty() && old) for (const auto& e : old->GetKeys()) m.keys.push_back({ e.time, e.data });
        }
        m.geom = g; m.what = what;
        if (!m.keys.empty()) out.push_back(m);
    };
    struct Owned { NiProperty* p; std::string by; };
    std::function<void(NiAVObject*, std::map<std::string, Owned>)> walk = [&](NiAVObject* o, std::map<std::string, Owned> props) {
        for (const auto& p : o->GetProperties()) props[p->GetType().GetTypeName()] = { p, o->GetName() };
        if (NiNode* n = dynamic_cast<NiNode*>(o)) { for (NiAVObjectRef c : n->GetChildren()) if (c) walk(c, props); return; }
        NiTriBasedGeom* g = dynamic_cast<NiTriBasedGeom*>(o);
        if (!g) return;
        for (auto& kv : props) {
            const std::vector<std::string> owners = { g->GetName(), kv.second.by };
            for (NiTimeControllerRef c = kv.second.p->controller; c; c = c->nextController) {
                if (NiTextureTransformController* x = dynamic_cast<NiTextureTransformController*>((NiTimeController*)c)) {
                    if (x->textureSlot != BASE_MAP || (int)x->operation < 0 || (int)x->operation > 4) continue;
                    static const char* names[5] = { "TRANSLATE_U", "TRANSLATE_V", "ROTATE", "SCALE_U", "SCALE_V" };
                    add(g, owners, x, (int)x->operation, (std::string("0-0-TT_") + names[(int)x->operation]).c_str(), x->data);
                } else if (NiAlphaController* a = dynamic_cast<NiAlphaController*>((NiTimeController*)c))
                    add(g, owners, a, 5, nullptr, a->data);
                else if (NiMaterialColorController* q = dynamic_cast<NiMaterialColorController*>((NiTimeController*)c))
                    if (q->targetColor == TC_SELF_ILLUM) add(g, owners, q, 6, "SELF_ILLUM", nullptr);
            }
        }
        for (NiTimeControllerRef c = g->controller; c; c = c->nextController)
            if (NiUVController* u = dynamic_cast<NiUVController*>((NiTimeController*)c)) {
                static const int slot[4] = { 0, 1, 3, 4 };
                if (u->data) for (int i = 0; i < 4; ++i) {
                    ModelChannel m; const Clock k = clockOf(u);
                    m.start = k.start; m.stop = k.stop; m.freq = k.freq; m.phase = k.phase; m.cycle = k.cycle;
                    m.geom = g; m.what = slot[i]; m.old = true;
                    for (const auto& e : u->data->uvGroups[i].keys) m.keys.push_back({ e.time, e.data });
                    if (!m.keys.empty()) out.push_back(m);
                }
            }
    };
    if (root) walk((NiAVObject*)root, {});
    return out;
}

struct EffectModel {
    std::vector<Bone> bones;
    std::vector<Mesh> meshes;
    std::vector<System> systems;
    float length = 0;
    int longAxis = -1;                 /* of a missile's body: 0..2, -1 = none */
    int attaches = 0;                  /* "ATTACH:node:type" lines: effects that hang on it, played by themselves */

    struct Link { std::string node, type; NiInterpolatorRef ip; Clock clock; };
    std::vector<Link> links;           /* from the KF, while loading */
    std::vector<Link> gates;           /* same, of EffectArt::gate */
    std::map<NiAVObject*, int> boneOf;

    void lasts(const Clock& c) { if (c.span() > length) length = c.span(); }
    const Link* link(const std::string& node, const char* type) const
    {
        for (const Link& l : links) if (l.node == node && (l.type == type || l.type.empty())) return &l;
        return nullptr;
    }

    /* A controller's interpolator, or the clip's if the clip drives it. */
    NiInterpolator* driver(NiTimeController* c, const std::string& node, Clock& k) const
    {
        const Link* l = link(node, c->GetType().GetTypeName().c_str());
        if (l && l->ip) { k = l->clock; return l->ip; }
        NiSingleInterpController* s = dynamic_cast<NiSingleInterpController*>(c);
        return s ? (NiInterpolator*)s->interpolator : nullptr;
    }
    void floats(NiTimeController* c, const std::string& node, NiFloatData* old, Channel<float>& out)
    {
        Clock k = clockOf(c);
        if (NiFloatInterpolator* f = dynamic_cast<NiFloatInterpolator*>(driver(c, node, k))) {
            if (f->GetData()) out.keys = f->GetData()->GetKeys();
            if (out.keys.empty() && fine(f->GetFloatValue())) out.constant(f->GetFloatValue());
        } else if (old) out.keys = old->GetKeys();
        out.clock = k;
        if (out.on()) lasts(k);
    }

    void transform(Bone& b, NiInterpolator* ip, NiKeyframeData* old, const Clock& k)
    {
        NiKeyframeData* d = old;
        if (NiTransformInterpolator* t = dynamic_cast<NiTransformInterpolator*>(ip)) {
            if (t->GetData()) d = t->GetData();
            const Vector3 p = t->GetTranslation(); const Quaternion q = t->GetRotation();
            if (fine(p.x) && fine(p.y) && fine(p.z)) b.move.constant(p);
            if (fine(q.w) && fine(q.x) && fabsf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z - 1) < 0.2f) b.turn.constant(q);
        }
        if (d) {
            auto t = d->GetTranslateKeys(); if (!t.empty()) b.move.keys = t;
            auto r = d->GetQuatRotateKeys();
            if (r.empty()) {
                auto x = d->GetXRotateKeys(), y = d->GetYRotateKeys(), z = d->GetZRotateKeys();
                std::vector<float> at;
                for (auto* c : { &x, &y, &z }) for (auto& e : *c) at.push_back(e.time);
                std::sort(at.begin(), at.end());
                /* Straight lines between far keys would miss whole turns. */
                std::vector<float> all;
                for (size_t i = 0; i < at.size(); ++i) {
                    if (i && at[i] - at[i-1] < 1e-5f) continue;
                    if (i) for (int s = 1; s < 8; ++s) all.push_back(at[i-1] + (at[i] - at[i-1]) * s / 8.0f);
                    all.push_back(at[i]);
                }
                for (float s : all) {
                    const float a = x.empty() ? 0 : sample(x, s) * 0.5f, e = y.empty() ? 0 : sample(y, s) * 0.5f,
                                c = z.empty() ? 0 : sample(z, s) * 0.5f;
                    Key<Quaternion> q; q.time = s;
                    const float ca = cosf(a), sa = sinf(a), ce = cosf(e), se = sinf(e), cc = cosf(c), sc = sinf(c);
                    q.data.w = cc*ce*ca + sc*se*sa; q.data.x = cc*ce*sa - sc*se*ca;
                    q.data.y = cc*se*ca + sc*ce*sa; q.data.z = sc*ce*ca - cc*se*sa;
                    r.push_back(q);
                }
            }
            if (!r.empty()) b.turn.keys = r;
            auto s = d->GetScaleKeys(); if (!s.empty()) b.grow.keys = s;
        }
        b.move.clock = b.turn.clock = b.grow.clock = k;
        lasts(k);
    }

    typedef std::map<std::string, NiProperty*> Props;

    /* A texture by name, or one carried inside the NIF. */
    std::map<NiSourceTexture*, bgfx::TextureHandle> inside;
    bgfx::TextureHandle image(NiSourceTexture* s, const std::string& nif, const Effects::TextureFinder& find)
    {
        NiPixelData* d = dynamic_cast<NiPixelData*>((ATextureRenderData*)s->pixelData);
        if (s->useExternal || !d) return find(s->GetTextureFileName(), nif);
        auto it = inside.find(s);
        if (it != inside.end()) return it->second;
        return inside[s] = embeddedTexture(s, nif.c_str());
    }

    void paint(Paint& p, const Props& props, const std::string& node, const std::string& nif,
               const Effects::TextureFinder& find)
    {
        auto get = [&](const char* n) { auto it = props.find(n); return it == props.end() ? nullptr : it->second; };
        if (NiTexturingProperty* t = dynamic_cast<NiTexturingProperty*>(get("NiTexturingProperty"))) {
            if (t->HasTexture(BASE_MAP) && t->GetTexture(BASE_MAP).source)
                p.texture = image(t->GetTexture(BASE_MAP).source, nif, find);
            if (t->HasTexture(DARK_MAP) && t->GetTexture(DARK_MAP).source) {
                p.over = image(t->GetTexture(DARK_MAP).source, nif, find);
                p.overUv = (int)t->GetTexture(DARK_MAP).uvSet;
            }
            for (NiTimeControllerRef c = t->controller; c; c = c->nextController)
                if (NiTextureTransformController* x = dynamic_cast<NiTextureTransformController*>((NiTimeController*)c))
                    if ((int)x->operation >= 0 && (int)x->operation < 5 && (int)x->textureSlot <= 1)
                        floats(x, node, x->data, p.uv[(int)x->textureSlot][(int)x->operation]);
            for (NiTimeControllerRef c = t->controller; c; c = c->nextController)
                if (NiFlipController* f = dynamic_cast<NiFlipController*>((NiTimeController*)c)) {
                    if (f->textureSlot != BASE_MAP) continue;
                    for (auto& s : f->sources) if (s) p.film.push_back(image(s, nif, find));
                    floats(f, node, nullptr, p.frame);
                    p.perFrame = f->delta;
                }
        }
        if (NiMaterialProperty* m = dynamic_cast<NiMaterialProperty*>(get("NiMaterialProperty"))) {
            const Color3 d = m->GetDiffuseColor(), e = m->GetEmissiveColor();
            /* Unlit: what the art's own glow and a middling daylight would give. */
            p.colour = Color4(std::min(1.f, e.r + 0.9f*d.r), std::min(1.f, e.g + 0.9f*d.g), std::min(1.f, e.b + 0.9f*d.b),
                              m->GetTransparency());
            for (NiTimeControllerRef c = m->controller; c; c = c->nextController) {
                if (NiAlphaController* a = dynamic_cast<NiAlphaController*>((NiTimeController*)c)) floats(a, node, a->data, p.alpha);
                else if (NiMaterialColorController* q = dynamic_cast<NiMaterialColorController*>((NiTimeController*)c)) {
                    if (q->targetColor != TC_SELF_ILLUM && (q->targetColor != TC_DIFFUSE || p.tint.on())) continue;
                    Clock k = clockOf(q);
                    if (NiPoint3Interpolator* ip = dynamic_cast<NiPoint3Interpolator*>(driver(q, node, k))) {
                        if (ip->GetData()) p.tint.keys = ip->GetData()->GetKeys();
                    } else if (q->data) p.tint.keys = q->data->GetKeys();
                    p.tint.clock = k;
                    if (p.tint.on()) lasts(k);
                }
            }
        }
        if (NiAlphaProperty* a = dynamic_cast<NiAlphaProperty*>(get("NiAlphaProperty"))) {
            const unsigned short f = a->GetFlags();
            p.blend = f & 1;
            p.src = (f >> 1) & 15; p.dst = (f >> 5) & 15;
            if (f & 0x200) p.alphaRef = std::max(0.02f, a->GetTestThreshold() / 255.0f);
        }
        p.writeZ = !p.blend;
        if (NiZBufferProperty* z = dynamic_cast<NiZBufferProperty*>(get("NiZBufferProperty"))) p.zTest = (z->GetFlags() & 1) != 0;
    }

    void geometry(NiAVObject* o, int bone, const Props& props, const std::string& nif, const Effects::TextureFinder& find)
    {
        NiTriBasedGeom* g = dynamic_cast<NiTriBasedGeom*>(o);
        if (!g) return;
        NiTriBasedGeomData* d = dynamic_cast<NiTriBasedGeomData*>((NiGeometryData*)g->GetData());
        if (!d || d->GetVertices().empty()) return;
        std::string low = g->GetName();
        for (char& c : low) c = (char)tolower((unsigned char)c);
        if (low.find("shadow") != std::string::npos && !shadows) return;
        Mesh m;
        m.bone = bone;
        for (int b = bone; b >= 0; b = bones[(size_t)b].parent) m.turned |= bones[(size_t)b].billboard >= 0;
        paint(m.paint, props, g->GetName(), nif, find);
        m.pos = d->GetVertices();
        if (d->GetUVSetCount() > 0) {
            m.uv = d->GetUVSet(0);
            m.uv2 = d->GetUVSet(std::max(0, std::min(m.paint.overUv, d->GetUVSetCount() - 1)));
        }
        auto vc = props.find("NiVertexColorProperty");
        const bool ignore = vc != props.end() && ((NiVertexColorProperty*)vc->second)->GetVertexMode() == 0;
        if (!ignore) m.col = d->GetColors();
        if (vc != props.end() && ((NiVertexColorProperty*)vc->second)->GetVertexMode() == 2 && !m.col.empty()) {
            m.paint.vertexLit = true;
            auto mp = props.find("NiMaterialProperty");
            if (mp != props.end()) m.paint.glow = ((NiMaterialProperty*)mp->second)->GetEmissiveColor();
        }
        for (const Triangle& t : d->GetTriangles()) { m.idx.push_back(t.v1); m.idx.push_back(t.v2); m.idx.push_back(t.v3); }
        for (NiTimeControllerRef c = g->controller; c; c = c->nextController) {
            if (NiUVController* u = dynamic_cast<NiUVController*>((NiTimeController*)c)) {
                if (!u->data) continue;
                static const int slot[4] = { 0, 1, 3, 4 };
                for (int i = 0; i < 4; ++i) {
                    m.paint.uv[0][slot[i]].keys = u->data->uvGroups[i].keys;
                    m.paint.uv[0][slot[i]].clock = clockOf(u);
                }
                m.paint.uvOld = true;
                lasts(clockOf(u));
            } else if (NiGeomMorpherController* q = dynamic_cast<NiGeomMorpherController*>((NiTimeController*)c)) {
                if (!q->data || q->data->GetVertexCount() != (int)m.pos.size()) continue;
                const int n = q->data->GetMorphCount();
                const std::vector<Vector3> base = n ? q->data->GetMorphVerts(0) : std::vector<Vector3>();
                for (int i = 1; i < n; ++i) {
                    Mesh::Morph mo;
                    mo.add = q->data->GetMorphVerts(i);
                    if (!q->data->relativeTargets) for (size_t v = 0; v < mo.add.size() && v < base.size(); ++v) mo.add[v] = mo.add[v] - base[v];
                    NiInterpolator* ip = i < (int)q->interpolators.size() ? (NiInterpolator*)q->interpolators[i]
                                       : i < (int)q->interpolatorWeights.size() ? (NiInterpolator*)q->interpolatorWeights[i].interpolator : nullptr;
                    if (NiFloatInterpolator* f = dynamic_cast<NiFloatInterpolator*>(ip)) {
                        if (f->GetData()) mo.weight.keys = f->GetData()->GetKeys();
                    } else if (!ip) mo.weight.keys = q->data->GetMorphKeys(i);
                    mo.weight.clock = clockOf(q);
                    if (mo.weight.on() && mo.add.size() == m.pos.size()) { m.morphs.push_back(mo); lasts(mo.weight.clock); }
                }
            }
        }
        if (own && particlesOnly) return;
        if (own) {
            /* The unit's own renderer shows all but its glows and the surfaces the
             * art animates by itself: the same test there leaves them to us. */
            if (!NifModel::playedApart(g)) return;
            if (!bgfx::isValid(m.paint.shown(0)) && !bgfx::isValid(m.paint.over)) return;
        }
        meshes.push_back(std::move(m));
    }
    bool own = false, particlesOnly = false, shadows = false;
    std::vector<std::string> anchors;
    /* The nodes nearest above everything shown whose place the unit's skeleton
     * can tell: named, the only one of that name, and not turned to the camera. */
    void findAnchors()
    {
        std::map<std::string, int> names;
        for (const Bone& b : bones) if (b.node) ++names[b.name];
        auto want = [&](int i) {
            int best = -1;
            for (int b = i; b >= 0; b = bones[(size_t)b].parent) {
                const Bone& q = bones[(size_t)b];
                if (q.billboard >= 0) best = -1;                 /* below one: look above it */
                else if (best < 0 && q.node && !q.name.empty() && names[q.name] == 1) best = b;
            }
            if (best < 0 || bones[(size_t)best].anchor >= 0) return;
            bones[(size_t)best].anchor = (int)anchors.size();
            anchors.push_back(bones[(size_t)best].name);
        };
        for (const Mesh& m : meshes) want(m.bone);
        for (const System& s : systems) { want(s.bone); want(s.emitter); for (const auto& f : s.forces) want(f.bone); }
    }

    int boneFor(NiAVObject* o, int otherwise) const
    {
        auto it = boneOf.find(o);
        return it == boneOf.end() ? otherwise : it->second;
    }

    void particles(NiAVObject* o, int bone, const Props& props, const std::string& nif, const Effects::TextureFinder& find)
    {
        NiParticles* ps = dynamic_cast<NiParticles*>(o);
        if (!ps) return;
        System s;
        s.bone = s.emitter = bone;
        bool found = false;
        const size_t room = ps->GetData() ? ps->GetData()->GetVertices().size() : 0;
        if (NiParticlesData* d = dynamic_cast<NiParticlesData*>((NiGeometryData*)ps->GetData()))
            s.most = std::max<size_t>(room, d->numParticles);
        if (NiParticleSystem* p = dynamic_cast<NiParticleSystem*>(ps)) {
            s.world = p->worldSpace;
            for (auto& ref : p->modifiers) {
                NiPSysModifier* m = ref;
                if (!m) continue;
                if (NiPSysEmitter* e = dynamic_cast<NiPSysEmitter*>(m)) {
                    found = true;
                    s.speed = e->speed; s.speedVar = e->speedVariation;
                    s.dec = e->declination; s.decVar = e->declinationVariation;
                    s.pan = e->planarAngle; s.panVar = e->planarAngleVariation;
                    s.colour = e->initialColor; s.radius = e->initialRadius; s.radiusVar = e->radiusVariation;
                    s.life = e->lifeSpan; s.lifeVar = e->lifeSpanVariation;
                    if (NiPSysVolumeEmitter* v = dynamic_cast<NiPSysVolumeEmitter*>(e)) s.emitter = boneFor((NiAVObject*)(NiNode*)v->emitterObject, bone);
                    if (NiPSysBoxEmitter* b = dynamic_cast<NiPSysBoxEmitter*>(e)) { s.shape = System::Box; s.size = Vector3(b->width, b->height, b->depth); }
                    else if (NiPSysCylinderEmitter* c = dynamic_cast<NiPSysCylinderEmitter*>(e)) { s.shape = System::Cylinder; s.size = Vector3(c->radius, c->height, 0); }
                    else if (NiPSysSphereEmitter* b = dynamic_cast<NiPSysSphereEmitter*>(e)) { s.shape = System::Sphere; s.size = Vector3(b->radius, 0, 0); }
                } else if (NiPSysGrowFadeModifier* g = dynamic_cast<NiPSysGrowFadeModifier*>(m)) { s.grow = g->growTime; s.fade = g->fadeTime; }
                else if (NiPSysColorModifier* c = dynamic_cast<NiPSysColorModifier*>(m)) { if (c->data) s.colours = c->data->GetKeys(); }
                else if (NiPSysGravityModifier* g = dynamic_cast<NiPSysGravityModifier*>(m))
                    s.forces.push_back({ boneFor((NiAVObject*)(NiNode*)g->gravityObject, bone), g->forceType == FORCE_SPHERICAL, g->gravityAxis, g->strength * 1.6f });
                else if (NiPSysRotationModifier* r = dynamic_cast<NiPSysRotationModifier*>(m)) {
                    s.spin = r->initialRotationSpeed; s.spinVar = r->initialRotationSpeedVariation;
                    s.angle = r->initialRotationAngle; s.angleVar = r->initialRotationAngleVariation; s.spinSign = r->randomRotSpeedSign;
                } else if (NiPSysDragModifier* d = dynamic_cast<NiPSysDragModifier*>(m)) s.drag = d->percentage;
            }
            for (NiTimeControllerRef c = p->controller; c; c = c->nextController)
                if (NiPSysEmitterCtlr* e = dynamic_cast<NiPSysEmitterCtlr*>((NiTimeController*)c)) {
                    floats(e, ps->GetName(), nullptr, s.rate);
                    if (NiBoolInterpolator* b = dynamic_cast<NiBoolInterpolator*>((NiInterpolator*)e->visibilityInterpolator)) {
                        if (b->GetData()) s.emits.keys = b->GetData()->GetKeys();
                        s.emits.clock = clockOf(e);
                    }
                    if (e->data && !s.rate.on()) { s.rate.keys = e->data->floatKeys_.keys; s.rate.clock = clockOf(e); lasts(s.rate.clock); }
                    for (const Link& l : gates) {
                        if (l.node != ps->GetName() || l.type != "NiPSysEmitterCtlr") continue;
                        if (NiBoolInterpolator* b = dynamic_cast<NiBoolInterpolator*>((NiInterpolator*)l.ip)) {
                            std::vector<Key<unsigned char>> keys;
                            if (b->GetData()) keys = b->GetData()->GetKeys();
                            if (keys.empty()) { Key<unsigned char> one; one.time = 0; one.data = b->GetBoolValue() ? 1 : 0; keys.push_back(one); }
                            s.emits.keys = keys; s.emits.clock = l.clock;
                        } else if (NiFloatInterpolator* f = dynamic_cast<NiFloatInterpolator*>((NiInterpolator*)l.ip)) {
                            if (f->GetData() && !f->GetData()->GetKeys().empty()) s.rate.keys = f->GetData()->GetKeys();
                            else if (fine(f->GetFloatValue())) s.rate.constant(f->GetFloatValue());
                            else continue;
                            s.rate.clock = l.clock;
                        }
                    }
                }
        } else {
            /* The generation before: everything in one controller. */
            for (NiTimeControllerRef c = ps->controller; c; c = c->nextController) {
                NiParticleSystemController* e = dynamic_cast<NiParticleSystemController*>((NiTimeController*)c);
                if (!e) continue;
                found = true;
                s.speed = e->speed; s.speedVar = 2 * e->speedRandom;
                s.dec = e->verticalDirection; s.decVar = 2 * e->verticalAngle;
                s.pan = e->horizontalDirection; s.panVar = 2 * e->horizontalAngle;
                s.radius = e->size; s.life = e->lifetime; s.lifeVar = 2 * e->lifetimeRandom;
                s.shape = System::Box; s.size = e->startRandom;
                s.emitter = boneFor(dynamic_cast<NiAVObject*>((NiObject*)e->emitter), bone);
                s.from = e->emitStartTime; s.to = e->emitStopTime;
                float rate = e->emitRate;
                if (!(rate > 0)) rate = (float)s.most / std::max(0.1f, s.life);
                s.rate.constant(rate); s.rate.clock = clockOf(e);
                lasts(s.rate.clock);
                for (NiParticleModifierRef m = e->particleExtra; m; m = m->nextModifier) {
                    NiParticleModifier* x = m;
                    if (NiParticleGrowFade* g = dynamic_cast<NiParticleGrowFade*>(x)) { s.grow = g->grow; s.fade = g->fade; }
                    else if (NiParticleColorModifier* q = dynamic_cast<NiParticleColorModifier*>(x)) { if (q->colorData) s.colours = q->colorData->GetKeys(); }
                    else if (NiParticleRotation* r = dynamic_cast<NiParticleRotation*>(x)) { s.spin = r->rotationSpeed_; s.angleVar = 2 * kPi; }
                    else if (NiGravity* g = dynamic_cast<NiGravity*>(x)) s.forces.push_back({ bone, g->type == FIELD_POINT, g->direction, g->force });
                }
            }
        }
        if (!found || s.life <= 0) return;
        {
            auto whole = [&](int b) { float k = 1.0f; for (; b >= 0; b = bones[(size_t)b].parent) k *= bones[(size_t)b].scale; return k; };
            const float mine = whole(s.bone), its = whole(s.emitter);
            if (mine > 1e-6f && its > 1e-6f) s.sized = mine / its;
        }
        paint(s.paint, props, ps->GetName(), nif, find);
        s.paint.blend = true; s.paint.writeZ = false;
        s.most = std::max<size_t>(4, std::min(s.most, kMostParticles));
        if (!s.rate.on()) s.rate.constant((float)s.most / s.life);
        systems.push_back(std::move(s));
    }

    void walk(NiAVObject* o, int parent, Props props, std::vector<std::pair<NiAVObject*, Props>>& leaves)
    {
        if (!o) return;
        if (o->GetFlags() & 1) { if (!o->controller && !link(o->GetName(), "NiVisController")) return; }
        Bone b;
        b.parent = parent; b.name = o->GetName(); b.node = dynamic_cast<NiNode*>(o) != nullptr;
        b.pos = o->GetLocalTranslation(); b.rot = o->GetLocalRotation(); b.scale = o->GetLocalScale();
        if (NiBillboardNode* n = dynamic_cast<NiBillboardNode*>(o)) b.billboard = (int)n->billboardMode;
        for (NiTimeControllerRef c = o->controller; c; c = c->nextController) {
            NiTimeController* t = c;
            Clock k = clockOf(t);
            if (NiKeyframeController* q = dynamic_cast<NiKeyframeController*>(t)) transform(b, driver(q, b.name, k), q->data, k);
            else if (NiVisController* v = dynamic_cast<NiVisController*>(t)) {
                if (NiBoolInterpolator* ip = dynamic_cast<NiBoolInterpolator*>(driver(v, b.name, k))) {
                    if (ip->GetData()) b.seen.keys = ip->GetData()->GetKeys();
                } else if (v->data) b.seen.keys = v->data->GetKeys();
                b.seen.clock = k; lasts(k);
            } else if (NiPathController* p = dynamic_cast<NiPathController*>(t)) {
                if (p->posData && p->floatData) {
                    b.path.keys = p->posData->GetKeys(); b.along.keys = p->floatData->GetKeys();
                    b.along.clock = k; lasts(k);
                }
            }
        }
        if (!b.move.on() && !b.turn.on())
            if (const Link* l = link(b.name, "NiTransformController")) transform(b, l->ip, nullptr, l->clock);
        for (NiPropertyRef p : o->GetProperties()) if (p) props[p->GetType().GetTypeName()] = p;
        const int me = (int)bones.size();
        boneOf[o] = me;
        bones.push_back(std::move(b));
        if (NiNode* n = dynamic_cast<NiNode*>(o)) { for (NiAVObjectRef c : n->GetChildren()) walk(c, me, props, leaves); }
        else leaves.push_back(std::make_pair(o, props));
    }

    bool load(const EffectArt& a, const Effects::TextureFinder& find)
    {
        std::vector<NiObjectRef> all = ReadNifList(a.nif);
        const NifRelease release(all);
        if (all.empty()) return false;
        own = a.own; particlesOnly = a.particles; shadows = a.shadows;
        const std::string& clip = a.kf.empty() ? a.gate : a.kf;
        if (!clip.empty()) try {
            if (NiControllerSequenceRef q = DynamicCast<NiControllerSequence>(ReadNifTree(clip))) {
                NiStringPaletteRef pal = q->GetStringPalette();
                auto word = [&](const std::string& s, unsigned at) {
                    return s.empty() && pal && at != (unsigned)-1 ? pal->GetSubStr((short)at) : s; };
                for (const ControllerLink& l : q->GetControllerData()) {
                    Link k;
                    k.node = word(l.nodeName, l.nodeNameOffset); k.type = word(l.controllerType, l.controllerTypeOffset);
                    k.ip = l.interpolator;
                    k.clock.start = q->GetStartTime(); k.clock.stop = q->GetStopTime(); k.clock.cycle = q->GetCycleType();
                    (a.kf.empty() ? gates : links).push_back(k);
                }
            }
        } catch (const std::exception& e) { fprintf(stderr, "[fx] %s: %s\n", clip.c_str(), e.what()); }
        NiAVObject* root = nullptr;
        for (auto& o : all) if (NiAVObject* v = dynamic_cast<NiAVObject*>((NiObject*)o)) if (!v->GetParent()) { root = v; break; }
        for (auto& o : all)
            if (NiStringExtraData* x = dynamic_cast<NiStringExtraData*>((NiObject*)o)) {
                const std::string text = x->GetData();
                for (size_t at = text.find("ATTACH:"); at != std::string::npos; at = text.find("ATTACH:", at + 7)) ++attaches;
            }
        if (!root) return false;
        std::vector<std::pair<NiAVObject*, Props>> leaves;
        walk(root, -1, Props(), leaves);
        for (auto& l : leaves) {
            geometry(l.first, boneFor(l.first, 0), l.second, a.nif, find);
            particles(l.first, boneFor(l.first, 0), l.second, a.nif, find);
        }
        if (a.missile && !meshes.empty()) {
            /* Shafts fly along their length. */
            std::vector<Matrix44> w; pose(0, Matrix44::IDENTITY, Matrix33(), w);
            Vector3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            for (const Mesh& m : meshes) for (const Vector3& v : m.pos) {
                const Vector3 p = placed(w[(size_t)m.bone], v);
                lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
                hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
            }
            const float d[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z };
            const int i = d[0] > d[1] ? (d[0] > d[2] ? 0 : 2) : (d[1] > d[2] ? 1 : 2);
            if (d[i] > 1.6f * d[(i+1) % 3] && d[i] > 1.6f * d[(i+2) % 3]) longAxis = i;
        }
        if (own) findAnchors();
        if (length <= 0) length = 1.0f;
        length = std::min(length, kLongest);
        links.clear(); boneOf.clear(); inside.clear();
        return !meshes.empty() || !systems.empty();
    }

    /* World matrices of all bones. `face` holds the axes of something that faces
     * the camera: right, up, towards it. */
    void pose(float t, const Matrix44& root, const Matrix33& face, std::vector<Matrix44>& out,
              const std::vector<Matrix44>* placedNodes = nullptr) const
    {
        out.resize(bones.size());
        for (size_t i = 0; i < bones.size(); ++i) {
            const Bone& b = bones[i];
            if (placedNodes && b.anchor >= 0) { out[i] = (*placedNodes)[(size_t)b.anchor]; continue; }
            Vector3 p = b.move.on() ? b.move.at(t) : b.pos;
            if (!b.path.keys.empty() && b.along.on()) {
                const float u = b.along.at(t), last = b.path.keys.back().time;
                p = sample(b.path.keys, u * (last > 0 ? last : 1));
            }
            const Matrix33 r = b.turn.on() ? b.turn.at(t).AsMatrix() : b.rot;
            const float s = b.grow.on() ? b.grow.at(t) : b.scale;
            const Matrix44 local(p, r, s);
            const Matrix44& up = b.parent < 0 ? root : out[(size_t)b.parent];
            Matrix44 w = local * up;
            if (b.billboard >= 0) {
                const float k = scaleOf(w);
                if (b.billboard == ROTATE_ABOUT_UP || b.billboard == ROTATE_ABOUT_UP2) {
                    /* Upright, its face turned to the camera (looking north: right is east). */
                    float rx = face[0][0], ry = face[0][1];
                    const float rl = sqrtf(rx * rx + ry * ry);
                    if (rl > 1e-4f) { rx /= rl; ry /= rl; } else { rx = 1.0f; ry = 0.0f; }
                    const float m[3][3] = { {rx,ry,0}, {0,0,1}, {ry,-rx,0} };
                    for (int a = 0; a < 3; ++a) for (int c = 0; c < 3; ++c) w[a][c] = m[a][c] * k;
                } else for (int a = 0; a < 3; ++a) for (int c = 0; c < 3; ++c) w[a][c] = face[a][c] * k;
            }
            out[i] = w;
        }
    }
    bool visible(int bone, float t) const
    {
        for (int b = bone; b >= 0; b = bones[(size_t)b].parent) if (!bones[(size_t)b].seen.on(t)) return false;
        return true;
    }
};

/* ---- Playing. ---- */

struct Effects::Live {
    const EffectModel* model = nullptr;
    const EffectArt* art = nullptr;
    std::string key;
    Matrix44 root;
    float t = 0, over = 0;             /* over: when it stops making anything new */
    struct P { Vector3 p, v; float age, life, radius, angle, spin; };
    struct Run { std::vector<P> p; float due = 0; };
    std::vector<Run> runs;
    std::vector<Matrix44> bones;
    bool held = false, seen = false, fresh = false;
    float light = 1.0f;                /* held ones: dimmed where the player does not see the plot now */
    bool lean = false;                 /* this frame: without its large shapes, see draw() */
    float depth = 0;
    unsigned layer = kDrawStanding;    /* where its see-through shapes come among the map's: map_layers.h */
    bool ofLayer = false;              /* a value of a mod's map layer, standing or overhead: after the models' see-through parts */
    std::vector<Matrix44> nodes;       /* of a unit's own model */
    const std::vector<Matrix44>* placedNodes() const { return model->own ? &nodes : nullptr; }
    /* missiles */
    bool flies = false, landed = false;
    Vector3 from, to; float flight = 0, arc = 0; float sign = 1, scale = 1;
};

namespace {
Matrix44 matrixOf(const EffectPlace& at, float scale)
{
    Matrix44 m;
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) m[r][c] = at.axis[r][c] * scale;
    m[3][0] = at.x * kPlot; m[3][1] = at.z * kPlot; m[3][2] = at.y * kPlot;
    for (int r = 0; r < 3; ++r) m[r][3] = 0;
    m[3][3] = 1;
    return m;
}
}

Effects::Effects() {}
Effects::~Effects() {}

float Effects::random()
{
    mSeed = mSeed * 1664525u + 1013904223u;
    return (float)(mSeed >> 8) / 16777216.0f;
}

EffectModel* Effects::model(const EffectArt& a)
{
    const std::string name = (a.particles ? a.nif + "#particles" : a.own ? a.nif + "#own" : a.nif) + (a.gate.empty() ? "" : "#" + a.gate)
                           + (a.shadows ? "#shadows" : "");
    auto it = mModels.find(name);
    if (it != mModels.end()) return it->second.get();
    std::unique_ptr<EffectModel> m(new EffectModel);
    bool ok = false;
    std::string why;
    try { ok = m->load(a, mTexture); } catch (const std::exception& e) { why = e.what(); }
    /* A file that only carries others ("ATTACH:" lines, a village's camp fire) has
     * nothing of its own to play and has not failed: those are played by themselves. */
    const bool carrier = !ok && why.empty() && m->attaches > 0;
    if (carrier) { if (!a.own) fprintf(stderr, "[fx] %s: nothing of its own to play, carries %d attached effect%s\n", a.nif.c_str(), m->attaches, m->attaches == 1 ? "" : "s"); }
    else if (!a.own || ok || !why.empty()) fprintf(stderr, "[fx] %s: %s%s, %zu meshes, %zu particle systems, %.2f s\n", a.nif.c_str(), ok ? "loaded" : "FAILED",
            why.c_str(), m->meshes.size(), m->systems.size(), m->length);
    /* CV4_FX_AUDIT=1: what each shape of a loaded effect is drawn with. */
    static const bool audit = getenv("CV4_FX_AUDIT") != nullptr;
    if (audit && ok) for (const Mesh& q : m->meshes)
        fprintf(stderr, "[fx-audit]   %zu verts, %zu colours, blend %d (%d>%d), ref %.3f, colour %.2f %.2f %.2f %.2f, texture %d, over %d, vertex-lit %d, alpha keys %d\n",
                q.pos.size(), q.col.size(), (int)q.paint.blend, q.paint.src, q.paint.dst, q.paint.alphaRef,
                q.paint.colour.r, q.paint.colour.g, q.paint.colour.b, q.paint.colour.a,
                (int)bgfx::isValid(q.paint.texture), (int)bgfx::isValid(q.paint.over), (int)q.paint.vertexLit, (int)q.paint.alpha.on());
    if (!ok) m.reset();
    return (mModels[name] = std::move(m)).get();
}

Effects::Live* Effects::start(const std::string& type, const EffectPlace& at)
{
    const EffectArt* a = mArt ? mArt(type) : nullptr;
    if (!a || a->nif.empty()) {
        if (!mUnknown[type]) { mUnknown[type] = true; fprintf(stderr, "[fx] '%s' is not in the mod's effect table\n", type.c_str()); }
        return nullptr;
    }
    if (mLive.size() - mHeld.size() >= kMostLive) return nullptr;
    EffectModel* m = model(*a);
    if (!m) return nullptr;
    std::unique_ptr<Live> l(new Live);
    l->model = m; l->art = a;
    l->root = matrixOf(at, a->scale);
    l->over = m->length;
    l->runs.resize(m->systems.size());
    mLive.push_back(std::move(l));
    return mLive.back().get();
}

bool Effects::play(const std::string& type, const EffectPlace& at, const std::string& key)
{
    Live* l = start(type, at);
    if (l) l->key = key;
    return l != nullptr;
}

bool Effects::shoot(const std::string& type, const EffectPlace& from, float x, float y, float z)
{
    Live* l = start(type, from);
    if (!l) return false;
    if (!l->art->missile || l->art->speed <= 0) return true;
    l->from = Vector3(from.x * kPlot, from.z * kPlot, from.y * kPlot);
    l->to = Vector3(x * kPlot, z * kPlot, y * kPlot);
    const Vector3 d = l->to - l->from;
    const float dist = length(d);
    if (dist < 1.0f) return true;
    l->flies = true;
    l->flight = dist / l->art->speed;
    /* How the EXE reads fArcValue is unknown. A quarter of the way up at 4 is a
     * throw at 45 degrees, which suits the catapults and grenades that use it. */
    l->arc = dist * l->art->arc / 16.0f;
    l->over = l->flight;
    l->scale = scaleOf(l->root);
    if (l->model->longAxis >= 0) {
        const int i = l->model->longAxis;
        const float dot = (l->root[i][0]*d.x + l->root[i][1]*d.y + l->root[i][2]*d.z) / (dist * std::max(1e-6f, l->scale));
        l->sign = dot < -0.3f ? -1.0f : 1.0f;
    }
    return true;
}

const std::vector<std::string>* Effects::nodesOf(const EffectArt& a)
{
    const EffectModel* m = model(a);
    return m ? &m->anchors : nullptr;
}

void Effects::hold(const std::string& key, const EffectArt& a, const EffectPlace& at, const std::vector<const EffectPlace*>* nodes, float light)
{
    auto it = mHeld.find(key);
    Live* l = it == mHeld.end() ? nullptr : it->second;
    if (!l) {
        EffectModel* m = model(a);
        if (!m) return;
        if (mHeld.size() >= kMostHeld) { ++mRefusing; return; }
        std::unique_ptr<Live> n(new Live);
        l = n.get();
        l->model = m; l->art = &a; l->over = 1e9f; l->held = l->fresh = true;
        l->runs.resize(m->systems.size());
        mLive.push_back(std::move(n));
        mHeld[key] = l;
    }
    l->seen = true;
    l->light = light;
    l->layer = at.layer ? at.layer : (unsigned)kDrawStanding;
    l->ofLayer = at.layer >= kDrawStanding;
    l->root = matrixOf(at, a.own ? 1.0f : a.scale);
    if (nodes) {
        l->nodes.resize(l->model->anchors.size(), l->root);
        for (size_t i = 0; i < l->nodes.size() && i < nodes->size(); ++i)
            l->nodes[i] = (*nodes)[i] ? matrixOf(*(*nodes)[i], 1.0f) : l->root;
    }
}

bool Effects::carried(const std::string& key) const
{
    for (const auto& l : mLive) if (l->key == key) return true;
    return false;
}

void Effects::follow(const std::string& key, const EffectPlace& at)
{
    for (auto& l : mLive) if (l->key == key) l->root = matrixOf(at, l->art->scale);
}

void Effects::update(float dt)
{
    dt = std::min(dt, 0.1f);
    if (mRefusing && !mRefused) fprintf(stderr, "[fx] more effects to hold than the %zu there is room for: %zu left out\n", kMostHeld, mRefusing);
    mRefused = mRefusing; mRefusing = 0;
    std::vector<std::pair<std::string, EffectPlace>> hits;
    for (auto it = mHeld.begin(); it != mHeld.end(); ) {
        if (it->second->seen) { it->second->seen = false; ++it; continue; }
        it->second->over = it->second->t; it->second->held = false;
        it = mHeld.erase(it);
    }
    for (auto& ptr : mLive) {
        Live& l = *ptr;
        const float rate = l.flies ? 1.0f : l.art->rate > 0 ? l.art->rate : 1.0f;
        /* A new one that stays has been burning for a while already. */
        for (int pass = l.fresh && !l.art->still ? 16 : 1; pass > 0; --pass) {
        const float d = l.art->still ? 0.0f : pass > 1 ? 0.1f : dt * rate;
        l.fresh = false;
        l.t += d;
        if (l.flies && !l.landed) {
            const float u = std::min(1.0f, l.t / l.flight);
            const Vector3 way = l.to - l.from;
            Vector3 p = l.from + way * u;
            p.z += 4 * l.arc * u * (1 - u);
            Vector3 dir = way; dir.z += 4 * l.arc * (1 - 2 * u);
            const float n = std::max(1e-3f, length(dir));
            dir = dir * (1 / n);
            if (l.model->longAxis >= 0) {
                const Vector3 a = dir * l.sign;
                Vector3 side(a.y, -a.x, 0);
                const float sl = length(side);
                side = sl > 1e-4f ? side * (1 / sl) : Vector3(1, 0, 0);
                const Vector3 up(side.y*a.z - side.z*a.y, side.z*a.x - side.x*a.z, side.x*a.y - side.y*a.x);
                const int i = l.model->longAxis;
                const Vector3 ax[3] = { a, up, side };       /* any right-handed set will do */
                for (int k = 0; k < 3; ++k) {
                    const Vector3& q = ax[k]; const int r = (i + k) % 3;
                    l.root[r][0] = q.x * l.scale; l.root[r][1] = q.y * l.scale; l.root[r][2] = q.z * l.scale;
                }
            }
            l.root[3][0] = p.x; l.root[3][1] = p.y; l.root[3][2] = p.z;
            if (u >= 1.0f) {
                l.landed = true;
                if (!l.art->impact.empty()) {
                    EffectPlace at; at.x = l.to.x / kPlot; at.y = l.to.z / kPlot; at.z = l.to.y / kPlot;
                    hits.push_back(std::make_pair(l.art->impact, at));
                }
            }
        }
        /* Which way the particles' own quads face does not matter here. */
        l.model->pose(l.t, l.root, Matrix33(), l.bones, l.placedNodes());
        for (size_t i = 0; i < l.runs.size(); ++i) {
            const System& s = l.model->systems[i];
            Live::Run& run = l.runs[i];
            const Matrix44& home = l.bones[(size_t)s.bone];
            Matrix44 em = l.bones[(size_t)s.emitter];
            float k = scaleOf(em);
            if (!s.world) { em = em * home.Inverse(); k = scaleOf(em); }
            k *= s.sized;
            const float kv = s.sized;                              /* em's axes carry its own scale */
            const float ct = s.rate.clock.at(l.t);
            const bool making = l.t < l.over && (l.held || s.rate.clock.running(l.t)) && s.emits.on(l.t) && ct >= s.from && ct <= s.to
                             && l.model->visible(s.bone, l.t);
            if (making) run.due += std::max(0.0f, s.rate.at(l.t)) * d;
            for (; run.due >= 1.0f; run.due -= 1.0f) {
                if (run.p.size() >= s.most) { run.due = 0; break; }
                Vector3 at(0, 0, 0);
                if (s.shape == System::Box) at = Vector3(s.size.x * spread(), s.size.y * spread(), s.size.z * spread());
                else if (s.shape != System::Point) {
                    const float a = 2 * kPi * random(), r = s.size.x * sqrtf(random());
                    at = Vector3(r * cosf(a), r * sinf(a), s.shape == System::Cylinder ? s.size.y * spread() : s.size.x * spread());
                }
                Live::P p;
                p.p = placed(em, at);
                p.v = turned(em, direction(s.dec + s.decVar * spread(), s.pan + s.panVar * spread()))
                    * ((s.speed + s.speedVar * spread()) * kv);
                p.age = d * random(); p.life = std::max(0.03f, s.life + s.lifeVar * spread());
                p.radius = std::max(0.0f, s.radius + s.radiusVar * spread()) * k;
                p.angle = s.angle + s.angleVar * spread();
                p.spin = s.spin + s.spinVar * spread();
                {   /* CV4_FX_AUDIT=1: how large each system's particles come out, once */
                    static const bool audit = getenv("CV4_FX_AUDIT") != nullptr;
                    static std::map<const System*, bool> told;
                    if (audit && !told[&s]) {
                        told[&s] = true;
                        fprintf(stderr, "[fx-audit] %s system %zu: emitter scale %.3f x %.2f, radius %.2f -> %.1f, speed %.1f -> %.1f\n",
                                l.art->nif.c_str(), i, scaleOf(l.bones[(size_t)s.emitter]), s.sized, s.radius, p.radius, s.speed, length(p.v));
                    }
                }
                if (s.spinSign && random() < 0.5f) p.spin = -p.spin;
                run.p.push_back(p);
            }
            for (Live::P& p : run.p) {
                p.age += d;
                for (const System::Force& f : s.forces) {
                    const Matrix44 fm = s.world ? l.bones[(size_t)f.bone] : l.bones[(size_t)f.bone] * home.Inverse();
                    Vector3 a;
                    if (f.point) {
                        a = Vector3(fm[3][0], fm[3][1], fm[3][2]) - p.p;
                        const float n = length(a); a = n > 1e-3f ? a * (k * f.strength / n) : Vector3(0, 0, 0);
                    } else a = turned(fm, f.axis) * (f.strength * s.sized);
                    p.v = p.v + a * d;
                }
                if (s.drag > 0) p.v = p.v * std::max(0.0f, 1 - s.drag * d);
                p.p = p.p + p.v * d;
                p.angle += p.spin * d;
            }
            run.p.erase(std::remove_if(run.p.begin(), run.p.end(), [](const Live::P& p) { return p.age >= p.life; }), run.p.end());
        }
        }
    }
    mLive.erase(std::remove_if(mLive.begin(), mLive.end(), [](const std::unique_ptr<Live>& l) {
        if (l->t < l->over) return false;
        for (const auto& r : l->runs) if (!r.p.empty()) return l->t > l->over + kLongest;
        return true; }), mLive.end());
    for (auto& h : hits) play(h.first, h.second);
}

void Effects::draw(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler, const float* view)
{
    mParticles = 0; mVertices = 0;
    if (mLive.empty()) return;
    static const bool audit = getenv("CV4_FX_AUDIT") != nullptr;
    const auto began = std::chrono::steady_clock::now();
    if (!bgfx::isValid(mWhite)) {
        const uint32_t w = 0xffffffffu;
        mWhite = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(&w, 4));
    }
    /* The view matrix's columns are the camera's axes; swap y and z for the art. */
    const Vector3 right(view[0], view[8], view[4]), up(view[1], view[9], view[5]), away(view[2], view[10], view[6]);
    Matrix33 face;
    const Vector3 rows[3] = { right, up, away * -1.0f };
    for (int r = 0; r < 3; ++r) { face[r][0] = rows[r].x; face[r][1] = rows[r].y; face[r][2] = rows[r].z; }

    std::vector<GV> v; std::vector<uint32_t> ix;
    unsigned layer = kDrawStanding;               /* of the effect being drawn */
    bool ofLayer = false;
    auto put = [&](const Vector3& p, const Color4& c, float tu, float tv) {
        v.push_back({ p.x / kPlot, p.z / kPlot, p.y / kPlot, 0, 1, 0, packed(c), tu, tv }); };
    /* Each triangle into four, so that a shape laid on the land can follow it. */
    auto finer = [&]() {
        std::vector<uint32_t> out;
        out.reserve(ix.size() * 4);
        auto mid = [&](uint32_t a, uint32_t b) {
            const GV p = v[a], q = v[b];
            GV m = p;
            m.x = 0.5f * (p.x + q.x); m.y = 0.5f * (p.y + q.y); m.z = 0.5f * (p.z + q.z);
            m.nx = 0.5f * (p.nx + q.nx); m.ny = 0.5f * (p.ny + q.ny); m.u = 0.5f * (p.u + q.u); m.v = 0.5f * (p.v + q.v);
            m.abgr = 0;
            for (int s = 0; s < 32; s += 8) m.abgr |= ((((p.abgr >> s) & 255) + ((q.abgr >> s) & 255)) / 2) << s;
            v.push_back(m);
            return (uint32_t)v.size() - 1;
        };
        for (size_t i = 0; i + 2 < ix.size(); i += 3) {
            const uint32_t a = ix[i], b = ix[i + 1], c = ix[i + 2], ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            const uint32_t t[12] = { a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca };
            out.insert(out.end(), t, t + 12);
        }
        ix.swap(out);
    };
    auto flush = [&](const Paint& p, float t, bool drape = false, float base = 0.0f, bool upright = false) {
        /* The shader adds the ground under each vertex. Large flat shapes need
         * more points to follow it; a sheet that stands facing the camera does not. */
        if (drape) {
            if (!upright) for (int i = ix.size() <= 3 * 32 ? 3 : ix.size() <= 3 * 200 ? 1 : 0; i > 0; --i) finer();
            for (GV& g : v) g.y -= base;
        }
        mVertices += v.size();
        const uint32_t nv = (uint32_t)v.size(), ni = (uint32_t)ix.size();
        const bgfx::VertexLayout& nl = NifModel::vertexLayout();
        if (nv && ni && bgfx::getAvailTransientVertexBuffer(nv, nl) == nv && bgfx::getAvailTransientIndexBuffer(ni, true) == ni) {
            bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
            bgfx::allocTransientVertexBuffer(&tvb, nv, nl); bgfx::allocTransientIndexBuffer(&tib, ni, true);
            memcpy(tvb.data, v.data(), nv * sizeof(GV)); memcpy(tib.data, ix.data(), ni * 4);
            bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
            bgfx::setTexture(0, sampler, bgfx::isValid(p.shown(t)) ? p.shown(t) : mWhite);
            uint64_t st = BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA;
            /* A mod's map layer (map_layers.h). Its see-through shapes come after those of the
             * models (roads, leaves, glass): bgfx draws what carries a reference value later, as
             * NifModel's do, and among those by `layer`. In the overhead band a shape the art draws
             * without a depth test is drawn so: a mist's puffs lie over all that is on the plot. */
            if (ofLayer && p.blend && !NifModel::picture()) {
                st |= BGFX_STATE_ALPHA_REF(1);
                if (!p.zTest && layer >= kDrawOverhead) st &= ~BGFX_STATE_DEPTH_TEST_MASK;
            }
            const uint64_t from = blendFactor(p.src), to = blendFactor(p.dst);
            if (p.blend && !NifModel::picture()) st |= BGFX_STATE_BLEND_FUNC(from, to);
            else if (p.blend) st |= BGFX_STATE_WRITE_A | (to == BGFX_STATE_BLEND_INV_SRC_ALPHA
                ? BGFX_STATE_BLEND_FUNC_SEPARATE(from, to, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA)
                : BGFX_STATE_BLEND_FUNC_SEPARATE(from, to, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE));
            if (p.writeZ) st |= BGFX_STATE_WRITE_Z;
            bgfx::setState(st);
            NifModel::Ground g; g.light = NifModel::LightNone; g.fog = false; g.pull = 0.03f; g.alphaRef = p.alphaRef; g.over = p.over;
            if (drape) { g.conform = true; g.pull = 0.05f; }
            NifModel::bindGround(g);
            bgfx::submit(NifModel::view(), prog, layer);
        } else if (nv && ni) ++mUndrawn;
        v.clear(); ix.clear();
    };
    auto shade = [](const Paint& p, float t) {
        Color4 c = p.colour;
        if (p.tint.on()) { const Vector3 q = p.tint.at(t); c.r = q.x; c.g = q.y; c.b = q.z; }
        if (p.alpha.on()) c.a = p.alpha.at(t);
        return c; };

    /* From the farthest to the nearest, as see-through things must be drawn. And
     * a whole land of haunted woods seen from far up is more than a frame has room
     * for (every dead tree is built anew each frame): then the farthest are drawn
     * without their large shapes, and keep their sheets and glows. */
    std::vector<Live*> order;
    order.reserve(mLive.size());
    for (auto& ptr : mLive) {
        Live& l = *ptr;
        l.depth = fabsf(l.root[3][0] / kPlot * view[2] + l.root[3][2] / kPlot * view[6] + l.root[3][1] / kPlot * view[10] + view[14]);
        order.push_back(&l);
    }
    std::stable_sort(order.begin(), order.end(), [](const Live* a, const Live* b) { return a->depth > b->depth; });
    size_t large = 0;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        size_t mine = 0;
        for (const Mesh& me : (*it)->model->meshes) if (me.pos.size() > kLargeShape) mine += me.pos.size();
        (*it)->lean = mine && large + mine > kMostLarge;
        if (!(*it)->lean) large += mine;
    }
    for (Live* lp : order) {
        Live& l = *lp;
        const EffectModel& m = *l.model;
        layer = l.layer; ofLayer = l.ofLayer;
        m.pose(l.t, l.root, face, l.bones, l.placedNodes());
        if (l.t <= l.over) for (const Mesh& me : m.meshes) {
            if (!m.visible(me.bone, l.t) || (l.lean && me.pos.size() > kLargeShape)) continue;
            const Color4 c = shade(me.paint, l.t);
            if (me.paint.blend && c.a < 0.004f) continue;
            const Matrix44& w = l.bones[(size_t)me.bone];
            std::vector<float> weights;
            for (const auto& mo : me.morphs) weights.push_back(mo.weight.at(l.t));
            float uv[2][5] = { { 0, 0, 0, 1, 1 }, { 0, 0, 0, 1, 1 } };
            for (int s = 0; s < 2; ++s) for (int i = 0; i < 5; ++i) if (me.paint.uv[s][i].on()) uv[s][i] = me.paint.uv[s][i].at(l.t);
            const float mid = me.paint.uvOld ? 0.0f : 0.5f, down = me.paint.uvOld ? -1.0f : 1.0f;
            auto moved = [&](const float* q, float& tu, float& tv) {
                const float cs = cosf(q[2]), sn = sinf(q[2]), a = (tu - mid) * q[3], b = (tv - mid) * q[4];
                tu = a * cs - b * sn + mid + q[0]; tv = a * sn + b * cs + mid + down * q[1]; };
            for (size_t i = 0; i < me.pos.size(); ++i) {
                Vector3 p = me.pos[i];
                for (size_t k = 0; k < weights.size(); ++k) p = p + me.morphs[k].add[i] * weights[k];
                Color4 q = c;
                if (me.paint.vertexLit && i < me.col.size()) {
                    const Color4& k = me.col[i];
                    const Color3 e = me.paint.tint.on() ? Color3(c.r, c.g, c.b) : me.paint.glow;
                    q = Color4(std::min(1.f, e.r + 0.9f * k.r), std::min(1.f, e.g + 0.9f * k.g), std::min(1.f, e.b + 0.9f * k.b), k.a);
                }
                else if (i < me.col.size()) { q.r *= me.col[i].r; q.g *= me.col[i].g; q.b *= me.col[i].b; q.a *= me.col[i].a; }
                q.r *= l.light; q.g *= l.light; q.b *= l.light;
                float tu = i < me.uv.size() ? me.uv[i].u : 0, tv = i < me.uv.size() ? me.uv[i].v : 0;
                moved(uv[0], tu, tv);
                put(placed(w, p), q, tu, tv);
                if (i < me.uv2.size()) {
                    float a = me.uv2[i].u, b = me.uv2[i].v;
                    moved(uv[1], a, b);
                    v.back().nx = a; v.back().ny = b;
                }
            }
            for (uint16_t i : me.idx) ix.push_back(i);
            flush(me.paint, l.t, l.art->drape && !NifModel::picture(), l.root[3][2] / kPlot, me.turned);
        }
        for (size_t i = 0; i < l.runs.size(); ++i) {
            const System& s = m.systems[i];
            if (l.runs[i].p.empty()) continue;
            const Color4 base = shade(s.paint, l.t);
            const Matrix44& home = l.bones[(size_t)s.bone];
            const float k = s.world ? 1.0f : scaleOf(home);
            for (const Live::P& p : l.runs[i].p) {
                float r = p.radius * k;
                if (s.grow > 0 && p.age < s.grow) r *= p.age / s.grow;
                if (s.fade > 0 && p.life - p.age < s.fade) r *= std::max(0.0f, p.life - p.age) / s.fade;
                Color4 c = s.colours.empty() ? s.colour : sample(s.colours, p.age / p.life);
                c.a *= base.a;
                c.r *= l.light; c.g *= l.light; c.b *= l.light;
                const Vector3 o = s.world ? p.p : placed(home, p.p);
                const float cs = cosf(p.angle) * r, sn = sinf(p.angle) * r;
                const Vector3 a = right * cs + up * sn, b = up * cs - right * sn;
                const uint32_t n = (uint32_t)v.size();
                put(o - a + b, c, 0, 0); put(o + a + b, c, 1, 0); put(o + a - b, c, 1, 1); put(o - a - b, c, 0, 1);
                for (uint32_t q : { 0u, 1u, 2u, 0u, 2u, 3u }) ix.push_back(n + q);
                ++mParticles;
            }
            flush(s.paint, l.t);
        }
    }
    if (mUndrawn && !mToldUndrawn) {
        mToldUndrawn = true;
        fprintf(stderr, "[fx] no room left in this frame for %zu shapes of %zu effects (%zu vertices drawn): some are missing\n",
                mUndrawn, mLive.size(), mVertices);
    }
    mUndrawn = 0;
    static int frames = 0;
    if (audit && (++frames == 5 || frames % 300 == 0))
        fprintf(stderr, "[fx-audit] frame %d: %zu playing (%zu held), %zu particles, %zu vertices, %.2f ms to draw\n", frames, mLive.size(),
                mHeld.size(), mParticles, mVertices, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
}

} // namespace cv4engine
