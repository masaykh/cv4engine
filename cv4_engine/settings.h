// settings.h — the player's settings: cv4_settings.json, which cv4_modhost keeps too.
// A value is looked up for the mod that runs, then under "default"; the file and the
// rules of writing are in cv4_ipc/cv4_settings.h.
#pragma once
#include <string>

namespace cv4engine {

void        settingsOpen(const std::string& file);
/* The folder name of the mod that runs: its section of the file. */
void        settingsMod(const std::string& mod);
/* Reads the file again: modhost writes it while a game runs. */
void        settingsReload();
std::string settingText(const std::string& key, const std::string& otherwise);
int         setting(const std::string& key, int otherwise);
bool        settingKnown(const std::string& key);
/* Writes the file at once: a setting of the machine under "default", any other in
 * the mod's section (and out of it again when it says what "default" says). */
void        settingPut(const std::string& key, const std::string& value);
void        settingPut(const std::string& key, int value);
void        settingRemove(const std::string& key);

} // namespace cv4engine
