/* cv4_modhost — the 32-bit half. Loads a mod's CvGameCoreDLL.dll, gives it the
 * interfaces the original program would, starts cv4_engine.exe and keeps the game
 * and the window in step through a named pipe (a socket under Wine, see "Linux").
 *
 *   cv4_modhost.exe [rules.dll] [--base <game folder>] [--root <mod folder>]
 *                   [--load <save>] [--autostart <action>] [--log <file>|stdout]
 *                   [--console]    a window that shows the log as it is written
 */
#define WIN32_LEAN_AND_MEAN
#include "Cv4DllProc.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>
#include <map>

#include "cv4_ipc.h"
#include "Cv4SaveLoad.h"
#include "Cv4ProgramDir.h"
#include "Cv4ModQuirks.h"

/* Generated client stubs + Utility facade + host-local iface impls. */

/* Path A constants — defaults for a 9-player Custom Game on Pangaea-class
 * setup. Mirrors retail "Custom Game → Start" with all-random civ/leader.
 * explicit set* calls with int indices to bypass STANDARD_X
 * string-typed defines that would AV the DLL otherwise. */
namespace pathA {
    /* Game mode (CvInitCore::init arg). 0 = GAMEMODE_NEW_GAME / SP. */
    constexpr int GAMEMODE_SP        = 0;

    /* Player slot fixture — 9 active (0=human, 1..8=AI), 9..17 closed.
     * Naming avoids the SDK CvDefines.h macros MAX_PLAYERS/etc. */
    /* AoE/Ashes of Erebus raised MAX_PLAYERS to 53 (vanilla BTS is 19). Verified
     * via WinDbg: CvGame::doVoteSelection sweeps all slots — loop bound 0x19EE4 /
     * CvPlayer stride 0x7D4 = 53. Every slot must have its per-player arrays
     * allocated (reset) or unguarded all-player sweeps deref NULL and AV. */
    int kMaxSlots          = 53;          /* set by read_slots() from the DLL */
    /* The last three slots are not civs: AoE puts its barbarians at
     * MAX_CIV_PLAYERS (ORC), +1 (ANIMAL) and +2 (DEMON) — CvDefines.h. */
    int kMaxCivSlots       = 50;
    int kBarbs             = 3;           /* other mods have one, right after the civs */
    int kOrcSlot           = kMaxCivSlots;
    /* Fallback player count, used only when neither the setup screen nor the
     * world size supplies one. Loops must use the runtime activeSlots. */
    constexpr int kDefaultActiveSlots = 9;
    constexpr int kHumanSlot         = 0;

    /* SlotStatus enum (CvEnums.h). */
    constexpr int SS_OPEN            = 0;
    constexpr int SS_COMPUTER        = 1;
    constexpr int SS_CLOSED          = 2;
    constexpr int SS_TAKEN           = 3;

    /* SlotClaim enum. */
    constexpr int SC_UNASSIGNED      = 0;
    constexpr int SC_RESERVED        = 1;
    constexpr int SC_ASSIGNED        = 2;

    /* STANDARD_X enum indices (verify against XML if changed). */
    constexpr int WORLD_STANDARD     = 3;
    constexpr int CLIMATE_TEMPERATE  = 0;
    constexpr int SEALEVEL_MEDIUM    = 1;
    constexpr int ERA_ANCIENT        = 0;
    constexpr int GAMESPEED_NORMAL   = 2;
    constexpr int TURNTIMER_MEDIUM   = 3;
    constexpr int CALENDAR_DEFAULT   = 0;

    /* Handicap (difficulty). 4 = NOBLE in vanilla, may shift in mods. */
    constexpr int HANDICAP_NOBLE     = 4;
}

#include "cv4_iface_defaults.h"
#include "CvDLLFAStarIFaceBase.h"
#include "Cv4FAStarIFaceImpl.h"
#include "Cv4PythonFacade.h"
#include "Cv4XmlIFaceImpl.h"
#include "Cv4UtilityFacade.h"
#include "Cv4LiveInterface.h"
extern "C" bool cv4_util_find_map_script(const char* name, char* out, unsigned outsz);
#include "Cv4UnitEvents.h"
#include "cv4_gamesetup.h"
#include "cv4_pyshim.h"
#include "cv4_setup_bridge.h"
#include "Cv4Scenario.h"
#include "cv4_tlog.h"   /* MUST be last: timestamps all fprintf(stderr,...) */

/* A file beside this program: scripts, settings, logs. */
static std::string home_file(const char* name)
{
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(NULL, exe, sizeof exe);
    std::string dir = exe;
    dir.resize(dir.find_last_of("/\\") + 1);
    return dir + name;
}
static std::string home_dir() { const std::string s = home_file(""); return s.substr(0, s.find_last_not_of("\\/") + 1); }
static std::string home_file_py(const char* name) { return cv4bridge::pyQuote(home_file(name)); }

extern "C" void cv4_util_set_roots(const char* mod, const char* bts, const char* base);

/* ── Linux ──
 * This program is always a Windows one; on Linux it runs under Wine, and the
 * engine beside it may be a native Linux program. Then the two cannot share a
 * Windows pipe: they talk over a socket on 127.0.0.1 (cv4_ipc_sock.c), and every
 * path handed to the engine is given the way Linux knows the file.
 *
 * Which transport: the socket under Wine, the pipe on Windows. The environment
 * variable CV4_IPC=tcp or CV4_IPC=pipe forces one of them (for tests; a native
 * Linux engine cannot use the pipe, so there "pipe" is not obeyed). The host
 * decides and tells the engine (--ipc); the engine has no switch of its own.
 *
 * All of it is in the host of the Linux package only (built with
 * -DCV4_HOST_SOCKETS, cv4_modhost_wine.exe). The host of the Windows package
 * has the pipe alone and none of the Wine questions below: it needs neither,
 * and a program that asks "am I under Wine?" and carries Winsock looks like
 * something else to an antivirus. */

/* Wine's version, or NULL on a real Windows: only Wine's ntdll has this name. */
extern "C" { volatile long g_cv4_debugger_go = 0; }   /* see --wait-debugger */

static const char* wine_version()
{
#ifdef CV4_HOST_SOCKETS
    typedef const char* (__cdecl *Fn)(void);
    const HMODULE nt = GetModuleHandleA("ntdll.dll");
    const Fn f = nt ? (Fn)GetProcAddress(nt, "wine_get_version") : NULL;
    return f ? f() : NULL;
#else
    return NULL;
#endif
}

/* A Linux program (ELF), not a Windows one? */
static bool is_linux_program(const char* file)
{
    unsigned char head[4] = { 0, 0, 0, 0 };
    DWORD got = 0;
    const HANDLE h = CreateFileA(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    ReadFile(h, head, sizeof head, &got, NULL);
    CloseHandle(h);
    return got == 4 && head[0] == 0x7f && head[1] == 'E' && head[2] == 'L' && head[3] == 'F';
}
static bool is_file(const std::string& f)
{
    const DWORD a = GetFileAttributesA(f.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* A Windows path as Linux opens the same file: Wine's own answer (kernel32
 * wine_get_unix_file_name). Unchanged when Wine has none. */
static std::string unix_path(const std::string& dos)
{
#ifndef CV4_HOST_SOCKETS
    return dos;
#else
    typedef char* (__cdecl *Fn)(const WCHAR*);
    static const Fn f = (Fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "wine_get_unix_file_name");
    if (!f || dos.empty()) return dos;
    std::vector<WCHAR> w(dos.size() + 2);
    if (!MultiByteToWideChar(CP_ACP, 0, dos.c_str(), -1, &w[0], (int)w.size())) return dos;
    char* u = f(&w[0]);
    if (!u) { fprintf(stderr, "[modhost] no Linux path for %s\n", dos.c_str()); return dos; }
    std::string out = u;
    HeapFree(GetProcessHeap(), 0, u);
    while (out.size() > 1 && out[out.size() - 1] == '/') out.resize(out.size() - 1);
    return out;
#endif
}

/* "C=/home/x/.wine/drive_c;Z=/": where Linux has each drive of this Wine. The
 * engine turns the paths that reach it later inside messages with it. */
static std::string drive_map()
{
    std::string out;
    const DWORD have = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(have & (1u << i))) continue;
        const char dos[4] = { (char)('A' + i), ':', '\\', 0 };
        const std::string u = unix_path(dos);
        if (u.empty() || u[0] != '/') continue;
        if (!out.empty()) out += ';';
        out += (char)('A' + i);
        out += '=';
        out += u;
    }
    return out;
}

static bool g_engine_started = false;    /* Wine gives no process id for a Linux program */

/* Spawn the engine process. Returns the engine PID (and process handle by
 * out-param) on success, 0 on failure. */
static DWORD spawn_engine(const char* engine_exe, HANDLE* out_hproc,
                          const char* log_target, bool nif_verbose, const std::string& more)
{
    char cmd[4096];
    /* Engine derives its endpoint from its own PID — we discover it by
     * looking at GetProcessId after CreateProcess returns. Forward our
     * `--log` selection so engine logs go to its own sibling file
     * (cv4_engine.log) or stdout in lockstep. Also forward --nif-verbose. */
    const char* verbose_arg = nif_verbose ? " --nif-verbose" : "";
    if (log_target && log_target[0] == '/') {       /* a Linux path, for a Linux engine: may hold spaces */
        _snprintf(cmd, sizeof cmd, "\"%s\" --log \"%s\"%s", engine_exe, log_target, verbose_arg);
    } else if (log_target) {
        _snprintf(cmd, sizeof cmd, "\"%s\" --log %s%s", engine_exe, log_target, verbose_arg);
    } else {
        _snprintf(cmd, sizeof cmd, "\"%s\"%s", engine_exe, verbose_arg);
    }
    cmd[sizeof cmd - 1] = 0;
    if (strlen(cmd) + more.size() < sizeof cmd) strcat(cmd, more.c_str());

    STARTUPINFOA si = {0};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi = {0};
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "[modhost] CreateProcess(%s) failed: %lu\n",
                engine_exe, GetLastError());
        return 0;
    }
    g_engine_started = true;
    if (pi.hThread) CloseHandle(pi.hThread);
    *out_hproc = pi.hProcess;
    return pi.dwProcessId;
}

/* The rules to load for `path`. Where a wrapper of ours stands in for the game's
 * file, the original is beside it as CvGameCoreDLL_real.dll. Everything here finds
 * the rules by their usual name, so a copy of the original is used from our own
 * folder; the installation stays as it is. */
static std::string rules_file(const std::string& path)
{
    const size_t cut = path.find_last_of("/\\");
    const std::string real = (cut == std::string::npos ? std::string() : path.substr(0, cut + 1)) + "CvGameCoreDLL_real.dll";
    WIN32_FILE_ATTRIBUTE_DATA from, have;
    if (!GetFileAttributesExA(real.c_str(), GetFileExInfoStandard, &from)) return path;
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    std::string dir = exe;
    dir.resize(dir.find_last_of("/\\") + 1);
    dir += "_rules";
    CreateDirectoryA(dir.c_str(), NULL);
    const std::string copy = dir + "\\CvGameCoreDLL.dll";
    if (!GetFileAttributesExA(copy.c_str(), GetFileExInfoStandard, &have) || have.nFileSizeLow != from.nFileSizeLow
        || CompareFileTime(&have.ftLastWriteTime, &from.ftLastWriteTime) != 0) {
        const bool ok = CopyFileA(real.c_str(), copy.c_str(), FALSE) != 0;
        fprintf(stderr, "[modhost] %s is a wrapper; copy of the original in %s: %s\n", path.c_str(), dir.c_str(), ok ? "ok" : "FAILED");
        if (!ok) return path;
    }
    return copy;
}

/* The first argument may name the rules file; without it the mod's own is used, and
 * the expansion's for a mod that has none. */
static bool dll_given(int argc, char** argv) { return argc >= 2 && strncmp(argv[1], "--", 2) != 0; }
static std::string mod_rules(const std::string& mod_root, const std::string& bts_root)
{
    const std::string own = mod_root + "\\Assets\\CvGameCoreDLL.dll";
    return GetFileAttributesA(own.c_str()) != INVALID_FILE_ATTRIBUTES ? own : bts_root + "\\Assets\\CvGameCoreDLL.dll";
}

/* Start this program anew, window and all, with another mod's folder. A mod without
 * rules of its own runs on the expansion's. */
static bool start_mod(int argc, char** argv, std::string root, const char* bts_root, const char* from)
{
    for (size_t i = 0; i < root.size(); ++i) if (root[i] == '/') root[i] = '\\';
    const std::string dll = mod_rules(root, bts_root);
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    std::string cmd = std::string("\"") + exe + "\" \"" + dll + "\"";
    for (int i = dll_given(argc, argv) ? 2 : 1; i < argc; ++i) {
        if (strcmp(argv[i], "--load") == 0 || strcmp(argv[i], "--autostart") == 0
            || strcmp(argv[i], "--attach") == 0 || strcmp(argv[i], "--root") == 0
            || strcmp(argv[i], "--ipc") == 0) { ++i; continue; }
        cmd += std::string(" \"") + argv[i] + "\"";
    }
    cmd += " --root \"" + root + "\"";
    bool home = false;                       /* the mod the player began with: the way back */
    for (int i = 1; i < argc; ++i) if (strcmp(argv[i], "--home") == 0) home = true;
    if (!home) cmd += std::string(" --home \"") + from + "\"";
    STARTUPINFOA si = {0};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {0};
    std::vector<char> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    const bool ok = CreateProcessA(exe, &buf[0], NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) != 0;
    fprintf(stderr, "[modhost] other mod: %s -> %s (%lu)\n", cmd.c_str(), ok ? "ok" : "FAILED", ok ? pi.dwProcessId : GetLastError());
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return ok;
}

/* Start this program again for the engine that is already running: a DLL can
 * run only one game, and the player keeps the window. `load`: a save to go on
 * with; `action`: what the menu should do at once; both empty: main menu. */
static bool restart_host(int argc, char** argv, DWORD engine_pid, const char* ipc,
                         const std::string& load, const std::string& action)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    std::string cmd = std::string("\"") + exe + "\"";
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--load") == 0 || strcmp(argv[i], "--autostart") == 0
            || strcmp(argv[i], "--attach") == 0 || strcmp(argv[i], "--ipc") == 0) { ++i; continue; }
        cmd += std::string(" \"") + argv[i] + "\"";
    }
    char b[40];
    _snprintf(b, sizeof b, " --attach %lu", engine_pid);
    cmd += b;
    /* A socket's address cannot be worked out from the engine's process id. */
    if (ipc && cv4_ipc_is_tcp(ipc)) cmd += std::string(" --ipc ") + ipc;
    if (!load.empty())   cmd += " --load \"" + load + "\" --autostart startgame";
    else if (!action.empty()) cmd += " --autostart \"" + action + "\"";
    STARTUPINFOA si = {0};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {0};
    std::vector<char> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    const bool ok = CreateProcessA(exe, &buf[0], NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) != 0;
    fprintf(stderr, "[modhost] restart: %s -> %s (%lu)\n", cmd.c_str(), ok ? "ok" : "FAILED", ok ? pi.dwProcessId : GetLastError());
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return ok;
}

#include "cv4_prof.h"
extern "C" { volatile int g_cv4_prof_tag = 0; }
bool g_log_detail = false;       /* LogDetail = 1 in the settings */
static char g_log_path[MAX_PATH] = "";
static int run_python(const char* code);

/* Write the save that was asked for. Only between ticks. */
static void write_pending_save(HMODULE h, void* globals)
{
    const std::string path = cv4saves::savePath();
    cv4saves::savePath().clear();
    run_python("import cv4_saves\ncv4_saves.before()\n");
    const int ok = cv4::cv4_save_savefile(h, globals, path.c_str(), cv4saves::modName().c_str());
    run_python(ok ? "cv4_saves.after(1)\n" : "cv4_saves.after(0)\n");
}

/* What the DLL was doing. It keeps no frame pointers: whatever on the stack looks
 * like a return address, with the names of its symbol file if it has one. */
static void dll_stack(DWORD esp)
{
    const DWORD* sp = (const DWORD*)esp;
    const BYTE* lo = (const BYTE*)cv4::dll_symbols().dll;
    MEMORY_BASIC_INFORMATION mb;
    if (!lo || !VirtualQuery(sp, &mb, sizeof mb)) return;
    const DWORD* end = (const DWORD*)((BYTE*)mb.BaseAddress + mb.RegionSize);
    const DWORD size = ((IMAGE_NT_HEADERS32*)(lo + ((IMAGE_DOS_HEADER*)lo)->e_lfanew))->OptionalHeader.SizeOfCode;
    for (int shown = 0; sp < end && shown < 24; ++sp) {
        const BYTE* a = (const BYTE*)*sp;
        if (a < lo + 0x1010 || a >= lo + 0x1000 + size) continue;
        if (a[-5] != 0xe8 && !(a[-2] == 0xff && (a[-1] & 0x38) == 0x10) && !(a[-3] == 0xff && (a[-2] & 0x38) == 0x10) && !(a[-6] == 0xff && (a[-5] & 0x38) == 0x10)) continue;
        fprintf(stderr, "[modhost]   stack +0x%lx %s\n", (unsigned long)(a - lo), cv4::name_of(a).c_str());
        ++shown;
    }
}

/* For tests: CV4_STACK_AFTER=seconds writes the stack of the main thread then, twice. */
static HANDLE g_main_thread = 0;
static DWORD WINAPI stack_watch(void* seconds)
{
    Sleep((DWORD)seconds * 1000);
    cv4::name_of(cv4::dll_symbols().dll);                 /* reads the names while nothing is held up */
    for (int i = 0; i < 2; ++i, Sleep(1500)) {
        CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(g_main_thread) == (DWORD)-1) return 0;
        const BOOL got = GetThreadContext(g_main_thread, &c);
        static DWORD copy[65536]; DWORD n = 0;
        MEMORY_BASIC_INFORMATION mb;
        if (got && VirtualQuery((void*)c.Esp, &mb, sizeof mb)) {
            n = (DWORD)((BYTE*)mb.BaseAddress + mb.RegionSize - (BYTE*)c.Esp);
            if (n > sizeof copy) n = sizeof copy;
            memcpy(copy, (void*)c.Esp, n);
        }
        ResumeThread(g_main_thread);                      /* before anything that allocates or prints */
        if (n < sizeof copy) memset((BYTE*)copy + n, 0, sizeof copy - n);
        fprintf(stderr, "[modhost] watch: the main thread is at %p %s\n", (void*)c.Eip, cv4::name_of((void*)c.Eip).c_str());
        dll_stack((DWORD)copy);
    }
    return 0;
}

/* Vectored exception handler — catches anything that local SEH misses
 * (terminate/abort/non-continuable raises). Logs the exception code and
 * lets the default handler take over so the process still dies, but at
 * least we know WHY it died. */
/* Where the last fault was, for the message the player sees: "CvGameCoreDLL.dll+0x1234". */
static char g_fault_where[96] = "";
static LONG WINAPI cv4_modhost_veh(EXCEPTION_POINTERS* info)
{
    /* OutputDebugString: Caveman2Cosmos tells a debugger everything it does. */
    if (info->ExceptionRecord->ExceptionCode == 0x40010006 || info->ExceptionRecord->ExceptionCode == 0x4001000A)
        return EXCEPTION_CONTINUE_SEARCH;
    fprintf(stderr, "[modhost] *** VEH: exception 0x%08lx at %p ***\n",
            info->ExceptionRecord->ExceptionCode,
            info->ExceptionRecord->ExceptionAddress);
    {
        HMODULE mod = NULL; char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)info->ExceptionRecord->ExceptionAddress, &mod)) GetModuleFileNameA(mod, name, MAX_PATH);
        const char* s = strrchr(name, '\\');
        _snprintf(g_fault_where, sizeof g_fault_where, "%s+0x%lx", s ? s + 1 : name,
                  (unsigned long)((char*)info->ExceptionRecord->ExceptionAddress - (char*)mod));
        g_fault_where[sizeof g_fault_where - 1] = 0;
    }
    /* Where: the module and offset, and the callers' return addresses. */
    static LONG reports = 0;
    if ((info->ExceptionRecord->ExceptionCode == 0xC0000005 || info->ExceptionRecord->ExceptionCode == 0xC0000374)   /* the heap found itself damaged */
        && InterlockedIncrement(&reports) <= 5) {
        void* at[17] = { info->ExceptionRecord->ExceptionAddress };
        const unsigned short n = CaptureStackBackTrace(0, 16, at + 1, NULL);
        for (unsigned i = 0; i <= n; ++i) {
            HMODULE mod = NULL; char name[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)at[i], &mod)) GetModuleFileNameA(mod, name, MAX_PATH);
            const char* s = strrchr(name, '\\');
            fprintf(stderr, "[modhost]   %s %s+0x%lx %s\n", i ? "from" : "at", s ? s + 1 : name,
                    (unsigned long)((char*)at[i] - (char*)mod), mod == cv4::dll_symbols().dll ? cv4::name_of(at[i]).c_str() : "");
        }
        dll_stack(info->ContextRecord->Esp);
        if (info->ExceptionRecord->NumberParameters >= 2)
            fprintf(stderr, "[modhost]   %s address %p\n", info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                    (void*)info->ExceptionRecord->ExceptionInformation[1]);
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* Run a Python snippet through python24.dll's PyRun_SimpleString. Returns the
 * interpreter rc (0 = OK) or -1 if the entry point isn't available. The GIL is
 * held on this (the embedding) thread between DLL update ticks, so this is safe
 * to call from the game loop. */
static int run_python_now(const char* script);
static int run_python(const char* script)
{
    const int was = g_cv4_prof_tag;
    if (was == 0) g_cv4_prof_tag = 9;
    const int rc = run_python_now(script);
    g_cv4_prof_tag = was;
    return rc;
}
static int run_python_now(const char* script)
{
    HMODULE hPy = GetModuleHandleA("python24.dll");
    if (!hPy) return -1;
    typedef int (__cdecl *PyRunFn)(const char*);
    PyRunFn pyRun = (PyRunFn)cv4::proc(hPy, "PyRun_SimpleString");
    if (!pyRun) return -1;
    return pyRun(script);
}

/* A civilization and leader for each slot that wants a random one. AoE's
 * CvGame::init picks them itself; the standard rules leave it to the EXE. No
 * civilization or leader comes twice while there are others. */
/* `early`: before CvGame::init, as the original's program does it, and only for
 * players with neither a civilization nor a leader. Rules that fill the gaps
 * themselves in init (Ashes of Erebus) do it with a generator that is not seeded
 * yet, and gave everyone the same civilization in every game (issue #40). What is
 * half chosen (a mod's "random good leader") is left to the rules, and to the
 * second call after init. */
static bool pick_random_civs(HMODULE h, void* globals, void* ic, int activeSlots, bool early = false)
{
    typedef int   (__thiscall *SlotGet)(void*, int);
    typedef void  (__thiscall *SlotSet)(void*, int, int);
    typedef void* (__thiscall *InfoFn)(void*, int);
    typedef int   (__thiscall *IntFn)(void*);
    typedef bool  (__thiscall *BoolFn)(void*);
    typedef bool  (__thiscall *HasFn)(void*, int);
    #define CV4_GET(name, type, sym) type name = (type)cv4::proc(h, sym)
    CV4_GET(getCiv,    SlotGet, "?getCiv@CvInitCore@@QBE?AW4CivilizationTypes@@W4PlayerTypes@@@Z");
    CV4_GET(getLeader, SlotGet, "?getLeader@CvInitCore@@QBE?AW4LeaderHeadTypes@@W4PlayerTypes@@@Z");
    CV4_GET(getStatus, SlotGet, "?getSlotStatus@CvInitCore@@QBE?AW4SlotStatus@@W4PlayerTypes@@@Z");
    CV4_GET(setCiv,    SlotSet, "?setCiv@CvInitCore@@QAEXW4PlayerTypes@@W4CivilizationTypes@@@Z");
    CV4_GET(setLeader, SlotSet, "?setLeader@CvInitCore@@QAEXW4PlayerTypes@@W4LeaderHeadTypes@@@Z");
    CV4_GET(civInfo,   InfoFn,  "?getCivilizationInfo@CvGlobals@@QAEAAVCvCivilizationInfo@@W4CivilizationTypes@@@Z");
    CV4_GET(numCivs,   IntFn,   "?getNumCivilizationInfos@CvGlobals@@QAEHXZ");
    CV4_GET(numLeaders, IntFn,  "?getNumLeaderHeadInfos@CvGlobals@@QAEHXZ");
    CV4_GET(playable,  BoolFn,  "?isPlayable@CvCivilizationInfo@@QBE_NXZ");
    CV4_GET(aiPlayable, BoolFn, "?isAIPlayable@CvCivilizationInfo@@QBE_NXZ");
    CV4_GET(leads,     HasFn,   "?isLeaders@CvCivilizationInfo@@QBE_NH@Z");
    #undef CV4_GET
    if (!getCiv || !getLeader || !getStatus || !setCiv || !setLeader || !civInfo || !numCivs || !numLeaders || !playable || !aiPlayable || !leads) {
        fprintf(stderr, "[start] cannot pick random civilizations: missing exports\n");
        return false;
    }
    const int nc = numCivs(globals), nl = numLeaders(globals);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    srand((unsigned)now.LowPart ^ GetTickCount());
    std::vector<char> civUsed((size_t)nc, 0), leaderUsed((size_t)nl, 0);
    for (int s = 0; s < activeSlots; ++s) {
        const int c = getCiv(ic, s), l = getLeader(ic, s);
        if (c >= 0 && c < nc) civUsed[(size_t)c] = 1;
        if (l >= 0 && l < nl) leaderUsed[(size_t)l] = 1;
    }
    for (int s = 0; s < activeSlots; ++s) {
        const int status = getStatus(ic, s);
        if (status != pathA::SS_TAKEN && status != pathA::SS_COMPUTER) continue;
        int civ = getCiv(ic, s), leader = getLeader(ic, s);
        if (civ >= 0 && leader >= 0) continue;
        if (early && (civ >= 0 || leader >= 0)) continue;
        for (int again = 0; civ < 0 && again < 2; ++again) {
            std::vector<int> may;
            for (int c = 0; c < nc; ++c) {
                void* info = civInfo(globals, c);
                if (!(status == pathA::SS_TAKEN ? playable : aiPlayable)(info) || (!again && civUsed[(size_t)c])) continue;
                if (leader >= 0 && !leads(info, leader)) continue;
                may.push_back(c);
            }
            if (!may.empty()) civ = may[(size_t)rand() % may.size()];
        }
        if (civ < 0) { if (early) continue; return false; }
        for (int again = 0; leader < 0 && again < 2; ++again) {
            std::vector<int> may;
            for (int l = 0; l < nl; ++l)
                if (leads(civInfo(globals, civ), l) && (again || !leaderUsed[(size_t)l])) may.push_back(l);
            if (!may.empty()) leader = may[(size_t)rand() % may.size()];
        }
        if (leader < 0) { if (early) continue; return false; }
        civUsed[(size_t)civ] = leaderUsed[(size_t)leader] = 1;
        setCiv(ic, s, civ); setLeader(ic, s, leader);
        fprintf(stderr, "[start] slot %d: random civilization %d, leader %d\n", s, civ, leader);
    }
    return true;
}

/* Assign each active slot a player colour.
 *
 * CvPlayer::getPlayerColor() is just `GC.getInitCore().getColor(getID())` -
 * a read-back of whatever was stored. Nothing in the DLL ever derives one,
 * because in retail the SETUP SCREEN picks it; the EXE owns this the same
 * way it owns the FAStar finders. Our boot was storing -1 (NO_PLAYERCOLOR)
 * for every slot, so every colour lookup downstream returned nothing and
 * unit bodies kept the raw TeamColor placeholder.
 *
 * Policy matches what the setup screen does: take the civilization's
 * <DefaultPlayerColor>, and if another slot already claimed it, walk to the
 * next free one. Civs are only known after CvGame::init has resolved the
 * random picks, so this has to run after that, not during slot config.
 */
