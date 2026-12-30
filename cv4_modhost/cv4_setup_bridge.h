/* cv4_setup_bridge.h — ModHost side of the game-setup plane.
 *
 * Three jobs, all of them thin glue between the Python helpers
 * (cv4_mapenv.py, cv4_setup_query.py) and the IPC control plane:
 *
 *   initEnv()            lay out sys.path and publish the EXE-side Cy
 *                        classes, so map scripts are importable at all.
 *   postSetupData()      enumerate every setup choice from the mod's own
 *                        loaded XML and post it to the engine.
 *   postMapScriptInfo()  import one map script and post its description
 *                        plus its user-defined map options.
 *
 * The Python does the enumerating and writes a text file; we read it back
 * and post it. That is the same shape as post_unit_snapshot() and it earns
 * its keep here: the payload is a variable-length list of translated
 * strings, which is far cheaper to build in Python than to marshal field by
 * field through the C API.
 */
#ifndef CV4_MODHOST_SETUP_BRIDGE_H
#define CV4_MODHOST_SETUP_BRIDGE_H

#include "Cv4ModQuirks.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "cv4_ipc.h"
#include "cv4_py.h"
#include "cv4_gamesetup.h"

/* Registered by Cv4UtilityFacade.cpp. */
extern "C" void        cv4_util_add_map_dir(const char* dir);
extern "C" const char* cv4_util_map_dir(unsigned i);
extern "C" unsigned    cv4_util_map_dir_count();

namespace cv4bridge {

/* Quote a Windows path as a Python string literal. Backslashes become
 * forward slashes (Python and the Win32 API both accept them, and it dodges
 * escape-sequence surprises), and the apostrophe in "Sid Meier's" is
 * escaped — which is also why r'...' is not an option here. */
inline std::string pyQuote(const std::string& in)
{
    std::string out = "'";
    for (size_t i = 0; i < in.size(); ++i) {
        char ch = in[i];
        if (ch == '\\')      out += '/';
        else if (ch == '\'') out += "\\'";
        else                 out += ch;
    }
    out += "'";
    return out;
}

inline bool runPython(const std::string& src)
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return false;
    if (a->ErrOccurred()) cv4py::clearError("left by the DLL");   /* or this script fails with it */
    int rc = a->RunSimpleString(src.c_str());
    if (rc != 0) {
        /* PyRun_SimpleString already printed the traceback to sys.stderr if
         * one is attached; make sure the failure is visible either way. */
        cv4py::clearError("PyRun_SimpleString");
        fprintf(stderr, "[setup] python snippet failed (rc=%d) %s\n",
                rc, cv4py::lastError());
        return false;
    }
    return true;
}

