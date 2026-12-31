/* cv4_ipc.h — messages between cv4_modhost (32-bit: game rules, Python) and
 * cv4_engine (64-bit: window, drawing, sound).
 *
 * A named pipe, or a socket on 127.0.0.1 (Linux, Wine), carries frames: a 16-byte header, then the payload. Little-endian,
 * one client, one call at a time.
 *
 *   offset  size  field
 *   0       4     payload_len   (bytes, without this header)
 *   4       4     correlation   (echoed in the response)
 *   8       2     iface_id      (CV4_IFACE_CONTROL)
 *   10      2     method_id     (CV4_CTRL_METHOD_*)
 *   12      1     flags         (CV4_IPC_FLAG_*)
 *   13      3     reserved      (zero)
 *
 * The host calls; the engine answers with the same correlation and FLAG_RESPONSE
 * (FLAG_ERROR: the payload is a message). A frame with FLAG_ASYNC gets no answer:
 * all state the host sends for drawing goes that way, so the game never waits for
 * the picture. Both programs are built from this file; there is no version field.
 */
#ifndef CV4_IPC_H
#define CV4_IPC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    CV4_IFACE_NONE           = 0,
    /* Engine→ModHost control plane — used by ModHost to poll for menu
     * actions, status updates, etc. Not a Civ4 iface; only meaningful
     * between cv4_modhost and cv4_engine processes. Methods:
     *   0  poll_menu_action     — response payload = action string
     *                             ("single_player" / "exit" / "" if none)
     *   1  notify_status        — request payload = status text
     *                             (ModHost notifies engine of boot progress)
     *   2  snapshot_map         — ModHost pushes plot data after regenerateMap
     *                             (request: cv4_map_snapshot_header + PlotSnap[])
     *   3  notify_game_started  — ModHost notifies engine to switch
     *                             MENU → IN_GAME render state
     */
    CV4_IFACE_CONTROL        = 16,
    CV4_IFACE_COUNT
} cv4_iface_id;

#define CV4_CTRL_METHOD_POLL_MENU_ACTION   0
#define CV4_CTRL_METHOD_NOTIFY_STATUS      1
#define CV4_CTRL_METHOD_SNAPSHOT_MAP       2
#define CV4_CTRL_METHOD_NOTIFY_GAME_STARTED 3
#define CV4_CTRL_METHOD_RESOLVE_ART_DEF    4
#define CV4_CTRL_METHOD_SNAPSHOT_UNITS     5
/* GAME_EVENT — ModHost forwards a DLL→Python iface call (game event) that its
 * local Cv4PythonFacade captured during a CvGame::update tick. Posted ASYNC
 * (fire-and-forget) from the live loop, never from inside the DLL call (a
 * synchronous forward wedged the boot — see Cv4PythonFacade.h). Payload:
 * UTF-8 text "<module>\t<function>\t<decoded args>[\t(xN)]" where (xN) marks
 * N collapsed consecutive repeats. The engine logs each event; ones it has no
 * handler for are skipped. */
#define CV4_CTRL_METHOD_GAME_EVENT         6