static void assign_player_colors(HMODULE h, void* globals, void* ic, int activeSlots)
{
    typedef int  (__thiscall *ICGetSlotFn)(void*, int);
    typedef void (__thiscall *ICSetSlotFn)(void*, int, int);
    typedef void* (__thiscall *GetInfoFn)(void*, int);
    typedef int  (__thiscall *GetIntFn)(void*);

    ICGetSlotFn icGetCiv   = (ICGetSlotFn)cv4::proc(
        h, "?getCiv@CvInitCore@@QBE?AW4CivilizationTypes@@W4PlayerTypes@@@Z");
    ICGetSlotFn icGetColor = (ICGetSlotFn)cv4::proc(
        h, "?getColor@CvInitCore@@QBE?AW4PlayerColorTypes@@W4PlayerTypes@@@Z");
    ICSetSlotFn icSetColor = (ICSetSlotFn)cv4::proc(
        h, "?setColor@CvInitCore@@QAEXW4PlayerTypes@@W4PlayerColorTypes@@@Z");
    GetInfoFn   gcGetCivInfo = (GetInfoFn)cv4::proc(
        h, "?getCivilizationInfo@CvGlobals@@QAEAAVCvCivilizationInfo@@W4CivilizationTypes@@@Z");
    GetIntFn    civDefColor = (GetIntFn)cv4::proc(
        h, "?getDefaultPlayerColor@CvCivilizationInfo@@QBEHXZ");
    GetIntFn    gcNumColors = (GetIntFn)cv4::proc(
        h, "?getNumPlayerColorInfos@CvGlobals@@QAEHXZ");

    if (!icGetCiv || !icSetColor || !gcGetCivInfo || !civDefColor || !gcNumColors) {
        fprintf(stderr, "[colors] cannot assign player colours: missing exports\n");
        return;
    }

    int nColors = 0;
    __try { nColors = gcNumColors(globals); }
    __except (EXCEPTION_EXECUTE_HANDLER) { nColors = 0; }
    if (nColors <= 0) {
        fprintf(stderr, "[colors] getNumPlayerColorInfos()=%d — cannot assign\n", nColors);
        return;
    }

    std::vector<char> taken((size_t)nColors, 0);
    int assigned = 0;
    /* The barbarian slots already hold their civs' colours; keep AI and human
     * players from picking the same ones. */
    for (int s = pathA::kOrcSlot; icGetColor && s < pathA::kMaxSlots; ++s) {
        __try {
            int cur = icGetColor(ic, s);
            if (cur >= 0 && cur < nColors) taken[(size_t)cur] = 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    for (int s = 0; s < activeSlots; ++s) {
        __try {
            /* Respect a colour that is already set (a save load, or a future
             * setup screen that lets the player choose one). */
            int cur = icGetColor ? icGetColor(ic, s) : -1;
            if (cur >= 0 && cur < nColors) {
                taken[(size_t)cur] = 1;
                continue;
            }
            int civ = icGetCiv(ic, s);
            int want = -1;
            if (civ >= 0) {
                void* civInfo = gcGetCivInfo(globals, civ);
                if (civInfo) want = civDefColor(civInfo);
            }
            if (want < 0 || want >= nColors || taken[(size_t)want]) {
                /* Collision or no default: first free colour. */
                want = -1;
                for (int c = 0; c < nColors; ++c) {
                    if (!taken[(size_t)c]) { want = c; break; }
                }
            }
            if (want < 0) continue;          /* more players than colours */
            taken[(size_t)want] = 1;
            icSetColor(ic, s, want);
            ++assigned;
            if (s < 8)
                fprintf(stderr, "[colors] slot %d: civ=%d -> playerColor=%d\n",
                        s, civ, want);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            fprintf(stderr, "[colors] slot %d: RAISED while assigning colour\n", s);
        }
    }
    fprintf(stderr, "[colors] assigned %d/%d player colours (of %d available)\n",
            assigned, activeSlots, nColors);
}

/* Post per-slot player colours so the engine can substitute them for the
 * TeamColor.bmp placeholder on unit bodies.
 *
 * Chain (all DllExport, all __thiscall except the static player accessor):
 *   CvPlayerAI::getPlayerNonInl(slot)        -> CvPlayer*
 *   CvPlayer::getPlayerColor()               -> PlayerColorTypes
 *   CvGlobals::getPlayerColorInfo(pct)       -> CvPlayerColorInfo&
 *   CvPlayerColorInfo::getColorTypePrimary() -> ColorTypes
 *   CvGlobals::getColorInfo(ct)              -> CvColorInfo&
 *   CvColorInfo::getColor()                  -> const NiColorA&  (4 floats)
 *
 * SEH-wrapped per slot: an uninitialised or closed slot anywhere in this
 * chain hands back a garbage reference, and this runs on the boot thread
 * where a fault would take the game with it. A slot that faults is simply
 * marked invalid.
 */
/* Has any player's colour changed since this was last asked? */
static bool player_colors_changed(HMODULE h)
{
    typedef void* (__cdecl *GetPlayerFn)(int);
    typedef int (__thiscall *GetIntFn)(void*);
    static GetPlayerFn getPlayer = (GetPlayerFn)cv4::proc(h, "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    static GetIntFn getPlayerColor = (GetIntFn)cv4::proc(h, "?getPlayerColor@CvPlayer@@QBE?AW4PlayerColorTypes@@XZ");
    static std::vector<int> last;
    if (!getPlayer || !getPlayerColor) return false;
    std::vector<int> now((size_t)pathA::kMaxSlots, -1);
    for (int s = 0; s < pathA::kMaxSlots; ++s) {
        __try { if (void* p = getPlayer(s)) now[(size_t)s] = getPlayerColor(p); }
        __except (EXCEPTION_EXECUTE_HANDLER) { now[(size_t)s] = -1; }
    }
    if (now == last) return false;
    const bool first = last.empty();
    last = now;
    return !first;
}

static void post_player_colors(cv4_ipc_conn* c, HMODULE h, void* globals)
{
    typedef void* (__cdecl   *GetPlayerFn)(int);
    typedef int   (__thiscall *GetIntFn)(void*);
    typedef void* (__thiscall *GetInfoFn)(void*, int);
    typedef const float* (__thiscall *GetColorFn)(void*);

    GetPlayerFn getPlayer = (GetPlayerFn)cv4::proc(
        h, "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    GetIntFn    getPlayerColor = (GetIntFn)cv4::proc(
        h, "?getPlayerColor@CvPlayer@@QBE?AW4PlayerColorTypes@@XZ");
    GetInfoFn   getPCInfo = (GetInfoFn)cv4::proc(
        h, "?getPlayerColorInfo@CvGlobals@@QAEAAVCvPlayerColorInfo@@W4PlayerColorTypes@@@Z");
    GetIntFn    getPrimary = (GetIntFn)cv4::proc(
        h, "?getColorTypePrimary@CvPlayerColorInfo@@QBEHXZ");
    GetIntFn    getSecondary = (GetIntFn)cv4::proc(
        h, "?getColorTypeSecondary@CvPlayerColorInfo@@QBEHXZ");
    GetInfoFn   getColorInfo = (GetInfoFn)cv4::proc(
        h, "?getColorInfo@CvGlobals@@QAEAAVCvColorInfo@@W4ColorTypes@@@Z");
    GetColorFn  getColor = (GetColorFn)cv4::proc(
        h, "?getColor@CvColorInfo@@QBEABVNiColorA@@XZ");

    if (!getPlayer || !getPlayerColor || !getPCInfo || !getPrimary ||
        !getColorInfo || !getColor) {
        fprintf(stderr, "[colors] player-colour exports unavailable; units will "
                        "render the raw TeamColor placeholder\n");
        return;
    }

    const int nSlots = pathA::kMaxSlots;
    size_t sz = sizeof(cv4_player_colors_header) +
                (size_t)nSlots * sizeof(cv4_player_color);
    std::vector<uint8_t> buf(sz, 0);
    cv4_player_colors_header* hdr = (cv4_player_colors_header*)&buf[0];
    hdr->numSlots = (uint32_t)nSlots;
    cv4_player_color* out = (cv4_player_color*)(&buf[0] + sizeof(*hdr));

    int nValid = 0;
    for (int s = 0; s < nSlots; ++s) {
        __try {
            void* player = getPlayer(s);
            if (!player) continue;
            int pct = getPlayerColor(player);
            if (pct < 0) continue;
            void* pci = getPCInfo(globals, pct);
            if (!pci) continue;
            int prim = getPrimary(pci);
            int sec  = getSecondary ? getSecondary(pci) : -1;
            if (prim < 0) continue;

            void* ci = getColorInfo(globals, prim);
            if (!ci) continue;
            const float* col = getColor(ci);   /* NiColorA: r,g,b,a */
            if (!col) continue;

            #define CV4_C8(f) ((uint8_t)((f) <= 0.0f ? 0 : ((f) >= 1.0f ? 255 : (int)((f) * 255.0f + 0.5f))))
            out[s].valid    = 1;
            out[s].primaryR = CV4_C8(col[0]);
            out[s].primaryG = CV4_C8(col[1]);
            out[s].primaryB = CV4_C8(col[2]);
            if (sec >= 0) {
                void* ci2 = getColorInfo(globals, sec);
                if (ci2) {
                    const float* col2 = getColor(ci2);
                    if (col2) {
                        out[s].secondaryR = CV4_C8(col2[0]);
                        out[s].secondaryG = CV4_C8(col2[1]);
                        out[s].secondaryB = CV4_C8(col2[2]);
                    }
                }
            }
            #undef CV4_C8
            ++nValid;
            if (s < 8)
                fprintf(stderr, "[colors] slot %d: playerColor=%d primary=(%u,%u,%u)\n",
                        s, pct, out[s].primaryR, out[s].primaryG, out[s].primaryB);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out[s].valid = 0;
        }
    }

    /* Flag emblems. The getter returns a wide string object by value, which is
     * not safe to call across the boundary, so ask through Python. */
    {
        char tmpDir[MAX_PATH] = {0}, path[MAX_PATH], script[1024];
        GetTempPathA(sizeof tmpDir, tmpDir);
        _snprintf(path, sizeof path, "%scv4_flags.txt", tmpDir);
        DeleteFileA(path);
        _snprintf(script, sizeof script,
            "import CvPythonExtensions as C\n"
            "gc = C.CyGlobalContext()\n"
            "f = open(r'%s', 'w')\n"
            "for i in range(%d):\n"
            "\tp = gc.getPlayer(i)\n"
            "\ttry:\n"
            "\t\tif p.getCivilizationType() >= 0: f.write('%%d %%d %%s\\n' %% (i, int(p.isWhiteFlag()), str(p.getFlagDecal())))\n"
            "\texcept Exception, e: f.write('-1 0 %%s\\n' %% repr(e))\n"
            "f.close()\n", path, nSlots);
        run_python(script);
        FILE* f = fopen(path, "r");
        int slot, white, nFlags = 0; char tex[260];
        while (f && fscanf(f, "%d %d %259[^\n]", &slot, &white, tex) == 3) {
            if (slot < 0) { fprintf(stderr, "[colors] flag emblem: %s\n", tex); continue; }
            if (slot >= nSlots || strlen(tex) >= sizeof out[slot].flagDecal) continue;
            strcpy(out[slot].flagDecal, tex);
            out[slot].whiteFlag = (uint8_t)white;
            ++nFlags;
        }
        if (f) fclose(f);
        fprintf(stderr, "[colors] %d flag emblems\n", nFlags);
    }

    int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_PLAYERS,
                          &buf[0], (uint32_t)sz);
    fprintf(stderr, "[colors] SNAPSHOT_PLAYERS posted: %d/%d slots valid, rc=%d\n",
            nValid, nSlots, rc);
}

/* Enumerate every unit via the authoritative CyMap/CyPlot/CyUnit Python API
 * and post a SNAPSHOT_UNITS frame to the engine. Offset-free: the Python writes
 * (x,y,type,owner) to a temp file which we read back. Safe to call repeatedly
 * for live updates as the game advances. */
static void post_unit_snapshot(cv4_ipc_conn* c)
{
    char tmpDir[MAX_PATH] = {0};
    GetTempPathA(sizeof tmpDir, tmpDir);
    char unitsPath[MAX_PATH], errPath[MAX_PATH];
    _snprintf(unitsPath, sizeof unitsPath, "%scv4_units.txt", tmpDir);
    _snprintf(errPath,   sizeof errPath,   "%s.err", unitsPath);
    DeleteFileA(unitsPath);
    DeleteFileA(errPath);
    std::string script =
        "import CvPythonExtensions as C\n"
        "try:\n\timport _cv4ui\n\tCV4_ALL = _cv4ui.editing() or C.CyGame().isDebugMode()\n"
        "except: CV4_ALL = 0\n"
        "CV4_COMMON = hasattr(C.CyUnit, 'isCommunalProperty')\n"
        "def cv4_center(us, act, team):\n"
        "\tbest = None; bk = None\n"
        "\tfor un in us:\n"
        "\t\tmine = un.getOwner() == act\n"
        "\t\tif not mine and not CV4_ALL and un.isInvisible(team, False): continue\n"
        "\t\tmhp = max(1, int(un.maxHitPoints()))\n"
        "\t\tif mhp < 100: mhp = 100\n"
        "\t\tk = (un.isFighting(), not un.isCargo(), not (CV4_COMMON and un.isCommunalProperty()), mine, un.baseCombatStr() * (mhp - un.getDamage()), -un.getID())\n"
        "\t\tif bk is None or k > bk: best = un; bk = k\n"
        "\treturn best\n"
        "def cv4_figures(gc, un):\n"
        "\tui = gc.getUnitInfo(un.getUnitType())\n"
        "\tn = max(1, min(8, ui.getGroupSize()))\n"
        "\tout = []\n"
        "\tfor i in range(ui.getGroupDefinitions()):\n"
        "\t\ta = un.getArtInfo(i, C.EraTypes(-1))\n"
        "\t\tif a is None: continue\n"
        "\t\tout += [str(a.getTag())] * max(1, ui.getUnitGroupRequired(i))\n"
        "\tif out:\n"
        "\t\twhile len(out) < n: out.append(out[-1])\n"
        "\tout = out[:n]\n"
        "\thp = 100\n"
        "\talive = max(1, (n * (hp - un.getDamage()) + hp / (n * 2 + 1)) / hp)\n"
        "\treturn ui.getType(), min(n, alive), out\n"
        /* Clip per ENTITY_EVENT_*: shovel, build, irrigate, mine, chop, railroad.
         * Numbers as in GlobalTypes.xml; gc.getEntityEventType() always throws. */
        "CV4_WORK = {28: 63, 29: 54, 30: 51, 31: 57, 32: 60, 33: 66}\n"
        "CV4_REST = (C.ActivityTypes.ACTIVITY_SLEEP, C.ActivityTypes.ACTIVITY_HEAL, C.ActivityTypes.ACTIVITY_SENTRY)\n"
        "def cv4_action(gc, un):\n"
        "\tb = un.getBuildType()\n"
        "\tif b >= 0: return CV4_WORK.get(gc.getBuildInfo(b).getEntityEvent(), 54)\n"
        "\tif un.getFortifyTurns() > 0 or un.getGroup().getActivityType() in CV4_REST: return 21\n"
        "\treturn 0\n"
        "try:\n"
        "\tgc = C.CyGlobalContext()\n"
        "\tm = gc.getMap()\n"
        "\tact = gc.getGame().getActivePlayer()\n"
        "\tteam = -1\n"
        "\tbest = max(1, gc.getGame().getBestLandUnitCombat())\n"
        "\tif act >= 0: team = gc.getPlayer(act).getTeam()\n"
        "\tf = open(r'@UNITS@', 'w')\n"
        "\tfor i in range(m.numPlots()):\n"
        "\t\tp = m.plotByIndex(i)\n"
        "\t\tus = [p.getUnit(u) for u in range(p.getNumUnits())]\n"
        "\t\tif not us: continue\n"
        "\t\tc = cv4_center(us, act, team)\n"
        "\t\tcid = None\n"
        "\t\tif c is not None: cid = (c.getOwner(), c.getID())\n"
        "\t\tfor un in us:\n"
        "\t\t\tfl = 0; ty = '-'; al = 0; ar = []; ac = 0; gv = 0\n"
        "\t\t\tif (un.getOwner(), un.getID()) == cid: fl = 1\n"
        "\t\t\tif fl or un.getOwner() == act:\n"
        "\t\t\t\tty, al, ar = cv4_figures(gc, un)\n"
        "\t\t\t\ttry: ac = cv4_action(gc, un)\n"
        "\t\t\t\texcept: pass\n"
        "\t\t\tif CV4_COMMON and un.isCommunalProperty(): fl |= 2\n"
        "\t\t\tif un.getFortifyTurns() > 0: fl |= 4\n"
        "\t\t\tif un.getOwner() == act:\n"
        "\t\t\t\tfl |= 8\n"
        /* What its group does (ActivityTypes): asleep or fortified shows the white light. */
        "\t\t\t\ttry: gv = 1 + int(un.getGroup().getActivityType())\n"
        "\t\t\t\texcept: pass\n"
        "\t\t\tif fl & 1 and un.getGroup().getActivityType() == C.ActivityTypes.ACTIVITY_INTERCEPT: fl |= 16\n"
        "\t\t\tmv = 0\n"
        "\t\t\tif un.canMove():\n"
        "\t\t\t\tmv = 1\n"
        "\t\t\t\tif un.movesLeft() >= un.maxMoves(): mv = 2\n"
        "\t\t\tf.write('%d %d %d %d %d %d %d %d %d %d %d %d %d %s %d %s\\n' % (un.getX(), un.getY(), un.getUnitType(), un.getVisualOwner(), un.getID(), fl, al, mv, ac, max(1, min(100, 100 - un.getDamage())), max(0, min(100, 50 * un.baseCombatStr() / best)), un.getFacingDirection(), gv, ty, len(ar), ' '.join(ar)))\n"
        "\tf.close()\n"
        "except Exception, e:\n"
        "\tg = open(r'@ERR@', 'w'); g.write(repr(e)); g.close()\n";
    script.replace(script.find("@UNITS@"), 7, unitsPath);
    script.replace(script.find("@ERR@"), 5, errPath);
    if (run_python(script.c_str()) < 0) {
        fprintf(stderr, "[unitsnap] PyRun_SimpleString unavailable\n");
        return;
    }
    FILE* ef = fopen(errPath, "rb");
    if (ef) {
        char eb[512]; size_t en = fread(eb, 1, sizeof eb - 1, ef);
        eb[en] = 0; fclose(ef);
        fprintf(stderr, "[unitsnap] python error: %s\n", eb);
    }
    std::vector<cv4_unit_snap> units;
    std::string strings;                       /* NUL-separated table */
    std::map<std::string, int> stringIdx;
    struct Intern {
        static int16_t get(const char* t, std::string& all, std::map<std::string, int>& idx)
        {
            if (!strcmp(t, "-")) return -1;
            std::map<std::string, int>::iterator it = idx.find(t);
            if (it == idx.end()) {
                it = idx.insert(std::make_pair(std::string(t), (int)idx.size())).first;
                all.append(t); all.push_back('\0');
            }
            return (int16_t)it->second;
        }
    };
    FILE* uf = fopen(unitsPath, "r");
    if (uf) {
        int ux, uy, ut, uo, uid, fl, al, mv, ac, nf, hp, sg, fc, gv;
        char tag[256];
        while (fscanf(uf, "%d %d %d %d %d %d %d %d %d %d %d %d %d %255s %d", &ux, &uy, &ut, &uo, &uid,
                      &fl, &al, &mv, &ac, &hp, &sg, &fc, &gv, tag, &nf) == 15) {
            cv4_unit_snap us;
            memset(&us, 0, sizeof us);
            us.x = (int16_t)ux; us.y = (int16_t)uy;
            us.unitType = (int16_t)ut; us.owner = (int16_t)uo;
            us.unitId = uid;
            us.flags = (uint8_t)fl; us.alive = (uint8_t)al; us.moves = (uint8_t)mv;
            us.action = (int16_t)ac;
            us.health = (uint8_t)hp; us.strength = (uint8_t)sg;
            us.facing = (uint8_t)(fc >= 0 && fc < 8 ? 1 + fc : 0);
            us.activity = (uint8_t)(gv > 0 && gv < 256 ? gv : 0);
            us.typeName = Intern::get(tag, strings, stringIdx);
            for (int k = 0; k < CV4_UNIT_MAX_FIGURES; ++k) us.figure[k] = -1;
            for (int k = 0; k < nf && fscanf(uf, "%255s", tag) == 1; ++k)
                if (k < CV4_UNIT_MAX_FIGURES)
                    us.figure[us.numFigures++] = Intern::get(tag, strings, stringIdx);
            units.push_back(us);
        }
        fclose(uf);
    }
    const size_t unitBytes = units.size() * sizeof(cv4_unit_snap);
    size_t usz = sizeof(cv4_unit_snapshot_header) + unitBytes + strings.size();
    std::vector<uint8_t> ubuf(usz);
    cv4_unit_snapshot_header* uh = (cv4_unit_snapshot_header*)&ubuf[0];
    uh->numUnits    = (uint32_t)units.size();
    uh->stringBytes = (uint32_t)strings.size();
    if (!units.empty()) memcpy(&ubuf[0] + sizeof(*uh), &units[0], unitBytes);
    if (!strings.empty()) memcpy(&ubuf[0] + sizeof(*uh) + unitBytes, strings.data(), strings.size());
    int urc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_UNITS,
                           &ubuf[0], (uint32_t)usz);
    {   /* The first ones and each change of the number; all of them with LogDetail. */
        static unsigned told = 0, last = ~0u;
        if (g_log_detail || told < 3 || last != (unsigned)units.size() || urc != 0) {
            ++told; last = (unsigned)units.size();
            fprintf(stderr, "[unitsnap] posted %u units, rc=%d\n", (unsigned)units.size(), urc);
        }
    }
}

/* The EXE says so once it can draw. Until then the DLL tells it nothing of what
 * happens on the map: CvUnit::setXY() reports no walk, so units would jump. */
static void graphics_ready(HMODULE h, void* globals)
{
    typedef void (__thiscall *SetFn)(void*, bool);
    SetFn set = (SetFn)cv4::proc(h, "?SetGraphicsInitialized@CvGlobals@@QAEX_N@Z");
    if (set) set(globals, true);
    fprintf(stderr, "[start] SetGraphicsInitialized%s\n", set ? "(true)" : " missing: units will not walk");
}

/* What the DLL writes on a city's bar: the EXE asks CvGameTextMgr for the name,
 * the production and the row of icons above (defence, trade, religions...), and
 * the city whether it wears the capital's star. */
struct CityBarFns
{
    typedef void (__thiscall *Build)(void*, void* /*CvWStringBuffer&*/, void* /*CvCity**/);
    typedef bool (__thiscall *Star)(const void*);
    Build name, production, icons;
    Star star;
};
static const CityBarFns& city_bar_fns()
{
    static CityBarFns f;
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
        f.name       = (CityBarFns::Build)cv4::proc(m, "?buildCityBillboardCityNameString@CvGameTextMgr@@QAEXAAVCvWStringBuffer@@PAVCvCity@@@Z");
        f.production = (CityBarFns::Build)cv4::proc(m, "?buildCityBillboardProductionString@CvGameTextMgr@@QAEXAAVCvWStringBuffer@@PAVCvCity@@@Z");
        f.icons      = (CityBarFns::Build)cv4::proc(m, "?buildCityBillboardIconString@CvGameTextMgr@@QAEXAAVCvWStringBuffer@@PAVCvCity@@@Z");
        f.star       = (CityBarFns::Star)cv4::proc(m, "?isStarCity@CvCity@@QBE_NXZ");
        if (!f.name || !f.production || !f.icons || !f.star) fprintf(stderr, "[cities] the DLL lacks city bar texts: the bars show less\n");
    }
    return f;
}
/* 1 with a star, 0 without, -1 if the city could not be asked. */
static int city_bar_raw(const CityBarFns* f, int owner, int id, cv4live::RawBuffer* name,
                        cv4live::RawBuffer* production, cv4live::RawBuffer* icons)
{
    __try {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok || owner < 0) return -1;
        void* city = d.city(d.player(owner), id);
        if (!city) return -1;
        void* tm = d.textMgr();
        if (f->name) f->name(tm, name, city);
        if (f->production) f->production(tm, production, city);
        if (f->icons) f->icons(tm, icons, city);
        return f->star ? (f->star(city) ? 1 : 0) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int told = 0;
        if (told++ < 5) fprintf(stderr, "[cities] bar of city %d/%d RAISED 0x%08lx\n", owner, id, GetExceptionCode());
        return -1;
    }
}
/* The buffer's text as UTF-8 on one line; frees it. */
static std::string city_bar_utf8(cv4live::RawBuffer& b)
{
    std::string s;
    if (b.p && b.len > 0) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, b.p, b.len, 0, 0, 0, 0);
        if (n > 0) { s.resize((size_t)n); WideCharToMultiByte(CP_UTF8, 0, b.p, b.len, &s[0], n, 0, 0); }
    }
    free(b.p);               /* allocated through our own newMemArray() */
    b.p = 0; b.len = b.cap = 0;
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == '\t' || s[i] == '\n' || s[i] == '\r') s[i] = ' ';
    return s;
}
/* A "C" line with the DLL's own name and production text, the star in its flags
 * and the icon row added at the end. */
static std::string city_bar_line(const std::string& line)
{
    std::vector<std::string> f(1);
    for (size_t i = 0; i < line.size(); ++i) if (line[i] == '\t') f.push_back(std::string()); else f.back() += line[i];
    if (f.size() != 16) return line;
    cv4live::RawBuffer name = { 0, 0, 0 }, production = { 0, 0, 0 }, icons = { 0, 0, 0 };
    /* A mod may shift the codes of the text icons for the bars' own font sheet
     * (Ashes of Erebus takes off its bonus count less 75), and ours has one
     * numbering for both sheets. So for these calls each icon gets a code far
     * from the next one's, in the private use area, and whatever comes back near
     * such a code is that icon. */
    enum { MARKS = 66, MARK_FIRST = 0xE000, MARK_STEP = 96 };
    std::vector<int>& ids = Cv4UtilityFacade::symbolIds();
    const std::vector<int> kept = ids;
    ids.assign(MARKS, 0);
    for (int i = 0; i < MARKS; ++i) ids[i] = MARK_FIRST + i * MARK_STEP;
    const int star = city_bar_raw(&city_bar_fns(), atoi(f[3].c_str()), atoi(f[4].c_str()), &name, &production, &icons);
    ids = kept;
    cv4live::RawBuffer* got[3] = { &name, &production, &icons };
    for (int b = 0; b < 3; ++b)
        for (int i = 0; got[b]->p && i < got[b]->len; ++i) {
            const int ch = (int)(unsigned short)got[b]->p[i] - (MARK_FIRST - MARK_STEP / 2);
            if (ch >= 0 && ch < MARKS * MARK_STEP && cv4live::iface())
                got[b]->p[i] = (wchar_t)cv4live::iface()->getSymbolID(ch / MARK_STEP);
        }
    const std::string n = city_bar_utf8(name), p = city_bar_utf8(production), ic = city_bar_utf8(icons);
    int fl = atoi(f[6].c_str());
    if (star >= 0) {
        if (!n.empty()) f[12] = n;
        if (!f[13].empty()) f[13] = p;      /* only where the player may know it */
        if (star == 1) fl |= 16;
    } else if (fl & 2) fl |= 16;            /* a capital, for want of better */
    char num[16]; _snprintf(num, sizeof num - 1, "%d", fl); num[sizeof num - 1] = 0;
    f[6] = num;
    f.push_back(star >= 0 ? ic : std::string());
    std::string out;
    for (size_t i = 0; i < f.size(); ++i) { if (i) out += '\t'; out += f[i]; }
    return out;
}

/* Every discovered city, gathered through Python like the units. The script
 * writes the message itself (see cv4_ipc.h); the bars' texts are the DLL's. */
