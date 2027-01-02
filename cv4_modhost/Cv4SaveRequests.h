/* Saving and loading, as asked for by the DLL, the scripts and the player.
 *
 * The DLL asks in the middle of its own work (AutoSave at the end of doTurn),
 * so a request is only noted here. main.cpp acts on it between two ticks, when
 * the player is to move and nothing is half done.
 *
 * A game can't be loaded into a DLL that already ran one. Loading, and leaving
 * for the main menu, therefore start this program anew for the same window:
 * see restart_host() in main.cpp. */
#ifndef CV4_SAVE_REQUESTS_H
#define CV4_SAVE_REQUESTS_H
#include "../cv4_ipc/cv4_settings.h"
#include "Cv4DllProc.h"
#include <string>
#include <utility>
#include <vector>
#include "cv4_iface_defaults.h"
#include "cv4_ipc.h"
#include "Cv4SaveLoad.h"

namespace cv4saves {

enum { ASK_SAVE = 1, ASK_LOAD = 2, ASK_QUICK = 4, ASK_AUTO = 8, ASK_FIRST = 16 };
inline int& asked() { static int a = 0; return a; }              /* ASK_ bits, for cv4_saves.py */

inline std::string& savePath() { static std::string s; return s; }  /* write this file next */

struct Restart { bool want; std::string load, action; Restart() : want(false) {} };
inline Restart& restart() { static Restart r; return r; }

/* The original's folder ("...\Saves\single"). CV4_SAVE_DIR replaces it in tests. */
inline std::string folder()
{
    if (const char* t = getenv("CV4_SAVE_DIR")) return t;
    char b[MAX_PATH] = { 0 };
    typedef HRESULT (WINAPI *Fn)(HWND, int, HANDLE, DWORD, LPSTR);
    HMODULE m = LoadLibraryA("shell32.dll");
    Fn f = m ? (Fn)cv4::proc(m, "SHGetFolderPathA") : 0;
    if (!f || f(0, 5 /* CSIDL_PERSONAL */, 0, 0, b) != 0) return "";
    return std::string(b) + "\\My Games\\Beyond the Sword\\Saves\\single";
}
/* "Mods\\<name>\\", as it stands in a save. */
inline std::string& modName() { static std::string s; return s; }

/* Our settings file (cv4_ipc/cv4_settings.h) and the section of the mod that runs. */
inline std::string& settingsFile() { static std::string s; return s; }
inline std::string& settingsMod()  { static std::string s; return s; }

/* The original's settings file, "" in a test (tests must not depend on the player's). */
inline std::string iniFile()
{
    if (const char* e = getenv("CV4_INI")) return e;        /* a test's own */
    if (getenv("CV4_SAVE_DIR")) return "";
    std::string p = folder();
    const size_t cut = p.rfind("\\Saves\\");
    return cut == std::string::npos ? "" : p.substr(0, cut) + "\\CivilizationIV.ini";
}

/* At the start: makes our settings file the first time, quietly, from what the player
 * already has - our old cv4_options.txt beside it (all of it, under "default") and then
 * the original's CivilizationIV.ini for what that did not say - and gives the mod that
 * runs its section, empty: "played, nothing of its own". */
inline void settingsStart(const std::string& file, const std::string& mod)
{
    settingsFile() = file; settingsMod() = mod;
    cv4cfg::Doc doc;
    int r = cv4cfg::load(file, doc);
    bool changed = false;
    if (r < 0) {
        const std::string bad = file + ".bad";
        remove(bad.c_str());
        rename(file.c_str(), bad.c_str());
        fprintf(stderr, "[settings] %s could not be read: kept as %s, starting anew\n", file.c_str(), bad.c_str());
        doc.sections.clear(); r = 0;
    }
    if (r == 0) {
        cv4cfg::Section& def = doc.def();
        const size_t cut = file.find_last_of("\\/");
        const std::string old = (cut == std::string::npos ? std::string() : file.substr(0, cut + 1)) + "cv4_options.txt";
        int fromOld = 0, fromIni = 0;
        if (FILE* f = fopen(old.c_str(), "rb")) {
            char b[1024];
            while (fgets(b, sizeof b, f)) {
                std::string l = b;
                while (!l.empty() && (l[l.size() - 1] == '\n' || l[l.size() - 1] == '\r' || l[l.size() - 1] == ' ')) l.erase(l.size() - 1);
                const size_t s = l.find(' ');
                if (s == std::string::npos || s == 0) continue;
                def[l.substr(0, s)] = l.substr(s + 1); ++fromOld;
            }
            fclose(f);
        }
        const std::string ini = iniFile();
        if (!ini.empty() && GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES) {
            struct Ini {
                static std::string text(const std::string& ini, const char* key)
                { char b[128] = { 0 }; GetPrivateProfileStringA("CONFIG", key, "", b, sizeof b, ini.c_str()); return b; }
                static int num(const std::string& ini, const char* key) { return (int)GetPrivateProfileIntA("CONFIG", key, 0, ini.c_str()); }
            };
            /* Kept under the original's own names: what we read as it reads it. */
            static const char* const same[] = { "AutoSaveInterval", "MaxAutoSaves", "CheatCode", 0 };
            for (int i = 0; same[i]; ++i) {
                const std::string v = Ini::text(ini, same[i]);
                if (!v.empty() && !(v == "0" && !strcmp(same[i], "CheatCode")) && !def.count(same[i])) { def[same[i]] = v; ++fromIni; }
            }
            /* What we have a setting of our own for. */
            char b[64];
            if (!def.count("VIDEO_FULLSCREEN")) { def["VIDEO_FULLSCREEN"] = Ini::num(ini, "FullScreen") ? "1" : "0"; ++fromIni; }
            if (!def.count("MOUSE_SCROLLING"))  { def["MOUSE_SCROLLING"]  = Ini::num(ini, "MouseScrolling") ? "1" : "0"; ++fromIni; }
            const int w = Ini::num(ini, "ScreenWidth"), h = Ini::num(ini, "ScreenHeight"), aa = Ini::num(ini, "AntiAliasing");
            if (!def.count("VIDEO_SIZE") && w >= 800 && h >= 600) { sprintf(b, "%dx%d", w, h); def["VIDEO_SIZE"] = b; ++fromIni; }
            if (!def.count("VIDEO_SAMPLES") && (aa == 2 || aa == 4 || aa == 8 || aa == 16)) { sprintf(b, "%d", aa); def["VIDEO_SAMPLES"] = b; ++fromIni; }
        }
        fprintf(stderr, "[settings] first run: %s made (%d from cv4_options.txt, %d from CivilizationIV.ini)\n", file.c_str(), fromOld, fromIni);
        changed = true;
    }
    if (!mod.empty() && !doc.sections.count(mod)) { doc.sections[mod]; changed = true; }
    /* The game's folder, when the player was asked for it (play.cmd): kept, so that
     * they are asked once. It is a setting of the machine. */
    if (getenv("CV4_GAME_FOLDER_ASKED") && getenv("CIV4_DIR") && doc.def()["GameFolder"] != getenv("CIV4_DIR")) {
        doc.def()["GameFolder"] = getenv("CIV4_DIR"); changed = true;
        fprintf(stderr, "[settings] the game's folder is kept: %s\n", getenv("CIV4_DIR"));
    }
    if (changed && !cv4cfg::save(file, doc)) fprintf(stderr, "[settings] can't write %s\n", file.c_str());
}

/* A number the original keeps in CivilizationIV.ini, under the same name in our file. */
inline int setting(const char* key, int preset)
{
    cv4cfg::Doc doc;
    if (settingsFile().empty() || cv4cfg::load(settingsFile(), doc) != 1) return preset;
    const std::string* v = cv4cfg::find(doc, settingsMod(), key);
    return v ? atoi(v->c_str()) : preset;
}

/* "CheatCode": "chipotle" in our settings file (taken over from the original's
 * CivilizationIV.ini at the first run) turns the testing keys on (Ctrl+Z shows the
 * whole map; the mod's own keys, such as auto play, follow). CV4_CHEATS=1 does the
 * same for tests. */
inline bool cheatCode()
{
    if (const char* e = getenv("CV4_CHEATS")) return atoi(e) != 0;
    cv4cfg::Doc doc;
    if (settingsFile().empty() || cv4cfg::load(settingsFile(), doc) != 1) return false;
    const std::string* v = cv4cfg::find(doc, settingsMod(), "CheatCode");
    return v && lstrcmpiA(v->c_str(), "chipotle") == 0;
}

} /* namespace cv4saves */