/* ── Game-setup plane (new-game configuration) ──────────────────────────
 *
 * Replaces the hardcoded CvInitCore fixture. Three pieces:
 *
 *  SETUP_DATA (modhost -> engine, ASYNC, posted once on reaching
 *  PHASE_PREMENU). Every choice the setup screen must offer, enumerated
 *  from the XML the mod DLL has already loaded. UTF-8 text, one record per
 *  line, tab-separated:
 *      "K<TAB>kind<TAB>count"                       section header
 *      "R<TAB>index<TAB>type<TAB>description<TAB>extra..."   one row
 *  Kinds: CIV LEADER HANDICAP WORLDSIZE CLIMATE SEALEVEL ERA GAMESPEED
 *         OPTION VICTORY MAPSCRIPT.
 *  Extra columns are kind-specific:
 *      CIV       -> playable(0/1), artStyle, default leader index
 *      LEADER    -> owning civ index (-1 = usable by any civ)
 *      WORLDSIZE -> gridW, gridH, defaultPlayers  (PLOT dims = grid * 4)
 *      MAPSCRIPT -> filename stem only; description/options come later
 *  Rows are data, never markup: descriptions are already resolved through
 *  GameText, so the engine renders them verbatim.
 *
 *  MAPSCRIPT_INFO (modhost -> engine, ASYNC, posted in reply to a
 *  "mapinfo <stem>" poll action). The selected script's self-description
 *  and its user-defined map options, which only exist once the script is
 *  imported (retail reads these when you pick a script in the setup UI):
 *      "S<TAB>stem<TAB>description<TAB>wrapX<TAB>wrapY<TAB>numPlayersOverride"
 *      "O<TAB>optIndex<TAB>name<TAB>numValues<TAB>defaultValue"
 *      "V<TAB>optIndex<TAB>valueIndex<TAB>description"
 *      "E<TAB>stem<TAB>error text"        (import or query failed)
 *
 *  Start request travels the other way, as a POLL_MENU_ACTION reply string
 *  (the engine cannot push - modhost is the IPC client and polls):
 *      "mapinfo <stem>"
 *      "startgame <k=v>[<TAB><k=v>...]"
 *  startgame keys (all optional; omitted = XML/engine default):
 *      script, worldsize, climate, sealevel, era, gamespeed, turntimer,
 *      calendar, handicap, players, civ<N>, leader<N>, team<N>,
 *      opt<N>=0|1 (GameOptionTypes), vic<N>=0|1 (VictoryTypes),
 *      mapopt<N>=<value> (custom map options), multiplier
 */
#define CV4_CTRL_METHOD_SETUP_DATA         7
#define CV4_CTRL_METHOD_MAPSCRIPT_INFO     8

/* ── Player colours (CV4_CTRL_METHOD_SNAPSHOT_PLAYERS) ──────────────────
 *
 * Civ4 unit models do not carry a diffuse texture on the body. They carry
 * TeamColor.bmp - a 2x2 solid swatch of RGB(230,0,0) - and the engine is
 * expected to substitute the OWNER'S player colour for it. Render that
 * placeholder literally and every unit in the game comes out bright red
 * with only its accessories (weapons, packs, heads) correctly textured.
 *
 * So the renderer needs, per player slot, the colour to paint those
 * submeshes with. It is game state, not art: the mod's CIV4PlayerColorInfos
 * maps a PlayerColorTypes to a primary/secondary ColorTypes, and
 * CIV4ColorVals gives those an RGBA - but WHICH player colour each slot got
 * is decided at game start.
 *
 * Posted once after NOTIFY_GAME_STARTED (colours are fixed for the game).
 * Payload: cv4_player_colors_header followed by cv4_player_color[numSlots],
 * indexed by PlayerTypes, so the engine indexes it directly with
 * cv4_unit_snap.owner. A slot that is not in the game has valid = 0. */
typedef struct
{
    uint8_t valid;              /* 0 = slot not in play; ignore the colours */
    uint8_t primaryR, primaryG, primaryB;
    uint8_t secondaryR, secondaryG, secondaryB;
    uint8_t whiteFlag;          /* the flag texture is already coloured */
    char    flagDecal[120];     /* emblem texture, e.g. "Art/.../Bannorflag.dds" */
} cv4_player_color;

typedef struct
{
    uint32_t numSlots;          /* entries that follow, indexed by PlayerTypes */
    uint8_t  reserved[4];
    /* Followed by cv4_player_color[numSlots]. */
} cv4_player_colors_header;

#define CV4_CTRL_METHOD_SNAPSHOT_PLAYERS   9

/* ── Host lifecycle state (CV4_CTRL_METHOD_NOTIFY_STATUS) ────────────────
 * modhost posts its current phase so the engine can show Loading / Generating /
 * Error instead of rendering blind. Payload wire format:
 *     [int32 phase little-endian][UTF-8 message bytes, no trailing NUL]
 * The phase drives the engine's state machine; the message is shown to the user.
 * Backward note: older modhost sent a bare string (no int prefix); the engine
 * treats a payload whose first 4 bytes aren't a valid phase as PHASE_BOOTING. */