static void post_city_snapshot(cv4_ipc_conn* c, bool verbose)
{
    char tmpDir[MAX_PATH] = {0};
    GetTempPathA(sizeof tmpDir, tmpDir);
    const std::string path = std::string(tmpDir) + "cv4_cities.txt", errPath = path + ".err";
    DeleteFileA(path.c_str());
    DeleteFileA(errPath.c_str());
    std::string script =
        "import CvPythonExtensions as C\n"
        "try:\n\timport _cv4ui\n\tCV4_ALL = _cv4ui.editing() or C.CyGame().isDebugMode()\n"
        "except: CV4_ALL = 0\n"
        "def cv4_buildings(gc, c, turn):\n"
        "\tglobal cv4_bcache\n"
        "\ttry: cv4_bcache\n"
        "\texcept NameError: cv4_bcache = {}\n"
        "\tk = (c.getOwner(), c.getID(), c.getX(), c.getY())\n"
        "\ts = (turn, c.getPopulation(), c.getProductionName())\n"
        "\to = cv4_bcache.get(k)\n"
        "\tif o is None or o[0] != s:\n"
        "\t\to = (s, [b for b in xrange(gc.getNumBuildingInfos()) if c.getNumBuilding(b) > 0])\n"
        "\t\tcv4_bcache[k] = o\n"
        "\treturn o[1]\n"
        "def cv4_city(gc, c, team, turn, used):\n"
        "\town = c.getTeam() == team\n"
        "\tfl = 0; growth = 0; food = (0, 0, 0); prod = (0, 0, 0); text = u''; button = ''\n"
        "\tif own: fl |= 1\n"
        "\tif c.isCapital(): fl |= 2\n"
        "\tif gc.getTeam(c.getTeam()).isAtWar(team): fl |= 4\n"
        "\ttry:\n\t\tif C.CyInterface().isCitySelected(c): fl |= 32\n"      /* picked on the map: its bar glows */
        "\texcept: pass\n"
        "\tfor b in cv4_buildings(gc, c, turn):\n"
        "\t\tif gc.getBuildingInfo(b).isAreaBorderObstacle(): fl |= 8\n"
        "\tname = c.getName()\n"
        "\tif own:\n"
        "\t\td = c.foodDifference(True); th = max(1, c.growthThreshold()); st = c.getFood()\n"
        "\t\tif d > 0: growth = 1\n"
        "\t\telif d < 0 and not (d == -1 and st >= 75 * th / 100): growth = -1\n"
        "\t\tif d < 0: food = (max(0, st + d) * 1000 / th, 0, min(-d, st) * 1000 / th)\n"
        "\t\telse: food = (st * 1000 / th, d * 1000 / th, 0)\n"
        "\t\tt = c.getFoodTurnsLeft()\n"
        "\t\tif d > 0 and t < 100000: name += u' (%d)' % t\n"
        "\t\tif c.getOrderQueueLength() > 0:\n"
        "\t\t\ttext = c.getProductionName()\n"
        "\t\t\tif not c.isProductionProcess():\n"
        "\t\t\t\tt = c.getProductionTurnsLeft()\n"
        "\t\t\t\tif t < 100000: text += u' (%d)' % t\n"
        "\t\t\t\tneed = max(1, c.getProductionNeeded())\n"
        "\t\t\t\ta = c.getCurrentProductionDifference(True, True)\n"
        "\t\t\t\tb = c.getCurrentProductionDifference(False, True) - a\n"
        "\t\t\t\tprod = (c.getProduction() * 1000 / need, a * 1000 / need, b * 1000 / need)\n"
        "\t\t\tif c.getProductionUnit() >= 0: button = gc.getPlayer(c.getOwner()).getUnitButton(c.getProductionUnit())\n"
        "\t\t\telif c.getProductionBuilding() >= 0: button = gc.getBuildingInfo(c.getProductionBuilding()).getButton()\n"
        "\t\t\telif c.getProductionProject() >= 0: button = gc.getProjectInfo(c.getProductionProject()).getButton()\n"
        "\t\t\telif c.getProductionProcess() >= 0: button = gc.getProcessInfo(c.getProductionProcess()).getButton()\n"
        "\tera = gc.getEraInfo(gc.getPlayer(c.getOwner()).getCurrentEra()).getType()\n"
        "\tbs = cv4_buildings(gc, c, turn)\n"
        "\tfor b in bs: used[b] = 1\n"
        "\trow = ['C', c.getX(), c.getY(), c.getOwner(), c.getID(), c.getPopulation(), fl, growth, era,\n"
        "\t\tgc.getArtStyleTypes(c.getArtStyleType()), '%d,%d,%d' % food, '%d,%d,%d' % prod,\n"
        "\t\tname, text, button, ','.join([str(b) for b in bs])]\n"
        "\treturn u'\\t'.join([unicode(v).replace(u'\\t', u' ').replace(u'\\n', u' ') for v in row])\n"
        "def cv4_cities():\n"
        "\tgc = C.CyGlobalContext()\n"
        "\tact = gc.getGame().getActivePlayer()\n"
        "\tif act < 0: return\n"
        "\tteam = gc.getPlayer(act).getTeam()\n"
        "\tturn = gc.getGame().getGameTurn()\n"
        "\tused = {}; rows = []; bad = None\n"
        "\tfor i in range(gc.getMAX_PLAYERS()):\n"
        "\t\tp = gc.getPlayer(i)\n"
        "\t\tif p is None or not p.isAlive(): continue\n"
        "\t\t(c, it) = p.firstCity(False)\n"
        "\t\twhile c:\n"
        "\t\t\ttry:\n"
        "\t\t\t\tif CV4_ALL or c.isRevealed(team, False): rows.append(cv4_city(gc, c, team, turn, used))\n"
        "\t\t\texcept Exception, e: bad = e\n"
        "\t\t\t(c, it) = p.nextCity(it, False)\n"
        "\tf = open(r'@OUT@', 'wb')\n"
        "\tdetail = 1\n"                    /* "Detailed city info" of the graphics options */
        "\ttry:\n\t\timport cv4_options\n\t\tdetail = int(cv4_options.graphic(int(C.GraphicOptionTypes.GRAPHICOPTION_CITY_DETAIL)))\n"
        "\texcept: pass\n"
        "\tf.write('G\\t%d\\n' % detail)\n"
        "\tf.write('K\\t%s\\n' % ','.join([str(i) for i in range(gc.getMAX_PLAYERS()) if gc.getPlayer(i) is not None and gc.getPlayer(i).isBarbarian()]))\n"
        "\tfor k in ('INTERFACE_CITY_BAR_REGULAR_GLOW', 'INTERFACE_CITY_BAR_CAPITAL_GLOW', 'INTERFACE_CITY_BAR_REGULAR_TEXTURE',\n"
        "\t\t'INTERFACE_CITY_BAR_CAPITAL_TEXTURE', 'INTERFACE_CITY_BAR_PRODUCTION_ICON_BEVEL', 'INTERFACE_BUTTONS_NOPRODUCTION'):\n"
        "\t\ttry: f.write('A\\t%s\\t%s\\n' % (k, C.CyArtFileMgr().getInterfaceArtInfo(k).getPath()))\n"
        "\t\texcept: pass\n"
        "\tfor b in used.keys(): f.write('B\\t%d\\t%s\\n' % (b, gc.getBuildingInfo(b).getType()))\n"
        "\tfor r in rows: f.write(r.encode('utf-8') + '\\n')\n"
        "\tf.close()\n"
        "\tif bad: raise bad\n"
        "try: cv4_cities()\n"
        "except Exception, e:\n"
        "\tg = open(r'@OUT@.err', 'w'); g.write(repr(e)); g.close()\n";
    for (size_t at; (at = script.find("@OUT@")) != std::string::npos; ) script.replace(at, 5, path);
    const DWORD t0 = GetTickCount();
    if (run_python(script.c_str()) < 0) return;
    if (FILE* ef = fopen(errPath.c_str(), "rb")) {
        char eb[512]; size_t en = fread(eb, 1, sizeof eb - 1, ef);
        eb[en] = 0; fclose(ef);
        static int told = 0;
        if (told++ < 5) fprintf(stderr, "[cities] python error: %s\n", eb);
    }
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string body;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
    fclose(f);
    {   /* The DLL asks the options whether to write turns and the good news; tell it first. */
        std::string all;
        for (size_t at = 0; at < body.size(); ) {
            size_t end = body.find('\n', at);
            if (end == std::string::npos) end = body.size();
            const std::string line = body.substr(at, end - at);
            at = end + 1;
            if (line.compare(0, 2, "G\t") == 0) { Cv4UtilityFacade::cityDetail() = atoi(line.c_str() + 2) != 0; continue; }
            const size_t from = all.size();
            all += line.compare(0, 2, "C\t") == 0 ? city_bar_line(line) : line;
            if (verbose && line.compare(0, 2, "B\t") != 0) fprintf(stderr, "[cities] %s\n", all.c_str() + from);
            all += '\n';
        }
        body.swap(all);
    }
    for (size_t i = 0; i < Cv4EngineLocal::walls().size(); ++i) {
        char w[48];
        _snprintf(w, sizeof w - 1, "W\t%d\t%d\n", Cv4EngineLocal::walls()[i].first, Cv4EngineLocal::walls()[i].second);
        w[sizeof w - 1] = 0; body += w;
    }
    if (body.empty()) body = "\n";      /* no cities: still tell the engine */
    const int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_CITIES,
                                body.data(), (uint32_t)body.size());
    if (verbose) fprintf(stderr, "[cities] posted %u bytes, rc=%d, %lu ms\n",
                         (unsigned)body.size(), rc, (unsigned long)(GetTickCount() - t0));
}

/* Improved, worked and resource plots, for the engine's field layouts. */
static void post_plot_snapshot(cv4_ipc_conn* c, bool verbose)
{
    char tmpDir[MAX_PATH] = {0};
    GetTempPathA(sizeof tmpDir, tmpDir);
    const std::string path = std::string(tmpDir) + "cv4_plots.txt", errPath = path + ".err";
    DeleteFileA(path.c_str());
    DeleteFileA(errPath.c_str());
    std::string script =
        "import CvPythonExtensions as C\n"
        "try:\n\timport _cv4ui\n\tCV4_ALL = _cv4ui.editing() or C.CyGame().isDebugMode()\n"
        "except: CV4_ALL = 0\n"
        "def cv4_plots():\n"
        "\tgc = C.CyGlobalContext(); m = gc.getMap(); g = gc.getGame()\n"
        "\tact = g.getActivePlayer(); t = g.getActiveTeam()\n"
        "\tif act < 0: return\n"
        "\tland = gc.getInfoTypeForString('IMPROVEMENT_LAND_WORKED')\n"
        "\tsea = gc.getInfoTypeForString('IMPROVEMENT_WATER_WORKED')\n"
        "\timps = {}; bons = {}; own = {}; rows = []\n"
        /* Layers of a mod's own plot data (plot effects of Ashes of Erebus): cv4_layers.py. */
        "\ttry:\n\t\timport cv4_layers\n\t\tlay = cv4_layers.sources(C); dark = cv4_layers.unrevealed(lay)\n\texcept: lay = []; dark = []\n"
        "\thostile = hasattr(C.CyUnit, 'isAlwaysHostile')\n"
        "\tfor n in xrange(m.numPlots()):\n"
        "\t\tp = m.plotByIndex(n)\n"
        /* A plot the player has not revealed: only what a layer shows there all the same (fog="always"). */
        "\t\tif not CV4_ALL and not p.isRevealed(t, False):\n"
        "\t\t\tfor one in dark:\n"
        "\t\t\t\te = one[1](p)\n"
        "\t\t\t\tif e >= 0 and cv4_layers.always(one, e, gc): one[2][e] = 1; rows.append('V %d %d %d\\n' % (one[0], n, e))\n"
        "\t\t\tcontinue\n"
        "\t\tfor one in lay:\n"
        "\t\t\te = one[1](p)\n"
        "\t\t\tif e >= 0: one[2][e] = 1; rows.append('V %d %d %d\\n' % (one[0], n, e))\n"
        /* CvUnit::shouldShowEnemyGlow: an enemy that can fight, on the player's land. */
        "\t\tif p.getTeam() == t and p.isVisible(t, False):\n"
        "\t\t\tfor k in xrange(p.getNumUnits()):\n"
        "\t\t\t\tu = p.getUnit(k)\n"
        "\t\t\t\tif u.getTeam() != t and u.canFight() and u.getDomainType() != C.DomainTypes.DOMAIN_AIR and not u.isDelayedDeath() and not u.isInvisible(t, False) and (gc.getTeam(t).isAtWar(u.getTeam()) or (hostile and u.isAlwaysHostile(p))):\n"
        "\t\t\t\t\trows.append('G %d\\n' % n); break\n"
        "\t\ti = p.getRevealedImprovementType(t, False); b = p.getBonusType(t); fl = 0\n"
        "\t\tif CV4_ALL: i = p.getImprovementType(); b = p.getBonusType(-1)\n"
        "\t\tif p.isVisible(t, False) and p.isBeingWorked() and not p.isCity():\n"
        "\t\t\tfl = 1\n"
        "\t\t\tif i < 0:\n"
        "\t\t\t\tif p.isWater(): i = sea\n"
        "\t\t\t\telse: i = land\n"
        "\t\tif (i < 0 and b < 0) or p.isCity(): continue\n"
        "\t\to = p.getRevealedOwner(t, False)\n"
        "\t\tif CV4_ALL: o = p.getOwner()\n"
        "\t\tif p.isIrrigated(): fl |= 2\n"
        "\t\tif i >= 0 and b >= 0 and gc.getImprovementInfo(i).isImprovementBonusTrade(b): fl |= 4\n"
        "\t\ty = p.calculateYield(C.YieldTypes(0), True) + p.calculateYield(C.YieldTypes(1), True) + p.calculateYield(C.YieldTypes(2), True)\n"
        "\t\tif i >= 0: imps[i] = 1\n"
        "\t\tif b >= 0: bons[b] = 1\n"
        "\t\town[o] = 1\n"
        "\t\trows.append('P %d %d %d %d %d %d\\n' % (n, i, b, o, fl, y))\n"
        "\tf = open(r'@OUT@', 'wb')\n"
        "\tfor i in imps.keys(): f.write('I %d %s\\n' % (i, gc.getImprovementInfo(i).getType()))\n"
        "\tfor b in bons.keys(): f.write('R %d %s\\n' % (b, gc.getBonusInfo(b).getType()))\n"
        "\ttry: cv4_layers.names(f.write, lay, gc)\n\texcept: pass\n"
        "\town[-1] = 1\n"
        "\tfor o in own.keys():\n"
        "\t\tq = o\n"
        "\t\tif q < 0: q = act\n"
        "\t\tq = gc.getPlayer(q)\n"
        "\t\tf.write('O %d %s %s\\n' % (o, gc.getEraInfo(q.getCurrentEra()).getType(), gc.getArtStyleTypes(q.getArtStyleType())))\n"
        "\tf.writelines(rows)\n"
        "\tf.close()\n"
        "try: cv4_plots()\n"
        "except Exception, e:\n"
        "\tg = open(r'@OUT@.err', 'w'); g.write(repr(e)); g.close()\n";
    for (size_t at; (at = script.find("@OUT@")) != std::string::npos; ) script.replace(at, 5, path);
    const DWORD t0 = GetTickCount();
    if (run_python(script.c_str()) < 0) return;
    if (FILE* ef = fopen(errPath.c_str(), "rb")) {
        char eb[512]; size_t en = fread(eb, 1, sizeof eb - 1, ef);
        eb[en] = 0; fclose(ef);
        static int told = 0;
        if (told++ < 5) fprintf(stderr, "[plots] python error: %s\n", eb);
    }
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string body;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
    fclose(f);
    if (body.empty()) return;
    const int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_PLOTS,
                                body.data(), (uint32_t)body.size());
    if (verbose) fprintf(stderr, "[plots] posted %u bytes, rc=%d, %lu ms\n",
                         (unsigned)body.size(), rc, (unsigned long)(GetTickCount() - t0));
}

/* What the active (human) team knows about a plot: resources only once their
 * technology is known, and improvements, roads and borders as last seen. */
struct PlotKnown
{
    uint8_t vis;     /* bit0 = isVisible, bit1 = isRevealed (cv4_plot_snap.flags) */
    int     bonus, improvement, route, owner;
    PlotKnown() : vis(0), bonus(-1), improvement(-1), route(-1), owner(-1) {}
};

/* Fetch that via the Cy API — offset-free, same temp-file pattern as
 * post_unit_snapshot. Fills `out` in plot-index order. Returns false on any
 * failure, in which case the caller decides the fallback. */
static bool fetch_plot_vis(int numPlots, std::vector<PlotKnown>& out)
{
    char tmpDir[MAX_PATH] = {0};
    GetTempPathA(sizeof tmpDir, tmpDir);
    char visPath[MAX_PATH], errPath[MAX_PATH];
    _snprintf(visPath, sizeof visPath, "%scv4_plotvis.txt", tmpDir);
    _snprintf(errPath,  sizeof errPath,  "%s.err", visPath);
    DeleteFileA(visPath);
    DeleteFileA(errPath);
    char script[4096];
    _snprintf(script, sizeof script,
        "import CvPythonExtensions as C\n"
        "try:\n"
        "\tgc = C.CyGlobalContext()\n"
        "\tm = gc.getMap()\n"
        "\tt = gc.getGame().getActiveTeam()\n"
        "\ta = 0\n"
        "\ttry:\n\t\timport _cv4ui\n\t\ta = _cv4ui.editing() or gc.getGame().isDebugMode()\n"
        "\texcept: pass\n"
        "\tf = open(r'%s', 'w')\n"
        "\tfor i in range(m.numPlots()):\n"
        "\t\tp = m.plotByIndex(i)\n"
        "\t\tv = int(p.isVisible(t, False)) + 2*int(p.isRevealed(t, False))\n"
        "\t\tb = -1; m2 = -1; r = -1; o = -1\n"
        "\t\tif a:\n"
        "\t\t\tv = 3; b = p.getBonusType(-1); m2 = p.getImprovementType(); r = p.getRouteType(); o = p.getOwner()\n"
        "\t\telif v & 2:\n"
        "\t\t\tb = p.getBonusType(t); m2 = p.getRevealedImprovementType(t, False)\n"
        "\t\t\tr = p.getRevealedRouteType(t, False); o = p.getRevealedOwner(t, False)\n"
        "\t\tf.write('%%d %%d %%d %%d %%d\\n' %% (v, b, m2, r, o))\n"
        "\tf.close()\n"
        "except Exception, e:\n"
        "\tg = open(r'%s', 'w'); g.write(repr(e)); g.close()\n",
        visPath, errPath);
    if (run_python(script) < 0) {
        fprintf(stderr, "[plotvis] PyRun_SimpleString unavailable\n");
        return false;
    }
    FILE* ef = fopen(errPath, "rb");
    if (ef) {
        char eb[512]; size_t en = fread(eb, 1, sizeof eb - 1, ef);
        eb[en] = 0; fclose(ef);
        fprintf(stderr, "[plotvis] python error: %s\n", eb);
        return false;
    }
    FILE* vf = fopen(visPath, "r");
    if (!vf) return false;
    out.assign((size_t)numPlots, PlotKnown());
    size_t got = 0;
    while (got < (size_t)numPlots) {
        PlotKnown& k = out[got];
        int v;
        if (fscanf(vf, "%d %d %d %d %d", &v, &k.bonus, &k.improvement, &k.route, &k.owner) != 5) break;
        k.vis = (uint8_t)(v & 0x03);
        ++got;
    }
    fclose(vf);
    if (got != (size_t)numPlots) {
        fprintf(stderr, "[plotvis] short read: %u of %d plots\n",
                (unsigned)got, numPlots);
        return false;
    }
    return true;
}

/* How many players the DLL was built for. AoE keeps three barbarian players
 * after the civs (orcs, animals, demons), every other mod one. */
static void read_slots(HMODULE h, void* globals)
{
    typedef int (__thiscall *CountFn)(void*);
    typedef int (__thiscall *TypeFn)(void*, const char*, bool);
    CountFn count = (CountFn)cv4::proc(h, "?getMaxCivPlayers@CvGlobals@@QBEHXZ");
    TypeFn  type  = (TypeFn)cv4::proc(h, "?getInfoTypeForString@CvGlobals@@QBEHPBD_N@Z");
    if (!count || !type) return;
    /* What our folder for the mod says (cv4_engine/mods/<mod>/mod.json). */
    pathA::kMaxCivSlots = pathA::kOrcSlot = count(globals);
    pathA::kBarbs    = cv4mods::number("game", "barbarian_players", 1);
    pathA::kMaxSlots = pathA::kMaxCivSlots + pathA::kBarbs;
    Cv4PythonFacade::xpScale()   = cv4mods::number("game", "experience_scale", 1);
    cv4::save_shape().civs       = pathA::kMaxCivSlots;
    cv4::save_shape().players    = pathA::kMaxSlots;
    cv4::save_shape().playerRead = 64;      /* the same in the DLLs checked (AoE, Rhye) */
    fprintf(stderr, "[start] this DLL has %d civ slots and %d barbarian slot(s)\n", pathA::kMaxCivSlots, pathA::kBarbs);
}

/* What nobody chose is the mod's own standard (GlobalDefines.xml, made numbers by
 * SetPostGlobalsGlobalDefines); another mod has other lists. */
static void fill_standards(HMODULE h, void* globals)
{
    typedef int (__thiscall *DefineFn)(void*, const char*);
    DefineFn def = (DefineFn)cv4::proc(h, "?getDefineINT@CvGlobals@@QBEHPBD@Z");
    if (!def) return;
    cv4setup::GameParams& g = cv4setup::current();
    struct { int* at; const char* name; } all[] = {
        { &g.worldsize, "STANDARD_WORLDSIZE" }, { &g.climate,   "STANDARD_CLIMATE" },
        { &g.sealevel,  "STANDARD_SEALEVEL" },  { &g.era,       "STANDARD_ERA" },
        { &g.gamespeed, "STANDARD_GAMESPEED" }, { &g.turntimer, "STANDARD_TURNTIMER" },
        { &g.calendar,  "STANDARD_CALENDAR" },  { &g.handicap,  "STANDARD_HANDICAP" },
    };
    for (int i = 0; i < 8; ++i) if (*all[i].at == cv4setup::kUnset) {
        const int v = def(globals, all[i].name);
        if (v >= 0 && v < 100) { *all[i].at = v; fprintf(stderr, "[start] %s = %d\n", all[i].name, v); }
    }
}

/* Build + post the map snapshot: the tiles through the DLL's exported functions
 * (the memory layout differs from mod to mod), what the player knows of them from
 * the Cy API. Called at game start and periodically from the live loop.
 * Returns 0 when a snapshot was posted, -1 on bad map state. */
struct PlotCalls {
    typedef int   (__thiscall *Int)(void*);
    typedef bool  (__thiscall *Yes)(void*);
    typedef int   (__thiscall *IntOf)(void*, int);
    typedef void* (__thiscall *At)(void*, int);
    Int gridW, gridH, terrain, feature, improvement, route, owner;
    Int featureVariety;      /* may be missing: then every feature is of its first variety */
    Yes wrapX, wrapY, peak, hills, water, northOfRiver, westOfRiver;
    IntOf bonus; At at; bool ok;
};
static const PlotCalls& plot_calls()
{
    static PlotCalls f; static bool done = false;
    if (done) return f;
    done = true; f.ok = true;
    HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
    #define CV4_PLOT(m, name) do { *(void**)&f.m = (void*)cv4::proc(h, name); \
        if (!f.m) { f.ok = false; fprintf(stderr, "[snap] missing %s\n", name); } } while (0)
    CV4_PLOT(gridW, "?getGridWidth@CvMap@@QBEHXZ");
    CV4_PLOT(gridH, "?getGridHeight@CvMap@@QBEHXZ");
    CV4_PLOT(wrapX, "?isWrapX@CvMap@@QAE_NXZ");
    CV4_PLOT(wrapY, "?isWrapY@CvMap@@QAE_NXZ");
    CV4_PLOT(at,    "?plotByIndex@CvMap@@QBEPAVCvPlot@@H@Z");
    CV4_PLOT(terrain, "?getTerrainType@CvPlot@@QBE?AW4TerrainTypes@@XZ");
    CV4_PLOT(feature, "?getFeatureType@CvPlot@@QBE?AW4FeatureTypes@@XZ");
    *(void**)&f.featureVariety = (void*)cv4::proc(h, "?getFeatureVariety@CvPlot@@QBEHXZ");
    CV4_PLOT(bonus,   "?getBonusType@CvPlot@@QBE?AW4BonusTypes@@W4TeamTypes@@@Z");
    CV4_PLOT(improvement, "?getImprovementType@CvPlot@@QBE?AW4ImprovementTypes@@XZ");
    CV4_PLOT(route,   "?getRouteType@CvPlot@@QBE?AW4RouteTypes@@XZ");
    CV4_PLOT(owner,   "?getOwner@CvPlot@@QBE?AW4PlayerTypes@@XZ");
    CV4_PLOT(peak,    "?isPeak@CvPlot@@QBE_NXZ");
    CV4_PLOT(hills,   "?isHills@CvPlot@@QBE_NXZ");
    CV4_PLOT(water,   "?isWater@CvPlot@@QBE_NXZ");
    CV4_PLOT(northOfRiver, "?isNOfRiver@CvPlot@@QBE_NXZ");
    CV4_PLOT(westOfRiver,  "?isWOfRiver@CvPlot@@QBE_NXZ");
    #undef CV4_PLOT
    return f;
}

static int post_map_snapshot(cv4_ipc_conn* c, void* pMap, bool verbose)
{
    const PlotCalls& f_ = plot_calls();
    if (!f_.ok) return -1;
    int gw = f_.gridW(pMap), gh = f_.gridH(pMap);
    uint8_t wx = f_.wrapX(pMap), wy = f_.wrapY(pMap);
    int n = gw * gh;
    void* mapPlots = n > 0 ? f_.at(pMap, 0) : NULL;
    if (verbose)
        fprintf(stderr, "[snap] map %dx%d (%d plots), wrap=%u/%u, m_pMapPlots=%p\n",
                gw, gh, n, wx, wy, mapPlots);

    if (!mapPlots || n <= 0 || n >= 200000) {
        fprintf(stderr, "[snap] skipped — bad map state\n");
        return -1;
    }
    size_t payloadSz =
        sizeof(cv4_map_snapshot_header) + (size_t)n * sizeof(cv4_plot_snap);
    std::vector<uint8_t> buf(payloadSz);
    cv4_map_snapshot_header* hdr = (cv4_map_snapshot_header*)&buf[0];
    hdr->gridWidth  = (uint16_t)gw;
    hdr->gridHeight = (uint16_t)gh;
    hdr->numPlots   = (uint32_t)n;
    hdr->wrapX      = wx;
    hdr->wrapY      = wy;
    hdr->reserved[0] = hdr->reserved[1] = 0;

    cv4_plot_snap* snaps = (cv4_plot_snap*)(&buf[0] + sizeof(*hdr));
    int riverCount = 0, impCount = 0, routeCount = 0;
    for (int i = 0; i < n; ++i) {
        void* p = f_.at(pMap, i);
        if (!p) continue;
        const int ePlot = f_.peak(p) ? 0 : f_.hills(p) ? 1 : f_.water(p) ? 3 : 2;     /* PlotTypes */
        const int eTerrain = f_.terrain(p), eFeature = f_.feature(p), eBonus = f_.bonus(p, -1);
        const int eImp = f_.improvement(p), eRoute = f_.route(p), eOwner = f_.owner(p);
        const bool riverS = f_.northOfRiver(p), riverE = f_.westOfRiver(p);
        snaps[i].terrain     =
            (eTerrain >= 0 && eTerrain < 255) ? (uint8_t)eTerrain : 255;
        snaps[i].feature     =
            (eFeature >= 0 && eFeature < 255) ? (uint8_t)eFeature : 255;
        snaps[i].plotType    =
            (ePlot >= 0 && ePlot < 255) ? (uint8_t)ePlot : 255;
        uint8_t f = 0;
        if (riverS) f |= 0x04; /* river on S edge */
        if (riverE) f |= 0x08; /* river on E edge */
        if (eFeature >= 0 && f_.featureVariety) {      /* which of the feature's looks: bits 4-7 */
            const int v = f_.featureVariety(p);
            f |= (uint8_t)((v < 0 ? 0 : v > 15 ? 15 : v) << 4);
        }
        snaps[i].flags           = f;
        snaps[i].ownerPlayer     = (int16_t)eOwner;
        snaps[i].bonusType       = (int16_t)eBonus;
        snaps[i].improvementType = (int16_t)eImp;
        snaps[i].routeType       = (int16_t)eRoute;
        if (riverS || riverE) ++riverCount;
        if (eImp   >= 0) ++impCount;
        if (eRoute >= 0) ++routeCount;
    }
    /* Merge per-plot visibility (flags bits 0/1 — spec'd in cv4_ipc.h but
     * previously never filled, leaving the engine minimap permanently
     * dimmed). If the Cy fetch fails, mark everything revealed: with no
     * fog data at all, an all-bright minimap is honest, an all-dark one
     * is misleading. */
    std::vector<PlotKnown> vis;
    if (fetch_plot_vis(n, vis)) {
        for (int i = 0; i < n; ++i) {
            const PlotKnown& k = vis[i];
            snaps[i].flags |= k.vis;
            if (!(k.vis & 0x02)) continue;     /* nothing known; the engine hides it */
            snaps[i].bonusType       = (int16_t)k.bonus;
            snaps[i].improvementType = (int16_t)k.improvement;
            snaps[i].routeType       = (int16_t)k.route;
            snaps[i].ownerPlayer     = (int16_t)k.owner;
        }
    } else {
        fprintf(stderr, "[snap] plot visibility unavailable — marking all revealed\n");
        for (int i = 0; i < n; ++i) snaps[i].flags |= 0x02;
    }
    if (verbose) {
        fprintf(stderr, "[snap] river=%d improvement=%d route=%d\n",
                riverCount, impCount, routeCount);
        fflush(stderr);
    }
    int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_MAP,
                          &buf[0], (uint32_t)payloadSz);
    if (verbose)
        fprintf(stderr, "[snap] SNAPSHOT_MAP posted (%u bytes), rc=%d\n",
                (unsigned)payloadSz, rc);
    return 0;
}

