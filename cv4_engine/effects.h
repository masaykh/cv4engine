#pragma once
/* Visual effects: spell bursts, dust, muzzle flashes, arrows and other missiles.
 *
 * What to play comes from CIV4EffectInfos.xml, and when from notes in the units'
 * animation clips ("Effect:<node>:<type>") or from the DLL (TriggerEffect). An
 * effect is a NIF with its own controllers and particle systems, played once.
 *
 * Positions given and taken here are in plots, y up, like the rest of the engine.
 * Inside, everything is in the art's own axes: x east, y north, z up, 180 a plot. */
#include <bgfx/bgfx.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cv4engine {

struct EffectArt {
    std::string nif, kf;           /* resolved; kf drives a model that came as a KFM */
    std::string gate;              /* clip of a model on the map: only switches its sprays on and off */
    std::string impact;            /* effect a missile leaves where it lands, or empty */
    float scale = 1.0f, rate = 1.0f;
    bool  missile = false;
    float speed = 0.0f, arc = 0.0f;
    bool  own = false;             /* a unit's model: only what NifModel leaves out */
    bool  particles = false;       /* with own: not the flat glows either (selection marks on resources) */
    bool  drape = false;           /* stands on the land point by point: every vertex of its shapes is as
                                    * high above the ground under it as the art has it above its origin
                                    * (mists, the red mark under an enemy). Particles keep to the origin. */
    bool  shadows = false;         /* draw the shapes named "shadow" too: a storm's soft dark patch, which
                                    * the original lays on the ground. Elsewhere they are left out. */
    bool  still = false;           /* its controllers do not run (a feature with <bAnimated>0) */
};

/* Where a note's node is. Axes are the node's own in world space, in the art's
 * convention, and carry its scale. */
struct EffectPlace {
    float x = 0, y = 0, z = 0;
    float axis[3][3] = {{1,0,0},{0,1,0},{0,0,1}};
    unsigned layer = 0;            /* for hold(): mapLayerDepth() of the map layer it belongs to, if that
                                    * is not among the things that stand (map_layers.h); 0 = stands */
};

struct EffectModel;

/* The picture a NiSourceTexture carries itself. The caller owns it. */
bgfx::TextureHandle embeddedTexture(void* niSourceTexture, const char* nif);

/* A surface that changes while its shape does not: water running over a wheel,
 * a fish fading into the deep. */
struct ModelChannel
{
    void* geom = nullptr;                  /* NiTriBasedGeom */
    int   what = 0;                        /* texture: 0 move u, 1 move v, 2 turn, 3 scale u, 4 scale v; 5 opacity; 6 glow */
    bool  old = false;                     /* NiUVController's convention */
    bool  clip = false;                    /* runs on the clip's time, else by itself */
    float start = 0, stop = 0, freq = 1, phase = 0; int cycle = 0;
    std::vector<std::pair<float, float>> keys;
    float at(float t) const;
};
/* All of a model's, driven by the clip `kf` (may be empty) or by themselves. */
std::vector<ModelChannel> readChannels(void* niRoot, const char* kf);


class Effects
{
public:
    Effects();
    ~Effects();
    typedef std::function<const EffectArt*(const std::string& type)> ArtFinder;
    typedef std::function<bgfx::TextureHandle(const std::string& file, const std::string& nif)> TextureFinder;
    void init(ArtFinder art, TextureFinder texture) { mArt = art; mTexture = texture; }

    /* Play `type` at a place. `key` names who carries it: follow() then moves it.
     * False if there is no such effect (many clips name some the mod lacks). */
    bool play(const std::string& type, const EffectPlace& at, const std::string& key = std::string());
    /* Send a missile to a point; effects that are not missiles just play. */
    bool shoot(const std::string& type, const EffectPlace& from, float x, float y, float z);
    void follow(const std::string& key, const EffectPlace& at);
    bool carried(const std::string& key) const;

    /* An effect that stays: call every frame, from the frame it stops being
     * called it fades. `nodes` are the places of the nodes nodesOf() named, for a
     * model that moves with the unit's skeleton; without them it hangs at `at`. */
    void hold(const std::string& key, const EffectArt& art, const EffectPlace& at,
              const std::vector<const EffectPlace*>* nodes = nullptr, float light = 1.0f);
    /* How many hold() could not take since the last update(): too many at once. */
    size_t refused() const { return mRefused; }
    /* Nodes to be told to hold(); null if the model has nothing to show. */
    const std::vector<std::string>* nodesOf(const EffectArt& art);

    void update(float dt);
    void draw(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler, const float* view);
    size_t playing() const { return mLive.size(); }
    size_t particles() const { return mParticles; }

private:
    struct Live;
    EffectModel* model(const EffectArt& a);
    Live* start(const std::string& type, const EffectPlace& at);
    std::map<std::string, Live*> mHeld;
    ArtFinder mArt;
    TextureFinder mTexture;
    std::map<std::string, std::unique_ptr<EffectModel>> mModels;
    std::map<std::string, bool> mUnknown;
    std::vector<std::unique_ptr<Live>> mLive;
    bgfx::TextureHandle mWhite = BGFX_INVALID_HANDLE;
    size_t mParticles = 0, mRefused = 0, mRefusing = 0, mVertices = 0, mUndrawn = 0;
    bool   mToldUndrawn = false;
    uint32_t mSeed = 7;
    float random();
    float spread() { return random() - 0.5f; }     /* the art gives whole ranges */
};

} // namespace cv4engine
