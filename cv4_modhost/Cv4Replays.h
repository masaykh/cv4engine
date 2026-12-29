/* Replays: the end of a game, kept as a file, and the list of all of them (the
 * Hall of Fame). The DLL writes and reads the contents, the EXE owns the files:
 * "...\My Games\Beyond the Sword\Replays\<leader>_Turn_0350_<n>.CivBeyondSwordReplay".
 *
 * Inside is a finished picture of the map, 512 x 512 DXT1, north on top and
 * squeezed to a square. The DLL copies it from getMinimapBaseTexture(); ours is
 * painted by cv4_end.py just before. */
#ifndef CV4_REPLAYS_H
#define CV4_REPLAYS_H
#include "Cv4DllProc.h"
#include <algorithm>
#include <string>
#include <vector>
#include "Cv4SaveRequests.h"
#include "Cv4SaveLoad.h"

class CvReplayInfo;

namespace cv4replays {

enum { PICTURE = 512 * 512 / 2 };
inline std::string& pixels() { static std::string s(PICTURE, '\0'); return s; }

/* What tells one replay from another, so the script can find its file. */
struct Known { std::string path; int messages, turn, score; };
inline std::vector<Known>& known() { static std::vector<Known> v; return v; }

/* Next to "Saves"; in tests inside the folder given for them. */
inline std::string folder()
{
    const std::string d = cv4saves::folder();
    const size_t cut = d.rfind("\\Saves\\");
    return (cut == std::string::npos || getenv("CV4_SAVE_DIR") ? d : d.substr(0, cut)) + "\\Replays";
}

inline FARPROC fn(const char* name)
{
    HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
    FARPROC p = m ? cv4::proc(m, name) : 0;
    if (!p) fprintf(stderr, "[replay] %s missing\n", name);
    return p;
}
inline int ask(const void* p, const char* name)
{
    typedef int (__thiscall *Get)(const void*);
    Get f = (Get)fn(name);
    return f ? f(p) : -1;
}
/* True while the DLL fills in a replay: only then it is told the mod's name. */
inline bool& naming() { static bool b = false; return b; }

struct Virtual { virtual ~Virtual() {} };
inline void drop(void* p) { delete (Virtual*)p; }        /* in the DLL, back to our free() */

inline void* fresh()
{
    typedef void* (__thiscall *New)(void*);
    New make = (New)fn("??0CvReplayInfo@@QAE@XZ");
    if (!make) return 0;
    void* p = calloc(1, 2048);                           /* more than it needs; the DLL frees it */
    return p ? make(p) : 0;
}
inline Known about(const void* p, const std::string& path)
{
    Known k;
    k.path = path;
    k.messages = ask(p, "?getNumReplayMessages@CvReplayInfo@@QBEIXZ");
    k.turn     = ask(p, "?getFinalTurn@CvReplayInfo@@QBEHXZ");
    k.score    = ask(p, "?getNormalizedScore@CvReplayInfo@@QBEHXZ");
    return k;
}

/* The screens look these numbers up without checking them. */
inline bool usable(const void* p, void* globals)
{
    typedef const char* (__thiscall *Name)(const void*);
    Name mod = (Name)fn("?getModName@CvReplayInfo@@QBEPBDXZ");
    const char* m = mod ? mod(p) : 0;
    if (!m || _stricmp(m, cv4saves::modName().c_str()) != 0) return false;
    static const char* const pair[][2] = {
        { "?getDifficulty@CvReplayInfo@@QBE?AW4HandicapTypes@@XZ", "?getNumHandicapInfos@CvGlobals@@QAEHXZ" },
        { "?getWorldSize@CvReplayInfo@@QBE?AW4WorldSizeTypes@@XZ", "?getNumWorldInfos@CvGlobals@@QAEHXZ" },
        { "?getEra@CvReplayInfo@@QBE?AW4EraTypes@@XZ",             "?getNumEraInfos@CvGlobals@@QAEHXZ" },
        { "?getGameSpeed@CvReplayInfo@@QBE?AW4GameSpeedTypes@@XZ", "?getNumGameSpeedInfos@CvGlobals@@QAEHXZ" },
    };
    for (int i = 0; i < 4; ++i) {
        const int v = ask(p, pair[i][0]);
        if (v < 0 || v >= ask(globals, pair[i][1])) return false;
    }
    return ask(p, "?getVictoryType@CvReplayInfo@@QBE?AW4VictoryTypes@@XZ") < ask(globals, "?getNumVictoryInfos@CvGlobals@@QAEHXZ")
        && ask(p, "?getNumPlayers@CvReplayInfo@@QBEHXZ") > 0;
}

/* No C++ objects in these: SEH and unwinding don't mix in one function. */
inline bool readRaw(void* p, const char* path)
{
    __try { return cv4::replay_read(p, path); }
    __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(stderr, "[replay] reading RAISED 0x%08lx\n", GetExceptionCode()); return false; }
}
inline bool writeRaw(void* p, int player, const char* path)
{
    typedef void (__thiscall *Create)(void*, int);
    Create create = (Create)fn("?createInfo@CvReplayInfo@@QAEXW4PlayerTypes@@@Z");
    if (!create) return false;
    naming() = true;
    __try { create(p, player); naming() = false; return cv4::replay_write(p, path); }
    __except (EXCEPTION_EXECUTE_HANDLER) { naming() = false; fprintf(stderr, "[replay] writing RAISED 0x%08lx\n", GetExceptionCode()); return false; }
}

inline int load(std::vector<CvReplayInfo*>& out, void* globals)
{
    std::vector<std::string> names;
    const std::string dir = folder();
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((dir + "\\*.CivBeyondSwordReplay").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do names.push_back(f.cFileName); while (FindNextFileA(h, &f));
        FindClose(h);
    }
    std::sort(names.begin(), names.end());
    known().clear();
    for (size_t i = 0; i < names.size(); ++i) {
        const std::string path = dir + "\\" + names[i];
        void* p = fresh();
        if (!p) break;
        if (readRaw(p, path.c_str()) && usable(p, globals)) {
            out.push_back((CvReplayInfo*)p);
            known().push_back(about(p, path));
        } else {
            fprintf(stderr, "[replay] left out: %s\n", names[i].c_str());
            drop(p);
        }
    }
    fprintf(stderr, "[replay] %u of %u files are of this mod\n", (unsigned)out.size(), (unsigned)names.size());
    return (int)out.size();
}

/* Keeps the game as it stands: in a file, and in the game for its last screens. */
inline bool save(void* game, int player, const std::string& path)
{
    typedef void (__thiscall *Set)(void*, void*);
    Set set = (Set)fn("?setReplayInfo@CvGame@@QAEXPAVCvReplayInfo@@@Z");
    void* p = set ? fresh() : 0;
    if (!p) return false;
    const bool ok = writeRaw(p, player, path.c_str());
    if (ok) known().push_back(about(p, path));
    set(game, p);                                        /* the DLL owns it now */
    fprintf(stderr, "[replay] %s: %s\n", ok ? "written" : "NOT written", path.c_str());
    return ok;
}

} /* namespace cv4replays */
#endif
