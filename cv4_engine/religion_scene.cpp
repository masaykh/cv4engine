#include <algorithm>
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
#include <map>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <bx/math.h>
#include "religion_scene.h"
#include "view_math.h"
#define private public
#define protected public
#include <niflib.h>
#include <obj/NiObject.h>
#include <obj/NiNode.h>
#include <obj/NiCamera.h>
#include <obj/NiTimeController.h>
#include <obj/NiSingleInterpController.h>
#include <obj/NiInterpolator.h>
#include <obj/NiLookAtInterpolator.h>
#include <obj/NiPoint3Interpolator.h>
#include <obj/NiPosData.h>
#include <obj/NiTriBasedGeom.h>
#include <obj/NiTriBasedGeomData.h>
#include <obj/NiMaterialProperty.h>
#include <obj/NiAlphaProperty.h>
#include <obj/NiTexturingProperty.h>
#include <obj/NiSourceTexture.h>
#include <obj/NiPointLight.h>
#include <obj/NiTextureEffect.h>
#include <obj/NiTextureTransformController.h>
#include <obj/NiFloatInterpolator.h>
#include <obj/NiFloatData.h>
#include "nif_release.h"
#undef private
#undef protected
#define BGFX_PLATFORM_SUPPORTS_DXIL  0
#define BGFX_PLATFORM_SUPPORTS_METAL 0
#define BGFX_PLATFORM_SUPPORTS_NVN   0
#define BGFX_PLATFORM_SUPPORTS_PSSL  0
#define BGFX_PLATFORM_SUPPORTS_ESSL  0
#define BGFX_PLATFORM_SUPPORTS_WGSL  0
#include <bgfx/embedded_shader.h>
#include "shaders/build/vs_scene.bin.h"
#include "shaders/build/fs_scene.bin.h"

using namespace Niflib;

namespace cv4engine {

static const bgfx::EmbeddedShader s_shaders[] = {
    BGFX_EMBEDDED_SHADER(vs_scene), BGFX_EMBEDDED_SHADER(fs_scene), BGFX_EMBEDDED_SHADER_END() };

namespace {
struct Vertex { float x, y, z, nx, ny, nz; uint32_t abgr; float u, v; };
/* The art's space (x east, y north, z up, 180 a plot) to ours, as everywhere. */
inline bx::Vec3 ours(const Vector3& p) { return bx::Vec3(p.x / kUnitsPerPlot, p.z / kUnitsPerPlot, p.y / kUnitsPerPlot); }
struct Lamp { Vector3 pos; Color3 colour; };
enum { Base, Normal, Gloss, Mirror, MirrorMask, Maps };
struct Part {
    bgfx::VertexBufferHandle vb = BGFX_INVALID_HANDLE; bgfx::IndexBufferHandle ib = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle map[Maps];
    bool blend = false, add = false, whole = false, lit = false, mirrors = false;
    float away = 0;                              /* distance from the camera */
    float drift = 0;                             /* picture widths a second */
    float alphaRef = 0, shine = 10, specular = 0;
};
}

struct ReligionScene::Impl
{
    std::vector<Part> parts;
    EffectArt candle;                                    /* Effects keeps a pointer to it */
    std::map<std::string, EffectPlace> nodes;
    std::vector<std::pair<float, Vector3>> path;
    Vector3 eye, target, top = Vector3(0, 0, 1);
    bool flat = false;
    float wide = 0, high = 0, full = 0;                 /* cover(): the largest part at distance 1 */
    float far_ = 5000.0f;
    float up = 0.4917f;                                  /* half height of the picture at distance 1 */
    float lights[10][4] = {};                            /* 3 places, 3 colours, 3 gloss colours, ambient */
    bgfx::ProgramHandle prog = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle sampler[Maps], uLights = BGFX_INVALID_HANDLE, uPart = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle white = BGFX_INVALID_HANDLE;
    Impl() { for (auto& s : sampler) s = BGFX_INVALID_HANDLE; }
    ~Impl()
    {
        for (Part& p : parts) { if (bgfx::isValid(p.vb)) bgfx::destroy(p.vb); if (bgfx::isValid(p.ib)) bgfx::destroy(p.ib); }
        for (auto& s : sampler) if (bgfx::isValid(s)) bgfx::destroy(s);
        if (bgfx::isValid(uLights)) bgfx::destroy(uLights);
        if (bgfx::isValid(uPart)) bgfx::destroy(uPart);
        if (bgfx::isValid(white)) bgfx::destroy(white);
        if (bgfx::isValid(prog)) bgfx::destroy(prog);
    }
};

ReligionScene::ReligionScene() : m(new Impl) {}
ReligionScene::~ReligionScene() {}

bool ReligionScene::load(const std::string& nif, const TextureFinder& texture)
{
    std::vector<NiObjectRef> all;
    try { all = ReadNifList(nif); } catch (std::exception& e) { fprintf(stderr, "[scene] %s: %s\n", nif.c_str(), e.what()); return false; }
    NifRelease release(all);

    m->candle.nif = nif; m->candle.own = m->candle.particles = true;
    for (const NiObjectRef& o : all) if (NiNode* n = dynamic_cast<NiNode*>((NiObject*)o)) {
        const Matrix44 w = n->GetWorldTransform();
        EffectPlace e; const bx::Vec3 p = ours(w.GetTranslation()); e.x = p.x; e.y = p.y; e.z = p.z;
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) e.axis[r][c] = w[r][c];
        m->nodes[n->GetName()] = e;
    }

