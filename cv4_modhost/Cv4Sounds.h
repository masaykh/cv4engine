#pragma once
/* What is to be heard. The DLL and the mod's scripts ask here; the live loop
 * passes it on to the engine, which knows the files. Line formats are in
 * cv4_ipc.h, CV4_CTRL_METHOD_SOUND.
 *
 * The DLL knows sounds by number and only asks which number a name has, so any
 * steady numbering will do: here, the order in the mod's own XML files. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

extern "C" bool cv4_xml_resolve(const char* rel, char* out, size_t size);

namespace cv4sound {

struct Names { bool read; std::vector<std::string> list; std::map<std::string, int> index; Names() : read(false) {} };

/* kind: AUDIOTAG_2DSCRIPT, _3DSCRIPT or _SOUNDSCAPE */
inline Names& names(int kind)
{
    static Names all[3];
    Names& n = all[kind - AUDIOTAG_2DSCRIPT];
    if (n.read) return n;
    n.read = true;
    static const char* const file[3] = { "Audio2DScripts", "Audio3DScripts", "AudioSoundscapeScripts" };
    static const char* const item[3] = { "<Script2DSound>", "<Script3DSound>", "<ScriptSoundscape>" };
    const int k = kind - AUDIOTAG_2DSCRIPT;
    char rel[96], path[1024];
    _snprintf(rel, sizeof rel, "XML\\Audio\\%s.xml", file[k]);
    FILE* f = cv4_xml_resolve(rel, path, sizeof path) ? fopen(path, "rb") : 0;
    if (!f) {
        _snprintf(rel, sizeof rel, "Assets\\XML\\Audio\\%s.xml", file[k]);
        f = cv4_xml_resolve(rel, path, sizeof path) ? fopen(path, "rb") : 0;
    }
    if (!f) { fprintf(stderr, "[sound] no %s.xml\n", file[k]); return n; }
    std::string t;
    char buf[8192];
    for (size_t got; (got = fread(buf, 1, sizeof buf, f)) > 0; ) t.append(buf, got);
    fclose(f);
    for (size_t p = 0; (p = t.find(item[k], p)) != std::string::npos; ) {
        p += strlen(item[k]);
        size_t a = t.find("<ScriptID>", p);
        if (a == std::string::npos) break;
        a += 10;
        const size_t b = t.find('<', a);
        if (b == std::string::npos) break;
        const std::string id = t.substr(a, b - a);
        if (!n.index.count(id)) { n.index[id] = (int)n.list.size(); n.list.push_back(id); }
        p = b;
    }
    fprintf(stderr, "[sound] %s: %u names\n", file[k], (unsigned)n.list.size());
    return n;
}
inline int index(const char* tag, int kind)
{
    if (!tag || !tag[0]) return -1;
    if (kind < AUDIOTAG_2DSCRIPT || kind > AUDIOTAG_SOUNDSCAPE)
        kind = !strncmp(tag, "AS2D", 4) ? AUDIOTAG_2DSCRIPT : !strncmp(tag, "ASSS", 4) ? AUDIOTAG_SOUNDSCAPE : AUDIOTAG_3DSCRIPT;
    Names& n = names(kind);
    std::map<std::string, int>::const_iterator it = n.index.find(tag);
    return it == n.index.end() ? -1 : it->second;
}
inline const char* name(int i, int kind)
{
    Names& n = names(kind);
    return i >= 0 && i < (int)n.list.size() ? n.list[i].c_str() : "";
}

/* Lines on their way to the engine. */
inline std::string& pending() { static std::string s; return s; }
inline void line(const char* s)
{
    if (pending().size() < 16000) { pending() += s; pending() += "\n"; }
}
inline void play(const char* script)
{
    if (!script || !script[0] || strlen(script) > 100) return;
    char b[128];
    _snprintf(b, sizeof b, "P %s", script);
    line(b);
}
/* The DLL's way to say "nowhere in particular" is -1, -1, -1. */
inline void play(const char* script, const NiPoint3& at)
{
    if (!script || !script[0] || strlen(script) > 100) return;
    if (at.x == -1.0f && at.y == -1.0f) { play(script); return; }
    char b[160];
    _snprintf(b, sizeof b, "P %s %.0f %.0f", script, at.x, at.y);
    line(b);
}

/* The leader's own music while the player talks to them; "" when nobody talks. */
inline std::string& leaderSong() { static std::string s; return s; }

