#pragma once
/* What units do on the map, for the engine to animate.
 *
 * The DLL tells the EXE's entity interface when a unit walks or fights. Its
 * arguments are pointers into this process, so they are turned into ids and
 * coordinates here, at once: the unit may be gone a moment later. The live loop
 * posts the lines between ticks; nothing here waits for the engine.
 *
 * Line formats are in cv4_ipc.h, CV4_CTRL_METHOD_UNIT_EVENTS. */
#include "Cv4DllProc.h"
#include <map>
#include <string>
#include <vector>
#include <cstdio>
#include "cv4_iface_defaults.h"
#include "Cv4LiveInterface.h"

class Cv4UnitEvents : public Cv4EntityDefault
{
public:
    explicit Cv4UnitEvents(cv4_ipc_conn* c)
        : m_live(0), m_tried(false), m_ok(false), m_busyUntil(0), m_stepSecs(1.0f), m_combat(-2) {}

    void setInterface(Cv4LiveInterface* i) { m_live = i; }

    /* Lines gathered since the last take(). */
    const std::string& pending() const { return m_lines; }
    void note(const char* line) { m_lines += line; }
    std::string take() { std::string s; s.swap(m_lines); return s; }
    /* A battle the player can see is being shown until then (GetTickCount). */
    bool showingBattle() const { return m_busyUntil && (int)(m_busyUntil - GetTickCount()) > 0; }

    /* An entity is only ever handed back to us, so the unit is its own entity. */
    virtual void createUnitEntity(CvUnit* u)
    {
        if (bind() && u) m_setEntity(u, (CvEntity*)u);
    }
    virtual void destroyEntity(CvEntity*& e, bool)  { m_paths.erase((const void*)e); e = 0; }

    /* The engine works these out from the snapshots. Each used to be a round
     * trip to it, for every unit that moved. */
    virtual void removeEntity(CvEntity*)            {}
    virtual void addEntity(CvEntity*, uint)         {}
    virtual void setup(CvEntity*)                   {}
    virtual void setVisible(CvEntity*, bool)        {}
    virtual void createCityEntity(CvCity*)          {}
    virtual void updatePosition(CvEntity*)          {}
    virtual void setupFloodPlains(CvRiver*)         {}
    virtual void PlayAnimation(CvEntity*, AnimationTypes, float, bool, int, float, float) {}
    virtual void StopAnimation(CvEntity*, AnimationTypes) {}
    virtual void StopAnimation(CvEntity*)           {}
    virtual void NotifyEntity(CvUnitEntity*, MissionTypes) {}
    virtual void MoveTo(CvUnitEntity*, const CvPlot*) {}
    virtual void RemoveUnitFromBattle(CvUnit*)      {}
    virtual void showPromotionGlow(CvUnitEntity*, bool) {}
    virtual void updateEnemyGlow(CvUnitEntity*)     {}
    virtual void updatePromotionLayers(CvUnitEntity*) {}
    virtual void updateGraphicEra(CvUnitEntity*, EraTypes) {}
    virtual void SetSiegeTower(CvUnitEntity*, bool) {}
    virtual bool GetSiegeTower(CvUnitEntity*)       { return false; }
    virtual bool IsSelected(const CvEntity* e) const
    {
        return e && m_live && m_ok && m_live->isUnitSelected(m_owner(e), m_id(e));
    }

    /* A walk: one QueueMove per plot, then ExecuteMove. The DLL leaves the
     * second out when a group stops before its goal with moves left (advancing
     * after a battle, or the way is suddenly closed) and for some moves that
     * are no mission: finishMoves() after its step sends those off. */
    virtual void QueueMove(CvUnitEntity* e, const CvPlot* p)
    {
        if (e && p && bind()) m_paths[(const void*)e].push_back(p);
    }
    /* On to a plot nobody sees: as far as it was seen, it still walked. */
    virtual void SetPosition(CvUnitEntity* e, const CvPlot*) { walk((const void*)e, m_stepSecs); }
    void finishMoves() { while (!m_paths.empty()) walk(m_paths.begin()->first, m_stepSecs); }
    virtual void ExecuteMove(CvUnitEntity* e, float seconds, bool bCombat)
    {
        if (bCombat) { m_paths.erase((const void*)e); return; }
        if (seconds > 0.0f) m_stepSecs = seconds;
        walk((const void*)e, seconds);
    }