    /* Lights and camera. The shader's lights are known by name; the others are
     * plain ones that light whatever has no shader. */
    std::vector<Lamp> lamps;
    static const char* const names[10] = { "", "", "", "key_diffuse", "fill_diffuse", "bak_diffuse",
                                           "key_specular", "fill_specular", "bak_specular", "ambient color" };
    bool camera = false;
    for (const NiObjectRef& o : all) {
        if (NiPointLight* l = dynamic_cast<NiPointLight*>((NiObject*)o)) {
            const std::string name = l->GetName();
            const Color3 c(l->diffuseColor.r * l->dimmer, l->diffuseColor.g * l->dimmer, l->diffuseColor.b * l->dimmer);
            const Vector3 at = l->GetWorldTransform().GetTranslation();
            for (int i = 3; i < 10; ++i) if (name == names[i]) {
                m->lights[i][0] = c.r; m->lights[i][1] = c.g; m->lights[i][2] = c.b;
                if (i < 6) { const bx::Vec3 p = ours(at); m->lights[i-3][0] = p.x; m->lights[i-3][1] = p.y; m->lights[i-3][2] = p.z; }
            }
            /* The two "Bloom" lights only carry numbers for a glow filter. */
            if (name.compare(0, 5, "Bloom") != 0) lamps.push_back({ at, c });
        } else if (NiCamera* c = dynamic_cast<NiCamera*>((NiObject*)o)) {
            NiNode* holder = c->GetParent();
            if (c->frustumTop > 0.01f) m->up = c->frustumTop;
            m->far_ = std::max(m->far_, std::min(c->frustumFar, 100000.0f));
            const Matrix44 cw = c->GetWorldTransform();
            m->eye = cw.GetTranslation(); camera = true;
            /* A camera looks along its own x, y is up. Those that follow a path look at the scene's middle. */
            if (!holder || !holder->controller) {
                m->target = m->eye + Vector3(cw[0][0], cw[0][1], cw[0][2]) * 100.0f;
                m->top = Vector3(cw[1][0], cw[1][1], cw[1][2]);
            }
            if (holder) for (NiTimeControllerRef t = holder->controller; t; t = t->nextController) {
                NiSingleInterpController* s = dynamic_cast<NiSingleInterpController*>((NiTimeController*)t);
                NiLookAtInterpolator* l = s ? dynamic_cast<NiLookAtInterpolator*>((NiInterpolator*)s->interpolator) : nullptr;
                if (!l) continue;
                if (l->lookAt) m->target = l->lookAt->GetWorldTransform().GetTranslation();
                if (l->unknownLink1 && l->unknownLink1->data)
                    for (const auto& k : l->unknownLink1->data->GetKeys()) m->path.push_back({ k.time, k.data });
            }
        }
    }

