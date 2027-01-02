#pragma once

#include <bgfx/bgfx.h>
#include <string>
#include <functional>
#include <vector>

/* Cv4 NIF model renderer. Each NifModel instance owns:
 *   - parsed geometry + skeleton from one or more .nif files
 *   - optional looping .kf animation + optional rest pose
 *   - bgfx vertex/index buffers (dynamic for animated models)
 *   - texture handles per submesh
 *
 */

namespace cv4engine {

class NifModel
{
public:
    /* How a draw relates to the ground; see bindGround(). */
    enum Light { LightSun = 0, LightUnit = 1, LightNone = 2 };
    struct Cut { float x, z, r; };   /* a circle on the ground */
    struct Ground {
        bool  conform = false;   /* lift each vertex by the terrain under it */
        float pull    = 0.0f;    /* towards the camera, plots; wins depth ties */
        int   light   = LightSun;
        float alphaRef = 0.0f;   /* discard texels below this (models set their own) */
        bool  fog     = true;    /* darkened by fog of war; retail exempts units and flags */
        /* Heraldry for flags and shields: emblem painted in the two player
         * colours (RGB 0..1). Meshes that need it stay plain without it. */
        bgfx::TextureHandle emblem = BGFX_INVALID_HANDLE;
        /* Effects only: multiplies the base texture; its u, v are in the normal. */
        bgfx::TextureHandle over = BGFX_INVALID_HANDLE;
        /* Trees standing in one of these are left out (setTrees models only). */
        const std::vector<Cut>* cuts = nullptr;
        float primary[4]   = {1, 1, 1, 1};
        float secondary[4] = {0, 0, 0, 1};
    };

    NifModel();
    ~NifModel();
    /* Before load(): keep the model's trees apart, so that single ones can be cut. */
    void setTrees(bool on);
    /* The clearings a model asks for (its "TreeCut" shapes), in model space. */
    const std::vector<Cut>& treeCuts() const;
    NifModel(const NifModel&) = delete;
    NifModel& operator=(const NifModel&) = delete;

    /* Parse + bake the primary NIF. Subsequent calls replace any existing
     * model. Returns false on parse failure. Textures resolve relative to
     * the NIF's directory. */
    bool load(const char* nifPath);

    /* Add a static prop (e.g., forest piece) loaded from a separate NIF.
     * Geometry baked into the same instance and rendered alongside the
     * primary model. No skinning/animation applied. */
    bool loadProp(const char* nifPath);

    /* Load a .kf clip. If `isRest=true`, the clip is sampled at t=0 every
     * frame as a static base pose (use this for arms-down fill-in tracks
     * that the looping clip doesn't animate). */
    bool loadAnimation(const char* kfPath, bool isRest);

    /* Per-frame: advance anim time, re-skin all bones, refresh accessory
     * parent transforms, sample visibility, upload dynamic verts. Safe to
     * call even when no animation is loaded (no-op). */
    /* Models nobody drew since the last call keep their pose (skinning is the
     * expensive part), but their clock still runs. */
    void update(float dt);