/* "ui song": what the DLL wants to hear next. It goes by religion and era. */
inline void nextSong(void* game, void* globals, bool now = false)
{
    if (!leaderSong().empty()) {
        char l[200];
        _snprintf(l, sizeof l, "SONG 0 %s", leaderSong().c_str());
        line(l);
        return;
    }
    HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
    typedef int (__thiscall *Next)(const void*, int, int);
    typedef int (__thiscall *Space)(const void*);
    static Next  next  = (Next)GetProcAddress(h, "?getNextSoundtrack@CvGame@@QBEHW4EraTypes@@H@Z");
    static Space space = (Space)GetProcAddress(h, "?getSoundtrackSpace@CvGame@@QBEHXZ");
    static int last = -1, played = 0;
    int id = -1, wait = 1;
    /* Songs are drawn with the generator that isn't part of the game's own
     * state. Nobody has seeded it yet: every game would begin the same way. */
    if (!played && globals) {
        typedef void* (__thiscall *Rand)(void*);
        typedef void (__thiscall *Init)(void*, unsigned long);
        Rand rand = (Rand)GetProcAddress(h, "?getASyncRand@CvGlobals@@QAEAAVCvRandom@@XZ");
        Init init = (Init)GetProcAddress(h, "?init@CvRandom@@QAEXK@Z");
        if (rand && init) init(rand(globals), GetTickCount());
        else fprintf(stderr, "[sound] can't seed the song choice\n");
    }
    /* Tests: a short sound for a first song, and no long wait for the second. */
    const char* test = getenv("CV4_SONG_TEST");
    if (next && space && game) {
        /* A choice of several: not the same one twice running. */
        for (int i = 0; i < 4 && (id < 0 || id == last); ++i) id = next(game, 0, last);
        if (played++) wait = space(game);
        last = id;
    }
    if (test) wait = 1;
    if (now) wait = 0;
    const char* s = test && played == 1 ? test : name(id, AUDIOTAG_2DSCRIPT);
    char b[200];
    _snprintf(b, sizeof b, "SONG %d %s", wait, s[0] ? s : "-");
    line(b);
    fprintf(stderr, "[sound] %s\n", b);
}

inline void talk(const char* script, void* game, void* globals)
{
    const bool was = !leaderSong().empty();
    leaderSong() = script && strlen(script) < 100 ? script : "";
    if (was || !leaderSong().empty()) nextSong(game, globals, true);
}

/* What the land sounds like, and the city on the city screen. */
inline void land(void* map, void* (__thiscall *plotAt)(const void*, int, int), int w, int h)
{
    typedef int (__thiscall *Fn)(const void*);
    static Fn of = (Fn)GetProcAddress(GetModuleHandleA("CvGameCoreDLL.dll"), "?getSoundScriptId@CvPlot@@QBEHXZ");
    static std::string sent;
    if (!of || !map || w <= 0 || h <= 0) return;
    std::vector<int> used;
    std::string cells;
    cells.reserve(w * h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        void* p = plotAt(map, x, y);
        const int id = p ? of(p) : -1;
        size_t i = 0;
        if (id >= 0) { while (i < used.size() && used[i] != id) ++i; if (i == used.size() && i < 40) used.push_back(id); }
        cells += id >= 0 && i < used.size() ? (char)('0' + i) : '.';
    }
    std::string l;
    char b[48];
    _snprintf(b, sizeof b, "LAND %d %d ", w, h);
    l = b;
    for (size_t i = 0; i < used.size(); ++i) { if (i) l += ","; l += name(used[i], AUDIOTAG_SOUNDSCAPE); }
    if (used.empty()) l += "-";
    l += " " + cells;
    if (l == sent) return;
    sent = l;
    pending() += l; pending() += "\n";
}
/* A step, a wheel, a wake: what each sounds like on each plot, as the DLL has it
 * (CvPlot::get3DAudioScriptFootstepIndex).
 *   STEPS w h types tags classes cells
 * `types` and `tags` are the two names every step has, by comma; a class is the
 * scripts for them ("-": the step's own name), classes are parted by '|'. */