    for (const NiObjectRef& o : all) {
        NiTriBasedGeom* g = dynamic_cast<NiTriBasedGeom*>((NiObject*)o);
        if (!g || (g->GetFlags() & 1)) continue;
        bool hidden = false;
        for (NiNodeRef n = g->GetParent(); n; n = n->GetParent()) hidden |= (n->GetFlags() & 1) != 0;
        NiTriBasedGeomData* d = dynamic_cast<NiTriBasedGeomData*>((NiGeometryData*)g->GetData());
        if (hidden || !d || !d->GetVertexCount()) continue;

        Part p; for (auto& t : p.map) t = BGFX_INVALID_HANDLE;
        Color3 tint(1, 1, 1), glow(0, 0, 0); float opacity = 1;
        auto find = [&](NiSourceTexture* s) {
            return s && !s->GetTextureFileName().empty() ? texture(s->GetTextureFileName(), nif) : bgfx::TextureHandle(BGFX_INVALID_HANDLE); };
        for (const NiPropertyRef& q : g->GetProperties()) {
            if (NiMaterialProperty* a = dynamic_cast<NiMaterialProperty*>((NiProperty*)q)) {
                tint = a->GetDiffuseColor(); glow = a->GetEmissiveColor(); opacity = a->GetTransparency(); p.shine = a->GetGlossiness();
                p.specular = a->GetSpecularColor().r;
            } else if (NiAlphaProperty* a = dynamic_cast<NiAlphaProperty*>((NiProperty*)q)) {
                p.blend = a->GetBlendState(); p.add = ((a->GetFlags() >> 5) & 15) == 0; p.whole = ((a->GetFlags() >> 1) & 15) == 0; if (a->GetTestState()) p.alphaRef = (a->GetTestThreshold() + 0.5f) / 255.0f;
            } else if (NiTexturingProperty* a = dynamic_cast<NiTexturingProperty*>((NiProperty*)q)) {
                if (a->HasTexture(BASE_MAP)) p.map[Base] = find(a->GetTexture(BASE_MAP).source);
                if (a->HasTexture(GLOSS_MAP)) p.map[MirrorMask] = find(a->GetTexture(GLOSS_MAP).source);
                for (const ShaderTexDesc& s : a->shaderTextures) if (s.isUsed) {
                    static const int slot[4] = { Mirror, Normal, Gloss, MirrorMask };
                    if (s.mapIndex < 4) { p.map[slot[s.mapIndex]] = find(s.textureData.source); p.lit = true; }
                }
            }
        }
        /* A picture that repeats and drifts, like a sky. */
        float tile[2] = { 1, 1 }, mid[2] = { 0, 0 }, shift[2] = { 0, 0 };
        for (const NiPropertyRef& q : g->GetProperties()) if (NiTexturingProperty* a = dynamic_cast<NiTexturingProperty*>((NiProperty*)q)) {
            if (a->HasTexture(BASE_MAP) && a->GetTexture(BASE_MAP).hasTextureTransform) {
                const TexDesc& d = a->GetTexture(BASE_MAP);
                tile[0] = d.tiling.u; tile[1] = d.tiling.v; mid[0] = d.centerOffset.u; mid[1] = d.centerOffset.v; shift[0] = d.translation.u; shift[1] = d.translation.v;
            }
            for (NiTimeControllerRef t = a->controller; t; t = t->nextController) {
                NiTextureTransformController* c = dynamic_cast<NiTextureTransformController*>((NiTimeController*)t);
                NiFloatInterpolator* l = c && c->operation == TT_TRANSLATE_U ? dynamic_cast<NiFloatInterpolator*>((NiInterpolator*)c->interpolator) : nullptr;
                if (!l || !l->data) continue;
                const auto k = l->data->GetKeys();
                if (k.size() > 1 && k.back().time > k[0].time) p.drift = (k.back().data - k[0].data) / (k.back().time - k[0].time);
            }
        }
        /* Without the shader: a reflection laid over what a gloss map allows. */
        if (!p.lit && bgfx::isValid(p.map[MirrorMask]))
            for (NiNodeRef n = g->GetParent(); n; n = n->GetParent())
                for (const auto& e : n->GetEffects())
                    if (NiTextureEffect* t = dynamic_cast<NiTextureEffect*>((NiDynamicEffect*)e)) if (t->sourceTexture) p.map[Mirror] = find(t->sourceTexture);
        p.mirrors = bgfx::isValid(p.map[Mirror]);

        const Matrix44 w = g->GetWorldTransform();
        const std::vector<Vector3> pos = d->GetVertices(), nrm = d->GetNormals();
        const std::vector<TexCoord> uv = d->GetUVSetCount() ? d->GetUVSet(0) : std::vector<TexCoord>();
        const bgfx::Memory* vm = bgfx::alloc((uint32_t)(pos.size() * sizeof(Vertex)));
        const Vector3 ahead = (m->target - m->eye).Normalized(), side = ahead.CrossProduct(m->top).Normalized();
        float box[4] = { 1e9f, -1e9f, 1e9f, -1e9f };
        for (size_t i = 0; i < pos.size(); ++i) {
            Vertex& v = ((Vertex*)vm->data)[i];
            const Vector3& o = pos[i];
            const Vector3 at(o.x*w[0][0] + o.y*w[1][0] + o.z*w[2][0] + w[3][0], o.x*w[0][1] + o.y*w[1][1] + o.z*w[2][1] + w[3][1],
                             o.x*w[0][2] + o.y*w[1][2] + o.z*w[2][2] + w[3][2]);
            {
                const Vector3 to = at - m->eye; const float far_ = std::max(1e-3f, to.DotProduct(ahead));
                p.away += far_ / pos.size();
                const float sx = to.DotProduct(side) / far_, sy = to.DotProduct(m->top) / far_;
                box[0] = std::min(box[0], sx); box[1] = std::max(box[1], sx); box[2] = std::min(box[2], sy); box[3] = std::max(box[3], sy);
            }
            Vector3 n(0, 0, 1);
            if (i < nrm.size()) n = Vector3(nrm[i].x*w[0][0] + nrm[i].y*w[1][0] + nrm[i].z*w[2][0], nrm[i].x*w[0][1] + nrm[i].y*w[1][1] + nrm[i].z*w[2][1],
                                            nrm[i].x*w[0][2] + nrm[i].y*w[1][2] + nrm[i].z*w[2][2]);
            const float len = std::max(1e-6f, sqrtf(n.x*n.x + n.y*n.y + n.z*n.z)); n = n / len;
            const bx::Vec3 q = ours(at);
            v = { q.x, q.y, q.z, n.x, n.z, n.y, 0, i < uv.size() ? (uv[i].u - mid[0]) * tile[0] + mid[0] + shift[0] : 0,
                  i < uv.size() ? (uv[i].v - mid[1]) * tile[1] + mid[1] + shift[1] : 0 };
            float c[3] = { tint.r, tint.g, tint.b };
            if (!p.lit) {
                float sum[3] = { 0, 0, 0 };
                for (const Lamp& l : lamps) {
                    const Vector3 to = l.pos - at;
                    const float f = std::max(0.0f, (to.x*n.x + to.y*n.y + to.z*n.z) / std::max(1e-6f, sqrtf(to.x*to.x + to.y*to.y + to.z*to.z)));
                    sum[0] += f * l.colour.r; sum[1] += f * l.colour.g; sum[2] += f * l.colour.b;
                }
                const float e[3] = { glow.r, glow.g, glow.b };
                for (int k = 0; k < 3; ++k) c[k] = std::min(1.0f, e[k] + c[k] * sum[k]);
            }
            auto b = [](float f) { return (uint32_t)(255.0f * std::max(0.0f, std::min(1.0f, f)) + 0.5f); };
            v.abgr = b(opacity) << 24 | b(c[2]) << 16 | b(c[1]) << 8 | b(c[0]);
        }
        /* A flat picture that fills the camera's view is what must cover the
         * window; a sky behind it may be larger, with ragged edges. */
        const float area = (box[1] - box[0]) * (box[3] - box[2]);
        const bool flat = pos.size() == 4 && area > 4 * m->up * m->up;
        if (flat && !m->flat) m->wide = m->high = 0;
        if ((flat || !m->flat) && area > 4 * m->wide * m->high) {
            m->flat = flat; m->wide = std::min(-box[0], box[1]); m->high = std::min(-box[2], box[3]); }
        const std::vector<Triangle> tri = d->GetTriangles();
        const bgfx::Memory* im = bgfx::alloc((uint32_t)(tri.size() * 6));
        for (size_t i = 0; i < tri.size(); ++i) { uint16_t* q = (uint16_t*)im->data + i * 3; q[0] = tri[i].v1; q[1] = tri[i].v2; q[2] = tri[i].v3; }
        bgfx::VertexLayout layout;
        layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
              .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true).add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float).end();
        p.vb = bgfx::createVertexBuffer(vm, layout); p.ib = bgfx::createIndexBuffer(im);
        m->parts.push_back(p);
    }
    if (m->parts.empty() || !camera) { fprintf(stderr, "[scene] %s: nothing to show\n", nif.c_str()); return false; }
    /* What can be seen through goes last. */
    std::stable_partition(m->parts.begin(), m->parts.end(), [](const Part& p) { return !p.lit; });
    if (m->flat) std::stable_sort(m->parts.begin(), m->parts.end(), [](const Part& a, const Part& b) { return a.away > b.away; });

    const bgfx::RendererType::Enum r = bgfx::getRendererType();
    m->prog = bgfx::createProgram(bgfx::createEmbeddedShader(s_shaders, r, "vs_scene"), bgfx::createEmbeddedShader(s_shaders, r, "fs_scene"), true);
    static const char* const s[Maps] = { "s_base", "s_bumps", "s_gloss", "s_mirror", "s_mirrorMask" };
    for (int i = 0; i < Maps; ++i) m->sampler[i] = bgfx::createUniform(s[i], bgfx::UniformType::Sampler);
    m->uLights = bgfx::createUniform("u_lights", bgfx::UniformType::Vec4, 10);
    m->uPart = bgfx::createUniform("u_part", bgfx::UniformType::Vec4, 2);
    const uint32_t c = 0xffffffffu;
    m->white = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(&c, 4));
    fprintf(stderr, "[scene] %s: %d parts, %d lights, camera path of %.1f s, half height %.3f, picture %.3f x %.3f\n", nif.c_str(), (int)m->parts.size(), (int)lamps.size(),
            m->path.empty() ? 0.0f : m->path.back().first, m->up, m->wide, m->high);
    return bgfx::isValid(m->prog);
}