inline std::string readFile(const char* path)
{
    std::string out;
    FILE* f = fopen(path, "rb");
    if (!f) return out;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

/* Plots-per-cell, read off the DLL LandscapeInfo once ResetLandscapeInfo
 * has run. CvMap multiplies a world size grid dimensions by this to get
 * real plot dimensions, so the setup screen needs it to show honest map
 * sizes instead of assuming 4. Shipped to the engine in SETUP_DATA as a
 * CONST section rather than compiled into the UI. */
inline int& plotsPerCellX() { static int v = 0; return v; }
inline int& plotsPerCellY() { static int v = 0; return v; }

/* Players a game can have, barbarians left out (and in Caveman2Cosmos the
 * animals, whom its getMaxCivPlayers counts). cv4_setup_query.py asks the DLL. */
inline int& maxCivs() { static int v = 50; return v; }
/* The rules file in use and the settings file, for the scripts. */
inline std::string& dllPath() { static std::string s; return s; }
inline std::string& optionsPath() { static std::string s; return s; }
inline std::string& wbDir() { static std::string s; return s; }        /* scenarios the player made */

inline std::string tempPath(const char* leaf)
{
    char dir[MAX_PATH] = {0};
    GetTempPathA(sizeof dir, dir);
    char p[MAX_PATH];
    _snprintf(p, sizeof p, "%s%s", dir, leaf);
    p[sizeof p - 1] = 0;
    return std::string(p);
}

/* ── Environment ──
 * hostDir is where cv4_mapenv.py / cv4_setup_query.py live (next to the
 * executable). The asset roots come from ModHost's own --root/--bts/--base
 * resolution, never from a constant in the Python. */
inline bool initEnv(const std::string& hostDir,
                    const std::string& modRoot,
                    const std::string& btsRoot,
                    const std::string& baseRoot,
                    bool early = false)         /* before the rules are loaded: folders and classes only */
{
    if (!cv4py::ready()) {
        fprintf(stderr, "[setup] python not available — map scripts disabled\n");
        return false;
    }

    std::string mapdirs = "[";
    for (unsigned i = 0; i < cv4_util_map_dir_count(); ++i) {
        if (i) mapdirs += ", ";
        mapdirs += pyQuote(cv4_util_map_dir(i));
    }
    mapdirs += "]";

    std::string src;
    src += "import sys, imp\n";
    src += "_e = sys.modules.get('Cv4Env')\n";
    src += "if _e is None:\n";
    src += "    _e = imp.new_module('Cv4Env')\n";
    src += "    _e.__file__ = '<modhost>'\n";
    src += "    sys.modules['Cv4Env'] = _e\n";
    src += "_e.host_dir  = " + pyQuote(hostDir)  + "\n";
    src += "_e.mod_root  = " + pyQuote(modRoot)  + "\n";
    src += "_e.quirks_dir = " + pyQuote(cv4mods::folder()) + "\n";     /* our folder for this mod, or '' */
    src += "_e.quirks_own = " + pyQuote(cv4mods::own()) + "\n";        /* the one it gets when there is none */
    src += "_e.bts_root  = " + pyQuote(btsRoot)  + "\n";
    src += "_e.base_root = " + pyQuote(baseRoot) + "\n";
    src += "_e.dll       = " + pyQuote(dllPath()) + "\n";
    src += "_e.options   = " + pyQuote(optionsPath()) + "\n";
    src += "_e.wb_dir    = " + pyQuote(wbDir()) + "\n";
    src += "_e.map_dirs  = " + mapdirs + "\n";
    src += early ? "_e.early = 1\n" : "_e.early = 0\n";
    src += "if _e.host_dir not in sys.path:\n";
    src += "    sys.path.insert(0, _e.host_dir)\n";
    src += "execfile(_e.host_dir + '/cv4_mapenv.py')\n";

    cv4py::failedImports().clear();                     /* the folders change */
    fprintf(stderr, "[setup] initialising map-script Python environment\n");
    bool ok = runPython(src);
    fprintf(stderr, "[setup] map-script environment %s (see mapenv.log)\n",
            ok ? "ready" : "FAILED");
    return ok;
}

/* ── SETUP_DATA ── */
inline bool postSetupData(cv4_ipc_conn* c)
{
    if (!cv4py::ready()) return false;
    std::string out = tempPath("cv4_setup.tsv");
    DeleteFileA(out.c_str());

    std::string src;
    src += "import sys, Cv4Env\n";
    src += "try:\n";
    src += "    import cv4_setup_query\n";
    src += "    cv4_setup_query.dump_setup(" + pyQuote(out) + ")\n";
    src += "except Exception:\n";
    src += "    import traceback; traceback.print_exc()\n";
    src += "    try:\n";
    src += "        import _cv4host\n";
    src += "        _cv4host.host_log('dump_setup failed: %s' % (sys.exc_info()[1],))\n";
    src += "    except Exception: pass\n";
    if (!runPython(src)) return false;

    std::string payload = readFile(out.c_str());
    const size_t civs = payload.find("\n@civs\t");        /* its last line, for us */
    if (civs != std::string::npos) {
        const int n = atoi(payload.c_str() + civs + 7);
        if (n > 1) maxCivs() = n;
        payload.resize(civs + 1);
    }
    /* Constants the Python enumeration cannot see: CvLandscapeInfo is not
     * exposed through CyGlobalContext, so plots-per-cell comes from the
     * C++ side. Appended as its own section so the engine never has to
     * assume a value. */
    if (!payload.empty()) {
        char cb[160];
        _snprintf(cb, sizeof cb,
                  "K\tCONST\t3\nR\t2\tMAX_CIV_PLAYERS\t%d\nR\t0\tPLOTS_PER_CELL_X\t%d\nR\t1\tPLOTS_PER_CELL_Y\t%d\n",
                  maxCivs(),
                  plotsPerCellX() > 0 ? plotsPerCellX() : 4,
                  plotsPerCellY() > 0 ? plotsPerCellY() : 4);
        cb[sizeof cb - 1] = 0;
        payload += cb;
    }
    if (payload.empty()) {
        fprintf(stderr, "[setup] SETUP_DATA enumeration produced nothing\n");
        return false;
    }
    int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SETUP_DATA,
                          payload.data(), (uint32_t)payload.size());
    /* Count the section headers so the log says something useful. */
    unsigned sections = 0, rows = 0;
    for (size_t i = 0; i < payload.size(); ++i) {
        if (i == 0 || payload[i - 1] == '\n') {
            if (payload[i] == 'K') ++sections;
            if (payload[i] == 'R') ++rows;
        }
    }
    fprintf(stderr, "[setup] SETUP_DATA posted: %u sections, %u rows, "
                    "%u bytes, rc=%d\n",
            sections, rows, (unsigned)payload.size(), rc);
    return rc == 0;
}

