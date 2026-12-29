// settings.cpp — see settings.h.
#include "settings.h"
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace cv4engine {
namespace {
std::string g_file;
std::vector<std::pair<std::string, std::string>> g_lines;        /* in the file's order */

void write()
{
    if (g_file.empty()) return;
    const std::string part = g_file + ".part";
    FILE* f = fopen(part.c_str(), "wb");
    if (!f) { fprintf(stderr, "[settings] can't write %s\n", part.c_str()); return; }
    bool ok = true;
    for (const auto& l : g_lines) ok = fprintf(f, "%s %s\n", l.first.c_str(), l.second.c_str()) > 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(part.c_str()); return; }
    remove(g_file.c_str());
    if (rename(part.c_str(), g_file.c_str()) != 0) fprintf(stderr, "[settings] can't replace %s\n", g_file.c_str());
}
std::pair<std::string, std::string>* find(const std::string& key)
{
    for (auto& l : g_lines) if (l.first == key) return &l;
    return nullptr;
}
} // namespace

void settingsOpen(const std::string& file) { g_file = file; settingsReload(); }

void settingsReload()
{
    FILE* f = fopen(g_file.c_str(), "rb");
    if (!f) return;
    g_lines.clear();
    char b[1024];
    while (fgets(b, sizeof b, f)) {
        std::string l = b;
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        const size_t s = l.find(' ');
        if (s == std::string::npos || s == 0) continue;
        g_lines.push_back({l.substr(0, s), l.substr(s + 1)});
    }
    fclose(f);
}

std::string settingText(const std::string& key, const std::string& otherwise)
{
    const auto* l = find(key);
    return l ? l->second : otherwise;
}
int setting(const std::string& key, int otherwise)
{
    const auto* l = find(key);
    return l ? atoi(l->second.c_str()) : otherwise;
}
bool settingKnown(const std::string& key) { return find(key) != nullptr; }

void settingPut(const std::string& key, const std::string& value)
{
    if (auto* l = find(key)) { if (l->second == value) return; l->second = value; }
    else g_lines.push_back({key, value});
    write();
}
void settingPut(const std::string& key, int value) { settingPut(key, std::to_string(value)); }
void settingRemove(const std::string& key)
{
    for (size_t i = 0; i < g_lines.size(); ++i) if (g_lines[i].first == key) { g_lines.erase(g_lines.begin() + i); write(); return; }
}

} // namespace cv4engine
