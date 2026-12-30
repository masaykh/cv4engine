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

/* A number from the original's settings file. */
inline int setting(const char* key, int preset)
{
    if (getenv("CV4_SAVE_DIR")) return preset;
    std::string p = folder();
    const size_t cut = p.rfind("\\Saves\\");
    if (cut == std::string::npos) return preset;
    p = p.substr(0, cut) + "\\CivilizationIV.ini";
    return (int)GetPrivateProfileIntA("CONFIG", key, preset, p.c_str());
}

/* "CheatCode = chipotle" in the original's settings file turns the testing keys on
 * (Ctrl+Z shows the whole map; the mod's own keys, such as auto play, follow).
 * CV4_CHEATS=1 does the same for tests, which have no settings file. */
inline bool cheatCode()
{
    if (const char* e = getenv("CV4_CHEATS")) return atoi(e) != 0;
    if (getenv("CV4_SAVE_DIR")) return false;
    std::string p = folder();
    const size_t cut = p.rfind("\\Saves\\");
    if (cut == std::string::npos) return false;
    p = p.substr(0, cut) + "\\CivilizationIV.ini";
    char b[64] = { 0 };
    GetPrivateProfileStringA("CONFIG", "CheatCode", "", b, sizeof b, p.c_str());
    return lstrcmpiA(b, "chipotle") == 0;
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