#define CV4_HOST_PHASE_BOOTING   0   /* loading DLL + XML (the slow/deadlock part) */
#define CV4_HOST_PHASE_PREMENU   1   /* pre-menu globals ready; idle, awaiting menu action */
#define CV4_HOST_PHASE_STARTING  2   /* CvGame::init / setInitialItems for the chosen game */
#define CV4_HOST_PHASE_GENMAP    3   /* generating / loading the map */
#define CV4_HOST_PHASE_IN_GAME   4   /* live; snapshots + HUD flowing */
#define CV4_HOST_PHASE_ENDING    5   /* tearing down (exit to menu / quit) */
#define CV4_HOST_PHASE_ERROR     6   /* fatal boot/runtime error; message = reason */

/* ── Art-def resolution (CV4_CTRL_METHOD_RESOLVE_ART_DEF) ────────────────
 *
 * Engine asks ModHost for the absolute filesystem paths backing an art-def
 * type name (e.g. "ART_DEF_FEATURE_FOREST"). ModHost reads
 * CIV4ArtDefines_*.xml at startup, resolves paths through the mod-overlay
 * search chain (mod → BTS → vanilla), and returns absolute paths the
 * engine can fopen directly.
 *
 * Request payload: a null-terminated ASCII string (no length prefix).
 * Response: cv4_art_def_resp. Empty path strings = not present in the XML
 * (some art-defs lack a KFM, SHADERNIF, etc.). */

#define CV4_ART_KIND_UNIT       1
#define CV4_ART_KIND_FEATURE    2
#define CV4_ART_KIND_BONUS      3
#define CV4_ART_KIND_TERRAIN    4
#define CV4_ART_KIND_NOT_FOUND  0

typedef struct
{
    uint8_t  kind;                  /* CV4_ART_KIND_* */
    uint8_t  reserved[3];
    float    fScale;
    char     nif[260];              /* primary model */
    char     kfm[260];              /* animation manifest (may be empty) */
    char     shaderNif[260];        /* FX overlay (may be empty) */
    char     shadowAttachNode[64];  /* bone to attach shadow under (may be empty) */
} cv4_art_def_resp;

/* ── Map snapshot wire format (CV4_CTRL_METHOD_SNAPSHOT_MAP) ──────────── */

/* Per-plot serialized state. 12 bytes/plot — a 84×52 map fits in 52 KB,
 * a small mod map (21×13 = 273 plots) is only ~3.3 KB. Source offsets in
 * CvPlot live at +0x32/+0x34/+0x36/+0x38/+0x3c/+0x3e/+0x40. */
typedef struct
{
    uint8_t  terrain;         /* CvPlot.m_eTerrainType (0..NumTerrainInfos-1) */
    uint8_t  feature;         /* CvPlot.m_eFeatureType (255 = NONE, since -1 packs as 0xff) */
    uint8_t  plotType;        /* 0=PEAK, 1=HILLS, 2=LAND, 3=OCEAN */
    uint8_t  flags;           /* bit0=isVisible (per ACTIVE_TEAM), bit1=isRevealed,
                               * bit2=isNOfRiver (plot is north of a river: SOUTH edge),
                               * bit3=isWOfRiver (plot is west of a river: EAST edge),
                               * bits 4-7 = CvPlot::getFeatureVariety (0..15; 0 without a feature) */
    int16_t  ownerPlayer;     /* CvPlot.m_eOwner (-1 = NONE) */
    int16_t  bonusType;       /* CvPlot.m_eBonusType (-1 = NONE) */
    int16_t  improvementType; /* CvPlot.m_eImprovementType (-1 = NONE) */
    int16_t  routeType;       /* CvPlot.m_eRouteType (-1 = NONE) */
} cv4_plot_snap;

typedef struct
{
    uint16_t gridWidth;     /* CvMap.m_iGridWidth */
    uint16_t gridHeight;    /* CvMap.m_iGridHeight */
    uint32_t numPlots;      /* gridWidth × gridHeight */
    uint8_t  wrapX, wrapY;  /* CvMap.m_bWrapX/Y — for engine to choose hex/quad/torus layout */
    uint8_t  reserved[2];
    /* Followed by cv4_plot_snap[numPlots] in row-major order. */
} cv4_map_snapshot_header;

/* ── Unit snapshot wire format (CV4_CTRL_METHOD_SNAPSHOT_UNITS) ─────────────
 *
 * Enumerated by ModHost via the authoritative CyMap/CyPlot/CyUnit Python API
 * (offset-free) and posted
 * after the map snapshot. One entry per unit. Art tags and unit type names are
 * indices into a string table that follows the units (-1 = none). Only the
 * unit that represents its plot and the active player's units (any of them can
 * be selected) carry art: the others are never drawn. */