    /* A figure's own pose of this model, for units that do not move in step.
     * The model must outlive it. */
    struct Pose {
        bgfx::DynamicVertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        std::vector<bool> visible;      /* per submesh */
        std::vector<float> turnAxis;    /* three per submesh, if any shape turns about its own up */
        float opacity = 1.0f;
        Pose() = default;
        Pose(const Pose&) = delete;
        Pose& operator=(const Pose&) = delete;
        ~Pose() { if (bgfx::isValid(vbh)) bgfx::destroy(vbh); }
    };
    /* Clips are loaded once per model and named by the returned number; -1 if
     * the file is no use. */
    int   addClip(const char* kfPath);
    const std::string& surfaceClip() const;   /* what playSurfaces() was given */
    float clipLength(int clip) const;
    /* The idle animation: where it is, and whether it began again in the last update(). */
    float idleTime() const;
    bool  idleEnded() const;
    /* Effects a clip starts as it plays: "Effect:<node>:<type>" text keys. */
    /* And sounds: "SOUND:<script>,<script>@33?" - `effect` is the script then,
     * `chance` how often of 100 times it is heard. */
    struct Note { float time; std::string node, effect; int chance = -1; bool sound() const { return chance >= 0; } };
    const std::vector<Note>& clipNotes(int clip) const;
    bool clipLoops(int clip) const;
    static std::vector<Note> readNotes(const char* kfPath);
    /* A node as setPose() has just left it, in the space render() takes: its
     * place, and its axes in the art's convention (z up) with their scale. */
    bool nodePlace(const std::string& name, float pos[3], float axis[3][3]) const;
    /* Effects that belong to the model for good: "ATTACH:<node>:<type>" lines in
     * its properties. */
    struct Attached { std::string node, type; };
    const std::vector<Attached>& attached() const;
    /* Where these nodes are in the idle animation, kept up by update(). */
    void watch(const std::vector<std::string>& names);
    /* What the loaded animation does: how far the furthest vertex gets (in the
     * model's scaled units), parts that come and go, and what is left out. */
    struct Motion { float length = 0, moved = 0, slid = 0, faded = 0; int tracks = 0, found = 0, flips = 0; std::string skipped, self; };
    Motion measure();
    /* Also play what changes on the surface (`kf` = the clip in use, may be
     * empty) and the parts that move by themselves. Call after load(). */
    void  playSurfaces(const char* kf);
    /* The clip's effects ("Effect:" keys) that came due in the last update(). */
    std::vector<Note> due() const;
    const std::vector<std::string>& watchNames() const;
    struct Place { bool ok = false; float pos[3], axis[3][3]; };
    const std::vector<Place>& watched() const;
    /* Skins the model into `p`: `clip` at t seconds, blended over `from`. Clips
     * that do not loop hold their last frame. -1 = the idle animation. */
    void  setPose(Pose& p, int clip, float t, int from, float fromT, float blend, float opacity);

    /* Render via the supplied shader program. Caller is responsible for
     * setting the view/proj matrices on view 0 before calling. `worldMtx`
     * is a row-major float[16] placing the model in scene-world space;
     * pass nullptr for identity (single-instance viewer use). */
    /* teamTex: substitute for submeshes textured with Civ4's TeamColor
     * placeholder. Honoured only in TeamColorMode::Paint; pass an invalid
     * handle to leave those submeshes as authored. Everything else binds
     * its own texture as usual. */
    void render(const float* worldMtx,
                bgfx::ProgramHandle prog,
                bgfx::UniformHandle texSampler,
                bgfx::TextureHandle teamTex = BGFX_INVALID_HANDLE,
                const Ground* ground = nullptr,
                const Pose* pose = nullptr);

    /* Configuration — must be set BEFORE calling load(). */
    void setScale(float s);
    float scale() const;       /* what setScale() was given: render space per unit of the art */
    void setUpAxis(bool yToZUp);
    /* Keep parts that are hidden, clear or look like a selection glow if they
     * have an animation of their own: a clip may bring them to life. */
    void setKeepAnimated(bool k);
    /* A unit's model: its glows and the surfaces its art animates by itself are
     * played by the effect player (EffectArt::own), which runs their controllers,
     * and left out here. For all other models they are drawn here. */
    void setEffectsApart(bool a);
    /* Is this shape (a NiTriBasedGeom) one of those? Not skinned, blending other
     * than plain alpha-over, and either flat or with a surface controller. */
    static bool playedApart(void* niTriBasedGeom);
    void pauseAnim(bool p);
    /* Extra directories to search when resolving bare texture filenames
     * referenced by the NIF (e.g. "Mountain.dds"). Searched AFTER the NIF's
     * own directory. Peak/hill NIFs reference textures stored in sibling
     * Features subdirs that wouldn't otherwise be found. */
    void addTextureSearchDir(const std::string& dir);

    /* Fallback finder used when neither nifDir nor extraTextureDirs has the
     * texture file. Takes a bare filename (e.g. "Trees_1024.dds") and
     * returns an absolute path or empty. Engine wires this to
     * ArtDb::findTexture so we get the full mod/BTS/Warlords/vanilla +
     * FPK search behaviour of retail Civ4. */
    typedef std::function<std::string(const std::string&)> TextureFinder;
    void setTextureFinder(TextureFinder finder);

    /* Force every submesh's diffuse texture to `tex`, ignoring whatever the
     * NIF references. Used for peak/hill models where the NIF's tiling
     * rocky texture (Mountain.dds) should be replaced with the snow-capped
     * peak/hill decal (peak_all_01.dds / hill_all_01.dds) so the model's
     * top reads as a snowy summit and edges as rocky slope. Call AFTER
     * load(). NifModel does NOT take ownership; caller manages the handle. */
    void overrideDiffuseTexture(bgfx::TextureHandle tex);

