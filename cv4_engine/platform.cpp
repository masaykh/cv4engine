/* platform.cpp - see platform.h.
 *
 * The Linux part is written with the standard library only, so that a test can
 * run it on Windows too: -DCV4_PLATFORM_TEST builds the Linux behaviour on any
 * system and leaves SDL out (tools/platform_test.cpp).
 *
 * Optional, Linux only: -DCV4_WRAP_FOPEN together with the linker options
 * -Wl,--wrap=fopen -Wl,--wrap=fopen64 sends every fopen of the program (ours,
 * pugixml's) through nativePath. That is the net under the places that build a
 * file name from a folder and a fixed name ("/Assets/XML/Art/...") and open it
 * directly: a mod that writes "Assets/xml" still loads.
 */
#include "platform.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#  include <process.h>          /* _getpid: the C library's, not a Win32 call */
#else
#  include <unistd.h>
#endif
#if !defined(CV4_PLATFORM_TEST)
#  include <SDL3/SDL.h>
#endif

#if defined(__linux__) || defined(CV4_PLATFORM_TEST)
#  define CV4_FOREIGN_PATHS 1   /* paths arrive in Windows form and have to be turned */
#endif

namespace cv4engine {

namespace {

std::string& driveList() { static std::string s; return s; }

#ifdef CV4_FOREIGN_PATHS
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

std::mutex g_mu;
std::map<char, std::string> g_drive;            /* 'C' -> /home/x/.wine/drive_c (no slash at the end, but "/") */

std::string lower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

std::string join(const std::string& dir, const std::string& name)
{
    if (dir.empty()) return name;
    return dir.back() == '/' ? dir + name : dir + "/" + name;
}

/* "", "/", "C:" and "C:/" have no folder above them to look in. */
bool isTop(const std::string& p)
{
    if (p.empty() || p == "/" || p == ".") return true;
    const bool letter = p.size() >= 2 && p[1] == ':' && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'));
    return letter && (p.size() == 2 || (p.size() == 3 && p[2] == '/'));
}

void splitLast(const std::string& p, std::string& dir, std::string& name)
{
    const size_t cut = p.find_last_of('/');
    if (cut == std::string::npos) { dir.clear(); name = p; return; }
    dir = p.substr(0, cut == 0 ? 1 : cut);
    if (dir.size() == 2 && dir[1] == ':') dir += '/';
    name = p.substr(cut + 1);
}

/* The names in a folder, by their lower-case form. Read once; read again when a
 * name is missed and the folder has changed since. */
struct Listing {
    std::unordered_map<std::string, std::string> byLower;
    std::unordered_map<std::string, bool> exact;
    fs::file_time_type when{};
    Clock::time_point checked{};
    bool ok = false;
};
std::unordered_map<std::string, Listing> g_listings;

void readListing(const std::string& dir, Listing& l)
{
    l.byLower.clear(); l.exact.clear();
    std::error_code ec;
    const fs::path at = fs::path(dir.empty() ? std::string(".") : dir);
    l.when = fs::last_write_time(at, ec);
    l.ok = false;
    for (fs::directory_iterator it(at, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        l.exact[name] = true;
        l.byLower.emplace(lower(name), name);          /* of two that differ only in case the first found wins */
        l.ok = true;
    }
    l.checked = Clock::now();
}

Listing& listingOf(const std::string& dir, bool missed)
{
    auto it = g_listings.find(dir);
    if (it == g_listings.end()) {
        Listing& l = g_listings[dir];
        readListing(dir, l);
        return l;
    }
    Listing& l = it->second;
    if (missed) {
        std::error_code ec;
        const fs::file_time_type now = fs::last_write_time(fs::path(dir.empty() ? std::string(".") : dir), ec);
        l.checked = Clock::now();
        if (ec || now != l.when) readListing(dir, l);
    }
    return l;
}

/* The real name of `name` in `dir` (a folder that exists as written), or "". */
std::string findIn(const std::string& dir, const std::string& name)
{
    const std::string low = lower(name);
    for (int pass = 0; pass < 2; ++pass) {
        Listing& l = listingOf(dir, pass == 1);
        if (l.exact.count(name)) return name;
        const auto it = l.byLower.find(low);
        if (it != l.byLower.end()) return it->second;
    }
    return std::string();
}

/* Is there something of exactly this name? On Linux the system says so. Where the
 * test runs on Windows the system ignores case, so the names are compared. */
bool existsExact(const std::string& p)
{
    std::error_code ec;
    if (!fs::exists(fs::path(p), ec)) return false;
#if defined(_WIN32)
    std::string at = p;
    while (!isTop(at)) {
        std::string dir, name;
        splitLast(at, dir, name);
        if (!name.empty()) {
            bool same = false;
            for (fs::directory_iterator it(fs::path(dir.empty() ? std::string(".") : dir), ec), end; !ec && it != end; it.increment(ec))
                if (it->path().filename().string() == name) { same = true; break; }
            if (!same) return false;
        }
        if (dir == at) break;
        at = dir;
    }
#endif
    return true;
}

/* A folder as written -> the folder as it is on disk; nothing when there is none.
 * Both answers are remembered; "there is none" only for a few seconds. */
struct Resolved { std::string real; bool found; Clock::time_point at; };
std::unordered_map<std::string, Resolved> g_dirs;

std::optional<std::string> resolveDir(const std::string& dir)
{
    if (isTop(dir)) return dir;
    const auto had = g_dirs.find(dir);
    if (had != g_dirs.end() && (had->second.found || Clock::now() - had->second.at < std::chrono::seconds(3))) {
        if (had->second.found) return had->second.real;
        return std::nullopt;
    }
    std::optional<std::string> out;
    std::error_code ec;
    if (existsExact(dir) && fs::is_directory(fs::path(dir), ec)) out = dir;
    else {
        std::string above, name;
        splitLast(dir, above, name);
        if (above != dir) {
            const std::optional<std::string> up = resolveDir(above);
            if (up) {
                const std::string real = findIn(*up, name);
                if (!real.empty() && fs::is_directory(fs::path(join(*up, real)), ec)) out = join(*up, real);
            }
        }
    }
    g_dirs[dir] = Resolved{ out ? *out : std::string(), (bool)out, Clock::now() };
    return out;
}

/* Slashes, the drive, no doubled slashes. */
std::string mapped(const std::string& path)
{
    std::string q;
    q.reserve(path.size() + 32);
    for (char c : path) {
        if (c == '\\') c = '/';
        if (c == '/' && !q.empty() && q.back() == '/') continue;
        q += c;
    }
    if (q.size() >= 2 && q[1] == ':' && ((q[0] >= 'A' && q[0] <= 'Z') || (q[0] >= 'a' && q[0] <= 'z'))) {
        const char letter = (char)(q[0] >= 'a' ? q[0] - 32 : q[0]);
        const auto d = g_drive.find(letter);
        if (d != g_drive.end()) {
            std::string rest = q.substr(2);
            if (!rest.empty() && rest[0] != '/') rest = "/" + rest;
            q = d->second == "/" ? (rest.empty() ? std::string("/") : rest) : d->second + rest;
        } else {
            static std::map<char, bool> told;
            if (!told[letter]) { told[letter] = true; fprintf(stderr, "[platform] no folder known for drive %c: (%s); --drives has \"%s\"\n", letter, path.c_str(), driveList().c_str()); }
        }
    }
    while (q.size() > 1 && q.back() == '/' && !isTop(q)) q.pop_back();
    return q;
}
#endif // CV4_FOREIGN_PATHS

} // namespace

void setDrives(const std::string& list)
{
    driveList() = list;
#ifdef CV4_FOREIGN_PATHS
    std::lock_guard<std::mutex> lk(g_mu);
    g_drive.clear();
    size_t at = 0;
    while (at < list.size()) {
        size_t end = list.find(';', at);
        if (end == std::string::npos) end = list.size();
        const std::string one = list.substr(at, end - at);
        at = end + 1;
        if (one.size() < 3 || one[1] != '=') continue;
        char letter = one[0];
        if (letter >= 'a' && letter <= 'z') letter = (char)(letter - 32);
        std::string root = one.substr(2);
        for (char& c : root) if (c == '\\') c = '/';
        while (root.size() > 1 && root.back() == '/') root.pop_back();
        g_drive[letter] = root;
    }
#endif
}

const std::string& drives() { return driveList(); }

std::string nativePath(const std::string& path)
{
#ifdef CV4_FOREIGN_PATHS
    if (path.empty()) return path;
    std::lock_guard<std::mutex> lk(g_mu);
    const std::string q = mapped(path);
    if (isTop(q) || existsExact(q)) return q;
    std::string dir, name;
    splitLast(q, dir, name);
    const std::optional<std::string> real = resolveDir(dir);
    if (!real) return q;
    const std::string file = findIn(*real, name);
    return join(*real, file.empty() ? name : file);
#else
    return path;
#endif
}

std::string hostPath(const std::string& path)
{
#ifdef CV4_FOREIGN_PATHS
    std::lock_guard<std::mutex> lk(g_mu);
    char best = 0; size_t bestLen = 0;
    for (const auto& d : g_drive) {
        const std::string& r = d.second;
        const bool fits = r == "/" ? (!path.empty() && path[0] == '/')
                        : (path.compare(0, r.size(), r) == 0 && (path.size() == r.size() || path[r.size()] == '/'));
        if (fits && (best == 0 || r.size() > bestLen)) { best = d.first; bestLen = r.size(); }
    }
    if (!best) return path;
    std::string rest = path.substr(g_drive[best] == "/" ? 0 : bestLen);
    for (char& c : rest) if (c == '/') c = '\\';
    if (rest.empty()) rest = "\\";
    return std::string(1, best) + ":" + rest;
#else
    return path;
#endif
}

std::string wineVersion()
{
#if defined(_WIN32) && !defined(CV4_PLATFORM_TEST)
    /* Wine's ntdll says which Wine it is; no Windows has this name. */
    static std::string version; static bool asked = false;
    if (!asked) {
        asked = true;
        if (SDL_SharedObject* nt = SDL_LoadObject("ntdll.dll")) {
            typedef const char* (*Fn)(void);
            if (Fn f = (Fn)SDL_LoadFunction(nt, "wine_get_version")) { const char* v = f(); version = v && *v ? v : "unknown"; }
            SDL_UnloadObject(nt);
        }
        SDL_ClearError();
    }
    return version;
#else
    return std::string();
#endif
}

unsigned long processId()
{
#if defined(_WIN32)
    return (unsigned long)_getpid();
#else
    return (unsigned long)getpid();
#endif
}

std::string windowsRunner()
{
#if defined(_WIN32)
    return std::string();
#else
    const char* w = getenv("CV4_WINE");
    return w && *w ? w : "wine";
#endif
}

} // namespace cv4engine

#if defined(__linux__) && defined(CV4_WRAP_FOPEN)
extern "C" {
FILE* __real_fopen(const char* path, const char* mode);
FILE* __real_fopen64(const char* path, const char* mode);
FILE* __wrap_fopen(const char* path, const char* mode)
{
    return __real_fopen(path ? cv4engine::nativePath(path).c_str() : path, mode);
}
FILE* __wrap_fopen64(const char* path, const char* mode)
{
    return __real_fopen64(path ? cv4engine::nativePath(path).c_str() : path, mode);
}
}
#endif