#define CV4_UNIT_CENTER    0x01   /* the one unit shown on its plot */
#define CV4_UNIT_NOFLAG    0x02   /* equipment and the like: no flag */
#define CV4_UNIT_FORTIFIED 0x04
#define CV4_UNIT_ACTIVE    0x08   /* belongs to the active player */
#define CV4_UNIT_PATROL    0x10   /* flies an air patrol; set for the unit shown */
#define CV4_UNIT_MAX_FIGURES 8
/* The light by the flag: cv4_unit_snap.moves (0 none left: red, 1 some: yellow, 2 all: green),
 * or 3 = white for a unit whose group sleeps or is fortified (ACTIVITY_SLEEP = 2). */
#define CV4_UNIT_LIGHT(u) ((u).activity == 1 + 2 ? 3 : (int)(u).moves)
typedef struct
{
    int16_t  x, y;          /* plot coords (CyUnit.getX/getY) */
    int16_t  unitType;      /* CyUnit.getUnitType - index into the DLL's own table */
    int16_t  owner;         /* CyUnit.getVisualOwner - PlayerTypes (-1 = NONE) */
    int32_t  unitId;        /* CyUnit.getID - for issuing orders (getPlayer(owner).
                             * getUnit(id)). Full int: FFreeListTrashArray IDs grow
                             * monotonically and exceed int16 range in long games. */
    uint8_t  flags;         /* CV4_UNIT_* */
    uint8_t  alive;         /* figures still standing (damage thins the group) */
    uint8_t  numFigures;    /* entries used in figure[] */
    uint8_t  moves;         /* 0 none left, 1 some, 2 all */
    int16_t  typeName;      /* string: UNIT_WARRIOR */
    int16_t  action;        /* clip it holds instead of idling: BaseID in
                             * Civ4AnimationInfos.xml (21 guard, 54 build...), 0 = idle */
    int16_t  figure[CV4_UNIT_MAX_FIGURES];   /* string per figure: ART_DEF_UNIT_... */
    uint8_t  health;        /* percent left */
    uint8_t  strength;      /* percent of twice the best land unit's: health bar length */
    uint8_t  facing;        /* 1 + DirectionTypes the unit looks (CyUnit.getFacingDirection), 0 unknown */
    uint8_t  activity;      /* the active player's units: 1 + ActivityTypes of the unit's group
                             * (CySelectionGroup.getActivityType), 0 unknown or somebody else's */
} cv4_unit_snap;

typedef struct
{
    uint32_t numUnits;
    uint32_t stringBytes;
    /* Followed by cv4_unit_snap[numUnits], then stringBytes bytes of
     * NUL-terminated strings. */
} cv4_unit_snapshot_header;

/* ── City snapshot (CV4_CTRL_METHOD_SNAPSHOT_CITIES) ────────────────────────
 *
 * Every city the active player has discovered, as UTF-8 text: one line per
 * record, fields separated by tabs.
 *   B  index  BUILDING_TYPE              names used by the lines below
 *   C  x  y  owner  id  population  flags  growth  era  artstyle  food  production
 *      name  productionText  productionButton  buildingIndex,buildingIndex,...  icons
 *   W  x  y                              a Great Wall round this city's land
 *   A  INTERFACE_CITY_BAR_...  path      the bar's pictures, from the mod's art list
 *   K  player,player,...                 the barbarians: the small map leaves their land plain
 * flags: 1 the player's own team, 2 capital, 4 at war with the player, 8 has a
 * building that raises a Great Wall, 16 its size stands in a star
 * (CvCity::isStarCity), 32 one of the cities picked on the map (its bar glows).
 * growth: -1 shrinking, 0 stagnant, 1 growing. food and production are three
 * bar shares in thousandths. Fields a player may not know about a foreign city
 * (growth, bars, production) are empty or zero.
 * name, productionText and icons are what CvGameTextMgr::buildCityBillboard...
 * String() wrote; icons is the row above the bar (defence, trade, religions,
 * ...), with the text icons as their character codes. */
