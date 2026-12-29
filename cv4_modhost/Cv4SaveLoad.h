/* Cv4SaveLoad.h — drives `CvGame::read` from a CivBeyondSwordSave file.
 *
 * Civ4 savefile layout (verified against retail BTS 3.19):
 *   [uint32 SAVE_VERSION]
 *   [string mod-rel-path] [string mod-md5-hash]
 *   [uint32 unk = 0]
 *   [string version-str] [string md5-A] [string md5-B]
 *   [string md5-C scripts] [string md5-D xml]
 *   [uint32 init-core-serialised-size]
 *   [CvInitCore::write payload]
 *   [uint32 marker = 0]
 *   [zlib-compressed game state]:
 *     [CvGame::write payload]
 *     [8-byte CvGame→CvMap bridge — retail writer/reader asymmetry]
 *     [CvMap::write payload]
 *     [CvTeam::write payload × MAX_TEAMS]
 *     [CvPlayer::write payload × MAX_PLAYERS]
 *     [CvEventReporter::writeStatistics payload]
 *
 * On success returns 1; CvMap, CvGame, all 19 CvTeam, all 19 CvPlayer
 * are populated and post-load setupGraphical + setActivePlayer ran. */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>

namespace cv4 {

int cv4_load_savefile(HMODULE hMod, void* p_globals, const char* path);

/* The mirror image. Writes next to `path` first and replaces it only when the
 * new file is complete. mod_name ("Mods\\X\\") is for games that were not
 * loaded from a save. Returns 1 on success. Call it between ticks. */
/* How many civ slots the DLL has, how many players in all, and where
 * CvPlayer::read is among its virtual functions (write follows it). */
struct SaveShape { int civs, players, playerRead; };
SaveShape& save_shape();
int cv4_save_savefile(HMODULE hMod, void* p_globals, const char* path, const char* mod_name);

/* Names on the map. In retail the EXE owns them and keeps them in the save.
 * player -1: a landmark, which everybody sees. */
struct MapSign { int kind, x, y, player; std::wstring text; };
std::vector<MapSign>& map_signs();
/* A replay's contents, by CvReplayInfo::write and read (see Cv4Replays.h). */
bool replay_write(void* info, const char* path);
bool replay_read(void* info, const char* path);
std::string md5_text(const std::string& s);
/* The pickled string AoE's event script gave to be saved. */
std::string& save_script();

}  // namespace cv4
