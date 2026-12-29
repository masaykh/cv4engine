// movie.h — plays one of the game's films (Bink, .bik) into a texture.
//
// Reading is FFmpeg's, a build with nothing but Bink in it (deps/ffmpeg, LGPL,
// made by references/ffmpeg/build_ffmpeg.sh). The sound goes through Audio and,
// where there is any, is the clock for the picture.
#pragma once
#include <bgfx/bgfx.h>
#include <memory>
#include <string>

namespace cv4engine {

class Audio;

class Movie
{
public:
    explicit Movie(Audio& audio);
    ~Movie();
    bool open(const std::string& file);          /* false: cannot be played */
    void step(double seconds);                   /* once per frame, any steady clock */
    bool over() const;                           /* the last picture has had its time */
    double played() const;                       /* seconds of it so far */
    void hush();                                 /* ends the sound, keeps the picture */
    bgfx::TextureHandle picture() const;         /* invalid until the first one is there */
    float aspect() const;                        /* width by height as it was meant to look */

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace cv4engine