    virtual void AddMission(const CvMissionDefinition* d)
    {
        if (!d || !bind()) return;
        CvUnit* a = m_missionUnit(d, 0);
        CvUnit* b = m_missionUnit(d, 1);
        const int type = m_missionType(d);
        const float secs = m_missionTime(d);
        char s[160];
        if (type == m_combat) {
            if (!a || !b) return;
            _snprintf(s, sizeof s, "B %d %d %d %d %.3f %d", m_seenOwner(a, -1), m_id(a),
                      m_seenOwner(b, -1), m_id(b), secs, m_advance(d) ? 1 : 0);
            m_lines += s;
            const int n = m_rounds(d);
            for (int i = 0; i < n; ++i) {
                /* killed[2], alive[2], wave size, ranged: plain data. */
                const int* r = (const int*)m_round(d, i);
                const bool ranged = *(const unsigned char*)(r + 5) != 0;
                _snprintf(s, sizeof s, " %c:%d:%d:%d:%d:%d", ranged ? 'r' : 'm', r[4], r[0], r[1], r[2], r[3]);
                m_lines += s;
            }
            /* AoE counts damage in 1000ths, plain BTS in 100ths. */
            HMODULE dll = GetModuleHandleA("CvGameCoreDLL.dll");
            typedef int (__thiscall *Max)(const void*);
            Max max = (Max)cv4::proc(dll, "?maxHitPoints@CvUnit@@QBEHXZ");
            const int most = max ? max(a) : 100;
            int h[4];
            for (int i = 0; i < 4; ++i) {
                h[i] = 100 - m_damage(d, i / 2, i % 2 ? 2 /* BATTLE_TIME_END */ : 0) * 100 / (most > 0 ? most : 100);
                if (h[i] < 0) h[i] = 0;
            }
            _snprintf(s, sizeof s, " h:%d:%d:%d:%d", h[0], h[1], h[2], h[3]);
            m_lines += s;
            if (const int look = m_live ? m_live->takeBattleLook() : 0) m_lines += look == 2 ? " c:2" : " c:1";
            m_lines += "\n";
            m_busyUntil = GetTickCount() + (DWORD)(secs * 1000.0f);
            if (!m_busyUntil) m_busyUntil = 1;
            return;
        }
        std::map<int, int>::const_iterator it = m_action.find(type);
        if (!a || it == m_action.end()) return;
        _snprintf(s, sizeof s, "A %d %d %d %.3f\n", m_seenOwner(a, -1), m_id(a), it->second, secs);
        m_lines += s;
    }

private:
    void walk(const void* e, float seconds)
    {
        std::map<const void*, std::vector<const CvPlot*> >::iterator it = m_paths.find(e);
        if (it == m_paths.end()) return;
        char b[64];
        _snprintf(b, sizeof b, "M %d %d %.3f", m_seenOwner(e, -1), m_id(e), seconds);
        m_lines += b;
        for (size_t i = 0; i < it->second.size(); ++i) {
            _snprintf(b, sizeof b, " %d %d", m_plotX(it->second[i]), m_plotY(it->second[i]));
            m_lines += b;
        }
        m_lines += "\n";
        m_paths.erase(it);
    }