#define CV4_CTRL_METHOD_SNAPSHOT_CITIES    10

/* ── Worked land (CV4_CTRL_METHOD_SNAPSHOT_PLOTS) ───────────────────────────
 *
 * What the map snapshot leaves out about plots with an improvement, a resource
 * or a citizen at work, as far as the active player knows. ASCII lines, fields
 * separated by spaces:
 *   I  index  IMPROVEMENT_TYPE           names used by the P lines
 *   R  index  BONUS_TYPE
 *   O  player  ERA_TYPE  ARTSTYLE_TYPE   player -1: unclaimed land
 *   P  plot  improvement  bonus  owner  flags  yield
 *   L  index  LAYER_NAME                 a layer of the mod's own plot data (docs/MAP_LAYERS.md)
 *   T  layer  value  TYPE                the name of one of its values (PLOT_EFFECT_FLAMES)
 *   V  layer  plot  value                what a revealed plot has in that layer; for a plot not
 *                                        revealed only a value whose rule is fog="always"
 *   S  LAYER_NAME  0|1                   a layer the player can switch (switch="1"): is it shown
 *   (E index TYPE and X plot effect: the same for plot effects alone, as written before
 *   layers; still read, for old scene files)
 *   G  plot                              an enemy that can fight stands here, on the player's
 *                                        own land and in sight: the original's red mark
 * flags: 1 worked, 2 irrigated, 4 the improvement connects the resource.
 * yield is food, production and commerce together. */
#define CV4_CTRL_METHOD_SNAPSHOT_PLOTS     11

