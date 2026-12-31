/* platform_test.cpp - checks nativePath / hostPath of ../platform.cpp.
 *
 *   c++ -std=c++20 -DCV4_PLATFORM_TEST -I .. -o platform_test platform_test.cpp ../platform.cpp
 *   platform_test <an empty scratch folder>
 *
 * Runs on Linux and, since CV4_PLATFORM_TEST builds the Linux behaviour
 * everywhere, on Windows as well. Makes a small folder tree with names in mixed
 * case, maps a made-up drive Q: to it and asks for its files the way a careless
 * Windows mod would. Exit code 0: all passed.
 */
#include "platform.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using cv4engine::nativePath;
using cv4engine::hostPath;

static int g_fail = 0;
static void same(const char* what, const std::string& got, const std::string& want)
{
    if (got == want) { printf("ok   %s\n", what); return; }
    ++g_fail;
    printf("FAIL %s\n     got  %s\n     want %s\n", what, got.c_str(), want.c_str());
}
static void touch(const std::string& p) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p) << "x"; }

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: platform_test <scratch folder>\n"); return 2; }
    std::string top = fs::absolute(argv[1]).generic_string();
    while (top.size() > 1 && top.back() == '/') top.pop_back();
    const std::string T = top + "/tree";
    fs::remove_all(T);
    touch(T + "/Mods/Ashes of Erebus/Assets/Art/Interface/Buttons/Units/Warrior.dds");
    touch(T + "/Mods/Ashes of Erebus/Assets/XML/Art/CIV4ArtDefines_Unit.xml");
    touch(T + "/Mods/Ashes of Erebus/Assets/Sounds/Soundtrack/Opening.MP3");
    touch(T + "/Mods/Ashes of Erebus/Resource/Civ4.thm");
    fs::create_directories(T + "/Saves/single");

    cv4engine::setDrives("Q=" + T + ";q2=ignored;R=" + T + "/Mods/");
    const std::string M = T + "/Mods/Ashes of Erebus";

    same("exact Windows path", nativePath("Q:\\Mods\\Ashes of Erebus\\Assets\\Art\\Interface\\Buttons\\Units\\Warrior.dds"), M + "/Assets/Art/Interface/Buttons/Units/Warrior.dds");
    same("forward slashes, lower-case drive letter", nativePath("q:/Mods/Ashes of Erebus/Resource/Civ4.thm"), M + "/Resource/Civ4.thm");
    same("wrong case in folders and file", nativePath("Q:\\MODS\\ashes of erebus\\assets\\art\\INTERFACE\\buttons\\units\\WARRIOR.DDS"), M + "/Assets/Art/Interface/Buttons/Units/Warrior.dds");
    same("wrong case in the extension only", nativePath("Q:/Mods/Ashes of Erebus/Assets/Sounds/Soundtrack/Opening.mp3"), M + "/Assets/Sounds/Soundtrack/Opening.MP3");
    same("native folder plus a careless relative part", nativePath(M + "/Assets/" + "art\\interface/Buttons\\units/warrior.dds"), M + "/Assets/Art/Interface/Buttons/Units/Warrior.dds");
    same("doubled slash", nativePath(M + "//Assets/xml/art/civ4artdefines_unit.xml"), M + "/Assets/XML/Art/CIV4ArtDefines_Unit.xml");
    same("the same again (from memory)", nativePath(M + "//Assets/xml/art/civ4artdefines_unit.xml"), M + "/Assets/XML/Art/CIV4ArtDefines_Unit.xml");
    same("a second drive, mapped deeper", nativePath("R:\\Ashes of Erebus\\resource\\civ4.THM"), M + "/Resource/Civ4.thm");
    same("a folder", nativePath("Q:\\mods\\ASHES OF EREBUS\\"), M);
    same("the drive alone", nativePath("Q:\\"), T);
    same("missing file in a folder of other case: folder corrected, name kept", nativePath("Q:\\saves\\SINGLE\\New Game.CivBeyondSwordSave"), T + "/Saves/single/New Game.CivBeyondSwordSave");
    same("missing folder: mapped, otherwise as written", nativePath("Q:\\Nowhere\\Sub\\File.txt"), T + "/Nowhere/Sub/File.txt");
    same("unknown drive: only the slashes", nativePath("W:\\a\\b.txt"), "W:/a/b.txt");
    same("relative path without a file", nativePath("no such folder\\x.dds"), "no such folder/x.dds");
    same("empty", nativePath(""), "");

    /* A file that appears later, under another case than asked for. */
    same("not there yet", nativePath("Q:\\saves\\single\\auto.sav"), T + "/Saves/single/auto.sav");
    touch(T + "/Saves/single/AUTO.SAV");
#if !defined(_WIN32)      /* Windows is slow to change a folder's time stamp, by which the change is noticed */
    same("found once it exists", nativePath("Q:\\saves\\single\\auto.sav"), T + "/Saves/single/AUTO.SAV");
#endif

    same("back to the host: deepest drive wins", hostPath(M + "/Resource/Civ4.thm"), "R:\\Ashes of Erebus\\Resource\\Civ4.thm");
    same("back to the host: other drive", hostPath(T + "/Saves/single/a.sav"), "Q:\\Saves\\single\\a.sav");
    same("back to the host: the drive's folder itself", hostPath(T), "Q:\\");
    same("back to the host: no drive fits", hostPath("relative/x"), "relative/x");
    same("there and back", nativePath(hostPath(M + "/Resource/Civ4.thm")), M + "/Resource/Civ4.thm");

#if !defined(_WIN32)
    cv4engine::setDrives("C=" + T + ";Z=/");
    same("Z: is the whole system", nativePath("Z:" + M + "/resource/civ4.thm"), M + "/Resource/Civ4.thm");
    same("back to the host through Z:", hostPath("/usr/lib"), "Z:\\usr\\lib");
    same("back to the host: C: before Z:", hostPath(T + "/Saves"), "C:\\Saves");
    same("root", nativePath("Z:\\"), "/");
#endif

    printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
