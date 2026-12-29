/* Cv4Scenario.h - what a scenario and a hot seat game add to the start sequence in
 * main.cpp. The file is read and applied by cv4_scenario.py. */
#ifndef CV4_MODHOST_SCENARIO_H
#define CV4_MODHOST_SCENARIO_H

#include "Cv4DllProc.h"
#include <windows.h>
#include <string>
#include "cv4_setup_bridge.h"

namespace cv4scenario {

/* Runs cv4_scenario.<what>() and reports an exception. */
inline bool run(const std::string& what)
{
    const std::string note = cv4bridge::tempPath("cv4_scenario.err");
    DeleteFileA(note.c_str());
    const std::string call = what.find('(') == std::string::npos ? what + "()" : what;
    cv4bridge::runPython("import sys, cv4_scenario\n"
                         "try: cv4_scenario." + call + "\n"
                         "except:\n"
                         "    import traceback\n"
                         "    open(" + cv4bridge::pyQuote(note) + ", 'w').write('%s\\n%s' % (sys.exc_info()[1], traceback.format_exc()))\n");
    const std::string err = cv4bridge::readFile(note.c_str());
    if (!err.empty()) fprintf(stderr, "[scenario] %s\n", err.c_str());
    return err.empty();
}

/* Fills cv4setup::current() from the chosen file. Returns what went wrong. */
inline std::string prepare()
{
    cv4setup::GameParams& g = cv4setup::current();
    const std::string out = cv4bridge::tempPath("cv4_scenario.tsv");
    DeleteFileA(out.c_str());
    char b[64];
    _snprintf(b, sizeof b, ", %d, %d, ", g.humanSlot, g.handicap == cv4setup::kUnset ? 4 : g.handicap);
    if (!run("prepare(" + cv4bridge::pyQuote(g.scenario) + b + cv4bridge::pyQuote(out) + ")")) {
        const std::string e = cv4bridge::readFile(cv4bridge::tempPath("cv4_scenario.err").c_str());
        return e.substr(0, e.find('\n'));
    }
    const std::string set = cv4bridge::readFile(out.c_str());
    std::string warn;
    if (set.empty() || !cv4setup::parseStartGame(set.c_str(), &g, &warn)) return "the file can't be read";
    if (!warn.empty()) fprintf(stderr, "[scenario] %s\n", warn.c_str());
    return "";
}

typedef void (__thiscall *SetFn)(void*, int);
typedef void (__thiscall *Set2Fn)(void*, int, int);
typedef void (__thiscall *SetTextFn)(void*, int, const CvWString&);
template <class F> inline F get(HMODULE h, const char* name)
{
    F f = (F)cv4::proc(h, name);
    if (!f) fprintf(stderr, "[start] (optional) missing %s\n", name);
    return f;
}

/* The kind of game, and what only a scenario sets. */
inline void setGame(HMODULE h, void* ic)
{
    const cv4setup::GameParams& g = cv4setup::current();
    int humans = 0;
    for (size_t i = 0; i < g.slots.size(); ++i) humans += g.slots[i].human;
    const bool sc = !g.scenario.empty(), hot = g.hotseat && humans > 1;
    const int type = hot ? (sc ? 7 : 6) : (sc ? 1 : 0);        /* GameType, CvEnums.h */
    if (SetFn f = get<SetFn>(h, "?setType@CvInitCore@@QAEXW4GameType@@@Z")) f(ic, type);
    if (!sc) return;
    const struct { const char* name; int v; } set[] = {
        { "?setGameTurn@CvInitCore@@QAEXH@Z", g.gameturn }, { "?setMaxTurns@CvInitCore@@QAEXH@Z", g.maxturns },
        { "?setMaxCityElimination@CvInitCore@@QAEXH@Z", g.cityelim },
        { "?setNumAdvancedStartPoints@CvInitCore@@QAEXH@Z", g.points }, { "?setTargetScore@CvInitCore@@QAEXH@Z", g.targetscore } };
    for (int i = 0; i < 5; ++i) if (set[i].v >= 0) if (SetFn f = get<SetFn>(h, set[i].name)) f(ic, set[i].v);
    if (!g.forces.empty())
        if (Set2Fn f = get<Set2Fn>(h, "?setForceControl@CvInitCore@@QAEXW4ForceControlTypes@@_N@Z"))
            for (size_t i = 0; i < g.forces.size(); ++i) f(ic, g.forces[i], 1);
}

/* What only a scenario says about a player. After its civilization is set. */
inline void setSlot(HMODULE h, void* ic, int s, const cv4setup::SlotCfg& c)
{
    if (cv4setup::current().scenario.empty()) return;
    if (c.color >= 0) if (Set2Fn f = get<Set2Fn>(h, "?setColor@CvInitCore@@QAEXW4PlayerTypes@@W4PlayerColorTypes@@@Z")) f(ic, s, c.color);
    if (c.art >= 0)   if (Set2Fn f = get<Set2Fn>(h, "?setArtStyle@CvInitCore@@QAEXW4PlayerTypes@@W4ArtStyleTypes@@@Z")) f(ic, s, c.art);
    if (Set2Fn f = get<Set2Fn>(h, "?setPlayableCiv@CvInitCore@@QAEXW4PlayerTypes@@_N@Z"))    f(ic, s, c.playable != 0);
    if (Set2Fn f = get<Set2Fn>(h, "?setMinorNationCiv@CvInitCore@@QAEXW4PlayerTypes@@_N@Z")) f(ic, s, c.minor != 0);
    if (Set2Fn f = get<Set2Fn>(h, "?setWhiteFlag@CvInitCore@@QAEXW4PlayerTypes@@_N@Z"))      f(ic, s, c.white != 0);
    const struct { const char* name; const std::string* v; } text[] = {
        { "?setCivDescription@CvInitCore@@QAEXW4PlayerTypes@@ABVCvWString@@@Z", &c.desc },
        { "?setCivShortDesc@CvInitCore@@QAEXW4PlayerTypes@@ABVCvWString@@@Z", &c.shortDesc },
        { "?setCivAdjective@CvInitCore@@QAEXW4PlayerTypes@@ABVCvWString@@@Z", &c.adjective },
        { "?setLeaderName@CvInitCore@@QAEXW4PlayerTypes@@ABVCvWString@@@Z", &c.leaderName },
        { "?setFlagDecal@CvInitCore@@QAEXW4PlayerTypes@@ABVCvWString@@@Z", &c.decal } };
    for (int i = 0; i < 5; ++i) {
        if (text[i].v->empty()) continue;
        SetTextFn f = get<SetTextFn>(h, text[i].name);
        if (!f) continue;
        wchar_t w[256];
        const int n = MultiByteToWideChar(CP_UTF8, 0, text[i].v->c_str(), -1, w, 255);
        w[n > 0 ? n : 0] = 0;
        CvWString str(w);
        f(ic, s, str);
    }
}

} /* namespace cv4scenario */

#endif
