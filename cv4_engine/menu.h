// menu.h — the main menu and its screens: Play Now, Custom Game, Hot Seat, Play
// Scenario, Load Game, Settings, Mods. What is on them comes from
// data/main_menu.xml and from modhost (setup_data.h), how they look from the
// mod's theme (theme.h).
#pragma once
#include <string>
#include <vector>

namespace cv4engine {

bool menuLoad(const std::string& xml);

/* Where the host keeps saved games (--saves, from a host that runs under Wine): the
 * Load Game page lists that folder. Empty: CV4_SAVE_DIR, else the Documents folder. */
std::string& menuSaveFolder();

/* The backgrounds the mod offers (CIV4MainMenus.xml) and the player's choice. */
struct MenuBack { std::string type, name, scene /* a .nif */, song; };
const std::vector<MenuBack>& menuBacks();
const MenuBack* menuBack();

/* Inside an ImGui frame. Returns what is to be done, or "":
 *   "exit"  "mapinfo <script>"  "startgame ..."  "loadgame <file>"
 *   "screen <id>"  "mod <folder>"  "settings" (a setting has changed)
 * `sound` gets the interface sound to play. `hostReady`: modhost has loaded the mod. */
std::string menuRender(float W, float H, float wheel, bool hostReady, const std::string& hostStatus, std::string& sound);
/* "Loading..." or an error over the background; true: back to the menu. */
bool menuStatus(float W, float H, bool error, const std::string& message, std::string& sound, const std::string& button = "Back to Menu");
/* Esc: one level up. False on the first page. */
bool menuEscape();
/* Back to the first page, for the next time the menu shows. */
void menuHome();

} // namespace cv4engine