void ReligionScene::camera(float t, float aspect, float view[16], float proj[16]) const
{
    Vector3 e = m->eye;
    if (!m->path.empty()) {
        e = t <= m->path.front().first ? m->path.front().second : m->path.back().second;
        for (size_t i = 1; i < m->path.size(); ++i) if (t >= m->path[i-1].first && t < m->path[i].first) {
            const float u = (t - m->path[i-1].first) / (m->path[i].first - m->path[i-1].first);
            e = m->path[i-1].second + (m->path[i].second - m->path[i-1].second) * u;
            break;
        }
    }
    bx::mtxLookAt(view, ours(e), ours(m->target), bx::Vec3(m->top.x, m->top.z, m->top.y));
    bx::mtxProj(proj, 2 * atanf(m->up) * 180.0f / kPi, aspect, 1.0f / kUnitsPerPlot, m->far_ / kUnitsPerPlot, bgfx::getCaps()->homogeneousDepth);
}

void ReligionScene::cover(float aspect)
{
    if (m->full == 0) m->full = m->up;
    if (m->wide > 0 && m->high > 0) m->up = std::min(m->full, std::min(m->high, m->wide / aspect));
}

void ReligionScene::flame(Effects& fx) const
{
    const std::vector<std::string>* names = fx.nodesOf(m->candle);
    if (!names) return;
    std::vector<const EffectPlace*> at;
    for (const std::string& n : *names) { auto it = m->nodes.find(n); at.push_back(it == m->nodes.end() ? nullptr : &it->second); }
    fx.hold("candle", m->candle, EffectPlace(), &at);
}

