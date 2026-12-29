/* cv4_gamesetup.h — the new-game configuration ModHost applies to CvInitCore.
 *
 * This replaces the hardcoded `pathA::WORLD_STANDARD / CLIMATE_TEMPERATE /
 * HANDICAP_NOBLE / civ = -1` fixture that used to live inline in the boot
 * path. Everything here arrives from the engine's setup screen as a
 * "startgame k=v<TAB>k=v..." POLL_MENU_ACTION reply.
 *
 * UNSET vs CHOSEN: every scalar defaults to kUnset (-1) and the boot path
 * only calls the corresponding CvInitCore setter when a value was actually
 * chosen. That matters — the DLL derives its own defaults from
 * GlobalDefines (STANDARD_WORLDSIZE etc.) and the XML, and writing a
 * guessed constant over them is exactly the hardcoding we're removing.
 * `players` == kUnset means "use the world size's <iDefaultPlayers>".
 *
 * Values are indices into the mod's own info arrays, resolved by the engine
 * from the SETUP_DATA enumeration — never baked-in enum constants, which
 * shift between mods (AoE has 7 world sizes and 8+ handicaps where vanilla
 * BTS has 6 and 9 respectively).
 */
#ifndef CV4_MODHOST_GAMESETUP_H
#define CV4_MODHOST_GAMESETUP_H

#include <string>
#include <vector>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

namespace cv4setup {

enum { kUnset = -1 };

/* Per-player-slot choices. A slot with `status` == kClosed is not in the
 * game at all; the DLL still needs every slot up to MAX_PLAYERS reset, but
 * only active ones get a civ/leader. */
struct SlotCfg
{
    int  civ;         /* CivilizationTypes index, kUnset = random */
    int  leader;      /* LeaderHeadTypes index,   kUnset = random */
    int  team;        /* TeamTypes index,         kUnset = own team */
    int  handicap;    /* HandicapTypes index,     kUnset = game handicap */
    bool human;
    /* Scenarios only. */
    bool closed;
    int  color, art, playable, minor, white;
    std::string desc, shortDesc, adjective, leaderName, decal;   /* UTF-8 or text keys */

    SlotCfg() : civ(kUnset), leader(kUnset), team(kUnset),
                handicap(kUnset), human(false), closed(false), color(kUnset),
                art(kUnset), playable(1), minor(0), white(0) {}
};

struct GameParams
{
    /* Map script module stem, e.g. "ErebusContinent". Empty = let the DLL
     * generate with its C++ fallback (all-PLOT_LAND), which is what the
     * pre-setup-screen boot did. */
    std::string script;

    int worldsize;
    int climate;
    int sealevel;
    int era;
    int gamespeed;
    int turntimer;
    int calendar;
    int handicap;      /* difficulty applied to every slot lacking its own */
    int players;       /* total active civs INCLUDING the human */
    int multiplier;    /* AoE world-size multiplier; kUnset = leave at 1 */
    int humanSlot;
    bool hotseat;
    std::string scenario;   /* the file, when a scenario is played */
    int gameturn, maxturns, cityelim, points, targetscore;
    std::vector<int> forces;                             /* ForceControlTypes */

    std::vector<SlotCfg>                slots;
    std::vector<std::pair<int, bool> >  options;     /* GameOptionTypes */
    std::vector<std::pair<int, bool> >  victories;   /* VictoryTypes    */
    std::vector<std::pair<int, int> >   mapOptions;  /* custom map opts */

    bool configured;   /* true once a startgame request has been parsed */

    GameParams() { reset(); }

    void reset()
    {
        script.clear();
        worldsize = climate = sealevel = era = kUnset;
        gamespeed = turntimer = calendar = kUnset;
        handicap  = players   = multiplier = kUnset;
        humanSlot = 0;
        hotseat = false;
        scenario.clear();
        gameturn = maxturns = cityelim = points = targetscore = kUnset;
        forces.clear();
        slots.clear();
        options.clear();
        victories.clear();
        mapOptions.clear();
        configured = false;
    }

    /* Grow `slots` so index i exists. */
    SlotCfg& slot(int i)
    {
        if (i < 0) i = 0;
        while ((int)slots.size() <= i) slots.push_back(SlotCfg());
        return slots[(size_t)i];
    }

