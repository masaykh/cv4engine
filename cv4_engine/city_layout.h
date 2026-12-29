/* city_layout.h - arranges a city's houses from the game's own grammar,
 * CIV4CityLSystem.xml, and a plot's crops, cottages and farm buildings from
 * CIV4PlotLSystem.xml, which is written in the same language.
 *
 * The rules follow the retail EXE as read from its disassembly (see
 * research_notes/Civ4 visual parity roadmap/cities.md, section 1): real
 * buildings are seated first, then the remaining ground is filled with houses,
 * nearest to the centre first, until the budget is spent. The order of retail's
 * random draws is unknown, so layouts are equivalent, not identical.
 *
 * Lengths here are the grammar's own units: a small house is 1x1, x east,
 * y north. No graphics code in this file. */
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace cv4engine {

class CityLayout
{
public:
    /* One thing to draw. */
    struct Piece {
        enum Kind { House, Lot, Building,
                    Goal,    /* plot: the improvement's own model; no file = its art define */
                    Crop };  /* plot: fields, vines, cottages, sheds */
        Kind        kind;
        std::string file;    /* House, Lot: model under Art/Structures/Cities/
                              * Goal, Crop: full game path */
        std::string node;    /* part of that model; empty = all of it */
        int         building = -1;   /* Building: index into Request::buildings */
        float       x, y;
        float       rot;     /* degrees, counter-clockwise */
        float       scale;   /* the ArtRef's own scale */
        std::string kfm;               /* Goal, Crop: its animations */
        int         play = -1;         /* the clip to play; -1 = by the plot's state */
        bool        wild = false;      /* Goal: the resource itself, not the improvement */
        bool        flat = false;      /* Crop: lies on the ground */
        bool        upright = false;   /* Crop: a building, does not bend with the ground */
        float       w = 0, h = 0;      /* House, Building: the ground it takes, before rot */
    };
    /* A building that does not sit in a slot: walls, harbours, lighthouses. */
    struct Special {
        std::string layout;            /* CityCenter, Coast, Water */
        std::string builder;           /* WallBuilder, AqueductBuilder, ... or empty */
        std::string postFile, wallFile;   /* WallBuilder: empty = the default art */
        float       scale = 1;
        struct Probe { float x, y, weight; bool wet; };
        std::vector<Probe> probes;     /* world units; +x should be water */
    };
    struct Corner { float x, y; };
    struct Request {
        std::string era, style;                /* ERA_ANCIENT, ARTSTYLE_BANNOR */
        int         houses = 0;                /* CvCity's number of generic buildings */
        std::vector<std::string> buildings;    /* slot tags (LSYSTEM_2x2), most important first */
        unsigned    seed = 0;
        std::function<bool(float, float)> blocked;   /* water at this point? */
    };

    bool load(const std::string& xmlPath);
    bool loaded() const { return !mNodes.empty(); }
    /* Every model with animations of its own: file, KFM, clip (-1 = by state). */
    struct Moving { std::string tag, file, kfm; int play; };
    std::vector<Moving> moving() const;
    /* Null if the tag names an ordinary slot, or nothing for this era. */
    const Special* special(const std::string& tag, const std::string& era) const;
    /* Straight-sided outline round the largest group of buildings, pushed out
     * by `offset`; counter-clockwise, first corner not repeated. */
    static std::vector<Corner> outline(const std::vector<Piece>& pieces, float offset);
    std::vector<Piece> build(const Request& rq) const;

    /* One plot. Lengths are twelfths of a plot; turn the whole layout by
     * PlotResult::twist degrees about the plot's centre. */
    struct PlotRequest {
        std::string era, style;                /* of the owner */
        std::string improvement = "NO_IMPROVEMENT", bonus = "NO_BONUS";
        bool  worked = false, irrigated = false;
        bool  bonusImproved = false;           /* the improvement connects the bonus */
        int   yield = 0;                       /* food + production + commerce */
        unsigned seed = 0;
        std::function<bool(float, float)> blocked;   /* water; twisted position */
        std::function<bool(float, float)> region;    /* road or river there? */
    };
    struct PlotResult {
        std::vector<Piece> pieces;
        float twist = 0;
        bool  hasImprovement = false, hasBonus = false;   /* no need for the fixed model */
    };
    PlotResult buildPlot(const PlotRequest& rq) const;

private:
    struct Filter {
        std::vector<std::string> era, style, improvement, bonus;
        std::vector<int> rot;
        int worked = -1, bonusWorked = -1, bonusImproved = -1, irrigated = -1;   /* -1 = either */
    };
    struct Art  {
        std::string kind, tag, file, node, kfm; Filter f; float x = 0, y = 0, rot = 0, scale = 1;
        std::vector<std::string> extras;
        int   cropArea = 0, cropMultiplier = 0;
        float twist = 0;
        Special special;
        int   play = -1;
        bool  place = true, extraOnly = false, turns = false, flat = false, isImprovement = false, isBonus = false;
    };
    struct To   { std::string name; float x = 0, y = 0, rot = 0; };
    struct Prod { Filter f; bool goalOnly = false, notFill = false; std::vector<To> to; std::vector<Art> art; };
    struct Node {
        float w = 1, h = 1, boost = 0;
        bool  notFill = false, region = true, water = true;
        std::vector<Art> art; std::vector<Prod> prods;
    };
    struct Builder;
    std::map<std::string, Node> mNodes;
};

} // namespace cv4engine