/* Tell the engine what phase we're in (drives its Loading/Generating/Error UI).
 * Wire: [int32 phase][UTF-8 message]. Best-effort, never blocks the boot on failure. */
static void post_host_status(cv4_ipc_conn* c, int phase, const char* msg)
{
    if (!c) return;
    unsigned char buf[256];
    buf[0] = (unsigned char)(phase & 0xff);
    buf[1] = (unsigned char)((phase >> 8) & 0xff);
    buf[2] = (unsigned char)((phase >> 16) & 0xff);
    buf[3] = (unsigned char)((phase >> 24) & 0xff);
    size_t mlen = msg ? strlen(msg) : 0;
    if (mlen > sizeof(buf) - 4) mlen = sizeof(buf) - 4;
    if (mlen) memcpy(buf + 4, msg, mlen);
    cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_NOTIFY_STATUS,
                 buf, (uint32_t)(4 + mlen));
    fprintf(stderr, "[status] phase=%d %s\n", phase, msg ? msg : "");
}

static __int64 file_stamp(const char* path);

/* The mod's interface: our script beside this program. Its errors go to ui_exec.err. */
static void run_ui_bootstrap()
{
    run_python(("try: execfile(" + home_file_py("ui_bootstrap.py") + ")\n"
                "except Exception,e:\n"
                " import traceback\n"
                " open(" + home_file_py("ui_exec.err") + ",'w').write(traceback.format_exc())\n").c_str());
}
static __int64 ui_bootstrap_stamp() { return file_stamp(home_file("ui_bootstrap.py").c_str()); }

/* Issue a move order to one unit via the Cy API: getPlayer(owner).getUnit(id),
 * then pushMission(MISSION_MOVE_TO=0, destX, destY). bManual=true (player-
 * issued, executes immediately). Moving onto an enemy-occupied plot triggers
 * an attack (Civ4 auto-combat) when the players are at war. The pending
 * cvgUpdate ticks carry out the movement/combat. */
static void exec_unit_move(int owner, int unitId, int dx, int dy)
{
    char script[1024];
    _snprintf(script, sizeof script,
        "import CvPythonExtensions as C\n"
        "try:\n"
        " gc=C.CyGlobalContext(); u=gc.getPlayer(%d).getUnit(%d)\n"
        " if u and not u.isNone():\n"
        "  u.getGroup().pushMission(C.MissionTypes.MISSION_MOVE_TO, %d, %d, 0, False, True, C.MissionAITypes.NO_MISSIONAI, C.CyPlot(), C.CyUnit())\n"
        "except Exception,e:\n"
        " open(%s,'w').write(str(e))\n",
        owner, unitId, dx, dy, home_file_py("move.err").c_str());
    int rc = run_python(script);
    fprintf(stderr, "[order] move player %d unit %d -> (%d,%d) rc=%d\n",
            owner, unitId, dx, dy, rc);
}

/* Dispatch a HUD button click into the mod's own input handling. The engine
 * hit-tested the widget; _hud_click (ui_bootstrap.py) replays it into
 * CvMainInterface.handleInput via a fake inputClass. */
static void exec_hud_click(const char* name, const char* wtype, int d1, int d2)
{
    char script[1024];
    _snprintf(script, sizeof script,
        "try: _hud_click('%s','%s',%d,%d)\n"
        "except Exception,e:\n"
        " open(%s,'w').write(str(e))\n",
        name, wtype, d1, d2, home_file_py("hudclick.err").c_str());
    int rc = run_python(script);
    fprintf(stderr, "[hud] dispatch click %s (%s) rc=%d\n", name, wtype, rc);
}

/* Needed by new games and loaded saves alike. */
static void resolve_type_defines(HMODULE h, void* globals, bool forSave)
{
    /* Terrain define string→int conversion. GlobalDefines.xml
     * stores LAND_TERRAIN etc. as <DefineTextVal>"TERRAIN_GRASS"</>;
     * getDefineINT casts the string pointer to int (garbage). Same
     * trap as STANDARD_X above. Retail Civ4.exe does the lookup
     * elsewhere; we do it explicitly here, after TerrainInfos are
     * loaded (Pre-menu) but before mapgen reads the defines. */
    typedef int (__thiscall *GetInfoTypeFn2)(void*, const char*, bool);
    GetInfoTypeFn2 getInfoType = (GetInfoTypeFn2)cv4::proc(
        h, "?getInfoTypeForString@CvGlobals@@QBEHPBD_N@Z");
    typedef void (__thiscall *SetDefineIntFn)(void*, const char*, int);
    SetDefineIntFn setDefineINT = (SetDefineIntFn)cv4::proc(
        h, "?setDefineINT@CvGlobals@@QAEXPBDH@Z");
    /* Caveman2Cosmos turns its texts into numbers itself, and names other types. */
    if (cv4::proc(h, "?gGlobals@@3PAVcvInternalGlobals@@A")) return;
    if (getInfoType && setDefineINT) {
        /* Conversion table for all known DefineTextVal entries
         * that the SDK reads via getDefineINT. Each pair maps
         * the define name to its referenced type string. If the
         * type doesn't exist (mod-specific), getInfoTypeForString
         * returns -1 = NO_X and we set that explicitly (so the
         * SDK's `!= NO_X` check falsifies). */
        struct { const char* def; const char* type; } pairs[] = {
            /* Terrain (CvPlot::setPlotType, CvGame::doGlobalWarming) */
            { "LAND_TERRAIN",                 "TERRAIN_GRASS"            },
            { "DEEP_WATER_TERRAIN",           "TERRAIN_OCEAN"            },
            { "SHALLOW_WATER_TERRAIN",        "TERRAIN_COAST"            },
            { "GLOBAL_WARMING_TERRAIN",       "TERRAIN_DESERT"           },
            /* What the original's rules read with getDefineINT although the XML
             * holds text: such a read returns a pointer, and using it as an index
             * crashes. A mod's own ones are in its mod.json ("text_defines"). */
            { "CAPITAL_BUILDINGCLASS",        "BUILDINGCLASS_PALACE"        },
            { "DEFAULT_SPECIALISTCLASS",      "SPECIALISTCLASS_CITIZEN"     },
            { "INITIAL_CITY_ROUTE_TYPE",      "ROUTE_ROAD"                  },
            { "LAND_IMPROVEMENT",             "IMPROVEMENT_LAND_WORKED"     },
            { "WATER_IMPROVEMENT",            "IMPROVEMENT_WATER_WORKED"    },
            { "RUINS_IMPROVEMENT",            "IMPROVEMENT_CITY_RUINS"      },
            { "NUKE_FEATURE",                 "FEATURE_FALLOUT"             },
        };
        for (auto& p : pairs) {
            int idx = getInfoType(globals, p.type, true);
            setDefineINT(globals, p.def, idx);   /* -1 if not found */
            fprintf(stderr, "[start] %s = %s (idx %d)\n",
                    p.def, p.type, idx);
        }
        if (const cv4cfg::Section* own = cv4mods::part("text_defines"))
            for (cv4cfg::Section::const_iterator p = own->begin(); p != own->end(); ++p) {
                const int idx = getInfoType(globals, p->second.c_str(), true);
                setDefineINT(globals, p->first.c_str(), idx);
                fprintf(stderr, "[start] %s = %s (idx %d)\n", p->first.c_str(), p->second.c_str(), idx);
            }
        /* A new game has set these already, from the setup screen. */
        if (forSave) {
            struct { const char* def; const char* type; } standard[] = {
                { "STANDARD_CLIMATE",        "CLIMATE_TEMPERATE"     },
                { "STANDARD_SEALEVEL",       "SEALEVEL_MEDIUM"       },
                { "STANDARD_ERA",            "ERA_ANCIENT"           },
                { "STANDARD_GAMESPEED",      "GAMESPEED_NORMAL"      },
                { "STANDARD_TURNTIMER",      "TURNTIMER_MEDIUM"      },
                { "STANDARD_CALENDAR",       "CALENDAR_DEFAULT"      },
                { "STANDARD_HANDICAP",       "HANDICAP_NOBLE"        },
                { "BARBARIAN_CIVILIZATION",  "CIVILIZATION_BARBARIAN" },
                { "BARBARIAN_LEADER",        "LEADER_BARBARIAN"      },
            };
            /* The mod's own (mod.json, "text_defines_of_a_save") come after the
             * original's and so win: a mod may name its barbarians otherwise. */
            std::vector<std::pair<std::string, std::string> > all;
            for (auto& p : standard) all.push_back(std::make_pair(std::string(p.def), std::string(p.type)));
            if (const cv4cfg::Section* own = cv4mods::part("text_defines_of_a_save"))
                for (cv4cfg::Section::const_iterator p = own->begin(); p != own->end(); ++p) all.push_back(*p);
            typedef int (__thiscall *GetFn)(void*, const char*);
            GetFn getDefine = (GetFn)cv4::proc(h, "?getDefineINT@CvGlobals@@QBEHPBD@Z");
            for (auto& p : all) {
                const int idx = getInfoType(globals, p.second.c_str(), true);
                /* A mod with other names has made its own a number already. */
                const int own = getDefine ? getDefine(globals, p.first.c_str()) : -1;
                if (idx < 0 && own > 0 && own < 10000) continue;
                setDefineINT(globals, p.first.c_str(), idx);
            }
        }
    }
}

/* Send the HUD text cv4_hud_live.py left with us, if there is a new one. */
static void post_hud_snapshot(cv4_ipc_conn* c)
{
    std::string& s = cv4live::hudText();
    if (s.empty()) return;
    const int rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SNAPSHOT_HUD,
                                (const uint8_t*)s.data(), (uint32_t)s.size());
    if (rc < 0) fprintf(stderr, "[hud] post of %u bytes failed rc=%d\n", (unsigned)s.size(), rc);
    s.erase();
}

/* Last write time of a file, 0 if it isn't there. */
static __int64 file_stamp(const char* path)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
    return ((__int64)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
}

/* "screen\t<verb>\t...": input for the mod's open full-window screen, routed by
 * cv4_screens.py. What it ordered happens before the screen is drawn again. */
static void exec_screen_action(const char* line, Cv4UtilityFacade& utility)
{
    char arg[600]; size_t n = 0;
    for (const char* s = line; *s && n + 5 < sizeof arg; ++s) {
        const unsigned char ch = (unsigned char)*s;
        if (ch < 32 || ch == '\'' || ch == '\\') n += sprintf(arg + n, "\\x%02x", ch);
        else arg[n++] = *s;
    }
    arg[n] = 0;
    char script[760];
    _snprintf(script, sizeof script, "try: _hud_screen('%s')\nexcept NameError: pass\n", arg);
    run_python(script);
    utility.pumpMessages();
    run_python("try: cv4_hud_live.screen_again()\nexcept NameError: pass\n");
}

/* One-time full-memory crash dump, written from an SEH __except FILTER (so the
 * faulting stack is still intact, before unwinding). dbghelp is loaded at
 * runtime to avoid a build/link dependency. Used to capture the reproducible
 * CvGame::update second-tick AV for offline WinDbg analysis WITHOUT freezing a
 * live debug target. Precise: IsBadReadPtr's deliberate first-chance AVs are
 * caught inside IsBadReadPtr and never reach this handler — only the real
 * unhandled crash does. Always returns EXCEPTION_EXECUTE_HANDLER. */
