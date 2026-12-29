// religion_scene.h — the small 3D scenes shown when a religion is founded
// (Art/Movies/Religion/*/*_Found.nif): a table with a holy object in a dark room,
// a candle, and a camera that moves in for five seconds and then stays.
//
// The room's light is painted into its textures. The object has the original's
// shader inputs: three named lights, a normal, gloss and reflection map. The
// shader itself is not in the game's files; fs_scene.sc is our reading of them.
#pragma once
#include <bgfx/bgfx.h>
#include <functional>
#include <memory>
#include <string>
#include "effects.h"

namespace cv4engine {

class ReligionScene
{
public:
    typedef std::function<bgfx::TextureHandle(const std::string& file, const std::string& nif)> TextureFinder;
    ReligionScene();
    ~ReligionScene();
    bool load(const std::string& nif, const TextureFinder& texture);
    /* The camera `t` seconds in, for a picture that is `aspect` wide by high. */
    void camera(float t, float aspect, float view[16], float proj[16]) const;
    /* For a scene that is one big picture, like the main menu's: come close enough
     * that a view of this shape has no bare edges. */
    void cover(float aspect);
    void draw(uint16_t viewId, float time = 0) const;
    /* The candle's flame, for Effects::hold(): the file's own particles and where
     * the nodes are that carry them. */
    void flame(Effects& fx) const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace cv4engine
