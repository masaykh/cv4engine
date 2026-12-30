// settings.cpp — see settings.h.
#include "settings.h"
#include "../cv4_ipc/cv4_settings.h"
#include <cstdio>
#include <cstdlib>

namespace cv4engine {
namespace {
std::string  g_file, g_mod;
cv4cfg::Doc  g_doc;

/* The file as it is now: cv4_modhost writes it too. A file that is not there for a
 * moment, or cannot be read, leaves what we have. */
void refresh()
{
    if (g_file.empty()) return;
    cv4cfg::Doc d;
    const int r = cv4cfg::load(g_file, d);
    if (r == 1) g_doc = d;
    else if (r < 0) fprintf(stderr, "[settings] %s cannot be read as it is: left alone until a setting changes\n", g_file.c_str());
}
void write()
{
    if (g_file.empty()) return;
    if (!cv4cfg::save(g_file, g_doc)) fprintf(stderr, "[settings] can't write %s\n", g_file.c_str());
}
} // namespace

void settingsOpen(const std::string& file) { g_file = file; settingsReload(); }
void settingsMod(const std::string& mod) { g_mod = mod; }
void settingsReload() { refresh(); }

std::string settingText(const std::string& key, const std::string& otherwise)
{
    const std::string* v = cv4cfg::find(g_doc, g_mod, key);
    return v ? *v : otherwise;
}
int setting(const std::string& key, int otherwise)
{
    const std::string* v = cv4cfg::find(g_doc, g_mod, key);
    return v ? atoi(v->c_str()) : otherwise;
}
bool settingKnown(const std::string& key) { return cv4cfg::find(g_doc, g_mod, key) != nullptr; }

void settingPut(const std::string& key, const std::string& value)
{
    const std::string* v = cv4cfg::find(g_doc, g_mod, key);
    if (v && *v == value) return;
    refresh();
    cv4cfg::put(g_doc, g_mod, key, value);
    write();
}
void settingPut(const std::string& key, int value) { settingPut(key, std::to_string(value)); }
void settingRemove(const std::string& key)
{
    if (!cv4cfg::find(g_doc, g_mod, key)) return;
    refresh();
    cv4cfg::drop(g_doc, g_mod, key);
    write();
}

} // namespace cv4engine