/* ── Interface (CV4_CTRL_METHOD_SNAPSHOT_HUD) ───────────────────────────────
 * UTF-8 text, one line per visible widget in draw order, tab-separated; sent
 * whenever the text changes. Written by cv4_hud_live.py (snapshot()):
 *   HUD   width height selected-units interface-mode      (first line)
 *   kind  name x y w h texture widget data1 data2 flags justify font extra text
 * kind: P panel, I image, B button, T text, M wrapped text, S stacked bar,
 *       N minimap, F flag, U unit portrait.
 * flags: 1 enabled, 2 pressed/on, 4 takes clicks.
 *       Z an area that scrolls: "ui scroll data1 lines"; for tables extra is
 *         table:first:shown:all.
 *   MSG id seconds r,g,b text   shown over the map, then fades
 * A pop-up may hold radio buttons (kind r) and edit boxes (kind e, data1 = most
 * letters allowed or -1). What was typed goes as "ui edit serial part hex", the
 * UTF-8 bytes in hex, just before the answer.
 * Actions the engine sends for the city screen: "ui city owner id" (-1 closes),
 *   "ui cityplot x y right"; and "ui keys mask" (1 shift, 2 ctrl, 4 alt)
 *   whenever the keys held differ from the last action.
 * After the first line, about the map:
 *   LOOK count x y        turn the camera there when count changes
 *   ROUND 1               the game knows the world is round: the far view rolls the map up
 *   FARVIEW count on      the globe button (CONTROL_GLOBELAYER, CyEngine.toggleGlobeview): when count
 *                         changes the camera goes up to where the far view begins (on 1) or back to where
 *                         it was (on 0). The engine answers as for the wheel: "ui farview 1|0" when the far
 *                         view came or went; the game's script then draws its layer buttons and lists
 *   SIGN x y player text  a name on the map; player -1: a landmark
 *   VIEW mask             how the map is shown: 1 grid, 2 yields, 4 resources, 8 unit icons, 16 bare
 *   ICON b|u index texture    the button of a resource or of a unit type
 *   YIELDS text           per plot three characters, food production commerce: '0' and up, blank unknown
 *   LAYER serial name option      a layer of the far view is chosen (units, resources, culture, trade,
 *                         religion) and what it paints follows, as the DLL's CvPlayer::getGlobeLayerColors()
 *                         gives it; read again when serial changes. Then VIEW has no 4 and no 8.
 *   LAYERC per width palette cells    the plots' colours, shown in the far view: `per` colours for a plot
 *                         (1, or 4: a square of two by two), the map's width, the palette (rrggbbaa for
 *                         each colour of an entry, entries from 1), and the plots from the first as
 *                         "entry" or "entry*count", split by commas; entry 0: no colour
 *   LAYERT number picture a picture the signs use
 *   LAYERI sign x y rrggbb visibility picture      a sign on a plot (CvPlotIndicatorData): its number
 *                         (help: "ui help 100004 sign 0 seq"), the ring's colour, visibility 0 always
 *                         (kept at the window's edge), 1 only inside the window, 2 only outside, 3 far
 *                         view only, 4 never; picture: a LAYERT number
 *   CITY x y id           the city screen is open for this city
 *   WORK x y working food production commerce     plots the city can work
 * One of the mod's full-window screens (advisors), written by cv4_screens.py:
 *   TURN degrees          a script turned the view about the upright axis (CyCamera.SetBaseTurn);
 *                         absent = 0, from the south
 *   SCREEN serial x y w h over escape
 *                                its rows follow, placed relative to x, y; escape 0: the Escape
 *                                key leaves it open (setCloseOnEscape), absent or 1: it closes it; over:
 *                                0 nothing behind it, 1 a window over a dimmed map, 2 the map around it
 *                                (over 1: the map stays visible, pop-ups go on top),
 *                                3 the advanced start: map and interface stay in use around its widgets.
 *                                4 a window with black around it, 6 a window over the map as it is (a talk).
 *                                Then "ui over x y held" when the plot under the mouse changes (-1: none;
 *                                held: the left button is down, to paint) and
 *                                "ui place x y right" for a click on the map.
 *                                The WorldBuilder uses it too; "ui worldbuilder" (Ctrl+W) enters and leaves it
 *   AIM x y               that screen wants this plot marked
 *   PATH x y turns ...    the route of the move the player aims, plot by plot from the first step to
 *                         the goal; turns = the turn it is reached in (1 = this turn). The engine asks
 *                         with "ui aim x y" while the right button is held on the map with units
 *                         selected, or a go-to mode is on, each time the plot under the mouse changes,
 *                         and ends it with "ui aim -1 -1"
 *   MARK rrggbb runs      an area outlined in that colour (the WorldBuilder)
 *         E an edit box; what is typed goes as "screen edit ...".
 *         V ... v an area that scrolls; data1 data2 is the size of its content.
 *         R table row, D pull-down (data1 chosen, choices split by byte 2),
 *         l line from x y to x+w y+h (extra: its colour r,g,b,a). With a text it is all the
 *           lines of one colour on a canvas at x y w h: "x1 y1 x2 y2" for each, counted from
 *           the canvas' corner and cut off at its edges.
 *         H slider: data1 = the stop it is on, 0..data2; extra "v" = upright, the first stop
 *           on top; widget = only for its help text. Answer: "screen slide name stop", for
 *           each new stop while it is dragged and where it is let go.
 *         K graph of filled layers (extra: the axes' names split by byte 2; text: per layer
 *           "r,g,b,a;" and its values in thousandths, layers split by byte 2).
 *         C a replay's map. U a model: extra "kind|type|index|tilt|turn|scale|background",
 *           kind unit, building, improvement, bonus, leader, sel, plot, scene, flag, or
 *           model = type is the model's file (addModelGraphicGFC).
 *         P with extra "=STYLE".
 *         flag 8: tell the script when the pointer enters and leaves.
 *         Y a film (text: its file), data1 its number, data2 1: over the whole
 *         window. "screen film number" when it is over or was ended.
 *   Actions: "screen close", "screen click|rclick|on|off name widget data1 data2",
 *   "screen row name row x", "screen pick name choice", "screen link target",
 *   "screen slide name stop", "screen edit name hex enter".
 * After the widgets, if there is one, the open pop-up window and a help text:
 *   QUIT                                 the player chose to exit
 *   POPUP serial has-OK-button item-for-Escape(-1 none) [state type]
 *         state, type: the DLL's PopupStates and PopupEventTypes (a script's own
 *         pop-up sends neither). State 2 (minimized) is the list at the side.
 *   PART  index kind widget data1 data2 on justify texture text
 *         kind: t title, x text, b button, s separator, i picture (data1 x
 *         data2 pixels), e edit box, c check box, r radio button,
 *         T a tab (those that follow one another make a strip), K the parts up to the
 *         next K stand in columns (justify = columns + 100 * rows in a column; 1 ends them),
 *         v a slider from left to right and V an upright one (data1 of data2; V with on 0 is
 *         greyed; the answer's index carries the place clicked: 1000 * (1 + value) + index),
 *         Z the window is at least data1 x data2 pixels (so it keeps its size from tab to
 *         tab); what is left over goes to the last block of columns, whose V sliders grow.
 *         A button with justify 5 is as wide as its text; such buttons that follow one
 *         another stand side by side in the middle (Restore Defaults, Exit)
 *   HELP  seq x y width text          grows upward from y
 * The engine answers with "ui popup serial index" (index -1: OK) and asks with
 * "ui help widget data1 data2 seq" or "ui plothelp x y seq".               */