    bool bind()
    {
        if (m_tried) return m_ok;
        m_tried = m_ok = true;
        HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
#define CV4_UE(field, name) \
        do { *(void**)&field = (void*)cv4::proc(h, name); \
             if (!field) { m_ok = false; fprintf(stderr, "[units] DLL export missing: %s\n", name); } } while (0)
        CV4_UE(m_setEntity,   "?setEntity@CvDLLEntity@@QAEXPAVCvEntity@@@Z");
        CV4_UE(m_id,          "?getID@CvUnit@@QBEHXZ");
        CV4_UE(m_owner,       "?getOwner@CvUnit@@QBE?AW4PlayerTypes@@XZ");
        CV4_UE(m_seenOwner,   "?getVisualOwner@CvUnit@@QBE?AW4PlayerTypes@@W4TeamTypes@@@Z");
        CV4_UE(m_plotX,       "?getX@CvPlot@@QBEHXZ");
        CV4_UE(m_plotY,       "?getY@CvPlot@@QBEHXZ");
        CV4_UE(m_missionUnit, "?getUnit@CvMissionDefinition@@QBEPAVCvUnit@@W4BattleUnitTypes@@@Z");
        CV4_UE(m_missionType, "?getMissionType@CvMissionDefinition@@QBE?AW4MissionTypes@@XZ");
        CV4_UE(m_missionTime, "?getMissionTime@CvMissionDefinition@@QBEMXZ");
        CV4_UE(m_advance,     "?isAdvanceSquare@CvBattleDefinition@@QBE_NXZ");
        CV4_UE(m_rounds,      "?getNumBattleRounds@CvBattleDefinition@@QBEHXZ");
        CV4_UE(m_round,       "?getBattleRound@CvBattleDefinition@@QBEABVCvBattleRound@@H@Z");
        CV4_UE(m_damage,      "?getDamage@CvBattleDefinition@@QBEHW4BattleUnitTypes@@W4BattleTimeTypes@@@Z");
#undef CV4_UE
        if (m_ok) fprintf(stderr, "[units] unit events on\n");
        return m_ok;
    }

public:
    /* Mission numbers, once the DLL has read its XML. AoE has missions the
     * headers we build with do not know, so they are looked up by name. */
    void learnMissions(void* globals, HMODULE h)
    {
        typedef int (__thiscall *TypeFn)(const void*, const char*, bool);
        TypeFn type = (TypeFn)cv4::proc(h, "?getInfoTypeForString@CvGlobals@@QBEHPBD_N@Z");
        if (!type || !globals) { fprintf(stderr, "[units] missions unknown: no battles or actions\n"); return; }
        m_combat = type(globals, "MISSION_BEGIN_COMBAT", true);
        /* Clip numbers: BaseID in Civ4AnimationInfos.xml. */
        static const struct { const char* name; int clip; } k[] = {
            { "MISSION_BOMBARD", 32 }, { "MISSION_RANGE_ATTACK", 32 },
            { "MISSION_AIRSTRIKE", 42 }, { "MISSION_AIRBOMB", 42 },
            { "MISSION_PILLAGE", 22 }, { "MISSION_PILLAGE_ROUTE", 22 }, { "MISSION_PLUNDER", 22 },
            { "MISSION_SABOTAGE", 17 }, { "MISSION_DESTROY", 17 }, { "MISSION_STEAL_PLANS", 16 },
            { "MISSION_GOLDEN_AGE", 15 }, { "MISSION_DISCOVER", 15 }, { "MISSION_HURRY", 15 },
            { "MISSION_TRADE", 15 }, { "MISSION_GREAT_WORK", 15 },
            { "MISSION_DIE_ANIMATION", 33 },
        };
        for (size_t i = 0; i < sizeof k / sizeof k[0]; ++i) {
            const int t = type(globals, k[i].name, true);
            if (t >= 0) m_action[t] = k[i].clip;
        }
        fprintf(stderr, "[units] combat is mission %d, %u other missions animated\n",
                m_combat, (unsigned)m_action.size());
    }

private:
    Cv4LiveInterface* m_live;
    bool m_tried, m_ok;
    DWORD m_busyUntil;
    float m_stepSecs;            /* for one plot, as the DLL last had it */
    int m_combat;
    std::map<int, int> m_action;
    std::string m_lines;
    std::map<const void*, std::vector<const CvPlot*> > m_paths;

    void  (__thiscall *m_setEntity)(void*, CvEntity*);
    int   (__thiscall *m_id)(const void*);
    int   (__thiscall *m_owner)(const void*);
    int   (__thiscall *m_seenOwner)(const void*, int);
    int   (__thiscall *m_plotX)(const void*);
    int   (__thiscall *m_plotY)(const void*);
    CvUnit* (__thiscall *m_missionUnit)(const void*, int);
    int   (__thiscall *m_missionType)(const void*);
    float (__thiscall *m_missionTime)(const void*);
    bool  (__thiscall *m_advance)(const void*);
    int   (__thiscall *m_rounds)(const void*);
    const void* (__thiscall *m_round)(const void*, int);
    int   (__thiscall *m_damage)(const void*, int, int);
};