/* What the DLL asks of the EXE's engine and this host answers itself. */
class Cv4EngineLocal : public Cv4EngineDefault {
public:
    explicit Cv4EngineLocal(cv4_ipc_conn* c) : m_note(0), m_noteTo(0), m_globals(0) {}
    /* Where effects are reported: a line for the engine (cv4_ipc.h, "E"). */
    typedef void (*NoteFn)(void*, const char*);
    void tellEffects(NoteFn f, void* to, void* globals) { m_note = f; m_noteTo = to; m_globals = globals; self() = this; }
    /* The one the scripts' CyEngine speaks to. */
    static Cv4EngineLocal*& self() { static Cv4EngineLocal* s = 0; return s; }

    /* Cities with a Great Wall round their land: what the spell Sanctuary
     * raises. After loading, cv4_saves.walls() puts them back. */
    static std::vector<std::pair<int, int> >& walls() { static std::vector<std::pair<int, int> > v; return v; }
    static bool cityPlace(CvCity* c, std::pair<int, int>& at)
    {
        typedef int (__thiscall *Get)(const void*);
        HMODULE dll = GetModuleHandleA("CvGameCoreDLL.dll");
        Get x = (Get)cv4::proc(dll, "?getX@CvCity@@QBEHXZ"), y = (Get)cv4::proc(dll, "?getY@CvCity@@QBEHXZ");
        if (!c || !x || !y) return false;
        at = std::make_pair(x(c), y(c));
        return true;
    }
    virtual void AddGreatWall(CvCity* c)
    {
        std::pair<int, int> at;
        RemoveGreatWall(c);
        if (cityPlace(c, at)) walls().push_back(at);
    }
    virtual void RemoveGreatWall(CvCity* c)
    {
        std::pair<int, int> at;
        if (!cityPlace(c, at)) return;
        for (size_t i = walls().size(); i-- > 0; ) if (walls()[i] == at) walls().erase(walls().begin() + i);
    }

