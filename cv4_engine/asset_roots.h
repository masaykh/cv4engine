#pragma once

/* Where the game's files are: the mod, then Beyond the Sword, then Warlords, then
 * the base game. The first folder that has a file wins, as in the original. */

#include <cstdlib>
#include <string>
#include <vector>

namespace cv4engine {

/* The host passes the folders it uses (--root, --bts, --base). The defaults serve
 * when the engine runs alone. Set once, before anything loads. */
struct AssetFolders {
    static std::string game()
    {
        const char* set = getenv("CIV4_DIR");
        return set ? set : "C:/Program Files (x86)/Steam/steamapps/common/"
                           "Sid Meier's Civilization IV Beyond the Sword";
    }
    std::string base = game();
    std::string bts = base + "/Beyond the Sword";
    std::string mod = bts + "/Mods/Ashes of Erebus";
};
inline AssetFolders& assetFolders() { static AssetFolders f; return f; }

inline std::vector<std::string> defaultAssetRoots()
{
    const AssetFolders& f = assetFolders();
    std::vector<std::string> r = { f.mod, f.bts, f.base + "/Warlords", f.base };
    if (f.mod == f.bts) r.erase(r.begin());
    return r;
}

} // namespace cv4engine