inline void steps(void* globals, void* map, void* (__thiscall *plotAt)(const void*, int, int), int w, int h)
{
    typedef int* (__thiscall *Num)(void*);
    typedef const char* (__thiscall *Tag)(void*, int);              /* a VC7.1 std::string& */
    typedef int (__thiscall *Of)(const void*, int);
    HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
    static Num num  = (Num)GetProcAddress(m, "?getNumFootstepAudioTypes@CvGlobals@@QAEAAHXZ");
    static Tag type = (Tag)GetProcAddress(m, "?getFootstepAudioTypes@CvGlobals@@QAEAAVCvString@@H@Z");
    static Tag tag  = (Tag)GetProcAddress(m, "?getFootstepAudioTags@CvGlobals@@QAEAAVCvString@@H@Z");
    static Of  of   = (Of)GetProcAddress(m, "?get3DAudioScriptFootstepIndex@CvPlot@@QBEHH@Z");
    static std::string sent;
    if (!num || !type || !tag || !of || !globals || !map || w <= 0 || h <= 0) return;
    const int n = *num(globals);
    if (n <= 0 || n > 200) return;
    std::map<std::vector<int>, int> classes;
    std::vector<int> v(n);
    std::string cells, list;
    cells.reserve(w * h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        void* p = plotAt(map, x, y);
        for (int i = 0; i < n; ++i) v[i] = p ? of(p, i) : -1;
        std::map<std::vector<int>, int>::iterator it = classes.find(v);
        if (it == classes.end()) {
            if (classes.size() >= 60) { cells += '.'; continue; }
            it = classes.insert(std::make_pair(v, (int)classes.size())).first;
            if (!list.empty()) list += "|";
            for (int i = 0; i < n; ++i) {
                const char* s = name(v[i], AUDIOTAG_3DSCRIPT);
                if (i) list += ",";
                list += s[0] ? s : "-";
            }
        }
        cells += (char)('0' + it->second);
    }
    char b[48];
    _snprintf(b, sizeof b, "STEPS %d %d ", w, h);
    std::string l = b;
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < n; ++i) {
            const char* s = (k ? tag : type)(globals, i);
            const char* t = *(const unsigned*)(s + 24) >= 16 ? *(const char* const*)(s + 4) : s + 4;
            if (i) l += ",";
            l += t[0] ? t : "-";
        }
        l += " ";
    }
    l += list + " " + cells;
    if (l == sent) return;
    sent = l;
    pending() += l; pending() += "\n";
}
/* Places with a sound of their own that the player sees now: cities with their
 * bustle and their leader's music, and villages.
 *   TOWNS x,y,soundscape,music ...      HUTS x,y ...     "-" for none */
inline void places(const void* game, void* map, void* (__thiscall *plotAt)(const void*, int, int), int w, int h)
{
    typedef void* (__thiscall *City)(const void*);
    typedef int (__thiscall *Num)(const void*);
    typedef bool (__thiscall *Seen)(const void*, int, bool);
    typedef bool (__thiscall *Goody)(const void*, int);
    typedef bool (__thiscall *Vis)(const void*, bool);
    HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
    static City  cityOf = (City)GetProcAddress(m, "?getPlotCity@CvPlot@@QBEPAVCvCity@@XZ");
    static Num   scape  = (Num)GetProcAddress(m, "?getSoundscapeScriptId@CvCity@@QBEHXZ");
    static Num   song   = (Num)GetProcAddress(m, "?getMusicScriptId@CvCity@@QBEHXZ");
    static Num   team   = (Num)GetProcAddress(m, "?getActiveTeam@CvGame@@QBE?AW4TeamTypes@@XZ");
    static Seen  seen   = (Seen)GetProcAddress(m, "?isVisible@CvCity@@QBE_NW4TeamTypes@@_N@Z");
    static Goody goody  = (Goody)GetProcAddress(m, "?isGoody@CvPlot@@QBE_NW4TeamTypes@@@Z");
    static Vis   vis    = (Vis)GetProcAddress(m, "?isActiveVisible@CvPlot@@QBE_N_N@Z");
    static std::string sent;
    if (!cityOf || !scape || !song || !team || !seen || !goody || !vis || !game || !map) return;
    const int t = team(game);
    if (t < 0) return;
    std::string a = "TOWNS", g = "HUTS";
    char b[320];
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        void* p = plotAt(map, x, y);
        if (!p) continue;
        if (void* c = cityOf(p)) {
            if (!seen(c, t, false)) continue;
            const char* s = name(scape(c), AUDIOTAG_SOUNDSCAPE);
            const char* u = name(song(c), AUDIOTAG_2DSCRIPT);
            _snprintf(b, sizeof b, " %d,%d,%.100s,%.100s", x, y, s[0] ? s : "-", u[0] ? u : "-");
            a += b;
        } else if (goody(p, -1) && vis(p, false)) { _snprintf(b, sizeof b, " %d,%d", x, y); g += b; }
    }
    a += "\n"; a += g; a += "\n";
    if (a == sent) return;
    sent = a;
    pending() += a;
}
inline void city(const void* c)
{
    typedef int (__thiscall *Fn)(const void*);
    static Fn of = (Fn)GetProcAddress(GetModuleHandleA("CvGameCoreDLL.dll"), "?getSoundscapeScriptId@CvCity@@QBEHXZ");
    static std::string sent = "-";
    const char* s = c && of ? name(of(c), AUDIOTAG_SOUNDSCAPE) : "";
    if (!s[0]) s = "-";
    if (sent == s) return;
    sent = s;
    line((std::string("CITY ") + s).c_str());
}
/* The voice a unit answers with when it is chosen. */
inline void chosen(const void* unit, float x, float y)
{
    typedef int (__thiscall *Fn)(const void*);
    static Fn of = (Fn)GetProcAddress(GetModuleHandleA("CvGameCoreDLL.dll"), "?getSelectionSoundScript@CvUnit@@QBEHXZ");
    if (!of || !unit) return;
    NiPoint3 at; at.x = x; at.y = y; at.z = 0;
    play(name(of(unit), AUDIOTAG_3DSCRIPT), at);
}

} /* namespace cv4sound */