#define CV4_CTRL_METHOD_SNAPSHOT_HUD       12

/* ── What units do (CV4_CTRL_METHOD_UNIT_EVENTS) ────────────────────────────
 *
 * Text, one line per event, in the order they happened. A unit snapshot with the
 * outcome always follows. Owners are the visible ones, as in the snapshot.
 *   M owner id seconds x y [x y...]      walks these plots, `seconds` for each
 *   B owner id owner2 id2 seconds advance round...
 *                                        attacks unit 2; a round is
 *       r|m:wave:killed1:killed2:alive1:alive2   ranged or melee, figures lost
 *                                        in it and left after it on each side
 *       h:from1:to1:from2:to2            percent of health before and after
 *       c:1|2                            the camera looks at it; 2 = from close by
 *   E type x y degrees                   an effect on a plot (EFFECT_...)
 *   A owner id clip seconds              plays a clip once (BaseID, see above) */
#define CV4_CTRL_METHOD_UNIT_EVENTS        13

/* ── What is to be heard (CV4_CTRL_METHOD_SOUND) ─────────────────────────────
 *
 * Text, one line each; names are ScriptIDs of the mod's Audio XML.
 *   P script [x y]        plays once; x y: world units, the map's middle is 0 0
 *   SONG seconds script   the next piece of music, after that much silence;
 *                         script "-": none. Answers "ui song", which the engine
 *                         sends when nothing is left to play
 *   LAND w h names cells  what each plot sounds like: names separated by ",",
 *                         cells row by row, '0' + index of the name, '.' none
 *   CITY script           of the city screen; "-": closed
 *   VOL m m e s a i       0..19: master, music, effects, speech, ambience,
 *                         interface                                          */
#define CV4_CTRL_METHOD_SOUND              14

/* ── Frame header ──────────────────────────────────────────────────────── */

typedef struct
{
    uint32_t payload_len;
    uint32_t correlation;
    uint16_t iface_id;
    uint16_t method_id;
    uint8_t  flags;
    uint8_t  reserved[3];
} cv4_ipc_header;

/* Static size check (16). Header must pack densely. */
#ifdef _MSC_VER
#  pragma pack(push, 1)
#endif
typedef struct
{
    cv4_ipc_header h;
} cv4_ipc_frame_hdr_check;
#ifdef _MSC_VER
#  pragma pack(pop)
#endif

#define CV4_IPC_HEADER_SIZE     16
#define CV4_IPC_MAX_PAYLOAD     (16u * 1024u * 1024u)  /* 16 MB ceiling per frame */

/* Flags */
#define CV4_IPC_FLAG_REQUEST    0x01u
#define CV4_IPC_FLAG_RESPONSE   0x02u
#define CV4_IPC_FLAG_ERROR      0x04u
#define CV4_IPC_FLAG_ASYNC      0x08u

/* ── Connection handle ─────────────────────────────────────────────────── */

typedef struct cv4_ipc_conn cv4_ipc_conn;

/* Client side: connect to a server pipe/socket. Blocking; returns NULL on
 * failure. `endpoint` is "tcp:127.0.0.1:PORT" (a socket: cv4_ipc_sock.c, the
 * only kind a Linux build has) or else a Windows pipe name
 * ("\\\\.\\pipe\\cv4_ipc_<pid>", cv4_ipc_pipe_win.c). */
cv4_ipc_conn* cv4_ipc_connect(const char* endpoint);

/* Server side: bind+listen and accept ONE client. Same endpoint format. */
cv4_ipc_conn* cv4_ipc_listen_accept(const char* endpoint);

