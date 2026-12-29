// audio.h — plays the game's sounds by the names its rule files give them.
//
// Audio2DScripts.xml, Audio3DScripts.xml and AudioSoundscapeScripts.xml say how
// loud, how high and how often; AudioDefines.xml says which files. All loading
// and choosing happens on a thread of its own, mixing on SDL's.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cv4engine {

class Audio
{
public:
    /* In the order of the sliders on the original's options screen. */
    enum Volume { Master, Music, Effects, Speech, Ambience, Interface, Volumes };
    static const int kStops = 20;

    Audio();
    ~Audio();
    /* False if there is no sound device; every call is then harmless. */
    bool start(const std::vector<std::string>& assetRoots);
    void stop();

    /* 0..kStops-1 */
    void volume(Volume which, int stop);

    /* Positions are world units (180 a plot): x east, y up, z north. A 2D
     * script ignores the position. */
    struct Point { float x = 0, y = 0, z = 0; };
    void play(const std::string& script);
    void play(const std::string& script, const Point& at);

    /* One song at a time; the last one fades out. Empty: silence. */
    void music(const std::string& script, bool loop);
    /* 0..1: how much of the song is let through just now. */
    void musicLevel(float level);
    /* True once nothing of the last music() is left to play. */
    bool musicOver() const;

    /* What sounds on for as long as it is asked for, by a key of the caller's
     * choice: collect it with hold(), then frame() once per frame. A script may
     * also be a soundscape, ASSS_... */
    void hold(const std::string& key, const std::string& script, float gain, const Point* at = nullptr);
    void frame(const Point& listener);

    /* A film's own sound, two channels; all else is silent meanwhile. */
    bool   filmBegin(int rate);
    void   filmSound(const float* pcm, int frames);
    double filmWaiting() const;                  /* seconds handed over and not yet played */
    void   filmEnd();

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace cv4engine