static int g_crash_dump_written = 0;
static long write_crash_dump(EXCEPTION_POINTERS* ep, const char* tag)
{
    if (g_crash_dump_written) return EXCEPTION_EXECUTE_HANDLER;  /* once only */
    g_crash_dump_written = 1;

    typedef struct {
        DWORD               ThreadId;
        EXCEPTION_POINTERS* ExceptionPointers;
        BOOL                ClientPointers;
    } CV4_MDEI;
    typedef BOOL (WINAPI *MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, int,
                                               CV4_MDEI*, void*, void*);

    HMODULE hDbg = LoadLibraryA("dbghelp.dll");
    MiniDumpWriteDumpFn mdwd = hDbg
        ? (MiniDumpWriteDumpFn)cv4::proc(hDbg, "MiniDumpWriteDump") : NULL;
    if (!mdwd) {
        fprintf(stderr, "[crashdump] MiniDumpWriteDump unavailable (%s)\n", tag);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    const std::string dump = home_file("cv4_modhost_crash.dmp");
    const char* path = dump.c_str();
    HANDLE hFile = CreateFileA(path, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "[crashdump] cannot create %s (err=%lu)\n", path, GetLastError());
        return EXCEPTION_EXECUTE_HANDLER;
    }
    CV4_MDEI mei;
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;
    const int MiniDumpWithFullMemory = 0x00000002;
    BOOL ok = mdwd(GetCurrentProcess(), GetCurrentProcessId(), hFile,
                   MiniDumpWithFullMemory, &mei, NULL, NULL);
    CloseHandle(hFile);
    fprintf(stderr, "[crashdump] %s: wrote %s (%s) code=0x%08lx at %p\n",
            tag, ok ? "OK" : "FAILED", path,
            ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0,
            ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : 0);
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* Icon codes: 8483 is the numbering AoE's text files assume; 25 is the icon
 * image's row length. */
static void assign_font_ids(HMODULE h)
{
    typedef void* (__cdecl    *TextMgrFn)(void);
    typedef void  (__thiscall *AssignFn)(void*, int, int);
    TextMgrFn tm = (TextMgrFn)cv4::proc(h, "?GetInstance@CvGameTextMgr@@SAAAV1@XZ");
    AssignFn assign = (AssignFn)cv4::proc(h, "?assignFontIds@CvGameTextMgr@@QAEXHH@Z");
    /* Caveman2Cosmos: once, while the list of religions still has the fillers its icon
     * sheet has room for. Its checksum of the mod's files counts these numbers too. */
    static bool done = false;
    if (cv4progdir::ownReader()) { if (done) return; done = true; }
    if (tm && assign) assign(tm(), 8483, 25);
    else fprintf(stderr, "[ui] no assignFontIds: text icons missing\n");
}

/* A click or key in the mod's interface: "hud\t...", "screen\t..." or "ui\t...". */
static void exec_ui_action(const char* act, cv4_ipc_conn* c, Cv4LiveInterface& iface, Cv4UtilityFacade& utility, int* uiSize)
{
    /* HUD button click: "hud\t<name>\t<wtype>\t<d1>\t<d2>". */
    if (act[0] && strncmp(act, "hud\t", 4) == 0) {
        char nm[96], wt[40]; int hd1 = 0, hd2 = 0;
        if (sscanf(act + 4,
                   "%95[^\t]\t%39[^\t]\t%d\t%d",
                   nm, wt, &hd1, &hd2) >= 2) {
            __try { exec_hud_click(nm, wt, hd1, hd2); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fprintf(stderr, "[hud] click RAISED 0x%08lx\n",
                        GetExceptionCode());
            }
        }
    }
    /* "screen\t<verb>\t...": cv4_ipc.h */
    else if (act[0] && strncmp(act, "screen\t", 7) == 0) {
        __try {
            exec_screen_action(act + 7, utility);
            cv4live::edited() = true;
            post_hud_snapshot(c);
            iface.makeInterfaceDirty();
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            fprintf(stderr, "[hud] screen action RAISED 0x%08lx\n",
                    GetExceptionCode());
        }
    }
    else if (act[0] && strncmp(act, "ui\t", 3) == 0) {
        char verb[16], hex[200]; int v[4] = { -1, -1, -1, -1 };
        /* "ui\tedit\t<serial>\t<part>\t<UTF-8 as hex>" */
        if (int n = sscanf(act + 3, "edit\t%d\t%d\t%199[0-9a-f]",
                           &v[0], &v[1], hex)) {
            char py[300];
            _snprintf(py, sizeof py,
                      "try: cv4_hud_live.edit(%d,%d,'%s')\nexcept NameError: pass\n",
                      v[0], v[1], n == 3 ? hex : "");
            __try { if (n >= 2) run_python(py); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fprintf(stderr, "[ui] edit RAISED 0x%08lx\n", GetExceptionCode());
            }
            return;
        }
        if (strcmp(act + 3, "song") == 0) {
            __try { cv4sound::nextSong(cv4live::dll().game, cv4live::dll().globals); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fprintf(stderr, "[sound] song RAISED 0x%08lx\n", GetExceptionCode());
            }
            return;
        }
        if (sscanf(act + 3, "%15[a-z]\t%d\t%d\t%d\t%d",
                   verb, &v[0], &v[1], &v[2], &v[3]) >= 1) {
            char py[160];
            const bool mouse = strcmp(verb, "mouse") == 0;     /* only where it is */
            if (!mouse && (strcmp(verb, "over") != 0 || v[2] > 0)) cv4live::edited() = true;
            if (strcmp(verb, "size") == 0) { uiSize[0] = v[0]; uiSize[1] = v[1]; }
            if (strcmp(verb, "popup") == 0) _snprintf(py, sizeof py,
                "try: _hud_popup(%d,%d)\nexcept NameError: pass\n", v[0], v[1]);
            else _snprintf(py, sizeof py,
                "try: cv4_hud_live.command('%s',%d,%d,%d,%d)\nexcept NameError: pass\n",
                verb, v[0], v[1], v[2], v[3]);
            __try { run_python(py); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fprintf(stderr, "[ui] %s RAISED 0x%08lx\n",
                        verb, GetExceptionCode());
            }
            /* Help only adds a line to the text we have. */
            if (!mouse && strcmp(verb, "help") != 0 && strcmp(verb, "plothelp") != 0 && strcmp(verb, "over") != 0)
                iface.makeInterfaceDirty();
            else post_hud_snapshot(c);
        }
    }
}

/* The mod's scripts, before a game: once. */
/* What the original tells the scripts once they are loaded. Caveman2Cosmos makes most of
 * its screens on the second one. */
static Cv4PythonFacade* g_python = 0;
static void tell_scripts_ready(HMODULE h)
{
    static bool told = false;
    if (told || !g_python) return;
    told = true;
    typedef void* (__cdecl *GetFn)();
    typedef void  (__thiscall *InitFn)(void*);
    typedef void  (__thiscall *ActiveFn)(void*, bool);
    GetFn get = (GetFn)cv4::proc(h, "?getInstance@CvEventReporter@@SAAAV1@XZ");
    InitFn init = (InitFn)cv4::proc(h, "?init@CvEventReporter@@QAEXXZ");
    ActiveFn active = (ActiveFn)cv4::proc(h, "?windowActivation@CvEventReporter@@QAEX_N@Z");
    if (!get || !init || !active) return;
    init(get());
    active(get(), true);
    fprintf(stderr, "[start] the scripts are told: Init, window active\n");
}

static void menu_scripts(HMODULE h, void* globals, Cv4LiveInterface& iface, bool& up)
{
    if (up) return;
    up = true;
    typedef void* (__thiscall *GetFn)(void*);
    GetFn getGame = (GetFn)cv4::proc(h, "?getGame@CvGlobals@@QAEAAVCvGameAI@@XZ");
    if (getGame) cv4live::bind(h, getGame(globals));
    assign_font_ids(h);
    cv4live::installPython(&iface);
    run_ui_bootstrap();
    if (g_python) g_python->enableRules();
    tell_scripts_ready(h);
    if (g_python && cv4progdir::ownReader()) g_python->alwaysRules();
    if (g_python) g_python->enableRules(false);
}

/* A map script may import the mod's other scripts (Caveman2Cosmos: its event managers).
 * In the original game those are up already in the main menu; here only when one asks. */
static void map_script_ready(const char* name, HMODULE h, void* globals, Cv4LiveInterface& iface, bool& up)
{
    if (!name || !name[0] || up) return;
    run_python("import sys\n_cv4_before = sys.modules.keys()\n");
    if (PyObject* m = cv4py::import(name)) { cv4py::decref(m); return; }
    fprintf(stderr, "[start] map script %s needs the mod's scripts: %s\n", name, cv4py::lastError());
    /* What it did import has copied the names there were: again, once all are there. */
    run_python("for _m in sys.modules.keys():\n"
               " _f = (getattr(sys.modules[_m], '__file__', None) or '').replace(chr(92), '/').lower()\n"
               " if _m not in _cv4_before and _f.endswith(('.py', '.pyc')[_f.endswith('c')]) and '/python/system/' not in _f:\n"
               "  del sys.modules[_m]\n");
    menu_scripts(h, globals, iface, up);
    cv4py::failedImports().clear();
}

/* A screen of the mod over the main menu: the Civilopedia or an entry of its own.
 * `line`: "<id>\t<width>\t<height>". There is no game yet, so only the interface
 * script runs, without the main interface. */
static void open_menu_screen(HMODULE h, void* globals, const char* line, Cv4LiveInterface& iface, bool& up)
{
    char id[64] = ""; int w = 1280, hh = 720;
    sscanf(line, "%63[A-Za-z0-9_]\t%d\t%d", id, &w, &hh);
    menu_scripts(h, globals, iface, up);
    char py[160];
    _snprintf(py, sizeof py, "cv4_hud_live.menu_screen('%s',%d,%d)\n", id, w, hh);
    run_python(py);
}

/* The C library keeps the last messages in memory; a program that hangs or is
 * ended from outside would never write them. */
static DWORD WINAPI log_flush(LPVOID)
{
    for (;;) { Sleep(500); fflush(stderr); }
}

/* --console: copies what is added to the log to the console window. The log file
 * stays the one place that is written to, so nothing else has to know. */
static DWORD WINAPI log_to_console(LPVOID file)
{
    const HANDLE in  = (HANDLE)file;
    const HANDLE out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    static char b[16384];
    for (;;) {
        DWORD n = 0, w = 0;
        fflush(stderr);
        while (ReadFile(in, b, sizeof b, &n, NULL) && n) WriteFile(out, b, n, &w, NULL);
        Sleep(100);
    }
}

int main(int argc, char** argv)
{
    /* Log routing — default: redirect stderr to <exe_dir>/cv4_modhost.log
     * (truncated on each run). Override with `--log stdout` to keep the
     * console, or `--log <path>` for an explicit file. Done FIRST so
     * subsequent fprintf(stderr) lands in the right place. Modhost and
     * cv4_engine share this convention but each writes to its own file
     * so logs don't interleave. */
    const char* log_target = NULL;   /* NULL → default <exe_dir>/cv4_modhost.log */
    bool nif_verbose = false, console = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--console") == 0) { console = true; continue; }
        if (i + 1 < argc && strcmp(argv[i], "--log") == 0) {
            log_target = argv[i + 1]; ++i; continue;
        }
        if (strcmp(argv[i], "--nif-verbose") == 0) { nif_verbose = true; continue; }
    }
    /* This is a program without a console of its own. "--log stdout" uses the one
     * it was started from. Otherwise the output goes nowhere, but it must exist:
     * Python's print raises an error if it does not. */
    if (console && (console = AllocConsole() != 0)) {
        SetConsoleTitleA("cv4_modhost");
        SetConsoleOutputCP(CP_UTF8);
        freopen("CONOUT$", "w", stdout);
        if (log_target && strcmp(log_target, "stdout") == 0) freopen("CONOUT$", "w", stderr);
    } else {
        const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE || GetFileType(out) == FILE_TYPE_UNKNOWN) {
            const bool con = log_target && strcmp(log_target, "stdout") == 0 && AttachConsole(ATTACH_PARENT_PROCESS);
            freopen(con ? "CONOUT$" : "NUL", "w", stdout);
            if (con) freopen("CONOUT$", "w", stderr);
        }
    }
    if (!log_target || strcmp(log_target, "stdout") != 0) {
        char log_path[MAX_PATH];
        if (log_target) {
            lstrcpynA(log_path, log_target, sizeof log_path);
        } else {
            GetModuleFileNameA(NULL, log_path, sizeof log_path);
            char* slash = strrchr(log_path, '\\');
            if (slash) { *slash = 0; }
            lstrcpynA(log_path + strlen(log_path),
                      "\\cv4_modhost.log",
                      (int)(sizeof log_path - strlen(log_path)));
        }
        /* Taking over from an earlier host: its log goes on. */
        bool goes_on = false;
        for (int i = 1; i < argc; ++i) if (strcmp(argv[i], "--attach") == 0) goes_on = true;
        /* Emptied for a new run, then always written at its end: the engine may write to the
         * same file (--log), and each program writing at its own place wiped out the other's lines. */
        if (!goes_on) { FILE* fresh = fopen(log_path, "w"); if (fresh) fclose(fresh); }
        FILE* lf = freopen(log_path, "a", stderr);
        if (lf) {
            fprintf(stderr, "[modhost] log → %s\n", log_path);
            lstrcpynA(g_log_path, log_path, sizeof g_log_path);
        }
        if (lf) CloseHandle(CreateThread(0, 0, log_flush, 0, 0, 0));
        if (lf && console) {
            const HANDLE f = CreateFileA(log_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                if (goes_on) SetFilePointer(f, 0, NULL, FILE_END);
                CloseHandle(CreateThread(0, 0, log_to_console, f, 0, 0));
            }
        }
        /* If freopen failed we silently fall back to the original stderr —
         * not worth a death panic if logging is misconfigured. */
    }

    /* Single-instance guard — modhost holds the retail DLL + a named pipe
     * server + a child engine process. Running two instances at once
     * means file locks on rebuild and ambiguous IPC endpoints. The named
     * mutex is auto-released when the process dies (graceful or crash),
     * so the user just closes the previous run and retries. */
    DWORD attach = 0;                    /* pid of an engine that already runs */
    for (int i = 1; i + 1 < argc; ++i)
        if (strcmp(argv[i], "--attach") == 0) attach = strtoul(argv[i + 1], NULL, 10);
    /* With a socket the engine's address comes along; the id may be 0 (Linux engine). */
    std::string ipcGiven;
    for (int i = 1; i + 1 < argc; ++i)
        if (strcmp(argv[i], "--ipc") == 0) ipcGiven = argv[i + 1];
    const bool attached = attach != 0 || !ipcGiven.empty();
    HANDLE singleton = CreateMutexA(NULL, TRUE,
        /* a windowless test may run beside a real game */
        (getenv("CV4_TEST_BESIDE") ? std::string("Local\\Cv4ModHost.Test.") + getenv("CV4_TEST_BESIDE") : std::string("Local\\Cv4ModHost.Singleton")).c_str());
    if (singleton && GetLastError() == ERROR_ALREADY_EXISTS
        /* The host we take over from is just closing. */
        && !(attached && WaitForSingleObject(singleton, 60000) != WAIT_TIMEOUT)) {
        fprintf(stderr, "[modhost] another cv4_modhost is already running. "
                        "close it (or kill its cv4_engine child) and retry.\n");
        return 2;
    }

    AddVectoredExceptionHandler(1, cv4_modhost_veh);
    if (const char* w = getenv("CV4_STACK_AFTER")) {
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(CreateThread(0, 0, stack_watch, (void*)(DWORD)atoi(w), 0, 0));
    }

    /* Line-buffer stderr so we see crash-adjacent output rather than
     * losing the last buffered chunk to abrupt process termination.
     * Per-line flush is fine at the DLL log rate; we just don't want
     * 64KB of buffer to vanish at process death. */
    setvbuf(stderr, NULL, _IOLBF, 0);

    /* The window: started now, so that it can show how the loading goes. */
    std::string engine_at = home_file("cv4_engine.exe");     /* a release has both in one folder */
    if (GetFileAttributesA(engine_at.c_str()) == INVALID_FILE_ATTRIBUTES) engine_at = home_file("..\\cv4_engine\\cv4_engine.exe");
    /* Under Wine a Linux engine comes first: beside this program without ".exe"
     * (a release), or where the Linux build puts it in the source tree. */
    const char* const wine = wine_version();
    if (wine) {
        fprintf(stderr, "[modhost] running under Wine %s\n", wine);
        const char* const at[] = { "cv4_engine", "..\\build\\linux\\cv4_engine", "..\\cv4_engine\\cv4_engine" };
        for (int i = 0; i < 3; ++i) if (is_file(home_file(at[i]))) { engine_at = home_file(at[i]); break; }
    }
    const char* engine_exe = engine_at.c_str();
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--engine") == 0) engine_exe = argv[i + 1];
    }
    const bool native = wine && !attached && is_linux_program(engine_exe);
    if (native) fprintf(stderr, "[modhost] the engine is a Linux program\n");

    fprintf(stderr, "[modhost] starting; engine='%s'\n", engine_exe);
    fprintf(stderr, "[modhost] sizeof(void*) = %u (32-bit if 4)\n",
            (unsigned)sizeof(void*));

    /* The game: --base, or CIV4_DIR, or where Steam puts it. The rest follows from it. */
    std::string baseDir, btsDir, modDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--root") == 0) modDir  = argv[i + 1];
        if (strcmp(argv[i], "--bts")  == 0) btsDir  = argv[i + 1];
        if (strcmp(argv[i], "--base") == 0) baseDir = argv[i + 1];
    }
    if (baseDir.empty() && getenv("CIV4_DIR")) baseDir = getenv("CIV4_DIR");
    if (baseDir.empty()) baseDir = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Sid Meier's Civilization IV Beyond the Sword";
    if (btsDir.empty()) btsDir = baseDir + "\\Beyond the Sword";
    /* A rules DLL named without --root: its mod is the folder its Assets folder is in. Rules
     * of one mod with the definitions of another damage memory while the game is loaded. */
    if (modDir.empty() && argc > 1 && argv[1][0] != '-') {
        std::string d = argv[1];
        for (size_t i = 0; i < d.size(); ++i) if (d[i] == '/') d[i] = '\\';
        const char tail[] = "\\Assets\\CvGameCoreDLL.dll";
        const size_t n = sizeof tail - 1;
        if (d.size() > n && lstrcmpiA(d.c_str() + d.size() - n, tail) == 0) {
            d.resize(d.size() - n);
            /* The base game's own rules belong to no mod. */
            modDir = lstrcmpiA(d.c_str(), baseDir.c_str()) == 0 ? btsDir : d;
            fprintf(stderr, "[modhost] mod folder from the rules DLL: %s\n", modDir.c_str());
        }
    }
    if (modDir.empty()) {
        modDir = btsDir + "\\Mods\\Ashes of Erebus";
        if (GetFileAttributesA(modDir.c_str()) == INVALID_FILE_ATTRIBUTES) modDir = btsDir;
    }
    const char* mod_root  = modDir.c_str();
    const char* bts_root  = btsDir.c_str();
    const char* base_root = baseDir.c_str();
    /* The player's settings, shared by both programs. */
    std::string options = home_file("cv4_settings.json");
    for (int i = 1; i + 1 < argc; ++i) if (strcmp(argv[i], "--options") == 0) options = argv[i + 1];
    cv4bridge::optionsPath() = options;
    cv4saves::settingsStart(options, cv4cfg::modOf(modDir));
    cv4mods::open(home_file(""), cv4cfg::modOf(modDir), modDir);
    /* The mod's own logs, and how much this program writes about its own work (LogDetail = 1:
     * every snapshot it sends). */
    Cv4UtilityFacade::dllLogs() = cv4saves::setting("LoggingEnabled", 0);
    g_log_detail = cv4saves::setting("LogDetail", 0) != 0;
    {
        std::string dir(g_log_path);
        const size_t slash = dir.find_last_of("\\/");
        Cv4UtilityFacade::dllLogDir() = (slash == std::string::npos ? std::string(".") : dir.substr(0, slash)) + "\\Logs\\";
    }
    fprintf(stderr, "[modhost] the mod's own logs: %s; detail of this log: %d\n",
            Cv4UtilityFacade::dllLogs() ? Cv4UtilityFacade::dllLogDir().c_str() : "off (LoggingEnabled = 1 keeps them)", (int)g_log_detail);
    if (cv4saves::cheatCode()) { Cv4UtilityFacade::cheats() = 1; fprintf(stderr, "[modhost] cheat code set: testing keys on\n"); }
    {
        std::string d = cv4saves::folder();
        const size_t cut = d.find_last_of("\\/");
        if (cut != std::string::npos) cv4bridge::wbDir() = d.substr(0, cut + 1) + "WorldBuilder";
    }
    const char* home = mod_root;
    for (int i = 1; i + 1 < argc; ++i) if (strcmp(argv[i], "--home") == 0) home = argv[i + 1];
    char self[MAX_PATH] = "";
    GetModuleFileNameA(NULL, self, sizeof self);
    /* A Linux engine gets every path as Linux knows it, and the list of drives. */
    #define CV4_FOR_ENGINE(p) (native ? unix_path(p) : std::string(p))
    std::string engineArgs = std::string(" --root \"") + CV4_FOR_ENGINE(mod_root) + "\" --bts \"" + CV4_FOR_ENGINE(bts_root) + "\" --base \"" + CV4_FOR_ENGINE(base_root) + "\" --quirks \"" + CV4_FOR_ENGINE(cv4mods::folder()) + "\" --options \"" + CV4_FOR_ENGINE(options)
                                 + "\" --host \"" + CV4_FOR_ENGINE(self) + "\" --home \"" + CV4_FOR_ENGINE(home) + "\"";
    if (native) engineArgs += " --drives \"" + drive_map() + "\"";
    /* A Linux engine has no Windows Documents folder to look for saved games in. */
    if (native && !cv4saves::folder().empty()) engineArgs += " --saves \"" + unix_path(cv4saves::folder()) + "\"";
    std::string engineLog = log_target && strcmp(log_target, "stdout") != 0 ? CV4_FOR_ENGINE(log_target) : std::string(log_target ? log_target : "");
    #undef CV4_FOR_ENGINE
    /* Two Windows programs can write one log; a Windows and a Linux program cannot
     * (each overwrites what the other wrote). The Linux engine gets its own, beside
     * ours: host.log -> host_engine.log. */
    if (native && log_target && strcmp(log_target, "stdout") != 0) {
        const size_t dot = engineLog.rfind('.'), slash = engineLog.find_last_of('/');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) engineLog.insert(dot, "_engine");
        else engineLog += "_engine";
        fprintf(stderr, "[modhost] the engine's log: %s\n", engineLog.c_str());
    }

    /* Pipe or socket (see "Linux" above). A host that takes over an engine uses
     * what that engine listens on: the socket it was told, else the pipe. */
    char endpoint[64] = "";
    bool tcp = wine != NULL;
    if (const char* force = getenv("CV4_IPC")) {
        if (strcmp(force, "tcp") == 0) tcp = true;
        else if (strcmp(force, "pipe") == 0 && !native) tcp = false;
        fprintf(stderr, "[modhost] CV4_IPC=%s\n", force);
    }
    if (attached) lstrcpynA(endpoint, ipcGiven.c_str(), sizeof endpoint);
    else if (tcp) {
#ifdef CV4_HOST_SOCKETS
        if (cv4_ipc_tcp_endpoint(endpoint, sizeof endpoint) < 0) { fprintf(stderr, "[modhost] no free port on 127.0.0.1\n"); return 3; }
#else
        fprintf(stderr, "[modhost] CV4_IPC=tcp: this host has the pipe only; the one with sockets is cv4_modhost_wine.exe\n");
        return 3;
#endif
        engineArgs += std::string(" --ipc ") + endpoint;
    }

    std::string otherMod;       /* the folder of the mod to change to */
    HANDLE hproc = NULL;
    DWORD  pid   = attach;
    if (attached) {
        if (attach) hproc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, attach);
        /* With a socket the id may be one this Wine cannot open (a Linux engine): the connection will tell. */
        if (attach && !hproc && ipcGiven.empty()) { fprintf(stderr, "[modhost] engine %lu is gone\n", attach); return 0; }
    } else pid = spawn_engine(engine_exe, &hproc, log_target ? engineLog.c_str() : NULL, nif_verbose, engineArgs);
    if (!pid && !attached && !g_engine_started) return 2;

    fprintf(stderr, "[modhost] engine spawned pid=%lu\n", pid);

    if (!endpoint[0]) cv4_ipc_default_endpoint(endpoint, sizeof endpoint, pid);
    fprintf(stderr, "[modhost] connecting to %s\n", endpoint);

    cv4_ipc_conn* c = cv4_ipc_connect(endpoint);
    if (!c) {
        fprintf(stderr, "[modhost] connect failed\n");
        return 3;
    }
    fprintf(stderr, "[modhost] connected\n");
    post_host_status(c, CV4_HOST_PHASE_BOOTING, "Loading game data...");

    Cv4UnitEvents          entity(c);
    Cv4EngineLocal         engine(c);
    /* Selection and end-turn state live here, not in the engine: the DLL reads
     * them back synchronously. See Cv4LiveInterface.h. */
    Cv4LiveInterface       iface(c);
    entity.setInterface(&iface);
    Cv4XmlIFaceImpl        xml;
    Cv4IniParserDefault   iniparser;
    Cv4SymbolDefault      symbol;
    Cv4FeatureDefault     feature;
    Cv4RouteDefault       route;
    Cv4PlotBuilderDefault plot_builder;
    Cv4RiverDefault       river;
    /* FAStar is served LOCALLY, not over IPC. It is the A* / flood-fill engine
     * the retail EXE owned, and CvMap::calculateAreas drives its area flood
     * fill through it -- stubbed, every plot stayed a 1-tile area and all
     * continent topology silently collapsed. See Cv4FAStarIFaceImpl.h. */
    CvDLLFAStarIFaceBase*  fa_star = cv4_create_fastar_iface();
    Cv4FlagEntityDefault  flag_entity;
    /* LOCAL Python facade (NOT the IPC client): the DLL fires Python events from
     * its update tick; forwarding them synchronously to the engine over IPC wedged
     * the boot (WinDbg: ZwWriteFile <- cv4_ipc_call <- MakeFunctionArgs <-
     * CvGame::update). The facade serves them locally (no-op returns) but CAPTURES
     * each call; the live loop drains the queue to the engine via async post
     * (python.drainEvents). See Cv4PythonFacade.h. */
    Cv4PythonFacade        python(c);
    g_python = &python;
    Cv4UtilityFacade       utility(c, &entity, &engine, &iface, &xml,
                                   &iniparser, &symbol, &feature, &route,
                                   &plot_builder, &river, fa_star,
                                   &flag_entity, &python);

    /* Register XML search roots — Civ4 content layering: mod overrides
     * win over BTS expansion, which in turn overrides vanilla Civ4. The
     * DLL prepends "Assets/" to its XML paths (e.g. "Assets//xml/GameInfo/
     * CIV4Foo.xml") so each root is the PARENT of an Assets/ dir.
     * none of these are hardcoded in production; --root / --bts / --base
     * accept overrides. */
    {
        const std::string r = mod_root;
        cv4saves::modName() = "Mods\\" + r.substr(r.find_last_of("\\/") + 1) + "\\";
    }
    /* Optional save-file load. When set, the boot path swaps regenerateMap
     * for cv4_load_savefile so the engine sees the exact map/players the
     * save was authored against. */
    const char* load_savefile = NULL;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--load") == 0) load_savefile = argv[i + 1];
    }
    /* --autostart "<action>" injects one menu action on the first poll, so
     * a game can be started with a specific configuration without a click.
     * That makes the start path scriptable, which is what A/B testing a
     * chosen configuration against the old defaults needs. */
    const char* autostart = NULL;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--autostart") == 0) autostart = argv[i + 1];
    }

    /* --wait-debugger: block before the mod DLL is loaded until a debugger
     * attaches. The interesting boot faults happen inside the DLL XML load,
     * roughly 19 seconds after launch, which is a race to attach into and
     * an easy one to lose. Waiting here means a debugger can attach calmly,
     * arm its exception filters (sxe av) and only then let the load run, so
     * a first-chance fault is caught the first time rather than the fifth. */
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--wait-debugger") != 0) continue;
        /* Released by the debugger itself, by setting the variable: the
         * program does not ask Windows whether it is being debugged. */
        fprintf(stderr, "[modhost] --wait-debugger: attach now (pid %lu), arm your filters, "
                        "then: ed cv4_modhost!g_cv4_debugger_go 1; g\n",
                GetCurrentProcessId());
        fflush(stderr);
        while (!g_cv4_debugger_go) Sleep(200);
        fprintf(stderr, "[modhost] released - continuing into the DLL load\n");
        fflush(stderr);
        break;
    }
    /* Three search roots — mod first (overrides win), BTS expansion next
     * (BTS-era content), vanilla Civ4 last (CIV4SeaLevelInfo, CIV4ClimateInfo,
     * etc. — kept in base Assets and inherited by BTS). The resolver itself
     * handles the DLL's inconsistent "Assets/" prefixing — it tries both
     * <root>/<path> and <root>/Assets/<path> for every root. */
    cv4_xml_add_search_root(mod_root);
    cv4_xml_add_search_root(bts_root);
    /* Traits, resources and processes of the plain game exist only here. */
    cv4_xml_add_search_root((std::string(base_root) + "/Warlords").c_str());
    cv4_xml_add_search_root(base_root);

    /* Map-script directories, same content layering: a mod's PrivateMaps
     * script shadows a same-named BTS PublicMaps one. Feeds both
     * pythonMapExists() -- which gates CvInitCore's custom-map-option
     * refresh -- and the setup-screen enumeration. */
    cv4bridge::registerMapDirs(mod_root, bts_root, base_root);
    /* The engine's own map scripts, for every mod and the game without one:
     * `maps` beside the programs (in the source tree cv4_engine/maps). They come
     * last, so a mod's script of the same name wins. */
    {
        const std::string own[2] = { home_file("maps"), home_file("..\\cv4_engine\\maps") };
        for (int i = 0; i < 2; ++i) {
            const DWORD a = GetFileAttributesA(own[i].c_str());
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) { cv4_util_add_map_dir(own[i].c_str()); break; }
        }
    }
    cv4_util_set_roots(mod_root, bts_root, base_root);
    /* CRITICAL: Pre-load python24.dll AND initialize Python (Py_NoSiteFlag=1,
     * Py_Initialize, create CvPythonExtensions module) BEFORE LoadLibrary on
     * the mod DLL. The mod DLL has static initializers in its DllMain that
     * run boost.python `class_<>` registrations. If Python isn't ready when
     * those fire, the scope ends up as None and boost.python's internal
     * registry gets bad state — manifesting LATER as heap corruption during
     * XML processing. */
    HMODULE hPyEarly = LoadLibraryA("python24.dll");
    HMODULE hBpEarly = LoadLibraryA("boost_python-vc71-mt-1_32.dll");
    if (!hPyEarly || !hBpEarly) {
        fprintf(stderr, "[modhost] FATAL: python24/boost_python not loaded before mod DLL\n");
        post_host_status(c, CV4_HOST_PHASE_ERROR,
                         "Cannot load python24.dll / boost_python (see cv4_modhost.log)");
        return 4;
    }
    {
        int* p_no_site = (int*)cv4::proc(hPyEarly, "Py_NoSiteFlag");
        if (p_no_site) *p_no_site = 1;
        typedef void (__cdecl *PyInitFn)(void);
        PyInitFn pyInit = (PyInitFn)cv4::proc(hPyEarly, "Py_Initialize");
        if (!pyInit) {
            fprintf(stderr, "[modhost] FATAL: Py_Initialize missing\n");
            post_host_status(c, CV4_HOST_PHASE_ERROR,
                             "python24.dll is unusable: Py_Initialize missing");
            return 4;
        }
        fprintf(stderr, "[modhost] Py_Initialize (pre-DLL)...\n");
        pyInit();
        /* Pre-create CvPythonExtensions module so DLL static-init boost.python
         * registrations have a real PyObject* scope to attach to. */
        typedef int (__cdecl *PyRunSimpleStringFn)(const char*);
        PyRunSimpleStringFn pyRun = (PyRunSimpleStringFn)cv4::proc(
            hPyEarly, "PyRun_SimpleString");
        if (pyRun) {
            /* What scripts print. Python takes NUL for a console and then asks for
             * its code page; there is none, and printing unicode text would raise
             * "unknown encoding: cp0". This output takes any text. */
            pyRun("import sys\n"
                  "class _Cv4Out:\n"
                  "    softspace = 0\n"
                  "    encoding = None\n"
                  "    def __init__(self, f): self.f = f\n"
                  "    def write(self, t):\n"
                  "        if isinstance(t, unicode): t = t.encode('utf-8')\n"
                  "        try: self.f.write(t)\n"
                  "        except (IOError, ValueError): pass\n"
                  "    def writelines(self, l):\n"
                  "        for t in l: self.write(t)\n"
                  "    def flush(self):\n"
                  "        try: self.f.flush()\n"
                  "        except (IOError, ValueError): pass\n"
                  "    def isatty(self): return False\n"
                  "sys.stdout = _Cv4Out(sys.stdout)\n");
            pyRun("import sys, imp\n"
                  "m = imp.new_module('CvPythonExtensions')\n"
                  "m.__file__ = '<built-in>'\n"
                  "sys.modules['CvPythonExtensions'] = m\n");
            fprintf(stderr, "[modhost]   CvPythonExtensions module pre-created\n");
        }
        /* Install scope-injection now so boost.python class_<>() during
         * DllMain attaches to our module. */
        typedef void* (__cdecl *AddModuleFn)(const char*);
        AddModuleFn pyAddModule = (AddModuleFn)cv4::proc(hPyEarly, "PyImport_AddModule");
        void** p_scope = (void**)cv4::proc(hBpEarly,
            "?current_scope@detail@python@boost@@3PAU_object@@A");
        if (pyAddModule && p_scope) {
            *p_scope = pyAddModule("CvPythonExtensions");
            fprintf(stderr, "[modhost]   boost.python scope pre-set to %p\n", *p_scope);
        }
    }

    /* Slice C: LoadLibrary mod DLL + setDLLIFace. */
    int rc = 0;
    if (!(argc >= 2 && strcmp(argv[1], "--no-dll") == 0)) {
        const std::string rules = rules_file(dll_given(argc, argv) ? argv[1] : mod_rules(mod_root, bts_root).c_str());
        const char* dll_path = rules.c_str();
        fprintf(stderr, "[modhost] LoadLibrary(%s)\n", dll_path);
        cv4progdir::set(mod_root, bts_root, dll_path);
        HMODULE h = LoadLibraryA(dll_path);
        if (!h) {
            DWORD loadErr = GetLastError();
            fprintf(stderr, "[modhost]   LoadLibrary failed: %lu\n", loadErr);
            char loadMsg[128];
            _snprintf(loadMsg, sizeof loadMsg,
                      "Cannot load the mod's CvGameCoreDLL.dll (error %lu)", loadErr);
            loadMsg[sizeof loadMsg - 1] = 0;
            post_host_status(c, CV4_HOST_PHASE_ERROR, loadMsg);
            rc = -1;
        } else {
            fprintf(stderr, "[modhost]   DLL base = %p\n", h);
            cv4progdir::hook(h);
            cv4::use_dll(h);

            /* The `_cv4host` extension module backs the Cy classes the
             * retail EXE used to publish -- CyFractal above all, since a
             * map script cannot make terrain without it (see
             * cv4_pyshim.h). CvFractal lives in this DLL, so the shim can
             * only resolve its exports once we hold the handle. */
            cv4shim::setDll(h);
            cv4shim::install();

            /* CvGlobals::getInstance() — static, returns CvGlobals&. */
            typedef void* (*GetInstanceFn)(void);
            GetInstanceFn getInstance = (GetInstanceFn)cv4::proc(
                h, "?getInstance@CvGlobals@@SAAAV1@XZ");
            if (!getInstance) {
                fprintf(stderr, "[modhost]   getInstance not found\n");
                post_host_status(c, CV4_HOST_PHASE_ERROR,
                                 "Incompatible mod DLL: CvGlobals::getInstance missing");
                rc = -1;
            } else {
                void* globals = getInstance();
                fprintf(stderr, "[modhost]   CvGlobals instance = %p\n", globals);

                /* CvGlobals::setDLLIFace(CvDLLUtilityIFaceBase*) — __thiscall. */
                typedef void (__thiscall *SetDLLIFaceFn)(void* /*this*/,
                                                        CvDLLUtilityIFaceBase*);
                SetDLLIFaceFn setDLLIFace = (SetDLLIFaceFn)cv4::proc(
                    h, "?setDLLIFace@CvGlobals@@QAEXPAVCvDLLUtilityIFaceBase@@@Z");
                if (!setDLLIFace) {
                    fprintf(stderr, "[modhost]   setDLLIFace not found\n");
                    post_host_status(c, CV4_HOST_PHASE_ERROR,
                                     "Incompatible mod DLL: CvGlobals::setDLLIFace missing");
                    rc = -1;
                } else {
                    fprintf(stderr, "[modhost]   calling setDLLIFace(utility)\n");
                    setDLLIFace(globals, &utility);
                    fprintf(stderr, "[modhost]   setDLLIFace returned\n");

                    /* ── Boot blueprint steps 1-5, per project_retail_boot_blueprint ── */
                    typedef void* (*GetSingleton)(void);
                    typedef void  (__thiscall *VoidThiscall)(void*);
                    typedef bool  (__thiscall *BoolThiscall)(void*);

                    /* Why the ladder stopped; empty = it completed. Shown to the
                     * player at boot_done, and blocks starting a game on a
                     * half-loaded DLL. Must be initialised before the first
                     * `goto boot_done`. */
                    char bootErr[160];
                    bootErr[0] = 0;
                    bool stepOk = false;   /* result of the last STEP_BOOL */
                    #define BOOT_FAIL(...)                                                  \
                        do { _snprintf(bootErr, sizeof bootErr, __VA_ARGS__);               \
                             bootErr[sizeof bootErr - 1] = 0;                               \
                             goto boot_done; } while (0)

                    #define STEP_VOID(label, fn_ptr, this_ptr)                              \
                        do {                                                                \
                            fprintf(stderr, "[modhost]   step: %s\n", label);               \
                            __try { fn_ptr(this_ptr);                                       \
                                    fprintf(stderr, "[modhost]     %s OK\n", label);        \
                            } __except (EXCEPTION_EXECUTE_HANDLER) {                        \
                                unsigned long _x = GetExceptionCode();                      \
                                fprintf(stderr, "[modhost]     %s RAISED 0x%08lx\n",        \
                                        label, _x);                                         \
                                BOOT_FAIL("%s crashed (0x%08lx)", label, _x);               \
                            }                                                               \
                        } while (0)
                    #define STEP_BOOL(label, fn_ptr, this_ptr)                              \
                        do {                                                                \
                            fprintf(stderr, "[modhost]   step: %s\n", label);               \
                            stepOk = false;                                                 \
                            __try { stepOk = fn_ptr(this_ptr);                              \
                                    fprintf(stderr, "[modhost]     %s -> %d\n", label, stepOk);\
                            } __except (EXCEPTION_EXECUTE_HANDLER) {                        \
                                unsigned long _x = GetExceptionCode();                      \
                                fprintf(stderr, "[modhost]     %s RAISED 0x%08lx\n",        \
                                        label, _x);                                         \
                                BOOT_FAIL("%s crashed (0x%08lx)", label, _x);               \
                            }                                                               \
                        } while (0)

                    /* Step 1: CvArtFileMgr::GetInstance() then ::Init() */
                    GetSingleton getArtMgr = (GetSingleton)cv4::proc(
                        h, "?GetInstance@CvArtFileMgr@@SAAAV1@XZ");
                    VoidThiscall artInit  = (VoidThiscall)cv4::proc(
                        h, "?Init@CvArtFileMgr@@QAEXXZ");
                    void* artMgr = getArtMgr ? getArtMgr() : NULL;
                    fprintf(stderr, "[modhost]   CvArtFileMgr instance = %p\n", artMgr);
                    if (artInit && artMgr) {
                        STEP_VOID("CvArtFileMgr::Init", artInit, artMgr);
                    }

                    /* Step 2: new CvXMLLoadUtility(...). Class has no virtual
                     * methods (per SDK header inspection) but mods or hidden
                     * members may make actual size much larger than the
                     * ~20 bytes of visible members. Crash at end of
                     * SetGlobalClassInfo iteration suggests buffer overrun.
                     * 4 KB is safely beyond anything reasonable. */
                    VoidThiscall xmlCtor = (VoidThiscall)cv4::proc(
                        h, "??0CvXMLLoadUtility@@QAE@XZ");
                    void* xmlUtil = malloc(4096);
                    memset(xmlUtil, 0, 4096);
                    if (xmlCtor) {
                        STEP_VOID("CvXMLLoadUtility::ctor", xmlCtor, xmlUtil);
                    }

                    /* Step 3: LoadPlayerOptions */
                    BoolThiscall loadPlayerOpts = (BoolThiscall)cv4::proc(
                        h, "?LoadPlayerOptions@CvXMLLoadUtility@@QAE_NXZ");
                    if (loadPlayerOpts) STEP_BOOL("LoadPlayerOptions", loadPlayerOpts, xmlUtil);

                    /* Step 4: LoadGraphicOptions */
                    BoolThiscall loadGfxOpts = (BoolThiscall)cv4::proc(
                        h, "?LoadGraphicOptions@CvXMLLoadUtility@@QAE_NXZ");
                    if (loadGfxOpts) STEP_BOOL("LoadGraphicOptions", loadGfxOpts, xmlUtil);

                    /* Step 5: CvGlobals::init */
                    VoidThiscall initGlobals = (VoidThiscall)cv4::proc(
                        h, "?init@CvGlobals@@QAEXXZ");
                    if (initGlobals) STEP_VOID("CvGlobals::init", initGlobals, globals);

                    /* ── FAStar finders ──
                     * CvGlobals keeps seven FAStar* members (path, interface
                     * path, step, route, border, area, plot group), all NULL
                     * from its constructor, plus a DllExport setter for each.
                     * That asymmetry is the tell: the retail EXE OWNS these
                     * objects and hands them to the DLL. Nothing in the DLL
                     * ever creates them.
                     *
                     * Skip this and every finder stays NULL. CvMap::setup then
                     * calls Initialize(&GC.getAreaFinder(), ...) on a NULL
                     * pointer and CvMap::calculateAreas calls GeneratePath on
                     * it -- both no-ops. No crash, no error: the area flood
                     * fill simply never runs, so every plot stays its own
                     * 1-tile area (4368 of them on an 84x52 map) and all
                     * continent topology is silently wrong. Must happen before
                     * CvMap::init, which is what calls setup(). */
                    {
                        typedef void (__thiscall *SetFinderFn)(void*, void*);
                        static const char* kFinderSetters[] = {
                            "?setPathFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setInterfacePathFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setStepFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setRouteFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setBorderFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setAreaFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                            "?setPlotGroupFinder@CvGlobals@@QAEXPAVFAStar@@@Z",
                        };
                        int nSet = 0;
                        for (int f = 0; f < 7; ++f) {
                            SetFinderFn setf = (SetFinderFn)cv4::proc(h, kFinderSetters[f]);
                            if (!setf) {
                                fprintf(stderr, "[modhost]   FAStar: missing %s\n",
                                        kFinderSetters[f]);
                                continue;
                            }
                            /* Storage only; CvMap::setup() calls Initialize on
                             * each with its own callbacks. */
                            setf(globals, fa_star->create());
                            ++nSet;
                        }
                        fprintf(stderr, "[modhost]   FAStar finders handed to CvGlobals: %d/7\n",
                                nSet);
                    }

                    /* steps 6 (scope) + 7 (DLLPublishToPython).
                     * Step 6 is already done above (pre-LoadLibrary). We
                     * re-assert the scope right before publish in case any
                     * boost.python static-init mutated it. */
                    {
                        void** p_scope = (void**)cv4::proc(hBpEarly,
                            "?current_scope@detail@python@boost@@3PAU_object@@A");
                        typedef void* (__cdecl *AddModuleFn)(const char*);
                        AddModuleFn pyAddModule = (AddModuleFn)cv4::proc(
                            hPyEarly, "PyImport_AddModule");
                        if (p_scope && pyAddModule) {
                            *p_scope = pyAddModule("CvPythonExtensions");
                            fprintf(stderr, "[modhost]   step: scope re-asserted (%p)\n", *p_scope);
                        }
                    }
                    /* Step 7: DLLPublishToPython — cdecl free function */
                    {
                        typedef void (__cdecl *PublishFn)(void);
                        PublishFn publish = (PublishFn)cv4::proc(
                            h, "?DLLPublishToPython@@YAXXZ");
                        if (!publish) {
                            fprintf(stderr, "[modhost]   DLLPublishToPython missing\n");
                            BOOT_FAIL("DLLPublishToPython missing from the mod DLL");
                        }
                        fprintf(stderr, "[modhost]   step: DLLPublishToPython\n");
                        __try { publish();
                                fprintf(stderr, "[modhost]     DLLPublishToPython OK\n"); }
                        __except (EXCEPTION_EXECUTE_HANDLER) {
                            unsigned long _x = GetExceptionCode();
                            fprintf(stderr, "[modhost]     DLLPublishToPython RAISED 0x%08lx\n", _x);
                            BOOT_FAIL("DLLPublishToPython crashed (0x%08lx)", _x);
                        }
                    }

                    /* ── heavy XML loads (steps 8-14) ── */
                    if (cv4progdir::ownReader()) cv4bridge::initEnv(home_dir(), mod_root, bts_root, base_root, true);
                    #define BOOT_BOOL(label, mangled)                                       \
                        do {                                                                \
                            BoolThiscall fn = (BoolThiscall)cv4::proc(h, mangled);     \
                            if (!fn) { fprintf(stderr, "[modhost]   %s: missing export\n", label); \
                                       BOOT_FAIL("%s missing from the mod DLL", label); }   \
                            STEP_BOOL(label, fn, xmlUtil);                                  \
                            if (!stepOk) BOOT_FAIL("%s failed to load the mod's XML", label);\
                        } while (0)
                    #define BOOT_VOID(label, mangled, this_ptr)                             \
                        do {                                                                \
                            VoidThiscall fn = (VoidThiscall)cv4::proc(h, mangled);     \
                            if (!fn) { fprintf(stderr, "[modhost]   %s: missing export\n", label); \
                                       BOOT_FAIL("%s missing from the mod DLL", label); }   \
                            STEP_VOID(label, fn, this_ptr);                                 \
                        } while (0)

                    BOOT_BOOL("SetGlobalDefines",     "?SetGlobalDefines@CvXMLLoadUtility@@QAE_NXZ");
                    BOOT_BOOL("LoadGlobalText",       "?LoadGlobalText@CvXMLLoadUtility@@QAE_NXZ");
                    BOOT_BOOL("SetGlobalTypes",       "?SetGlobalTypes@CvXMLLoadUtility@@QAE_NXZ");
                    BOOT_BOOL("SetGlobalArtDefines",  "?SetGlobalArtDefines@CvXMLLoadUtility@@QAE_NXZ");
                    BOOT_VOID("buildArtFileInfoMaps", "?buildArtFileInfoMaps@CvArtFileMgr@@QAEXXZ", artMgr);
                    BOOT_BOOL("LoadBasicInfos",       "?LoadBasicInfos@CvXMLLoadUtility@@QAE_NXZ");
                    /* ── Landscape infos — the map-size fix ──
                     * CvMap::reset sizes the map as
                     *     grid = WorldInfo.getGridWidth/Height()
                     *     if (GC.getNumLandscapeInfos() > 0)
                     *         grid *= LandscapeInfo.getPlotsPerCellX/Y()
                     * and CIV4TerrainSettings.xml sets PlotsPerCell = 4. That
                     * vector is filled ONLY by CvXMLLoadUtility::
                     * ResetLandscapeInfo(), a DllExport the retail EXE calls
                     * during boot and this ladder never did — so the
                     * multiplier was skipped and every map came out at raw
                     * grid-cell size: WORLDSIZE_STANDARD generated 21x13
                     * plots instead of 84x52.
                     *
                     * Ordered BEFORE LoadPreMenuGlobals on purpose. That step
                     * reliably AVs at the end of its work, and BOOT_BOOL's
                     * handler jumps to boot_done — which silently skipped this
                     * call when it sat after it. It only needs CreateFXml and
                     * the XML iface, both live since SetGlobalDefines, so
                     * nothing is lost by running it earlier.
                     *
                     * Hand-rolled SEH rather than BOOT_VOID for the mirror
                     * reason: BOOT_VOID would goto boot_done on a fault here
                     * and cost us LoadPreMenuGlobals, which mostly succeeds.
                     * A missing landscape multiplier is a bad map; a missing
                     * LoadPreMenuGlobals is no game at all. */
                    {
                        typedef int  (__thiscall *IntThiscall)(void*);
                        typedef void (__thiscall *SetIntThiscall)(void*, int);
                        VoidThiscall resetLandscape = (VoidThiscall)cv4::proc(
                            h, "?ResetLandscapeInfo@CvXMLLoadUtility@@QAEXXZ");
                        IntThiscall numLandscapes = (IntThiscall)cv4::proc(
                            h, "?getNumLandscapeInfos@CvGlobals@@QAEHXZ");
                        SetIntThiscall setLandscape = (SetIntThiscall)cv4::proc(
                            h, "?setActiveLandscapeID@CvGlobals@@QAEXH@Z");
                        if (!resetLandscape) {
                            fprintf(stderr, "[modhost]   ResetLandscapeInfo: missing export "
                                            "— maps will be at grid-cell size\n");
                        } else {
                            fprintf(stderr, "[modhost]   step: ResetLandscapeInfo\n");
                            __try {
                                resetLandscape(xmlUtil);
                                fprintf(stderr, "[modhost]     ResetLandscapeInfo OK\n");
                            } __except (EXCEPTION_EXECUTE_HANDLER) {
                                fprintf(stderr, "[modhost]     ResetLandscapeInfo RAISED "
                                                "0x%08lx (continuing)\n", GetExceptionCode());
                            }
                        }
                        int nLandscape = numLandscapes ? numLandscapes(globals) : -1;
                        /* m_iActiveLandscapeID is absent from CvGlobals' ctor
                         * init list — it is only zero because the singleton
                         * has static storage. Set it explicitly. */
                        if (setLandscape && nLandscape > 0) setLandscape(globals, 0);
                        /* Read the real plots-per-cell so the setup screen can
                         * show honest map sizes. CvLandscapeInfo is not exposed
                         * through CyGlobalContext, so this is the only route to
                         * it, and it beats hardcoding 4 in the UI. */
                        {
                            typedef void* (__thiscall *GetLandscapeFn)(void*, int);
                            typedef int   (__thiscall *LIGetIntFn)(void*);
                            GetLandscapeFn getLandscape = (GetLandscapeFn)cv4::proc(
                                h, "?getLandscapeInfo@CvGlobals@@QAEAAVCvLandscapeInfo@@H@Z");
                            LIGetIntFn ppcx = (LIGetIntFn)cv4::proc(
                                h, "?getPlotsPerCellX@CvLandscapeInfo@@QBEHXZ");
                            LIGetIntFn ppcy = (LIGetIntFn)cv4::proc(
                                h, "?getPlotsPerCellY@CvLandscapeInfo@@QBEHXZ");
                            if (getLandscape && ppcx && ppcy && nLandscape > 0) {
                                void* li = getLandscape(globals, 0);
                                if (li) {
                                    cv4bridge::plotsPerCellX() = ppcx(li);
                                    cv4bridge::plotsPerCellY() = ppcy(li);
                                    fprintf(stderr, "[modhost]   plots per cell = %dx%d\n",
                                            cv4bridge::plotsPerCellX(),
                                            cv4bridge::plotsPerCellY());
                                }
                            }
                        }
                        fprintf(stderr, "[modhost]   landscape infos = %d "
                                        "(0 leaves maps at grid-cell size)\n",
                                nLandscape);
                    }

                    /* Not BOOT_BOOL: this step has been seen to fault at the very
                     * end of its work with everything already loaded and the
                     * game still playable, so a fault here is only a warning.
                     * An orderly `false` still means the XML didn't load. */
                    {
                        BoolThiscall preMenu = (BoolThiscall)cv4::proc(
                            h, "?LoadPreMenuGlobals@CvXMLLoadUtility@@QAE_NXZ");
                        if (!preMenu) BOOT_FAIL("LoadPreMenuGlobals missing from the mod DLL");
                        fprintf(stderr, "[modhost]   step: LoadPreMenuGlobals\n");
                        stepOk = true;
                        __try {
                            stepOk = preMenu(xmlUtil);
                            fprintf(stderr, "[modhost]     LoadPreMenuGlobals -> %d\n", stepOk);
                        } __except (EXCEPTION_EXECUTE_HANDLER) {
                            fprintf(stderr, "[modhost]     LoadPreMenuGlobals RAISED 0x%08lx "
                                            "(continuing)\n", GetExceptionCode());
                        }
                        if (!stepOk) BOOT_FAIL("LoadPreMenuGlobals failed to load the mod's XML");
                    }
                    /* Names in the defines (STANDARD_HANDICAP, LAND_TERRAIN,
                     * CAPITAL_BUILDINGCLASS ...) become numbers. Once only: the
                     * names are gone afterwards. */
                    if (BoolThiscall names = (BoolThiscall)cv4::proc(
                            h, "?SetPostGlobalsGlobalDefines@CvXMLLoadUtility@@QAE_NXZ")) {
                        __try { fprintf(stderr, "[modhost]   SetPostGlobalsGlobalDefines -> %d\n", (int)names(xmlUtil)); }
                        __except (EXCEPTION_EXECUTE_HANDLER) {
                            fprintf(stderr, "[modhost]   SetPostGlobalsGlobalDefines RAISED 0x%08lx\n", GetExceptionCode());
                        }
                    } else fprintf(stderr, "[modhost]   SetPostGlobalsGlobalDefines missing\n");

                    boot_done: ;
                    fprintf(stderr, "[modhost]   boot ladder done\n");
                    if (bootErr[0]) fprintf(stderr, "[modhost] BOOT FAILED: %s\n", bootErr);
                    else            fprintf(stderr, "[modhost] PASS\n");

                    /* ── idle loop ──
                     * Don't exit after boot. Poll the engine's control-plane
                     * iface for menu actions. On "start_game" / "single_player"
                     * etc. kick off the post-menu DLL sequence (CvInitCore::init
                     * → per-slot config → CvGame::init → setInitialItems →
                     * CvGame::update tick). On "exit" tear down cleanly. */
                    if (bootErr[0]) {
                        /* Stay in the idle loop so "Exit" still works, but don't
                         * claim to be ready or enumerate half-loaded XML. */
                        post_host_status(c, CV4_HOST_PHASE_ERROR, bootErr);
                    } else {
                        /* Pre-menu globals ready; idle awaiting a menu action. */
                        if (cv4progdir::ownReader()) assign_font_ids(h);
                        post_host_status(c, CV4_HOST_PHASE_PREMENU, "Ready");

                        /* Game-setup plane. The environment must be up
                         * before anything imports a map script, and the
                         * enumeration needs the DLL's XML already loaded --
                         * which it now is, so PREMENU is the moment for
                         * both. Failure here is not fatal: the engine falls
                         * back to a default configuration and the DLL to its
                         * own C++ map generator. */
                        {
                            char hostDir[MAX_PATH] = {0};
                            GetModuleFileNameA(NULL, hostDir, sizeof hostDir);
                            char* slash = strrchr(hostDir, '\\');
                            if (slash) *slash = 0;
                            cv4bridge::dllPath() = dll_path;
                            if (cv4bridge::initEnv(hostDir, mod_root, bts_root, base_root)) {
                                python.bindDefaultImplFlag();
                                cv4live::installPython(&iface);     /* the scripts below import it */
                                cv4bridge::postSetupData(c);
                            }
                        }
                        fprintf(stderr, "[modhost] entering idle loop; click a button in the engine window\n");
                    }
                    int loop_rc = 0;
                    bool startFailed = false;     /* this DLL can't start another game */
                    bool menuUi = false;          /* the interface script runs over the menu */
                    int  menuSize[2] = { 0, 0 };
                    DWORD menuDrawn = 0;
                    for (;;) {
                        /* A "startgame" reply carries one key=value pair
                         * per game option, victory condition and player
                         * slot; AoE alone has ~40 options, so 256 bytes
                         * silently truncated the configuration. */
                        uint8_t resp[4096];
                        int n = cv4_ipc_call(c, CV4_IFACE_CONTROL,
                                             CV4_CTRL_METHOD_POLL_MENU_ACTION,
                                             NULL, 0, resp, sizeof resp, NULL);
                        if (n < 0) {
                            fprintf(stderr, "[modhost] poll failed (engine gone?), exiting idle\n");
                            break;
                        }
                        const char* act = (const char*)resp;
                        /* Chosen in the main menu's list of saves. */
                        static char chosen[MAX_PATH];
                        if (strncmp(act, "loadgame ", 9) == 0) {
                            lstrcpynA(chosen, act + 9, sizeof chosen);
                            if (startFailed) {
                                cv4saves::restart().load = chosen; cv4saves::restart().want = true;
                                break;
                            }
                            load_savefile = chosen;
                            strcpy((char*)resp, "startgame");
                        } else if (startFailed && strncmp(act, "startgame", 9) == 0) {
                            cv4saves::restart().action = act; cv4saves::restart().want = true;
                            break;
                        }
                        if (autostart) {
                            fprintf(stderr, "[modhost] --autostart: %s\n", autostart);
                            lstrcpynA((char*)resp, autostart, (int)sizeof resp);
                            act = (const char*)resp;
                            autostart = NULL;
                        }
                        if (act && act[0]) {
                            fprintf(stderr, "[modhost] menu action: '%s'\n", act);
                            if (strcmp(act, "exit") == 0) {
                                loop_rc = 0;
                                break;
                            }
                            /* The setup screen asks for one script's
                             * details when the player selects it -- exactly
                             * when retail reads a script's user-defined map
                             * options. Doing it up front would mean
                             * importing every script in the list. */
                            if (strncmp(act, "mod ", 4) == 0) {
                                otherMod = act + 4;
                                break;
                            }
                            if (strncmp(act, "screen ", 7) == 0) {
                                __try { open_menu_screen(h, globals, act + 7, iface, menuUi); }
                                __except (EXCEPTION_EXECUTE_HANDLER) {
                                    fprintf(stderr, "[menu] screen RAISED 0x%08lx\n", GetExceptionCode());
                                }
                                post_hud_snapshot(c);
                                continue;
                            }
                            if (menuUi && (strncmp(act, "hud\t", 4) == 0 || strncmp(act, "screen\t", 7) == 0
                                           || strncmp(act, "ui\t", 3) == 0)) {
                                python.enableRules();         /* the DLL opens the mod's pages */
                                exec_ui_action(act, c, iface, utility, menuSize);
                                python.enableRules(false);
                                run_python("cv4_hud_live.menu_refresh()\n");
                                post_hud_snapshot(c);
                                continue;
                            }
                            if (strncmp(act, "mapinfo ", 8) == 0) {
                                map_script_ready(act + 8, h, globals, iface, menuUi);
                                cv4bridge::postMapScriptInfo(c, act + 8);
                                continue;
                            }

                            /* Configuration chosen in the setup screen. Parse
                             * it before falling through into the start
                             * sequence, which reads cv4setup::current(). */
                            if (strncmp(act, "startgame", 9) == 0) {
                                const char* payload = act + 9;
                                while (*payload == ' ' || *payload == '\t') ++payload;
                                std::string warn;
                                /* CV4_SETUP_IGNORE=1 discards the chosen
                                 * configuration and leaves every field unset, so
                                 * the start path falls back to the constants it
                                 * used before the setup screen existed. A/B
                                 * switch for telling "the setup screen broke it"
                                 * apart from "it was already broken" without
                                 * rebuilding.
                                 */
                                const char* ignoreSetup = getenv("CV4_SETUP_IGNORE");
                                if (ignoreSetup && ignoreSetup[0] && ignoreSetup[0] != '0') {
                                    cv4setup::current().reset();
                                    fprintf(stderr, "[start] CV4_SETUP_IGNORE=1: using pre-setup-screen defaults\n");
                                } else
                                cv4setup::parseStartGame(payload, &cv4setup::current(), &warn);
                                if (!cv4setup::current().scenario.empty() && !load_savefile) {
                                    const std::string err = cv4scenario::prepare();
                                    if (!err.empty()) {
                                        fprintf(stderr, "[start] scenario: %s\n", err.c_str());
                                        post_host_status(c, CV4_HOST_PHASE_ERROR, ("The scenario can't be played: " + err).c_str());
                                        continue;
                                    }
                                }
                                fprintf(stderr, "[start] setup: %s\n",
                                        cv4setup::describe(cv4setup::current()).c_str());
                                if (!warn.empty())
                                    fprintf(stderr, "[start] setup warnings: %s\n",
                                            warn.c_str());
                            }

                            if (strncmp(act, "startgame", 9)   == 0 ||
                                strcmp(act, "single_player") == 0 ||
                                strcmp(act, "custom_game")   == 0 ||
                                strcmp(act, "hot_seat")      == 0)
                            {
                                if (bootErr[0]) {
                                    /* Boot never finished: starting would run on
                                     * half-loaded data. Repeat the reason. */
                                    post_host_status(c, CV4_HOST_PHASE_ERROR, bootErr);
                                    continue;
                                }
                                post_host_status(c, CV4_HOST_PHASE_STARTING, "Starting game...");

                                /* State read at or after the game_done /
                                 * post_game_setup labels. Initialised HERE, ahead
                                 * of every goto: clang accepts a goto that jumps
                                 * over an initialiser (-Wmicrosoft-goto, silenced
                                 * by -Wno-everything) and leaves garbage. */
                                char startErr[160];
                                startErr[0] = 0;
                                bool live_exit  = false;  /* set by the live game loop */
                                int activeSlots = 0;      /* 0 on the save-load path */
                                #define START_FAIL(...)                                             \
                                    do { _snprintf(startErr, sizeof startErr, __VA_ARGS__);         \
                                         startErr[sizeof startErr - 1] = 0;                         \
                                         goto game_done; } while (0)
                                /* ── Path A game-start sequence ──
                                 * Rounds 3-7.
                                 * Drives CvInitCore::init x3, applies STANDARD_X
                                 * enum trap fix, configures 9 active slots,
                                 * LoadPostMenuGlobals, CvGame::init,
                                 * CvTeam/CvPlayer::init per slot, setInitialItems,
                                 * then enters 4Hz update loop. */
                                #define STEPCALL(label, expr)                                       \
                                    do {                                                            \
                                        g_fault_where[0] = 0;                                       \
                                __try { (expr); fprintf(stderr, "[start] %s OK\n", label); }\
                                        __except (EXCEPTION_EXECUTE_HANDLER) {                      \
                                            unsigned long _x = GetExceptionCode();                  \
                                            fprintf(stderr, "[start] %s RAISED 0x%08lx\n", label, _x);\
                                            START_FAIL("%s crashed (0x%08lx at %s). Please send cv4_modhost.log", label, _x, g_fault_where); \
                                        }                                                           \
                                    } while (0)

                                /* Lookups. */
                                typedef void* (__thiscall *GetInitCoreFn)(void*);
                                typedef void (__thiscall *InitGameModeFn)(void*, int);
                                typedef void (__thiscall *SlotSetFn)(void*, int slot, int val);
                                typedef void (__thiscall *EnumSetFn)(void*, int val);
                                typedef void (__thiscall *ResetFn)(void*, int eID, int bConstructorCall);
                                typedef void (__thiscall *VoidFn)(void*);
                                typedef bool (__thiscall *BoolFn)(void*);
                                typedef void* (__cdecl *GetPlayerAIFn)(int);

                                #define GET(label, type, mangled)                                   \
                                    type label = (type)cv4::proc(h, mangled);                  \
                                    if (!label) {                                                   \
                                        fprintf(stderr, "[start] missing export %s\n", mangled);    \
                                        START_FAIL("Incompatible mod DLL: missing %s", mangled);    \
                                    }

                                GET(getInitCore,   GetInitCoreFn,  "?getInitCore@CvGlobals@@QAEAAVCvInitCore@@XZ")
                                GET(icInit,        InitGameModeFn, "?init@CvInitCore@@QAEXW4GameMode@@@Z")
                                GET(icSetActive,   EnumSetFn,      "?setActivePlayer@CvInitCore@@QAEXW4PlayerTypes@@@Z")
                                GET(icSetWorldSz,  EnumSetFn,      "?setWorldSize@CvInitCore@@QAEXW4WorldSizeTypes@@@Z")
                                GET(icSetClimate,  EnumSetFn,      "?setClimate@CvInitCore@@QAEXW4ClimateTypes@@@Z")
                                GET(icSetSeaLvl,   EnumSetFn,      "?setSeaLevel@CvInitCore@@QAEXW4SeaLevelTypes@@@Z")
                                GET(icSetEra,      EnumSetFn,      "?setEra@CvInitCore@@QAEXW4EraTypes@@@Z")
                                GET(icSetGameSpd,  EnumSetFn,      "?setGameSpeed@CvInitCore@@QAEXW4GameSpeedTypes@@@Z")
                                GET(icSetTurnTmr,  EnumSetFn,      "?setTurnTimer@CvInitCore@@QAEXW4TurnTimerTypes@@@Z")
                                GET(icSetCalendar, EnumSetFn,      "?setCalendar@CvInitCore@@QAEXW4CalendarTypes@@@Z")
                                GET(icSetSlotSt,   SlotSetFn,      "?setSlotStatus@CvInitCore@@QAEXW4PlayerTypes@@W4SlotStatus@@@Z")
                                GET(icSetSlotCl,   SlotSetFn,      "?setSlotClaim@CvInitCore@@QAEXW4PlayerTypes@@W4SlotClaim@@@Z")
                                GET(icSetHandicap, SlotSetFn,      "?setHandicap@CvInitCore@@QAEXW4PlayerTypes@@W4HandicapTypes@@@Z")
                                GET(icSetCiv,      SlotSetFn,      "?setCiv@CvInitCore@@QAEXW4PlayerTypes@@W4CivilizationTypes@@@Z")
                                GET(icSetLeader,   SlotSetFn,      "?setLeader@CvInitCore@@QAEXW4PlayerTypes@@W4LeaderHeadTypes@@@Z")
                                GET(icSetColor,    SlotSetFn,      "?setColor@CvInitCore@@QAEXW4PlayerTypes@@W4PlayerColorTypes@@@Z")
                                GET(loadPostMenu,  BoolThiscall,   "?LoadPostMenuGlobals@CvXMLLoadUtility@@QAE_NXZ")
                                GET(getGame,       GetInitCoreFn,  "?getGame@CvGlobals@@QAEAAVCvGameAI@@XZ")
                                GET(cvgInit,       EnumSetFn,      "?init@CvGame@@QAEXW4HandicapTypes@@@Z")
                                GET(cvgSetItems,   VoidFn,         "?setInitialItems@CvGame@@QAEXXZ")
                                GET(cvgUpdate,     VoidFn,         "?update@CvGame@@QAEXXZ")
                                GET(getPlayerAI,   GetPlayerAIFn,  "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z")
                                GET(getTeamAI,     GetPlayerAIFn,  "?getTeamNonInl@CvTeamAI@@SAAAV1@W4TeamTypes@@@Z")
                                GET(playerInit,    EnumSetFn,      "?init@CvPlayer@@QAEXW4PlayerTypes@@@Z")
                                GET(teamInit,      EnumSetFn,      "?init@CvTeam@@QAEXW4TeamTypes@@@Z")
                                GET(playerReset,   ResetFn,        "?reset@CvPlayer@@QAEXW4PlayerTypes@@_N@Z")
                                GET(getMapFn,      GetInitCoreFn,  "?getMap@CvGlobals@@QAEAAVCvMap@@XZ")
                                GET(mapInit,       EnumSetFn,      "?init@CvMap@@QAEXPAUCvMapInitData@@@Z")
                                GET(gameRegen,     VoidFn,         "?regenerateMap@CvGame@@QAEXXZ")

                                void* ic = getInitCore(globals);
                                fprintf(stderr, "[start] CvInitCore = %p\n", ic);

                                /* Hoisted because both code paths (new-game + save-load)
                                 * end at `post_game_setup:` and the snapshot/tick code
                                 * below references them. C++ doesn't allow `goto` to
                                 * jump over `void*` initializers cleanly. */
                                void* game = NULL;
                                void* pMap = NULL;

                                read_slots(h, globals);
                                /* Game-start branch: when --load is given we run the
                                 * minimal pre-load sequence (LoadPostMenuGlobals +
                                 * SetGraphicsInitialized) and call cv4_load_savefile;
                                 * the DLL's CvGame::read / CvMap::read / CvTeam::read /
                                 * CvPlayer::read populate ALL game state — none of the
                                 * new-game InitCore/CvGame init paths run.
                                 *
                                 * This mirrors the order in the original's save
                                 * loader. Doing new-game init first poisons the InitCore
                                 * state that the save's resetGame/resetPlayers will then
                                 * copy from, causing AVs deep in resetPlayer for slots
                                 * beyond the active-slot count. */
                                if (load_savefile) {
                                    /* Trigger cleanTGA() — strips the 38 bogus religion/
                                     * corp entries that AddTGABogus padded into the vectors
                                     * for GAMEFONT TGA-index alignment. cleanTGA fires from
                                     * CvInitCore::init → reset → cleanTGA; retail's normal
                                     * boot path runs this, but our save-load shortcut
                                     * bypassed it, leaving getNumReligionInfos()=46 instead
                                     * of 8. That made CvGame::read consume 38×8=304 too many
                                     * bytes from the save stream → garbage iSize → AV.
                                     * NO_GAMEMODE (=-1) skips setDefaults but still runs
                                     * cleanTGA. Before the last definitions are read, as for a
                                     * new game: Caveman2Cosmos then adds up its checksum, and with
                                     * the bogus entries in it takes each save for one of another version. */
                                    fprintf(stderr, "[start] CvInitCore::init(NO_GAMEMODE) → cleanTGA\n");
                                    icInit(ic, -1);
                                    STEPCALL("LoadPostMenuGlobals", loadPostMenu(xmlUtil));

                                    graphics_ready(h, globals);

                                    /* Such a mod's DLL starts the mod's scripts while it reads
                                     * the map: they must be up by then, as after the main menu. */
                                    if (cv4progdir::ownReader()) menu_scripts(h, globals, iface, menuUi);

                                    fprintf(stderr, "[start] loading save: %s\n",
                                            load_savefile);
                                    resolve_type_defines(h, globals, true);
                                    int loaded = cv4::cv4_load_savefile(h, globals,
                                                                        load_savefile);
                                    fprintf(stderr, "[start] cv4_load_savefile rc=%d\n", loaded);
                                    if (loaded != 1)
                                        START_FAIL("Could not load the save (see cv4_modhost.log)");
                                    goto post_game_setup;
                                }

                                /* ── New-game configuration ──
                                 * Everything below comes from the engine's
                                 * setup screen via cv4setup::current(), which
                                 * a "startgame k=v..." poll reply filled in.
                                 * The rule throughout: a value the player did
                                 * NOT choose (kUnset) means "don't call the
                                 * setter" — the DLL then keeps its own default
                                 * from GlobalDefines/XML. Writing a guessed
                                 * constant over those defaults is exactly the
                                 * hardcoding this replaces. */
                                /* Accessed through a macro rather than a local
                                 * reference: the save-load path above does
                                 * `goto post_game_setup`, which jumps forward
                                 * past this point, and jumping across a
                                 * reference initialization is ill-formed. */
                                #define GP cv4setup::current()
                                fill_standards(h, globals);

                                /* Pick a value, preferring the player's choice
                                 * and falling back to the old fixture constant
                                 * so a bare "single_player" click (no setup
                                 * screen) still behaves as it did. */
                                #define GP_OR(field, fallback) \
                                    ((GP.field != cv4setup::kUnset) ? GP.field : (fallback))

                                /* the SDK's resetPlayer / resetGame
                                 * read STANDARD_X defines from FVariableSystem and
                                 * cast to enum. They were loaded as STRINGS from
                                 * GlobalDefines.xml (DefineTextVal), so the cast
                                 * yields garbage and a later index-into-info AVs.
                                 * Pre-set them as INTs via setDefineINT (exported)
                                 * so init() reads valid enum indices from the start.
                                 * This is more robust than the post-init setter
                                 * approach.
                                 * Seeding them with the CHOSEN values also means
                                 * init() starts consistent with what we're about
                                 * to set, rather than being corrected afterwards. */
                                typedef void (__thiscall *SetDefineIntFn)(void*, const char*, int);
                                SetDefineIntFn setDefineINT = (SetDefineIntFn)cv4::proc(
                                    h, "?setDefineINT@CvGlobals@@QAEXPBDH@Z");
                                if (setDefineINT) {
                                    setDefineINT(globals, "STANDARD_WORLDSIZE",  GP_OR(worldsize, pathA::WORLD_STANDARD));
                                    setDefineINT(globals, "STANDARD_CLIMATE",    GP_OR(climate,   pathA::CLIMATE_TEMPERATE));
                                    setDefineINT(globals, "STANDARD_SEALEVEL",   GP_OR(sealevel,  pathA::SEALEVEL_MEDIUM));
                                    setDefineINT(globals, "STANDARD_ERA",        GP_OR(era,       pathA::ERA_ANCIENT));
                                    setDefineINT(globals, "STANDARD_GAMESPEED",  GP_OR(gamespeed, pathA::GAMESPEED_NORMAL));
                                    setDefineINT(globals, "STANDARD_TURNTIMER",  GP_OR(turntimer, pathA::TURNTIMER_MEDIUM));
                                    setDefineINT(globals, "STANDARD_CALENDAR",   GP_OR(calendar,  pathA::CALENDAR_DEFAULT));
                                    setDefineINT(globals, "STANDARD_HANDICAP",   GP_OR(handicap,  pathA::HANDICAP_NOBLE));
                                    fprintf(stderr, "[start] STANDARD_X defines seeded from setup selection\n");
                                }

                                /* CvInitCore::init x3 (retail does this — phases). */
                                STEPCALL("init #1", icInit(ic, pathA::GAMEMODE_SP));
                                STEPCALL("init #2", icInit(ic, pathA::GAMEMODE_SP));
                                STEPCALL("init #3", icInit(ic, pathA::GAMEMODE_SP));

                                /* Optional exports: resolved without GET so a
                                 * mod DLL that predates one of them still
                                 * boots (we just lose that one feature). */
                                typedef void (__thiscall *ICSetBoolFn)(void*, int idx, bool on);
                                typedef void (__thiscall *ICSetIntPairFn)(void*, int, int);
                                typedef void (__thiscall *ICSetWStrFn)(void*, const CvWString&);
                                typedef int  (__thiscall *ICGetIntFn)(void*);
                                typedef unsigned (__thiscall *ICGetUIntFn)(void*);
                                typedef void (__thiscall *ICSetUIntFn)(void*, unsigned);
                                typedef void* (__thiscall *GetWorldInfoFn)(void*, int);
                                typedef int  (__thiscall *WIGetIntFn)(void*);

                                #define OPT(label, type, mangled)                                   \
                                    type label = (type)cv4::proc(h, mangled);                  \
                                    if (!label) fprintf(stderr, "[start] (optional) missing %s\n", mangled)

                                OPT(icSetMapScript, ICSetWStrFn,    "?setMapScriptName@CvInitCore@@QAEXABVCvWString@@@Z");
                                OPT(icSetOption,    ICSetBoolFn,    "?setOption@CvInitCore@@QAEXW4GameOptionTypes@@_N@Z");
                                OPT(icSetVictory,   ICSetBoolFn,    "?setVictory@CvInitCore@@QAEXW4VictoryTypes@@_N@Z");
                                OPT(icSetMapOpt,    ICSetIntPairFn, "?setCustomMapOption@CvInitCore@@QAEXHW4CustomMapOptionTypes@@@Z");
                                OPT(icNumMapOpts,   ICGetIntFn,     "?getNumCustomMapOptions@CvInitCore@@QBEHXZ");
                                OPT(icGetMapSeed,   ICGetUIntFn,    "?getMapRandSeed@CvInitCore@@QBEIXZ");
                                OPT(icSetMapSeed,   ICSetUIntFn,    "?setMapRandSeed@CvInitCore@@QAEXI@Z");
                                OPT(icSetTeam,      SlotSetFn,      "?setTeam@CvInitCore@@QAEXW4PlayerTypes@@W4TeamTypes@@@Z");
                                OPT(gcGetWorldInfo, GetWorldInfoFn, "?getWorldInfo@CvGlobals@@QAEAAVCvWorldInfo@@W4WorldSizeTypes@@@Z");
                                OPT(wiDefPlayers,   WIGetIntFn,     "?getDefaultPlayers@CvWorldInfo@@QBEHXZ");

                                /* Scalars. Each call is skipped when unchosen. */
                                #define IC_SET(label, fn, field, fallback)                          \
                                    do { int _v = GP_OR(field, fallback);                           \
                                         STEPCALL(label, fn(ic, _v)); } while (0)

                                IC_SET("setWorldSize", icSetWorldSz,  worldsize, pathA::WORLD_STANDARD);
                                IC_SET("setClimate",   icSetClimate,  climate,   pathA::CLIMATE_TEMPERATE);
                                IC_SET("setSeaLevel",  icSetSeaLvl,   sealevel,  pathA::SEALEVEL_MEDIUM);
                                IC_SET("setEra",       icSetEra,      era,       pathA::ERA_ANCIENT);
                                IC_SET("setGameSpeed", icSetGameSpd,  gamespeed, pathA::GAMESPEED_NORMAL);
                                IC_SET("setTurnTimer", icSetTurnTmr,  turntimer, pathA::TURNTIMER_MEDIUM);
                                IC_SET("setCalendar",  icSetCalendar, calendar,  pathA::CALENDAR_DEFAULT);

                                STEPCALL("game type", cv4scenario::setGame(h, ic));
                                if (GP.multiplier != cv4setup::kUnset && GP.multiplier > 1)
                                    fprintf(stderr, "[start] world-size multiplier %d requested but "
                                                    "setWorldSizeMultiplier is not exported by this "
                                                    "DLL — ignoring\n", GP.multiplier);

                                /* ── Player slots ──
                                 * How many civs are in the game. The player's
                                 * choice wins; failing that, the world size's
                                 * own <iDefaultPlayers> (what retail offers as
                                 * the default); failing that, the old fixture. */
                                activeSlots = GP.activeSlots();
                                if (activeSlots == cv4setup::kUnset && gcGetWorldInfo && wiDefPlayers) {
                                    int ws = GP_OR(worldsize, pathA::WORLD_STANDARD);
                                    void* wi = gcGetWorldInfo(globals, ws);
                                    if (wi) {
                                        int def = wiDefPlayers(wi);
                                        if (def > 0) {
                                            activeSlots = def;
                                            fprintf(stderr, "[start] player count from world size: %d\n", def);
                                        }
                                    }
                                }
                                if (activeSlots == cv4setup::kUnset) activeSlots = pathA::kDefaultActiveSlots;
                                if (activeSlots < 2) activeSlots = 2;
                                /* Civ slots only — the top three are barbarians. */
                                if (activeSlots > pathA::kMaxCivSlots) activeSlots = pathA::kMaxCivSlots;
                                if (activeSlots > cv4bridge::maxCivs()) activeSlots = cv4bridge::maxCivs();

                                int humanSlot = GP.humanSlot;
                                if (humanSlot < 0 || humanSlot >= activeSlots) humanSlot = 0;

                                for (int s = 0; s < activeSlots; ++s) {
                                    /* A per-slot handicap beats the game-wide
                                     * one — that is how a mixed-difficulty
                                     * game is expressed, and it costs nothing
                                     * to support here. */
                                    int hcap = pathA::HANDICAP_NOBLE;
                                    if (GP.handicap != cv4setup::kUnset) hcap = GP.handicap;
                                    int civ = cv4setup::kUnset, leader = cv4setup::kUnset;
                                    int team = cv4setup::kUnset;
                                    if (s < (int)GP.slots.size()) {
                                        const cv4setup::SlotCfg& sc = GP.slots[(size_t)s];
                                        if (sc.handicap != cv4setup::kUnset) hcap = sc.handicap;
                                        civ    = sc.civ;
                                        leader = sc.leader;
                                        team   = sc.team;
                                    }
                                    icSetHandicap(ic, s, hcap);
                                    /* kUnset is -1, which is precisely Civ4's
                                     * "random civ / random leader", so these
                                     * pass straight through. */
                                    icSetCiv   (ic, s, civ);
                                    icSetLeader(ic, s, leader);
                                    icSetColor (ic, s, -1);
                                    if (team != cv4setup::kUnset && icSetTeam) icSetTeam(ic, s, team);
                                    const bool human = s == humanSlot || (s < (int)GP.slots.size() && GP.slots[(size_t)s].human);
                                    const bool shut  = !human && s < (int)GP.slots.size() && GP.slots[(size_t)s].closed;
                                    if (s < (int)GP.slots.size() && !shut) cv4scenario::setSlot(h, ic, s, GP.slots[(size_t)s]);
                                    icSetSlotCl(ic, s, human ? pathA::SC_ASSIGNED : pathA::SC_UNASSIGNED);
                                    icSetSlotSt(ic, s, human ? pathA::SS_TAKEN : shut ? pathA::SS_CLOSED : pathA::SS_COMPUTER);
                                }
                                for (int s = activeSlots; s < pathA::kMaxCivSlots; ++s) {
                                    icSetSlotCl(ic, s, pathA::SC_UNASSIGNED);
                                    icSetSlotSt(ic, s, pathA::SS_CLOSED);
                                }

                                /* ── Barbarian slots ──
                                 * The retail EXE configures these; the DLL never
                                 * does. AoE has three. Its InitCore setters mirror
                                 * ORC's values to ANIMAL/DEMON only when they equal
                                 * ORC_CIVILIZATION etc., which GlobalDefines.xml
                                 * stores as text, so getDefineINT can't match them
                                 * until they are converted here. All three slots
                                 * are still set explicitly rather than relying on
                                 * that mirroring. */
                                bool haveBarbs = false;
                                {
                                    typedef int (__thiscall *InfoTypeFn)(void*, const char*, bool);
                                    typedef void* (__thiscall *CivInfoFn)(void*, int);
                                    typedef int (__thiscall *CivColorFn)(void*);
                                    InfoTypeFn infoType = (InfoTypeFn)cv4::proc(
                                        h, "?getInfoTypeForString@CvGlobals@@QBEHPBD_N@Z");
                                    CivInfoFn civInfoFn = (CivInfoFn)cv4::proc(
                                        h, "?getCivilizationInfo@CvGlobals@@QAEAAVCvCivilizationInfo@@W4CivilizationTypes@@@Z");
                                    CivColorFn civColorFn = (CivColorFn)cv4::proc(
                                        h, "?getDefaultPlayerColor@CvCivilizationInfo@@QBEHXZ");
                                    struct { int slot; const char *civDef, *civType, *ldrDef, *ldrType;
                                             int civ, leader; } barbs[3] = {
                                        { pathA::kOrcSlot,    "ORC_CIVILIZATION",    "CIVILIZATION_ORC",
                                          "ORC_LEADER",       "LEADER_ORC",    -1, -1 },
                                        { pathA::kOrcSlot + 1, "ANIMAL_CIVILIZATION", "CIVILIZATION_ANIMAL",
                                          "ANIMAL_LEADER",    "LEADER_ANIMAL", -1, -1 },
                                        { pathA::kOrcSlot + 2, "DEMON_CIVILIZATION",  "CIVILIZATION_DEMON",
                                          "DEMON_LEADER",     "LEADER_DEMON",  -1, -1 },
                                    };
                                    const int nBarbs = pathA::kBarbs;
                                    if (nBarbs == 1) {
                                        barbs[0].civDef = "BARBARIAN_CIVILIZATION"; barbs[0].civType = "CIVILIZATION_BARBARIAN";
                                        barbs[0].ldrDef = "BARBARIAN_LEADER";       barbs[0].ldrType = "LEADER_BARBARIAN";
                                    }
                                    bool resolved = infoType && setDefineINT;
                                    for (int b = 0; resolved && b < nBarbs; ++b) {
                                        barbs[b].civ    = infoType(globals, barbs[b].civType, true);
                                        barbs[b].leader = infoType(globals, barbs[b].ldrType, true);
                                        /* Other names (Caveman2Cosmos): its script has made the
                                         * defines numbers already. */
                                        typedef int (__thiscall *GetFn)(void*, const char*);
                                        GetFn getDefine = (GetFn)cv4::proc(h, "?getDefineINT@CvGlobals@@QBEHPBD@Z");
                                        if (nBarbs == 1 && getDefine && (barbs[b].civ < 0 || barbs[b].leader < 0)) {
                                            const int c = getDefine(globals, barbs[b].civDef), l = getDefine(globals, barbs[b].ldrDef);
                                            if (c > 0 && c < 10000 && l > 0 && l < 10000) { barbs[b].civ = c; barbs[b].leader = l; }
                                        }
                                        if (barbs[b].civ < 0 || barbs[b].leader < 0) resolved = false;
                                    }
                                    if (!resolved) {
                                        fprintf(stderr, "[start] WARNING: barbarian civs not found in "
                                                        "this mod — no barbarians this game\n");
                                        for (int b = 0; b < nBarbs; ++b) {
                                            icSetSlotCl(ic, barbs[b].slot, pathA::SC_UNASSIGNED);
                                            icSetSlotSt(ic, barbs[b].slot, pathA::SS_CLOSED);
                                        }
                                    } else {
                                        for (int b = 0; b < nBarbs; ++b) {
                                            setDefineINT(globals, barbs[b].civDef, barbs[b].civ);
                                            setDefineINT(globals, barbs[b].ldrDef, barbs[b].leader);
                                        }
                                        setDefineINT(globals, "BARBARIAN_CIVILIZATION", barbs[0].civ);
                                        setDefineINT(globals, "BARBARIAN_LEADER",       barbs[0].leader);
                                        /* Every civ before any colour: setColor(ORC)
                                         * looks up all three slots' civs, and
                                         * getCivilizationInfo(-1) is a wild pointer. */
                                        for (int b = 0; b < nBarbs; ++b)
                                            icSetCiv(ic, barbs[b].slot, barbs[b].civ);
                                        /* BTS GlobalDefines.xml BARBARIAN_HANDICAP. */
                                        int barbHcap = infoType(globals, "HANDICAP_CHIEFTAIN", true);
                                        if (barbHcap >= 0)
                                            setDefineINT(globals, "BARBARIAN_HANDICAP", barbHcap);
                                        for (int b = 0; b < nBarbs; ++b) {
                                            int s = barbs[b].slot;
                                            icSetLeader(ic, s, barbs[b].leader);
                                            if (icSetTeam) icSetTeam(ic, s, s);
                                            if (barbHcap >= 0) icSetHandicap(ic, s, barbHcap);
                                            void* ci = civInfoFn ? civInfoFn(globals, barbs[b].civ) : NULL;
                                            if (ci && civColorFn) {
                                                /* Cosmetic: never worth losing the game over. */
                                                __try { icSetColor(ic, s, civColorFn(ci)); }
                                                __except (EXCEPTION_EXECUTE_HANDLER) {
                                                    fprintf(stderr, "[start] barbarian slot %d: "
                                                                    "setColor RAISED\n", s);
                                                }
                                            }
                                            icSetSlotCl(ic, s, pathA::SC_UNASSIGNED);
                                            icSetSlotSt(ic, s, pathA::SS_COMPUTER);
                                        }
                                        haveBarbs = true;
                                        fprintf(stderr, "[start] barbarian slots %d..%d: civs %d/%d/%d\n",
                                                pathA::kOrcSlot, pathA::kOrcSlot + nBarbs - 1,
                                                barbs[0].civ, barbs[1].civ, barbs[2].civ);
                                    }
                                }
                                STEPCALL("setActivePlayer", icSetActive(ic, humanSlot));
                                fprintf(stderr, "[start] %d player slots configured (human = %d)\n",
                                        activeSlots, humanSlot);

                                /* ── Game options and victory conditions ──
                                 * Indices come from the SETUP_DATA enumeration,
                                 * so they are already the mod's own, not
                                 * vanilla constants. */
                                if (icSetOption) {
                                    for (size_t i = 0; i < GP.options.size(); ++i)
                                        icSetOption(ic, GP.options[i].first, GP.options[i].second);
                                    if (!GP.options.empty())
                                        fprintf(stderr, "[start] %u game option(s) applied\n",
                                                (unsigned)GP.options.size());
                                }
                                /* What the advanced start may spend: worked out from era, map
                                 * size and speed, or as chosen. A scenario brings its own. */
                                if (GP.scenario.empty()) {
                                    typedef void (__thiscall *ResetFn)(void*);
                                    typedef void (__thiscall *SetFn)(void*, int);
                                    typedef int  (__thiscall *GetFn)(const void*);
                                    ResetFn reset = (ResetFn)cv4::proc(h, "?resetAdvancedStartPoints@CvInitCore@@QAEXXZ");
                                    SetFn set = (SetFn)cv4::proc(h, "?setNumAdvancedStartPoints@CvInitCore@@QAEXH@Z");
                                    GetFn get = (GetFn)cv4::proc(h, "?getNumAdvancedStartPoints@CvInitCore@@QBEHXZ");
                                    if (reset) reset(ic);
                                    if (set && GP.points >= 0) set(ic, GP.points);
                                    if (get) fprintf(stderr, "[start] advanced start points: %d\n", get(ic));
                                }
                                if (icSetVictory) {
                                    for (size_t i = 0; i < GP.victories.size(); ++i)
                                        icSetVictory(ic, GP.victories[i].first, GP.victories[i].second);
                                    if (!GP.victories.empty())
                                        fprintf(stderr, "[start] %u victory condition(s) applied\n",
                                                (unsigned)GP.victories.size());
                                }

                                /* ── Map script ──
                                 * setMapScriptName is not just a store: it
                                 * calls refreshCustomMapOptions(), which asks
                                 * gDLL->pythonMapExists() and then queries the
                                 * script for getNumCustomMapOptions /
                                 * getCustomMapOptionDefault. Both of those only
                                 * answer truthfully now that the Utility facade
                                 * resolves map scripts locally and the Python
                                 * facade really dispatches — which is why this
                                 * has to come after init(), not before. */
                                /* Without a script the DLL makes an all-grass
                                 * world; use the mod's own continents instead. */
                                const std::string* usual = cv4mods::text("game", "map_script");
                                if (GP.script.empty() && usual &&
                                    cv4_util_find_map_script(usual->c_str(), 0, 0))
                                    GP.script = *usual;
                                else if (GP.script.empty() && cv4_util_find_map_script("Continents", 0, 0))
                                    GP.script = "Continents";
                                map_script_ready(GP.script.c_str(), h, globals, iface, menuUi);
                                if (!GP.script.empty() && icSetMapScript) {
                                    std::wstring wide;
                                    for (size_t i = 0; i < GP.script.size(); ++i)
                                        wide += (wchar_t)(unsigned char)GP.script[i];
                                    CvWString scriptName(wide.c_str());
                                    STEPCALL("setMapScriptName", icSetMapScript(ic, scriptName));

                                    int nOpts = icNumMapOpts ? icNumMapOpts(ic) : 0;
                                    fprintf(stderr, "[start] map script '%s': %d custom option(s) "
                                                    "defaulted by the script\n",
                                            GP.script.c_str(), nOpts);
                                    /* Now override the ones the player changed. */
                                    if (icSetMapOpt) {
                                        int applied = 0;
                                        for (size_t i = 0; i < GP.mapOptions.size(); ++i) {
                                            int idx = GP.mapOptions[i].first;
                                            if (idx < 0 || (nOpts > 0 && idx >= nOpts)) {
                                                fprintf(stderr, "[start] map option %d out of range "
                                                                "(script has %d) — skipped\n", idx, nOpts);
                                                continue;
                                            }
                                            icSetMapOpt(ic, idx, GP.mapOptions[i].second);
                                            ++applied;
                                        }
                                        if (applied)
                                            fprintf(stderr, "[start] %d custom map option(s) overridden\n",
                                                    applied);
                                    }
                                } else if (!GP.script.empty()) {
                                    fprintf(stderr, "[start] map script '%s' chosen but "
                                                    "setMapScriptName is unavailable\n",
                                            GP.script.c_str());
                                }

                                /* Seed the fractal generator the Python-side
                                 * CyFractal wraps. CvInitCore::init picks a map
                                 * seed; if it left it at zero we choose one, so
                                 * two runs don't generate the same world. */
                                {
                                    unsigned seed = icGetMapSeed ? icGetMapSeed(ic) : 0u;
                                    if (seed == 0u) {
                                        seed = (unsigned)GetTickCount();
                                        if (icSetMapSeed) icSetMapSeed(ic, seed);
                                    }
                                    cv4shim::seedRandom(seed);
                                }

                                STEPCALL("LoadPostMenuGlobals", loadPostMenu(xmlUtil));

                                /* CvGame::init via CvGlobals::getGame(). */
                                game = getGame(globals);
                                fprintf(stderr, "[start] CvGame = %p\n", game);
                                pick_random_civs(h, globals, ic, activeSlots, true);
                                STEPCALL("CvGame::init", cvgInit(game, GP_OR(handicap, pathA::HANDICAP_NOBLE)));
                                /* Players the DLL has brought to life in there (the animals and
                                 * Neanderthals of Caveman2Cosmos) are ready: not to be touched below. */
                                std::vector<char> ownInit((size_t)pathA::kMaxSlots, 0);
                                {
                                    typedef bool (__thiscall *AliveFn)(void*);
                                    AliveFn alive = (AliveFn)cv4::proc(h, "?isAlive@CvPlayer@@QBE_NXZ");
                                    int n = 0;
                                    for (int s = 0; alive && s < pathA::kMaxSlots; ++s) {
                                        void* p = getPlayerAI(s);
                                        if (p && alive(p)) { ownInit[(size_t)s] = 1; ++n; }
                                    }
                                    if (n) fprintf(stderr, "[start] %d players set up by the DLL itself\n", n);
                                }
                                /* It also closes the barbarians' slot, for the main program to open. */
                                if (haveBarbs)
                                    for (int b = 0; b < pathA::kBarbs; ++b)
                                        icSetSlotSt(ic, pathA::kOrcSlot + b, pathA::SS_COMPUTER);
                                if (!pick_random_civs(h, globals, ic, activeSlots)) START_FAIL("No civilization is left for one of the players");

                                /* team + player init, driven by the host.
                                 *
                                 * All teams first: CvPlayer::init adds itself to its
                                 * team's member count, and CvTeam::init resets that
                                 * count, so interleaving the two loses members when
                                 * players share a team. teamInit(ORC) initialises the
                                 * ANIMAL and DEMON teams itself (CvTeam.cpp). */
                                for (int s = 0; s <= pathA::kOrcSlot; ++s) {
                                    if (ownInit[(size_t)s]) continue;
                                    void* team = getTeamAI(s);
                                    if (!team) continue;
                                    __try { teamInit(team, s); }
                                    __except (EXCEPTION_EXECUTE_HANDLER) {
                                        unsigned long _x = GetExceptionCode();
                                        fprintf(stderr, "[start] CvTeam::init(%d) RAISED 0x%08lx\n", s, _x);
                                        START_FAIL("Team %d failed to initialise (0x%08lx)", s, _x);
                                    }
                                }

                                /* Allocate per-slot arrays for the INACTIVE slots too.
                                 * We only init() the active players, but the DLL's
                                 * end-of-turn sweeps (e.g. CvGame::doVoteSelection →
                                 * CvPlayer::isFullMember → isCivic) iterate ALL
                                 * MAX_PLAYERS slots with no isAlive() guard and deref
                                 * m_paeCivics (CvPlayer+0x478). Uninitialized slots have
                                 * NULL arrays → reproducible AV in CvGame::update's 2nd
                                 * tick (WinDbg-traced; was player slot 9). reset(eID,
                                 * bConstructorCall=false) allocates the arrays exactly as
                                 * init()→reset() does for active players, but WITHOUT
                                 * setAlive — so these stay closed/dead, matching retail
                                 * (which resets every slot during game setup). */
                                for (int s = 0; s < pathA::kMaxSlots; ++s) {
                                    if (s < activeSlots && !(s < (int)GP.slots.size() && GP.slots[(size_t)s].closed)) continue;
                                    if (ownInit[(size_t)s]) continue;
                                    void* player = getPlayerAI(s);
                                    if (!player) continue;
                                    __try { playerReset(player, s, 0); }
                                    __except (EXCEPTION_EXECUTE_HANDLER) {
                                        unsigned long _x = GetExceptionCode();
                                        fprintf(stderr, "[start] CvPlayer::reset(%d) RAISED 0x%08lx\n", s, _x);
                                        START_FAIL("Player slot %d failed to reset (0x%08lx)", s, _x);
                                    }
                                }
                                fprintf(stderr, "[start] CvPlayer::reset OK for slots %d..%d\n",
                                        activeSlots, pathA::kMaxSlots - 1);

                                /* CvPlayer::init sets m_bAlive for TAKEN/COMPUTER
                                 * slots. Runs over every configured civ — not a
                                 * fixed count, which left the extra civs of a Huge
                                 * (14-player) game dead. */
                                for (int s = 0; s < activeSlots; ++s) {
                                    if (s < (int)GP.slots.size() && GP.slots[(size_t)s].closed) continue;
                                    void* player = getPlayerAI(s);
                                    if (!player) START_FAIL("Player slot %d does not exist", s);
                                    __try { playerInit(player, s); }
                                    __except (EXCEPTION_EXECUTE_HANDLER) {
                                        unsigned long _x = GetExceptionCode();
                                        fprintf(stderr, "[start] CvPlayer::init(%d) RAISED 0x%08lx\n", s, _x);
                                        START_FAIL("Player %d failed to initialise (0x%08lx)", s, _x);
                                    }
                                }
                                /* ORC only: its init() initialises ANIMAL and DEMON.
                                 * Calling those directly too would count each one
                                 * twice in its team. */
                                if (haveBarbs) {
                                    void* orc = getPlayerAI(pathA::kOrcSlot);
                                    __try { if (orc) playerInit(orc, pathA::kOrcSlot); }
                                    __except (EXCEPTION_EXECUTE_HANDLER) {
                                        unsigned long _x = GetExceptionCode();
                                        fprintf(stderr, "[start] barbarian init RAISED 0x%08lx\n", _x);
                                        START_FAIL("Barbarians failed to initialise (0x%08lx)", _x);
                                    }
                                }
                                /* Report what actually came alive. */
                                {
                                    typedef bool (__thiscall *IsAliveFn)(void*);
                                    IsAliveFn isAlive = (IsAliveFn)cv4::proc(
                                        h, "?isAlive@CvPlayer@@QBE_NXZ");
                                    if (isAlive) {
                                        int nAlive = 0, nBarb = 0;
                                        for (int s = 0; s < pathA::kMaxSlots; ++s) {
                                            void* p = getPlayerAI(s);
                                            bool alive = p && isAlive(p);
                                            if (s >= pathA::kOrcSlot) { nBarb += alive; continue; }
                                            nAlive += alive;
                                            if (s < activeSlots && !alive)
                                                fprintf(stderr, "[start] WARNING: player %d is configured "
                                                                "but not alive\n", s);
                                        }
                                        fprintf(stderr, "[start] alive after init: %d/%d civs, %d/%d barbarians\n",
                                                nAlive, activeSlots, nBarb, pathA::kBarbs);
                                        void* human = getPlayerAI(humanSlot);
                                        if (!human || !isAlive(human))
                                            START_FAIL("The human player (slot %d) is not alive", humanSlot);
                                    }
                                }

                                resolve_type_defines(h, globals, false);

                                /* Map init + regen — retail engine drives these between
                                 * CvGame::init and setInitialItems. CvMap::init(NULL)
                                 * derives dims from CvInitCore worldsize and allocates
                                 * m_pMapPlots; regenerateMap runs the Python mapscript
                                 * (falls back to all-PLOT_LAND via our stub PythonIFace)
                                 * and then calls setInitialItems internally. */
                                pMap = getMapFn(globals);
                                fprintf(stderr, "[start] CvMap = %p\n", pMap);
                                if (!GP.scenario.empty()) {
                                    post_host_status(c, CV4_HOST_PHASE_GENMAP, "Reading the scenario...");
                                    /* Its map comes from the file. */
                                    if (!cv4scenario::run("make_map")) START_FAIL("The scenario's map can't be made");
                                } else
                                STEPCALL("CvMap::init",   mapInit(pMap, 0));
                                /* Exported but never called by the DLL: the EXE does
                                 * it, before setInitialItems. It makes each team
                                 * "meet" itself and puts the barbarian teams at war
                                 * with everyone; without it they never attack. */
                                {
                                    VoidFn initDiplo = (VoidFn)cv4::proc(
                                        h, "?initDiplomacy@CvGame@@QAEXXZ");
                                    if (initDiplo) STEPCALL("CvGame::initDiplomacy", initDiplo(game));
                                    else fprintf(stderr, "[start] WARNING: initDiplomacy missing — "
                                                         "barbarians will be at peace\n");
                                }
                                post_host_status(c, CV4_HOST_PHASE_GENMAP, "Generating map...");
                                /* As in the original, the mod's scripts hear what happens while the
                                 * map is made and the first units are placed: Ashes of Erebus names its
                                 * unique improvements and sets who may enter them in "improvement built". */
                                __try { menu_scripts(h, globals, iface, menuUi); python.enableRules(); }
                                __except (EXCEPTION_EXECUTE_HANDLER) {
                                    fprintf(stderr, "[start] the mod's scripts RAISED 0x%08lx before the map\n", GetExceptionCode());
                                }
                                /* Before the map: MapScriptTools asks for replay info while
                                 * generating, which looks up every player's colour. */
                                assign_player_colors(h, globals, ic, activeSlots);
                                if (!GP.scenario.empty()) {
                                    if (!cv4scenario::run("place_items")) START_FAIL("The scenario's cities and units can't be placed");
                                    /* Players the file gives neither units nor cities start
                                     * as in a new game; the DLL leaves the others alone. */
                                    VoidFn freeUnits = (VoidFn)cv4::proc(h, "?initFreeUnits@CvGame@@QAEXXZ");
                                    if (freeUnits) STEPCALL("CvGame::initFreeUnits", freeUnits(game));
                                    /* The rest of what regenerateMap() does. */
                                    VoidFn initScore = (VoidFn)cv4::proc(h, "?initScoreCalculation@CvGame@@QAEXXZ");
                                    if (initScore) STEPCALL("CvGame::initScoreCalculation", initScore(game));
                                    typedef void (__thiscall *FlagFn)(void*, bool);
                                    FlagFn finalInit = (FlagFn)cv4::proc(h, "?setFinalInitialized@CvGame@@QAEX_N@Z");
                                    if (finalInit) STEPCALL("CvGame::setFinalInitialized", finalInit(game, true));
                                    else fprintf(stderr, "[start] WARNING: setFinalInitialized missing\n");
                                } else
                                STEPCALL("regenerateMap", gameRegen(game));
                                python.enableRules(false);              /* on again with the interface */
                                pMap = getMapFn(globals);               /* may be another object now (viewports) */
                                /* (don't call cvgSetItems separately — regenerateMap did it) */
                                (void)cvgSetItems;
                                graphics_ready(h, globals);

                            post_game_setup:
                                /* Both paths (new game + save load) end here. In the
                                 * save-load path the goto skipped the new-game block
                                 * where game/pMap were assigned, so populate them now
                                 * from the loaded state. */
                                if (load_savefile) {
                                    game = getGame(globals);
                                    pMap = getMapFn(globals);
                                    fprintf(stderr, "[start] (post-load) CvGame=%p CvMap=%p\n",
                                            game, pMap);
                                }

                                /* G1.4 — push map snapshot to engine (raw peek +
                                 * Cy-API visibility; see post_map_snapshot). */
                                if (post_map_snapshot(c, pMap, /*verbose=*/true) == 0) {
                                    /* G1.5 — initial unit snapshot (re-posted
                                     * live in the game loop below). */
                                    post_unit_snapshot(c);
                                    post_city_snapshot(c, true);
                                    post_plot_snapshot(c, true);

                                    int nrc = cv4_ipc_post(c, CV4_IFACE_CONTROL,
                                                           CV4_CTRL_METHOD_NOTIFY_GAME_STARTED,
                                                           NULL, 0);
                                    fprintf(stderr, "[snap] NOTIFY_GAME_STARTED posted, rc=%d\n", nrc);

                                    /* Per-slot player colours. Unit bodies are
                                     * textured with TeamColor.bmp - a 2x2 solid
                                     * RGB(230,0,0) placeholder - which the engine
                                     * is meant to replace with the owner colour.
                                     * Without this every unit renders bright red. */
                                    assign_player_colors(h, globals, ic, activeSlots);
                                    post_player_colors(c, h, globals);
                                } else {
                                    START_FAIL("The game started without a valid map");
                                }

                                /* ── Live game loop ──
                                 * Civ4 is turn-based and starts on the HUMAN's turn,
                                 * so without intervention the game waits and units
                                 * never move. Enable AI auto-play (CyGame.setAIAutoPlay)
                                 * so turns advance autonomously, then tick
                                 * CvGame::update continuously and re-post the unit
                                 * snapshot ~1/s so the engine reflects live movement.
                                 * Each tick is SEH-wrapped (ticks may AV — trap and
                                 * continue). Polls the engine for "exit" and detects
                                 * the engine going away. */
                                /* The human plays slot 0. Diplomacy is the DLL's: a new
                                 * game starts at peace, knowing nobody. */
                                fprintf(stderr, "[start] auto-play off\n");
                                run_python(
                                    "import CvPythonExtensions as C\n"
                                    "g = C.CyGlobalContext().getGame()\n"
                                    "try: g.setAIAutoPlay(0)\n"
                                    "except: g.setAIAutoPlay(g.getActivePlayer(), 0)\n");
                                /* A new game first runs the mod's start script, which may
                                 * move the start and opens a film: show nothing before. */
                                bool inGame = load_savefile != 0;
                                if (inGame) post_host_status(c, CV4_HOST_PHASE_IN_GAME, "In game");
                                /* What the live interface needs from the DLL. */
                                if (cv4diplo::bind(h, game), cv4live::bind(h, game)) {
                                    assign_font_ids(h);
                                }
                                cv4live::installPython(&iface);
                                entity.learnMissions(globals, h);
                                struct Tell { static void line(void* to, const char* s) { ((Cv4UnitEvents*)to)->note(s); } };
                                engine.tellEffects(&Tell::line, &entity, globals);
                                entity.take();       /* setting up is not news */
                                DWORD lastUpdate = 0, lastUnits = 0, updateTook = 0;      /* updateTook: the rules' share of the last step, ms */
                                __int64 uiStamp = 0;
                                bool told = false;   /* the event script knows the game has begun */
                                int uiSize[2] = { 0, 0 };   /* the window, as last told */
                                fprintf(stderr, "[start] entering live update loop\n");
                                for (int tick = 0; ; ++tick) {
                                    /* While the computer has moves to make the pause is only a nod to the other programs:
                                     * ten milliseconds here (fifteen, as Windows counts them) were a sixth of every turn
                                     * (profile of 2027-01-01); 0 only lets others run if they are waiting.
                                     * Only when the last step was full of such moves: else the steps would follow each
                                     * other a hundred times as fast, and each brings its snapshots. */
                                    g_cv4_prof_tag = 7; Sleep(!(iface.othersMoving() || iface.autoPlaying()) ? 150 : updateTook >= 50 ? 0 : 10); g_cv4_prof_tag = 0;
                                    updateTook = 0;

                                    /* ── Live Python probe ──
                                     * If pyexec.txt exists next to the exe, run it as
                                     * Python and delete it. The game state that matters
                                     * for map-script bugs (how many areas the map has,
                                     * what a MapConstants field ended up as) only exists
                                     * at runtime and cannot be read from source or from
                                     * a log after the fact. A file drop is the cheapest
                                     * way in: no new IPC method, no engine UI, and it
                                     * works from a shell while the game is live. Use
                                     * _cv4host.host_log() to report from inside. */
                                    {
                                        FILE* pf = fopen("pyexec.txt", "rb");
                                        if (pf) {
                                            std::string code;
                                            char cb[4096];
                                            size_t got;
                                            while ((got = fread(cb, 1, sizeof cb, pf)) > 0)
                                                code.append(cb, got);
                                            fclose(pf);
                                            DeleteFileA("pyexec.txt");
                                            fprintf(stderr, "[pyexec] running %u byte(s)\n",
                                                    (unsigned)code.size());
                                            int prc = run_python(code.c_str());
                                            fprintf(stderr, "[pyexec] rc=%d\n", prc);
                                        }
                                    }
                                    /* Tick the game until the first crash, which we
                                     * capture as a full-memory dump (in the filter, so
                                     * the faulting stack is intact). After that, stop
                                     * ticking — the game is wedged at the crash anyway —
                                     * but keep the loop alive to serve snapshots/exit. */
                                    /* A battle on screen runs at the game's own speed,
                                     * four steps a second, so it does not end before
                                     * the player has seen it. */
                                    const bool battle = entity.showingBattle();
                                    /* No step before the scripts have heard of the
                                     * start: Rhye's hands out the first units then, and
                                     * a player without any has lost. */
                                    if (!g_crash_dump_written && (told || tick > 40)
                                        && !(battle && GetTickCount() - lastUpdate < 250)) {
                                        lastUpdate = GetTickCount();
                                        __try {
                                            /* One step for the user's own turn. While the
                                             * others move, as many as fit in a tenth of a
                                             * second: each one advances only one of them. */
                                            const DWORD from = GetTickCount();
                                            g_cv4_prof_tag = 1; do { cvgUpdate(game); }
                                            while (!entity.showingBattle() && (iface.othersMoving() || iface.autoPlaying())
                                                   && GetTickCount() - from < 100);
                                            updateTook = GetTickCount() - from;
                                            if (uiStamp && !entity.showingBattle() && !cv4diplo::active()) iface.testEndTurn();
                                        }
                                        __except (write_crash_dump(GetExceptionInformation(), "cvgUpdate")) {
                                            fprintf(stderr, "[start] tick %d RAISED 0x%08lx — crash dump captured; "
                                                    "halting further cvgUpdate ticks\n",
                                                    tick, GetExceptionCode());
                                        }
                                    }
                                    /* Carry out the commands given since last time. */
                                    if (!g_crash_dump_written) utility.pumpMessages();
                                    iface.sweep();
                                    if (!g_crash_dump_written) iface.showNextPopup();
                                    if (!g_crash_dump_written && uiStamp && !entity.showingBattle() && !cv4diplo::active()) {
                                        g_cv4_prof_tag = 0; __try { iface.cycleUnits(); }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[start] choosing a unit RAISED 0x%08lx\n", GetExceptionCode());
                                        }
                                    }
                                    /* A leader wants to talk, or the talk is over. */
                                    if (!g_crash_dump_written && uiStamp) {
                                        const char* py = 0;
                                        if (cv4diplo::active()) {
                                            if (cv4diplo::st().end) { cv4diplo::st().end = false; py = "import cv4_diplo\ncv4_diplo.close()\n"; }
                                            else if (cv4diplo::st().again) { cv4diplo::st().again = false; py = "import cv4_diplo\ncv4_diplo.greet_again()\n"; }
                                        } else if (iface.canTalk() && !entity.showingBattle() && cv4diplo::next())
                                            py = "import cv4_diplo\ncv4_diplo.open()\n";
                                        if (py) {
                                            __try { run_python(py); }
                                            __except (EXCEPTION_EXECUTE_HANDLER) {
                                                fprintf(stderr, "[diplo] script RAISED 0x%08lx\n", GetExceptionCode());
                                            }
                                            iface.makeInterfaceDirty();
                                        }
                                    }
                                    /* Saving, when the player is to move and nothing is
                                     * half done. */
                                    if (uiStamp && !iface.othersMoving() && !entity.showingBattle() && !cv4diplo::active()) {
                                        __try {
                                            if (cv4saves::asked()) {
                                                char py[80];
                                                _snprintf(py, sizeof py, "import cv4_saves\ncv4_saves.asked(%d)\n", cv4saves::asked());
                                                cv4saves::asked() = 0;
                                                run_python(py);
                                            }
                                            if (!cv4saves::savePath().empty()) {
                                                if (g_crash_dump_written) {     /* never keep a broken game */
                                                    cv4saves::savePath().clear();
                                                    run_python("cv4_saves.after(0)\n");
                                                } else write_pending_save(h, globals);
                                            }
                                        } __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[save] RAISED 0x%08lx\n", GetExceptionCode());
                                        }
                                    }
                                    if (cv4saves::restart().want) { live_exit = true; break; }
                                    /* Forward the DLL→Python calls the facade captured
                                     * during the tick (and during game setup, on the
                                     * first iteration). Async post only — never IPC
                                     * from inside the DLL call itself. Uses the
                                     * CURRENT connection (reconnects replace `c`). */
                                    python.drainEvents(c);
                                    /* While the computer plays every side nobody acts on what is shown: the
                                     * pictures of the game go to the engine a quarter as often. */
                                    const int every = iface.autoPlaying() ? 28 : 7;
                                    if (tick % 7 == 2) {
                                        __try { iface.listen(tick % 28 == 2); }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[sound] land RAISED 0x%08lx\n", GetExceptionCode());
                                        }
                                    }
                                    if (!cv4sound::pending().empty()) {
                                        cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_SOUND,
                                                     cv4sound::pending().data(), (uint32_t)cv4sound::pending().size());
                                        cv4sound::pending().erase();
                                    }
                                    /* What units did, then where that left them: the
                                     * engine starts an animation when it has both. */
                                    entity.finishMoves();
                                    const std::string& news = entity.pending();
                                    const bool tell = !news.empty() && GetTickCount() - lastUnits >= 300;
                                    if (tell) {
                                        fprintf(stderr, "[units] %s", news.c_str());
                                        cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_UNIT_EVENTS,
                                                     news.data(), (uint32_t)news.size());
                                        entity.take();
                                    }
                                    /* Re-snapshot units ~once per second (every 7 ticks). */
                                    /* In the WorldBuilder a change shows at once; on
                                     * entering and leaving, the fog goes and comes. */
                                    static bool wasEditing = false;
                                    static DWORD lastEdit = 0;
                                    const bool editing = Cv4UtilityFacade::editing() && !iface.isInAdvancedStart();
                                    const bool hot = editing != wasEditing
                                        || (editing && cv4live::edited() && GetTickCount() - lastEdit >= 400);
                                    if (hot) { cv4live::edited() = false; wasEditing = editing; }
                                    if (tell || hot || (tick % every == 6 && news.empty())) {
                                        lastUnits = GetTickCount();
                                        __try { g_cv4_prof_tag = 2; post_unit_snapshot(c); g_cv4_prof_tag = 0; }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[start] unit snapshot RAISED 0x%08lx\n",
                                                    GetExceptionCode());
                                        }
                                    }
                                    /* A player may come to life in the middle of a game, or take
                                     * another colour (a leader who breaks away, a civilization
                                     * that returns): the engine needs the colours again, or that
                                     * player's borders are not drawn at all (issue #42). */
                                    if (tick % 70 == 35 && player_colors_changed(h)) post_player_colors(c, h, globals);
                                    if (hot || tick % every == 5) {
                                        __try { g_cv4_prof_tag = 4; post_city_snapshot(c, g_log_detail && tick % 70 == 5); g_cv4_prof_tag = 0; }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[cities] snapshot RAISED 0x%08lx\n",
                                                    GetExceptionCode());
                                        }
                                    }
                                    if (hot || tick % every == 1) {
                                        __try { g_cv4_prof_tag = 3; post_plot_snapshot(c, g_log_detail && tick % 70 == 1); g_cv4_prof_tag = 0; }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[plots] snapshot RAISED 0x%08lx\n",
                                                    GetExceptionCode());
                                        }
                                    }
                                    /* Re-snapshot the map ~once per second, so fog
                                     * lifts soon after a unit moves. Plots change as
                                     * turns advance (ownership, improvements, routes,
                                     * fog); without this the engine renders the
                                     * turn-0 state forever. Offset from the units'
                                     * tick so the Python round-trips don't pile up. */
                                    if (hot || tick % every == 3) {
                                        const DWORD t0 = GetTickCount();
                                        __try { g_cv4_prof_tag = 5; post_map_snapshot(c, pMap = getMapFn(globals), /*verbose=*/false); g_cv4_prof_tag = 0; }
                                        __except (EXCEPTION_EXECUTE_HANDLER) {
                                            fprintf(stderr, "[snap] map re-snapshot RAISED 0x%08lx\n",
                                                    GetExceptionCode());
                                        }
                                        if (tick % 70 == 3)
                                            fprintf(stderr, "[snap] map re-snapshot took %lu ms\n",
                                                    (unsigned long)(GetTickCount() - t0));
                                    }
                                    if (hot) lastEdit = GetTickCount();
                                    /* The mod's interface. ui_bootstrap.py sets up the
                                     * Python side once, and again when the file is edited
                                     * (no rebuild needed). After that cv4_hud_live
                                     * refreshes on a change, and once a second for what
                                     * changes by itself (clock, scores, moves left). */
                                    {
                                        const __int64 st = tick >= 2
                                            ? ui_bootstrap_stamp() : 0;
                                        const bool boot = st != 0 && st != uiStamp;
                                        if (boot) uiStamp = st;
                                        __try {
                                            if (boot) run_ui_bootstrap();
                                            if (uiStamp) { python.enableRules(); tell_scripts_ready(h); }
                                            /* Retail's EXE reports these two itself. */
                                            if (uiStamp && !told) {
                                                told = true;
                                                iface.setCycleSelectionCounter(1);
                                                if (uiSize[0]) {        /* came before the script was up */
                                                    char py[80];
                                                    _snprintf(py, sizeof py, "cv4_hud_live.command('size',%d,%d,-1,-1)\n", uiSize[0], uiSize[1]);
                                                    run_python(py);
                                                }
                                                run_python(load_savefile
                                                    ? "try: _hud_started(1)\nexcept NameError: pass\n"
                                                    : "try: _hud_started(0)\nexcept NameError: pass\n");
                                            }
                                            if (uiStamp && (boot || iface.takeDirty() || tick % every == 0))
                                                { g_cv4_prof_tag = 6; run_python("try: cv4_hud_live.refresh()\nexcept NameError: pass\n"); }
                                            g_cv4_prof_tag = 6; post_hud_snapshot(c); g_cv4_prof_tag = 0;
                                        } __except (write_crash_dump(GetExceptionInformation(), "interface")) {
                                            fprintf(stderr, "[start] interface RAISED 0x%08lx\n",
                                                    GetExceptionCode());
                                        }
                                    }
                                    if (!inGame && (uiStamp || tick > 40)) {
                                        inGame = true;
                                        post_host_status(c, CV4_HOST_PHASE_IN_GAME, "In game");
                                    }
                                    /* Poll engine for exit / detect engine-gone.
                                     * A single failed poll is NOT proof the engine
                                     * died — the cv4_ipc connection can drop on a
                                     * transient hiccup (esp. right after the heavy
                                     * first in-game frame). Recover by retrying on
                                     * the same connection, then reconnecting, before
                                     * concluding the engine is gone. Otherwise one
                                     * bad poll tears down the live loop before the
                                     * HUD probe ever runs. */
                                    /* 256 (not 64): the engine's HUD click actions are up
                                     * to 160 chars ("hud\t<name>\t<wtype>\t<d1>\t<d2>").
                                     * cv4_ipc_recv returns -7 WITHOUT draining the payload
                                     * when it exceeds the caller's cap, so a >63-char
                                     * action didn't just get lost — it desynchronized the
                                     * pipe stream and forced the reconnect recovery path. */
                                    uint8_t presp[256];
                                    presp[0] = 1;
                                    /* The engine queues actions; empty the queue. */
                                    for (int act = 0; act < 16 && presp[0]; ++act) {
                                    presp[0] = 0;
                                    g_cv4_prof_tag = 8;
                                    int pn = cv4_ipc_call(c, CV4_IFACE_CONTROL,
                                                          CV4_CTRL_METHOD_POLL_MENU_ACTION,
                                                          NULL, 0, presp, sizeof presp, NULL);
                                    if (pn < 0) {
                                        int recovered = 0;
                                        for (int attempt = 0; attempt < 10 && !recovered; ++attempt) {
                                            /* The user closing the window looks the same as a
                                             * dropped pipe. Reconnecting waits up to 30 s a try,
                                             * so check first whether the engine process ended. */
                                            if (hproc && WaitForSingleObject(hproc, 1500) == WAIT_OBJECT_0) {
                                                fprintf(stderr, "[start] engine process has exited\n");
                                                break;
                                            }
                                            if (!hproc) Sleep(150);
                                            /* (a) retry on the current connection */
                                            int pr = cv4_ipc_call(c, CV4_IFACE_CONTROL,
                                                                  CV4_CTRL_METHOD_POLL_MENU_ACTION,
                                                                  NULL, 0, presp, sizeof presp, NULL);
                                            if (pr >= 0) { pn = pr; recovered = 1; break; }
                                            /* (b) reconnect (engine re-listens after a drop) */
                                            /* No process to watch (a Linux engine): do not wait long for one that has gone. */
                                            cv4_ipc_conn* c2 = hproc ? cv4_ipc_connect(endpoint) : cv4_ipc_connect_ms(endpoint, 3000);
                                            if (c2) {
                                                cv4_ipc_close(c);
                                                c = c2;
                                                int pr2 = cv4_ipc_call(c, CV4_IFACE_CONTROL,
                                                                       CV4_CTRL_METHOD_POLL_MENU_ACTION,
                                                                       NULL, 0, presp, sizeof presp, NULL);
                                                if (pr2 >= 0) {
                                                    fprintf(stderr, "[start] poll recovered via reconnect (attempt %d)\n", attempt + 1);
                                                    pn = pr2; recovered = 1; break;
                                                }
                                            }
                                        }
                                        if (!recovered) {
                                            fprintf(stderr, "[start] poll failed after 10 recovery attempts; engine truly gone\n");
                                            live_exit = true; break;
                                        }
                                    }
                                    if (presp[0] && strcmp((const char*)presp, "exit") == 0) {
                                        fprintf(stderr, "[start] exit requested; leaving live loop\n");
                                        live_exit = true; break;
                                    }
                                    /* Unit move/attack order from an engine click:
                                     * "move <owner> <unitId> <destX> <destY>". */
                                    if (presp[0] && strncmp((const char*)presp, "move ", 5) == 0) {
                                        int mo, mid, mx, my;
                                        if (sscanf((const char*)presp + 5, "%d %d %d %d",
                                                   &mo, &mid, &mx, &my) == 4) {
                                            __try { exec_unit_move(mo, mid, mx, my); }
                                            __except (EXCEPTION_EXECUTE_HANDLER) {
                                                fprintf(stderr, "[order] move RAISED 0x%08lx\n",
                                                        GetExceptionCode());
                                            }
                                        }
                                    }
                                    exec_ui_action((const char*)presp, c, iface, utility, uiSize);
                                    g_cv4_prof_tag = 0;
                                    }
                                    if (live_exit) break;
                                }
                                fprintf(stderr, "[start] live update loop ended\n");

                                game_done: ;
                                #undef GET
                                #undef STEPCALL
                                #undef START_FAIL
                                /* The live loop only ends via live_exit, so getting
                                 * here without it means the start sequence failed.
                                 * Say so: the engine otherwise shows "Loading..."
                                 * forever, with no way back. */
                                if (!live_exit) {
                                    fprintf(stderr, "[start] FAILED: %s\n", startErr);
                                    /* Latch it: the DLL can't run the start
                                     * sequence twice (LoadPostMenuGlobals AVs the
                                     * second time), so a retry would only replace
                                     * the real reason with that crash. */
                                    _snprintf(bootErr, sizeof bootErr, "%s",
                                              startErr[0] ? startErr : "The game could not be started");
                                    bootErr[sizeof bootErr - 1] = 0;
                                    startFailed = true;
                                    post_host_status(c, CV4_HOST_PHASE_ERROR, bootErr);
                                }
                                if (live_exit) { loop_rc = 0; break; }
                            }
                            /* Other actions ignored for now. */
                        }
                        if (menuUi && GetTickCount() - menuDrawn >= 200) {
                            menuDrawn = GetTickCount();
                            __try { run_python("cv4_hud_live.menu_refresh()\n"); }
                            __except (EXCEPTION_EXECUTE_HANDLER) { menuUi = false; }
                            post_hud_snapshot(c);
                        }
                        Sleep(50);   /* 20 Hz poll */
                    }
                    rc = loop_rc;
                }
            }
            /* No FreeLibrary: the DLL does not survive being unloaded. */
        }
    } else {
        fprintf(stderr, "[modhost] (slice-D DLL phase skipped — no path on argv)\n");
    }

    if (!otherMod.empty()) {
        cv4_ipc_close(c);
        if (hproc) WaitForSingleObject(hproc, 8000);      /* it closes by itself */
        const bool ok = start_mod(argc, argv, otherMod, bts_root, mod_root);
        fflush(stderr);
        TerminateProcess(GetCurrentProcess(), ok ? 0 : 4);
    }
    if (cv4saves::restart().want) {
        const std::string& f = cv4saves::restart().load;
        std::string msg = f.empty() ? "Returning to the main menu..." : "Loading " + f.substr(f.find_last_of("\\/") + 1);
        post_host_status(c, CV4_HOST_PHASE_BOOTING, msg.c_str());
        cv4_ipc_close(c);
        fflush(stderr);
        const bool ok = restart_host(argc, argv, pid, endpoint, f, cv4saves::restart().action);
        fflush(stderr);
        /* Nothing of the old game is worth tidying up, and the DLL's own
         * teardown is not known to be safe. */
        TerminateProcess(GetCurrentProcess(), ok ? 0 : 4);
    }
    cv4_ipc_close(c);

    /* Engine should already be exiting (user clicked Exit). Wait briefly. */
    if (hproc) {
        WaitForSingleObject(hproc, 3000);
        CloseHandle(hproc);
    }

    if (rc < 0) {
        fprintf(stderr, "[modhost] FAIL\n");
        return 1;
    }
    fprintf(stderr, "[modhost] clean shutdown\n");
    return 0;
}