void ReligionScene::draw(uint16_t viewId, float time) const
{
    float id[16]; bx::mtxIdentity(id);
    for (const Part& p : m->parts) {
        bgfx::setTransform(id);
        bgfx::setVertexBuffer(0, p.vb); bgfx::setIndexBuffer(p.ib);
        for (int i = 0; i < Maps; ++i) bgfx::setTexture((uint8_t)i, m->sampler[i], bgfx::isValid(p.map[i]) ? p.map[i] : m->white);
        bgfx::setUniform(m->uLights, m->lights, 10);
        const float q[8] = { p.lit ? 1.0f : 0.0f, p.mirrors ? 1.0f : 0.0f, p.shine, p.specular, p.alphaRef, p.drift * time, 0, 0 };
        bgfx::setUniform(m->uPart, q, 2);
        uint64_t s = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_MSAA;
        if (p.blend) s |= BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
        if (p.blend && p.add) s = (s & ~(BGFX_STATE_BLEND_MASK | BGFX_STATE_WRITE_Z)) 
            | BGFX_STATE_BLEND_FUNC_SEPARATE(p.whole ? BGFX_STATE_BLEND_ONE : BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE);
        bgfx::setState(s);
        bgfx::submit(viewId, m->prog);
    }
}

} // namespace cv4engine