    /* Plots the rules mark for the player (CvGame::updateColoredPlots): the reach of a ranged unit, a city's
     * work area, places for a city. style -1: one plot of an area that gets a border; else a ring on the plot. */
    struct Mark { int x, y, layer, style; unsigned rgba; };
    static std::vector<Mark>& marks() { static std::vector<Mark> v; return v; }
    static unsigned rgbaOf(const NiColorA& c)
    {
        const float f[4] = { c.r, c.g, c.b, c.a }; unsigned v = 0;
        for (int i = 0; i < 4; ++i) { const float x = f[i] < 0 ? 0 : f[i] > 1 ? 1 : f[i]; v = v << 8 | (unsigned)(x * 255.0f + 0.5f); }
        return v;
    }
    static void dropMarks(int layer, bool area)
    {
        std::vector<Mark>& m = marks();
        for (size_t i = m.size(); i-- > 0; ) if (m[i].layer == layer && (m[i].style < 0) == area) m.erase(m.begin() + i);
    }
    virtual void addColoredPlot(int x, int y, const NiColorA& c, PlotStyles s, PlotLandscapeLayers l)
    { Mark m = { x, y, (int)l, (int)s < 0 ? 0 : (int)s, rgbaOf(c) }; marks().push_back(m); }
    virtual void clearColoredPlots(PlotLandscapeLayers l) { dropMarks((int)l, false); }
    virtual void fillAreaBorderPlot(int x, int y, const NiColorA& c, AreaBorderLayers l)
    { Mark m = { x, y, (int)l, -1, rgbaOf(c) }; marks().push_back(m); }
    virtual void clearAreaBorderPlots(AreaBorderLayers l) { dropMarks((int)l, true); }

