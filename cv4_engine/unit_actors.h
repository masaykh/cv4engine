#pragma once
/* Units in motion: walks, battles and one-off actions, as timelines.
 *
 * The host sends what happened as events (cv4_ipc.h, UNIT_EVENTS), each followed
 * by a unit snapshot with the outcome. A unit named by an event becomes an actor:
 * it is drawn from its timeline until the timeline ends where the snapshot has it,
 * and from the snapshot again after that. Nothing here draws or loads anything.
 *
 * World units are plots; headings are radians clockwise from north. Clip numbers
 * are BaseID in Civ4AnimationInfos.xml. */
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cv4engine {

enum UnitClip {
    ClipIdle = 0, ClipFidget = 1, ClipMove = 10, ClipRunDie = 12,
    ClipFortify = 20, ClipGuard = 21, ClipStrike = 22, ClipHurt = 23, ClipDie = 24, ClipDieFade = 25,
    ClipRangedGuard = 31, ClipRangedStrike = 32, ClipRangedDie = 33, ClipRangedDieFade = 34,
};

/* A unit as the latest snapshot has it. `figures` is empty if the host sent no
 * art for it (another player's unit that is not the one its plot shows). */
struct UnitState {
    int owner = -1, id = -1, x = 0, y = 0;
    int alive = 0, action = 0, moves = 0;
    float health = 1, strength = 0.5f;     /* 0..1; strength sets the bar's length */
    bool centre = false, noFlag = false, active = false, patrol = false;
    int facing = -1;                       /* DirectionTypes the game says it looks, -1 unknown */
    std::string type;
    std::vector<std::string> figures;      /* art tag per figure */
};

struct FigurePlace { float x, z, dir; };

class UnitActors
{
public:
    typedef std::pair<int, int> Key;       /* owner, unit id */

    struct Hooks {
        /* Where figure f of n stands when its unit rests on plot (x, y). */
        std::function<FigurePlace(const UnitState&, int f, int n, int x, int y)> rest;
        /* Place in the battle line, in half plots: x to the right, y back. */
        std::function<FigurePlace(const UnitState&, int f, int n)> battleSlot;
        /* Seconds the clip runs; 0 if the art has none. */
        std::function<float(const std::string& art, int clip, int variant)> clipLength;
        std::function<void(int x, int y, float& wx, float& wz)> plotCentre;
        std::function<bool(const UnitState&)> selected;
    };

    /* What to draw for one figure. `from*` is the clip being left; blend goes
     * 0 -> 1 over the first tenth of a second, as in the KFM files. */
    struct Figure {
        const std::string* art;
        float x, z, dir;
        int   clip, variant;       float time;
        int   fromClip, fromVariant; float fromTime;
        float blend, opacity;
        bool  aimed; float ax, az;  /* what a shot from this clip flies at */
    };
    struct Shown {
        const UnitState* unit;
        float x, z;                /* middle of the group: flag, ring, culling */
        bool  battle;
        float health;              /* 0..1, sinking as the rounds pass */
        std::vector<Figure> figures;
        std::vector<int> index;    /* figure number of each entry, stable over time */
    };

    /* A line block from the host. Waits for the next snapshot(). */
    void events(const char* text, size_t len);
    /* The latest units. Call once per new snapshot, after its events. */
    void snapshot(std::vector<UnitState> units, const Hooks& h);
    void update(float dt, const Hooks& h);

    const std::vector<Shown>& shown() const { return mShown; }
    bool acting(int owner, int id) const { return mActors.count(Key(owner, id)) != 0; }
    /* Effects the game asked for on a plot, once each ("E" lines). */
    struct Burst { std::string type; int x, y; float turn; };
    std::vector<Burst> takeBursts() { std::vector<Burst> b; b.swap(mBursts); return b; }
    bool busy() const { return !mActors.empty(); }
    /* The way a unit looks since it last walked or fought, as the game rules keep
     * it too (CvUnit::m_eFacingDirection); false: it has not turned yet, south. */
    bool facing(int owner, int id, float& dir) const
    {
        auto it = mFacing.find(Key(owner, id));
        if (it == mFacing.end()) return false;
        dir = it->second;
        return true;
    }
    /* How fast the player's own units walk: 1 as always, n: n times as fast
     * (PLAYEROPTION_QUICK_MOVES), 0: they are at their goal at once. */
    void quickMoves(int speed) { mQuick = speed; }
    /* The battle being shown that the camera should look at: 0 = none, 1 = turn
     * to (x, z), 2 = and come close. */
    int battleView(float& x, float& z) const;
    /* Plots a battle is fought over: only the fighters are drawn there. */
    bool fighting(int x, int y) const { return mFights.count(std::make_pair(x, y)) != 0; }

private:
    struct Event {
        char kind = 0;             /* M, B, A */
        Key a, b;
        float seconds = 0;
        int clip = 0; bool advance = false, fresh = true;
        std::vector<std::pair<int, int>> path;
        int look = 0;
        struct Round { bool ranged; int wave, killed[2], alive[2]; };
        std::vector<Round> rounds;
        float health[2][2] = {{1,1},{1,1}};      /* before and after, each side */
    };
    struct Seg {                   /* one figure doing one thing */
        float t0, t1, x0, z0, x1, z1, dir;
        int   clip, variant;
        float phase, fade0, fade1;
        bool  aimed = false; float ax = 0, az = 0;
    };
    typedef std::vector<Seg> Track;
    struct Actor {
        UnitState unit;            /* as last seen with its figures */
        std::vector<Track> figures;
        Track centre;
        float t = 0, end = 0;      /* playing while t < end */
        int   x = 0, y = 0;        /* plot it stands on once done */
        bool  battle = false, dead = false, parked = false;
        float idle = 0;            /* seconds with nothing left to play */
        std::pair<int, int> fightA, fightB;
        std::vector<std::pair<float, float>> health;   /* time, share left */
    };

    Actor* actorFor(const Key& k, const Hooks& h);
    void park(Actor& a, const Hooks& h);
    bool start(Event& e, const Hooks& h);
    void startMove(Actor& a, const Event& e, const Hooks& h, float pace);
    void turnTo(const Key& k, int fromX, int fromY, int toX, int toY);
    void startBattle(Actor& a, Actor& d, const Event& e, const Hooks& h);
    void startAction(Actor& a, const Event& e, const Hooks& h);
    bool settle(Actor& a, const UnitState& now, const Hooks& h);
    static void dropFallen(Actor& a);
    void rebuild(const Hooks& h);

    std::map<Key, UnitState> mUnits;       /* latest snapshot */
    std::map<Key, UnitState> mSeen;        /* last state that had figures */
    std::map<Key, Actor> mActors;
    std::map<Key, float> mFacing;
    int mQuick = 1;
    std::deque<Event> mQueue;
    std::map<std::pair<int, int>, int> mFights;
    std::vector<Shown> mShown;
    std::vector<Burst> mBursts;
    int mLook = 0; Key mLookAt; float mLookX = 0, mLookZ = 0;
    uint32_t mSeed = 1;
    float random();
};

} // namespace cv4engine
