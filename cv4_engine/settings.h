// settings.h — the player's settings, one "KEY value" line each, in the file that
// modhost's cv4_options.py keeps too. Lines neither side knows stay as they are.
#pragma once
#include <string>

namespace cv4engine {

void        settingsOpen(const std::string& file);
/* Reads the file again: modhost writes it while a game runs. */
void        settingsReload();
std::string settingText(const std::string& key, const std::string& otherwise);
int         setting(const std::string& key, int otherwise);
bool        settingKnown(const std::string& key);
/* Writes the file at once. */
void        settingPut(const std::string& key, const std::string& value);
void        settingPut(const std::string& key, int value);
void        settingRemove(const std::string& key);

} // namespace cv4engine
