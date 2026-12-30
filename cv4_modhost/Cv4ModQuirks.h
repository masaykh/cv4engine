// Cv4ModQuirks.h — what is special about the mod that runs, from our folder for it:
//
//     <engine folder>/mods/<the mod's folder name>/mod.json
//
// (in the source tree cv4_engine/mods, in a release `mods` beside the programs).
// Everything the two programs need for one mod and no other belongs in that folder,
// not in the code: see cv4_engine/mods/README.md for the files and their keys.
// The file has the shape of the settings file: parts with plain values.
#pragma once
#include "../cv4_ipc/cv4_settings.h"
#include <string>
#include <windows.h>

namespace cv4mods {

inline std::string& folder() { static std::string s; return s; }      /* "" = we have none for this mod */
inline cv4cfg::Doc& doc()    { static cv4cfg::Doc d; return d; }

/* Where our folders for mods are, with its slash; and the folder a mod gets when
 * none is ours yet (made when something is first kept there, such as compiled scripts). */
inline std::string& base() { static std::string s; return s; }
inline std::string& own()  { static std::string s; return s; }

inline bool isDir(const std::string& p)
{
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
inline bool isFile(const std::string& p)
{
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
inline bool fileHas(const std::string& file, const std::string& text)
{
    FILE* f = fopen(file.c_str(), "rb");
    if (!f) return false;
    std::string all; char b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) all.append(b, n);
    fclose(f);
    return all.find(text) != std::string::npos;
}
/* Does a folder's mod.json say it is for this mod too? Its part "applies_to":
 *   "folders": "Name One;Name Two"       other names of the mod's folder
 *   "file" and "text"                    a file of the mod (from its folder) that holds a text:
 *                                        how a whole family of mods is known */
inline bool appliesTo(const cv4cfg::Doc& d, const std::string& mod, const std::string& modDir)
{
    std::map<std::string, cv4cfg::Section>::const_iterator s = d.sections.find("applies_to");
    if (s == d.sections.end()) return false;
    cv4cfg::Section::const_iterator k = s->second.find("folders");
    if (k != s->second.end()) {
        std::string one;
        for (size_t i = 0; i <= k->second.size(); ++i) {
            if (i < k->second.size() && k->second[i] != ';') { one += k->second[i]; continue; }
            while (!one.empty() && one[0] == ' ') one.erase(0, 1);
            while (!one.empty() && one[one.size() - 1] == ' ') one.erase(one.size() - 1);
            if (!one.empty() && lstrcmpiA(one.c_str(), mod.c_str()) == 0) return true;
            one.clear();
        }
    }
    cv4cfg::Section::const_iterator f = s->second.find("file"), t = s->second.find("text");
    return f != s->second.end() && t != s->second.end() && !t->second.empty() && fileHas(modDir + "\\" + f->second, t->second);
}

/* Once, at the start: `home` is the folder of the programs, with its slash. The
 * folder is, in this order: the one with the mod's name, if it has a mod.json; one
 * whose mod.json says it applies to this mod; the one with the mod's name. */
inline void open(const std::string& home, const std::string& mod, const std::string& modDir)
{
    const std::string at[2] = { home + "mods\\", home + "..\\cv4_engine\\mods\\" };
    for (int i = 0; i < 2 && base().empty(); ++i) if (isDir(at[i])) base() = at[i];
    if (base().empty()) base() = at[0];
    own() = base() + mod;
    if (isFile(own() + "\\mod.json")) folder() = own();
    else {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((base() + "*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
                cv4cfg::Doc d;
                if (cv4cfg::load(base() + fd.cFileName + "\\mod.json", d) == 1 && appliesTo(d, mod, modDir)) {
                    folder() = base() + fd.cFileName;
                    fprintf(stderr, "[mods] \"%s\" is taken as one of the family of \"%s\"\n", mod.c_str(), fd.cFileName);
                    break;
                }
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        if (folder().empty() && isDir(own())) folder() = own();
    }
    if (folder().empty()) { fprintf(stderr, "[mods] no folder of ours for \"%s\": nothing special is known about it\n", mod.c_str()); return; }
    const int r = cv4cfg::load(folder() + "\\mod.json", doc());
    if (r < 0) fprintf(stderr, "[mods] %s\\mod.json cannot be read: left out\n", folder().c_str());
    fprintf(stderr, "[mods] %s%s\n", folder().c_str(), r == 1 ? ", with mod.json" : "");
}

inline const cv4cfg::Section* part(const char* name)
{
    std::map<std::string, cv4cfg::Section>::const_iterator s = doc().sections.find(name);
    return s == doc().sections.end() ? 0 : &s->second;
}
inline const std::string* text(const char* partName, const char* key)
{
    const cv4cfg::Section* s = part(partName);
    if (!s) return 0;
    cv4cfg::Section::const_iterator k = s->find(key);
    return k == s->end() ? 0 : &k->second;
}
inline int number(const char* partName, const char* key, int otherwise)
{
    const std::string* v = text(partName, key);
    return v ? atoi(v->c_str()) : otherwise;
}

} // namespace cv4mods
