#pragma once

/* What differs between the systems the engine runs on, as far as files and the
 * other program are concerned.
 *
 * The host (cv4_modhost.exe) is always a Windows program; on Linux it runs under
 * Wine while the engine is a native program. Every path the host knows is a
 * Windows one (C:\Games\...\Art\x.dds), and mods are written on Windows, where
 * Art/Interface/Buttons/x.dds and art\interface\buttons\X.DDS are one file. A
 * Linux engine has to turn both into something it can open. */

#include <string>

namespace cv4engine {

/* --drives "C=/home/x/.wine/drive_c;Z=/": where each Windows drive is on this
 * system. The host builds it from Wine's own answers. May be called again; the
 * new list replaces the old. On Windows it is kept but not used. */
void setDrives(const std::string& list);
const std::string& drives();

/* A path that came from the host, from the mod's data or from the command line,
 * as this system opens it.
 *   Windows: the argument, unchanged.
 *   Linux:   X:\a\b and X:/a/b go through the drive list, backslashes become
 *            slashes, and when no file of exactly that name exists the path is
 *            looked up folder by folder without regard to case. A path that
 *            cannot be found comes back mapped but otherwise as written, so a
 *            file to be created still lands in the right place.
 * Cheap for a path that exists as written (one look); the rest is remembered. */
std::string nativePath(const std::string& path);

/* The other way, for a path the engine hands to the host: /home/x/.wine/drive_c/a
 * becomes C:\a (the longest drive folder that fits; Z: when only that fits).
 * Unchanged on Windows and when no drive fits. */
std::string hostPath(const std::string& path);

/* The Wine version when this Windows program runs under Wine, else "". Always ""
 * for a native Linux build. */
std::string wineVersion();

/* This process' number, for the pipe's name. */
unsigned long processId();

/* The command that starts a Windows program from here: nothing on Windows,
 * "wine" (or $CV4_WINE) on Linux. */
std::string windowsRunner();

} // namespace cv4engine