/* ── MAPSCRIPT_INFO ── */
inline bool postMapScriptInfo(cv4_ipc_conn* c, const char* stem)
{
    if (!cv4py::ready() || !stem || !stem[0]) return false;
    std::string out = tempPath("cv4_mapinfo.tsv");
    DeleteFileA(out.c_str());

    std::string src;
    src += "import sys, Cv4Env\n";
    src += "try:\n";
    src += "    import cv4_setup_query\n";
    /* Re-read the query helper on every request. The setup screen asks for
     * a script options each time the selection changes, so picking up an
     * edited cv4_setup_query.py without a 20-second DLL+XML reboot is well
     * worth one module recompile. */
    src += "    reload(cv4_setup_query)\n";
    src += "    cv4_setup_query.dump_mapscript(" + pyQuote(stem) + ", "
                                                 + pyQuote(out) + ")\n";
    src += "except Exception:\n";
    src += "    import traceback; traceback.print_exc()\n";
    if (!runPython(src)) return false;

    std::string payload = readFile(out.c_str());
    if (payload.empty()) {
        /* Report the failure to the engine rather than leaving the setup
         * screen waiting — an 'E' record is the documented way to say
         * "this script would not load". */
        payload = std::string("E\t") + stem + "\tno response from map script query\n";
    }
    int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_MAPSCRIPT_INFO,
                          payload.data(), (uint32_t)payload.size());
    fprintf(stderr, "[setup] MAPSCRIPT_INFO('%s') posted: %u bytes, rc=%d\n",
            stem, (unsigned)payload.size(), rc);
    return rc == 0;
}

/* Register <root>/PrivateMaps, PublicMaps and UnsupportedMaps for each
 * asset root, in content-layering order (mod overrides win). */
inline void registerMapDirs(const std::string& modRoot,
                            const std::string& btsRoot,
                            const std::string& baseRoot)
{
    const std::string roots[4] = { modRoot, btsRoot,
                                   baseRoot + "\\Warlords", baseRoot };
    const char* subs[3] = { "PrivateMaps", "PublicMaps", "UnsupportedMaps" };
    for (int r = 0; r < 4; ++r) {
        if (roots[r].empty()) continue;
        for (int s = 0; s < 3; ++s) {
            std::string d = roots[r] + "\\" + subs[s];
            DWORD attr = GetFileAttributesA(d.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES &&
                (attr & FILE_ATTRIBUTE_DIRECTORY))
                cv4_util_add_map_dir(d.c_str());
        }
    }
}

} /* namespace cv4bridge */

#endif /* CV4_MODHOST_SETUP_BRIDGE_H */