    /* Read-back. yShift() is the vertical offset applied so the model's
     * feet sit on Y=0. extent() is the largest dim of the bind-pose bbox
     * (useful for camera framing). */
    float yShift() const;
    /* The camera that the artist put into the file (every leader's head has one):
     * where it stands, what it looks at, which way is up, and the tangent of half
     * its height. In the space render() takes. */
    struct Eye { bool ok = false; float at[3] = {}, to[3] = {}, up[3] = {}, half = 0; };
    const Eye& eye() const;
    /* Large parts hide what is behind them even when they are marked as see-through
     * (some leaders' whole bodies are; the throat and the eyeballs showed). */
    void bodiesHide();
    float extent() const;
    /* Largest dim of the vertices as they stand now (current pose). */
    float poseExtent() const;
    bool  hasGeom() const;
    /* The box round the vertices as they stand now, in the space render() takes. */
    /* `body`: leave out glows and ripples, and the few vertices far from the rest. */
    /* `flat` = false: without see-through sheets lying flat (ripples, shadows), but with
     * see-through bodies (a whale fades as it dives). */
    bool  bounds(float lo[3], float hi[3], bool body = false, bool flat = true) const;

    /* Vertex layout shared across all NifModels. Call once at engine init
     * (before any model render); the layout has position + normal +
     * color0 + texcoord0. */
    static const bgfx::VertexLayout& vertexLayout();
    static void initVertexLayout();

    /* Toggle diagnostic "submesh skipped — selection glow / no texture"
     * logging. Off by default (those messages fire for almost every NIF
     * and crowd the log). Engine main() should set this true if invoked
     * with --nif-verbose. */
    static void setVerboseLogging(bool enabled);

    /* What to do with geometry whose base texture is Civ4's TeamColor.bmp
     * placeholder.
     *
     * Paint  - bind the owner's player colour there (what we did first).
     * Skip   - don't draw the submesh at all.
     *
     * Skip is what an apitrace of retail BTS+AoE argues for: TeamColor.bmp
     * exists on no disk anywhere, the retail loader manufactures a 2x2
     * 0xE60000 dummy for it, and across the whole 13,042,992-call trace
     * that dummy is never once bound to a texture stage, while unit bodies
     * bind their real *_128.dds skins byte-for-byte with a white material.
     * No TEXTUREFACTOR, no BLENDTEXTUREALPHA outside the menu, no per-draw
     * tint of any kind. Runtime-selectable because the trace is an
     * uncontrolled capture - it cannot prove the units that carry a
     * TeamColor *body* (Duskbringer, Chislev horsearcher) were ever on
     * screen in it, so the two readings have to be compared on screen. */
    enum class TeamColorMode { Paint, Skip };
    static void setTeamColorMode(TeamColorMode mode);
    static TeamColorMode teamColorMode();

    /* Surface state for every draw that uses the NIF program. It has to be set
     * again before each submit: bgfx reorders draws, so uniforms do not carry
     * over from one to the next. */
    static void initGround();
    static void releaseGround();
    /* Fog of war texture over the map whose corner is at (originX, originZ).
     * An invalid handle means no fog. */
    static void setFog(bgfx::TextureHandle fog, float originX, float originZ, float plotsX, float plotsZ);
    /* Binds it for programs of our own that use the same uniforms (terrain). */
    static bool bindFog();
    /* The far view's globe (view_math.h, Globe::u): 7 x 4 numbers, or null for the flat world.
     * bindFog() hands it to every draw of the world's view; other views are never bent. */
    static void setGlobe(const float* globe);
    /* How often a second update() builds the shapes of a model anew for its pose; 0: each time. */
    static void setPoseRate(float timesASecond);
    static void setGroundMap(bgfx::TextureHandle height, float originX, float originZ,
                             float texelsPerPlot, int texW, int texH);
    static void bindGround(const Ground& g);
    /* Where the following draws go. `picture`: a view that starts out see-through
     * and keeps, in its alpha, how much of it is covered (colours come out
     * multiplied by it). Back to setView(0, false) for the world. */
    static void setView(uint16_t view, bool picture);
    static uint16_t view();
    static bool     picture();

    /* Read a single textured quad (a unit's blob shadow) without the filters
     * load() applies. Positions are in NIF units, x east / y north. */
    struct FlatQuad { float x[4], y[4], u[4], v[4]; std::string texture; };
    static bool readFlatQuad(const char* nifPath, FlatQuad& out);

private:
    struct Impl;
    Impl* m;
};

} // namespace cv4engine
