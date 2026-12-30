// cv4_settings.h — the player's settings file, shared by cv4_modhost and cv4_engine.
//
// One JSON file, cv4_settings.json beside the programs:
//
//     { "default": { "VIDEO_SIZE": "1280x720", "VOLUME_MUSIC": 12, ... },
//       "Ashes of Erebus": { "QUICK_MOVES_SPEED": 5 },
//       "Rhye's and Fall of Civilization": {} }
//
// "default" holds every setting. A section named after a mod's folder holds only
// what differs for that mod; an empty one says the mod was played and changed
// nothing. Reading a key looks in the mod's section, then in "default".
//
// Writing goes by the kind of the key (machineKey): the machine's settings (screen,
// sound, mouse, clock) go to "default", everything else (the options of play, the
// last choices for a new game) to the section of the mod that runs, and is taken
// out of it again when it equals "default". A key that someone put in a mod's
// section by hand stays there.
//
// Values are numbers or text. cv4_modhost's cv4_options.py reads and writes the
// same file with the same rules: keep the two in step.
//
// Header only, and written for the old standard library cv4_modhost builds with.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace cv4cfg {

typedef std::map<std::string, std::string> Section;
struct Doc {
    std::map<std::string, Section> sections;
    Section& def() { return sections["default"]; }
};

/* Settings of the machine, not of one mod. The names taken from the original's
 * CivilizationIV.ini ("AutoSaveInterval") are among them: they start with a capital
 * and go on in small letters. */
inline bool machineKey(const std::string& k)
{
    static const char* const pre[] = { "VIDEO_", "VOLUME_", "MOUSE_", "CLOCK_", "ALARM_", "MENU", 0 };
    for (int i = 0; pre[i]; ++i) if (k.compare(0, strlen(pre[i]), pre[i]) == 0) return true;
    return k.size() > 1 && k[1] >= 'a' && k[1] <= 'z';
}