    /* Number of slots the caller should configure as active, or kUnset to
     * say "derive it" (the boot path then uses the world size's own
     * <iDefaultPlayers>).
     *
     * Deliberately NOT slots.size(): that only records how far the engine
     * indexed its per-slot keys. The setup screen sends civ0/leader0 for
     * the human and nothing for the AI slots, so trusting slots.size()
     * would start a one-player game. */
    int activeSlots() const
    {
        if (players != kUnset && players > 0) return players;
        return kUnset;
    }
};

/* Process-wide selection. Written by the poll handler, read by the boot
 * path, the Utility facade (getMapScriptName) and the Python facade
 * (getMapScriptModule). Single-threaded by construction — everything runs
 * on the embedding thread. */
inline GameParams& current()
{
    static GameParams g;
    return g;
}

/* ── Parsing ──
 * Input is the payload after "startgame ": tab-separated `key=value`
 * pairs. Unknown keys are ignored (forward compatibility with a newer
 * engine), malformed ones are reported but don't abort the parse — a
 * partial configuration still beats refusing to start.
 */
inline bool parseStartGame(const char* payload, GameParams* out, std::string* warn)
{
    if (!out) return false;
    out->reset();
    if (!payload) return false;

    std::string w;
    std::string s(payload);
    size_t pos = 0;
    int fields = 0;

    while (pos <= s.size()) {
        size_t tab = s.find('\t', pos);
        std::string tok = s.substr(pos, (tab == std::string::npos)
                                        ? std::string::npos : tab - pos);
        pos = (tab == std::string::npos) ? s.size() + 1 : tab + 1;
        if (tok.empty()) continue;

        size_t eq = tok.find('=');
        if (eq == std::string::npos) { w += "no '=' in '" + tok + "'; "; continue; }
        std::string key = tok.substr(0, eq);
        std::string val = tok.substr(eq + 1);
        ++fields;

        /* Indexed keys: civ<N>, leader<N>, team<N>, hcap<N>, opt<N>,
         * vic<N>, mapopt<N>. Split the trailing digits off the name. */
        size_t digit = key.size();
        while (digit > 0 && key[digit - 1] >= '0' && key[digit - 1] <= '9') --digit;
        std::string base = key.substr(0, digit);
        int idx = (digit < key.size()) ? atoi(key.c_str() + digit) : -1;
        int    iv = atoi(val.c_str());
        bool   bv = (iv != 0);

        if      (base == "script")     out->script     = val;
        else if (base == "worldsize")  out->worldsize  = iv;
        else if (base == "climate")    out->climate    = iv;
        else if (base == "sealevel")   out->sealevel   = iv;
        else if (base == "era")        out->era        = iv;
        else if (base == "gamespeed")  out->gamespeed  = iv;
        else if (base == "turntimer")  out->turntimer  = iv;
        else if (base == "calendar")   out->calendar   = iv;
        else if (base == "handicap")   out->handicap   = iv;
        else if (base == "players")    out->players    = iv;
        else if (base == "multiplier") out->multiplier = (iv > 0 ? iv : 1);
        else if (base == "humanslot")  out->humanSlot  = (iv >= 0 ? iv : 0);
        else if (base == "hotseat")    out->hotseat    = bv;
        else if (base == "scenario")   out->scenario   = val;
        else if (base == "gameturn")   out->gameturn   = iv;
        else if (base == "maxturns")   out->maxturns   = iv;
        else if (base == "cityelim")   out->cityelim   = iv;
        else if (base == "points")     out->points     = iv;
        else if (base == "targetscore") out->targetscore = iv;
        else if (base == "force"  && idx >= 0) out->forces.push_back(idx);
        else if (base == "human"  && idx >= 0) out->slot(idx).human    = bv;
        else if (base == "closed" && idx >= 0) out->slot(idx).closed   = bv;
        else if (base == "color"  && idx >= 0) out->slot(idx).color    = iv;
        else if (base == "art"    && idx >= 0) out->slot(idx).art      = iv;
        else if (base == "playable" && idx >= 0) out->slot(idx).playable = iv;
        else if (base == "minor"  && idx >= 0) out->slot(idx).minor    = iv;
        else if (base == "white"  && idx >= 0) out->slot(idx).white    = iv;
        else if (base == "desc"   && idx >= 0) out->slot(idx).desc       = val;
        else if (base == "short"  && idx >= 0) out->slot(idx).shortDesc  = val;
        else if (base == "adj"    && idx >= 0) out->slot(idx).adjective  = val;
        else if (base == "lname"  && idx >= 0) out->slot(idx).leaderName = val;
        else if (base == "decal"  && idx >= 0) out->slot(idx).decal      = val;
        else if (base == "civ"    && idx >= 0) out->slot(idx).civ      = iv;
        else if (base == "leader" && idx >= 0) out->slot(idx).leader   = iv;
        else if (base == "team"   && idx >= 0) out->slot(idx).team     = iv;
        else if (base == "hcap"   && idx >= 0) out->slot(idx).handicap = iv;
        else if (base == "opt"    && idx >= 0) out->options.push_back(std::make_pair(idx, bv));
        else if (base == "vic"    && idx >= 0) out->victories.push_back(std::make_pair(idx, bv));
        else if (base == "mapopt" && idx >= 0) out->mapOptions.push_back(std::make_pair(idx, iv));
        else w += "unknown key '" + key + "'; ";
    }

    /* Somebody has to be human: the first one named, else humanSlot. */
    int first = -1;
    for (size_t i = 0; i < out->slots.size() && first < 0; ++i) if (out->slots[i].human) first = (int)i;
    if (first < 0) out->slot(out->humanSlot).human = true;
    else if (!out->slot(out->humanSlot).human) out->humanSlot = first;

    out->configured = (fields > 0);
    if (warn) *warn = w;
    return out->configured;
}

/* Render the active configuration for the log — the single most useful line
 * when a generated map comes out wrong. */
inline std::string describe(const GameParams& p)
{
    char b[512];
    _snprintf(b, sizeof b,
              "script='%s' worldsize=%d mult=%d climate=%d sealevel=%d era=%d "
              "speed=%d handicap=%d players=%d slots=%d opts=%d vics=%d mapopts=%d%s%s",
              p.script.c_str(), p.worldsize, p.multiplier, p.climate, p.sealevel,
              p.era, p.gamespeed, p.handicap, p.players, (int)p.slots.size(),
              (int)p.options.size(), (int)p.victories.size(),
              (int)p.mapOptions.size(), p.hotseat ? " hot seat" : "",
              p.scenario.empty() ? "" : " scenario");
    b[sizeof b - 1] = 0;
    return std::string(b);
}

} /* namespace cv4setup */

#endif /* CV4_MODHOST_GAMESETUP_H */
