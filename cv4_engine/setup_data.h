// setup_data.h — what modhost says can be chosen for a new game: the mod's own
// civilizations, map sizes, options, scenarios (SETUP_DATA) and one map script's
// questions (MAPSCRIPT_INFO). Layouts in cv4_ipc.h.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cv4engine {

struct SetupRow {
    int index = 0;
    std::string type, desc;
    std::vector<std::string> extra;
    int num(size_t i, int otherwise = 0) const;
};
typedef std::vector<SetupRow> SetupRows;
struct MapOption { int index = 0, chosen = 0; bool random = false; std::string name; std::vector<std::string> values; };
struct MapScript {
    std::string stem, desc, error;
    bool climate = true, sealevel = true;        /* it asks for these */
    std::vector<MapOption> options;
};

/* From the IPC thread. */
void setupIngestData(const void* text, uint32_t len);
void setupIngestMapScript(const void* text, uint32_t len);

/* From the render thread: takes over what has come in. `serial` changes with it. */
struct Setup {
    bool ready = false; int serial = 0;
    std::map<std::string, SetupRows> sections;
    std::map<std::string, MapScript> scripts;    /* by stem, as asked for */
    const SetupRows& rows(const std::string& section) const;
    const SetupRow* row(const std::string& section, int index) const;
    /* The row whose type contains `word`, else the first one's; -1: none. */
    int find(const std::string& section, const std::string& word) const;
    int constant(const std::string& name, int otherwise) const;
};
const Setup& setup();
/* The rules' own order of a kind ("TERRAINTYPE", "UNITTYPE"...): type names by index.
 * Empty if the host did not say. */
std::vector<std::string> setupTypes(const char* kind);

} // namespace cv4engine