// ---- reading -----------------------------------------------------------------
namespace detail {
struct In {
    const std::string& s; size_t i; bool bad, nested;
    explicit In(const std::string& text) : s(text), i(0), bad(false), nested(false) {}
    void space() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i; }
    bool take(char c) { space(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    static void utf8(std::string& o, unsigned c)
    {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
        else { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    }
    std::string text()
    {
        std::string o;
        if (!take('"')) { bad = true; return o; }
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c != '\\') { o += c; continue; }
            if (i >= s.size()) break;
            c = s[i++];
            if (c == 'n') o += '\n'; else if (c == 't') o += '\t'; else if (c == 'r') o += '\r';
            else if (c == 'b') o += '\b'; else if (c == 'f') o += '\f';
            else if (c == 'u' && i + 4 <= s.size()) { utf8(o, (unsigned)strtoul(s.substr(i, 4).c_str(), 0, 16)); i += 4; }
            else o += c;
        }
        if (i >= s.size()) bad = true; else ++i;
        return o;
    }
    /* A value as text: a number as it stands, true and false as 1 and 0. Anything
     * nested is skipped, since the file has none. */
    std::string value()
    {
        space();
        if (i >= s.size()) { bad = true; return ""; }
        if (s[i] == '"') return text();
        if (s[i] == '{' || s[i] == '[') {
            nested = true;
            int depth = 0; bool in = false;
            for (; i < s.size(); ++i) {
                const char c = s[i];
                if (in) { if (c == '\\') ++i; else if (c == '"') in = false; continue; }
                if (c == '"') in = true;
                else if (c == '{' || c == '[') ++depth;
                else if ((c == '}' || c == ']') && --depth == 0) { ++i; break; }
            }
            return "";
        }
        const size_t a = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ' ' && s[i] != '\r' && s[i] != '\n' && s[i] != '\t') ++i;
        const std::string w = s.substr(a, i - a);
        if (w == "true") return "1";
        if (w == "false" || w == "null") return "0";
        return w;
    }
};
inline bool whole(const std::string& v)
{
    size_t i = (!v.empty() && v[0] == '-') ? 1 : 0;
    if (i == v.size() || v.size() - i > 9 || (v[i] == '0' && v.size() - i > 1)) return false;
    for (; i < v.size(); ++i) if (v[i] < '0' || v[i] > '9') return false;
    return true;
}
inline std::string quoted(const std::string& v)
{
    std::string o = "\"";
    for (size_t i = 0; i < v.size(); ++i) {
        const unsigned char c = (unsigned char)v[i];
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n"; else if (c == '\t') o += "\\t"; else if (c == '\r') o += "\\r";
        else if (c < 0x20) { char b[8]; sprintf(b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
} // namespace detail

inline bool parse(const std::string& text, Doc& doc)
{
    detail::In in(text);
    doc.sections.clear();
    if (!in.take('{')) return false;
    if (in.take('}')) return true;
    do {
        const std::string name = in.text();
        if (in.bad || !in.take(':')) return false;
        if (!in.take('{')) { in.value(); continue; }          /* not a section: left out */
        Section& sec = doc.sections[name];
        if (in.take('}')) continue;
        do {
            const std::string key = in.text();
            if (in.bad || !in.take(':')) return false;
            in.nested = false;
            const std::string v = in.value();
            if (in.bad) return false;
            if (!in.nested) sec[key] = v;
        } while (in.take(','));
        if (!in.take('}')) return false;
    } while (in.take(','));
    return in.take('}');
}

/* 1 read, 0 no such file, -1 a file that cannot be understood. */
inline int load(const std::string& file, Doc& doc)
{
    FILE* f = fopen(file.c_str(), "rb");
    if (!f) return 0;
    std::string text; char b[4096]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) text.append(b, n);
    fclose(f);
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    return parse(text, doc) ? 1 : -1;
}

// ---- writing -----------------------------------------------------------------
inline std::string print(const Doc& doc)
{
    std::vector<std::string> names;
    names.push_back("default");
    for (std::map<std::string, Section>::const_iterator s = doc.sections.begin(); s != doc.sections.end(); ++s)
        if (s->first != "default") names.push_back(s->first);
    std::string o = "{\n";
    for (size_t n = 0; n < names.size(); ++n) {
        std::map<std::string, Section>::const_iterator s = doc.sections.find(names[n]);
        o += "    " + detail::quoted(names[n]) + ": {";
        if (s != doc.sections.end() && !s->second.empty()) {
            o += "\n";
            for (Section::const_iterator k = s->second.begin(); k != s->second.end(); ) {
                o += "        " + detail::quoted(k->first) + ": " + (detail::whole(k->second) ? k->second : detail::quoted(k->second));
                o += ++k == s->second.end() ? "\n" : ",\n";
            }
            o += "    ";
        }
        o += n + 1 < names.size() ? "},\n" : "}\n";
    }
    return o + "}\n";
}

inline bool save(const std::string& file, const Doc& doc)
{
    const std::string part = file + ".part", text = print(doc);
    FILE* f = fopen(part.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(part.c_str()); return false; }
    /* The other program may hold the file for a moment. */
    for (int i = 0; i < 20; ++i) {
        remove(file.c_str());
        if (rename(part.c_str(), file.c_str()) == 0) return true;
    }
    remove(part.c_str());
    return false;
}

// ---- the rules ---------------------------------------------------------------
inline const std::string* find(const Doc& doc, const std::string& mod, const std::string& key)
{
    std::map<std::string, Section>::const_iterator s = doc.sections.find(mod);
    if (!mod.empty() && s != doc.sections.end()) {
        Section::const_iterator k = s->second.find(key);
        if (k != s->second.end()) return &k->second;
    }
    s = doc.sections.find("default");
    if (s == doc.sections.end()) return 0;
    Section::const_iterator k = s->second.find(key);
    return k == s->second.end() ? 0 : &k->second;
}

inline void put(Doc& doc, const std::string& mod, const std::string& key, const std::string& value)
{
    Section& def = doc.def();
    if (mod.empty() || mod == "default") { def[key] = value; return; }
    Section& mine = doc.sections[mod];
    if (machineKey(key)) {
        if (mine.count(key)) mine[key] = value; else def[key] = value;
        return;
    }
    Section::const_iterator d = def.find(key);
    if (d != def.end() && d->second == value) mine.erase(key); else mine[key] = value;
}

/* Back to what "default" says; a machine setting goes from "default" too. */
inline void drop(Doc& doc, const std::string& mod, const std::string& key)
{
    if (!mod.empty() && doc.sections.count(mod)) doc.sections[mod].erase(key);
    if (mod.empty() || mod == "default" || machineKey(key)) doc.def().erase(key);
}

/* The folder name of a mod's path: the name of its section. */
inline std::string modOf(std::string path)
{
    while (!path.empty() && (path[path.size() - 1] == '/' || path[path.size() - 1] == '\\')) path.erase(path.size() - 1);
    const size_t cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

} // namespace cv4cfg