    /* The DLL turns plots into points and back with these. */
    virtual void GetLandscapeGameDimensions(float& w, float& h)
    {
        int gw = 0, gh = 0;
        grid(gw, gh);
        w = 180.0f * gw; h = 180.0f * gh;
    }
    virtual void TriggerEffect(int effect, NiPoint3 at, float turn)
    {
        typedef void* (__thiscall *Info)(void*, int);
        typedef const char* (__thiscall *Type)(const void*);
        HMODULE dll = GetModuleHandleA("CvGameCoreDLL.dll");
        Info info = (Info)cv4::proc(dll, "?getEffectInfo@CvGlobals@@QAEAAVCvEffectInfo@@H@Z");
        Type type = (Type)cv4::proc(dll, "?getType@CvInfoBase@@QBEPBDXZ");
        int gw = 0, gh = 0;
        if (effect < 0 || !m_note || !m_globals || !info || !type || !grid(gw, gh)) return;
        void* e = info(m_globals, effect);
        const char* name = e ? type(e) : 0;
        if (!name || !*name) return;
        char b[200];
        _snprintf(b, sizeof b - 1, "E %s %d %d %.0f\n", name, (int)(at.x / 180.0f + gw * 0.5f),
                  (int)(at.y / 180.0f + gh * 0.5f), turn);
        b[sizeof b - 1] = 0;
        m_note(m_noteTo, b);
    }
    bool grid(int& w, int& h)
    {
        typedef void* (__thiscall *Map)(void*);
        typedef int (__thiscall *Get)(const void*);
        HMODULE dll = GetModuleHandleA("CvGameCoreDLL.dll");
        Map map = (Map)cv4::proc(dll, "?getMap@CvGlobals@@QAEAAVCvMap@@XZ");
        Get gw = (Get)cv4::proc(dll, "?getGridWidth@CvMap@@QBEHXZ"), gh = (Get)cv4::proc(dll, "?getGridHeight@CvMap@@QBEHXZ");
        void* m = m_globals && map ? map(m_globals) : 0;
        if (!m || !gw || !gh) return false;
        w = gw(m); h = gh(m);
        return w > 0 && h > 0;
    }
    virtual void AutoSave(bool bInitial) { cv4saves::asked() |= bInitial ? cv4saves::ASK_FIRST : cv4saves::ASK_AUTO; }
    virtual void SaveGame(CvString&, SaveGameTypes) { cv4saves::asked() |= cv4saves::ASK_SAVE; }
    virtual void addLandmark(CvPlot* plot, const wchar* caption)
    {
        typedef int (__thiscall *Get)(const void*);
        HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
        Get x = (Get)cv4::proc(h, "?getX@CvPlot@@QBEHXZ"), y = (Get)cv4::proc(h, "?getY@CvPlot@@QBEHXZ");
        if (!plot || !x || !y) return;
        cv4::MapSign s; s.kind = 0; s.x = x(plot); s.y = y(plot); s.player = -1;
        if (caption) s.text = caption;
        cv4::map_signs().push_back(s);
    }
    virtual void clearSigns() { cv4::map_signs().clear(); }
private:
    NoteFn m_note; void* m_noteTo; void* m_globals;
};
#endif