/* Close + free. Idempotent on NULL. */
void cv4_ipc_close(cv4_ipc_conn* c);

/* ── Frame I/O ─────────────────────────────────────────────────────────── */

/* Write a complete frame (header + payload). Returns 0 on success,
 * negative errno-style on failure. Blocking. */
int cv4_ipc_send(cv4_ipc_conn* c,
                 const cv4_ipc_header* hdr,
                 const void*           payload);

/* Read one complete frame. Caller passes an output header struct and a
 * caller-owned payload buffer of `payload_cap` bytes. Returns:
 *   > 0  : success; value = payload_len bytes actually copied into payload.
 *   0    : peer closed connection cleanly.
 *   < 0  : error (errno-style).
 *
 * If payload_len exceeds payload_cap, returns -E2BIG without consuming the
 * frame. Caller should bump cap and retry (or close — frames > 16 MB
 * shouldn't happen).
 */
int cv4_ipc_recv(cv4_ipc_conn*   c,
                 cv4_ipc_header* hdr,
                 void*           payload,
                 uint32_t        payload_cap);

/* ── Sync RPC (client-side convenience) ────────────────────────────────── */

/* Send request frame, block reading response with matching correlation.
 * Constructs request hdr from (iface, method, REQUEST flag). Returns
 * payload_len of response on success, negative on error. payload_cap
 * applies to the response buffer.
 *
 * Out parameter `out_flags` (may be NULL) receives the response flags so
 * the caller can check FLAG_ERROR.
 */
int cv4_ipc_call(cv4_ipc_conn* c,
                 uint16_t      iface_id,
                 uint16_t      method_id,
                 const void*   req_payload,
                 uint32_t      req_payload_len,
                 void*         resp_payload,
                 uint32_t      resp_payload_cap,
                 uint8_t*      out_flags);

/* Fire-and-forget — sends with FLAG_ASYNC, doesn't wait for response. */
int cv4_ipc_post(cv4_ipc_conn* c,
                 uint16_t      iface_id,
                 uint16_t      method_id,
                 const void*   payload,
                 uint32_t      payload_len);

/* ── Server-side dispatch ──────────────────────────────────────────────── */

/* Handler signature. Receives an incoming request frame; populates
 * `resp_payload` with the return value and returns payload_len (or
 * negative for error). `iface_id`/`method_id` already validated by the
 * dispatcher.
 *
 * The handler is called synchronously on the server's IPC thread; it must
 * complete quickly. Long-running work should be queued for the main loop.
 */
typedef int (*cv4_ipc_handler_fn)(uint16_t      iface_id,
                                  uint16_t      method_id,
                                  const void*   req_payload,
                                  uint32_t      req_payload_len,
                                  void*         resp_payload,
                                  uint32_t      resp_payload_cap,
                                  void*         user_data);

/* Register a single dispatch function. Replaces any previous registration. */
void cv4_ipc_set_handler(cv4_ipc_handler_fn fn, void* user_data);

/* Pump one request from the connection and dispatch via the registered
 * handler. Sends the response automatically. Returns 0 on success,
 * -1 on connection close, -2 on protocol error. */
int cv4_ipc_serve_one(cv4_ipc_conn* c);

/* ── Default endpoint helpers ──────────────────────────────────────────── */

/* Generate a per-pid endpoint name. Buffer must be >= 64 bytes. */
void cv4_ipc_default_endpoint(char* out, uint32_t out_len, uint32_t pid);

/* The three below are in cv4_ipc_sock.c only (not in a program built from
 * cv4_ipc_pipe_win.c alone). */

/* Is this endpoint a socket ("tcp:...")? */
int cv4_ipc_is_tcp(const char* endpoint);

/* Write "tcp:127.0.0.1:PORT" with a port that is free now; returns the port,
 * negative on failure. The host picks the endpoint this way and hands it to the
 * engine (--ipc), which listens there. Buffer must be >= 64 bytes. */
int cv4_ipc_tcp_endpoint(char* out, uint32_t out_len);

/* cv4_ipc_connect that gives up after `timeout_ms` when nobody listens (a
 * socket; a pipe keeps its own 30 seconds). */
cv4_ipc_conn* cv4_ipc_connect_ms(const char* endpoint, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* CV4_IPC_H */
