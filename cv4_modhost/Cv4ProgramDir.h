#ifndef CV4_PROGRAM_DIR_H
#define CV4_PROGRAM_DIR_H
/* Where the rules DLL believes the program is.
 *
 * Mods with modular loading (Ashes of Erebus) make up paths themselves:
 * <folder of the exe><getModName()>Assets\..., and once with the current folder in
 * place of the first part. Our exe is not in the game's folder, so both questions
 * are answered with the mod's folder, and getModName() is empty. Only the DLL sees
 * this: the real current folder stays, or files would be written into the game.
 *
 * A DLL that reads its XML itself (Caveman2Cosmos) looks for <getModName()>Assets\...,
 * Assets\..., ..\Warlords\Assets\... and ..\Assets\... from the current folder. It gets
 * the original's answers: the expansion's folder and "Mods\<mod>\", and the relative
 * names it opens are completed with that folder. */
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <string>

namespace cv4progdir {

inline bool& ownReader() { static bool b = false; return b; }
inline std::string& modName() { static std::string s; return s; }
inline std::string& folder() { static std::string s; return s; }     /* without a slash at the end */

inline DWORD WINAPI current_directory(DWORD size, char* out)
{
    const std::string& f = folder();
    if (!out || size <= f.size()) return (DWORD)f.size() + 1;
    memcpy(out, f.c_str(), f.size() + 1);
    return (DWORD)f.size();
}

/* Does the DLL file import this function? Asked before it is loaded. */
inline bool file_mentions(const char* path, const char* word)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    HANDLE m = CreateFileMappingA(f, 0, PAGE_READONLY, 0, 0, 0);
    const char* b = m ? (const char*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : 0;
    const DWORD n = GetFileSize(f, 0), k = (DWORD)strlen(word) + 1;
    bool found = false;
    for (const char* p = b; b && !found && (p = (const char*)memchr(p, word[0], b + n - p)) != 0 && p + k <= b + n; ++p)
        found = memcmp(p, word, k) == 0;
    if (b) UnmapViewOfFile(b);
    if (m) CloseHandle(m);
    CloseHandle(f);
    return found;
}

/* Before the DLL is loaded: _pgmptr of the C runtime it shares with us. */
inline void set(const std::string& mod_root, const std::string& bts_root, const char* dll_path)
{
    std::string mod = mod_root, bts = bts_root;
    std::string* both[2] = { &mod, &bts };
    for (int k = 0; k < 2; ++k) {
        std::string& s = *both[k];
        for (size_t i = 0; i < s.size(); ++i) if (s[i] == '/') s[i] = '\\';
        while (!s.empty() && s[s.size() - 1] == '\\') s.erase(s.size() - 1);
    }
    ownReader() = file_mentions(dll_path, "GetFullPathNameW");
    folder() = ownReader() ? bts : mod;
    if (ownReader()) {
        const bool inside = mod.size() > bts.size() && _strnicmp(mod.c_str(), bts.c_str(), bts.size()) == 0 && mod[bts.size()] == '\\';
        modName() = (inside ? mod.substr(bts.size() + 1) : mod) + "\\";
    }
    static std::string exe;
    exe = folder() + "\\Civ4BeyondSword.exe";
    HMODULE crt = GetModuleHandleA("msvcr71.dll");
    char** p = crt ? (char**)GetProcAddress(crt, "_pgmptr") : 0;
    if (p) *p = &exe[0];
}

inline bool relative(const char* s)    { return s && s[0] && s[0] != '\\' && s[0] != '/' && s[1] != ':'; }
inline bool relativeW(const wchar_t* s) { return s && s[0] && s[0] != L'\\' && s[0] != L'/' && s[1] != L':'; }
inline std::string full(const char* s)  { return relative(s) ? folder() + "\\" + s : std::string(s ? s : ""); }
inline std::wstring fullW(const wchar_t* s)
{
    if (!relativeW(s)) return std::wstring(s ? s : L"");
    wchar_t base[MAX_PATH] = L"";
    MultiByteToWideChar(CP_ACP, 0, folder().c_str(), -1, base, MAX_PATH);
    return std::wstring(base) + L"\\" + s;
}
inline DWORD WINAPI current_directoryW(DWORD size, wchar_t* out)
{
    wchar_t base[MAX_PATH] = L"";
    MultiByteToWideChar(CP_ACP, 0, folder().c_str(), -1, base, MAX_PATH);
    const DWORD n = (DWORD)wcslen(base);
    if (!out || size <= n) return n + 1;
    memcpy(out, base, (n + 1) * 2);
    return n;
}
inline FILE* __cdecl open_c(const char* s, const char* mode) { return fopen(full(s).c_str(), mode); }
inline HANDLE WINAPI create_fileA(const char* s, DWORD a, DWORD b, LPSECURITY_ATTRIBUTES c, DWORD d, DWORD e, HANDLE f) { return CreateFileA(full(s).c_str(), a, b, c, d, e, f); }
inline HANDLE WINAPI create_fileW(const wchar_t* s, DWORD a, DWORD b, LPSECURITY_ATTRIBUTES c, DWORD d, DWORD e, HANDLE f) { return CreateFileW(fullW(s).c_str(), a, b, c, d, e, f); }
inline DWORD WINAPI full_pathA(const char* s, DWORD n, char* out, char** name)          { return GetFullPathNameA(full(s).c_str(), n, out, name); }
inline DWORD WINAPI full_pathW(const wchar_t* s, DWORD n, wchar_t* out, wchar_t** name) { return GetFullPathNameW(fullW(s).c_str(), n, out, name); }
inline DWORD WINAPI attributesA(const char* s) { return GetFileAttributesA(full(s).c_str()); }
inline HANDLE WINAPI find_firstA(const char* s, LPWIN32_FIND_DATAA d) { return FindFirstFileA(full(s).c_str(), d); }

/* After it is loaded: what it imports to ask for the current folder and to open files. */
inline void hook(HMODULE dll)
{
    static const struct { const char* name; void* ours; bool always; } f[] = {
        { "GetCurrentDirectoryA", (void*)&current_directory, true }, { "GetCurrentDirectoryW", (void*)&current_directoryW, false },
        { "fopen", (void*)&open_c, false }, { "CreateFileA", (void*)&create_fileA, false }, { "CreateFileW", (void*)&create_fileW, false },
        { "GetFullPathNameA", (void*)&full_pathA, false }, { "GetFullPathNameW", (void*)&full_pathW, false },
        { "GetFileAttributesA", (void*)&attributesA, false }, { "FindFirstFileA", (void*)&find_firstA, false } };
    BYTE* base = (BYTE*)dll;
    const IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (const IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; ++d) {
        if (!d->OriginalFirstThunk) continue;
        const DWORD* name = (DWORD*)(base + d->OriginalFirstThunk);
        DWORD* slot = (DWORD*)(base + d->FirstThunk);
        for (; *name; ++name, ++slot) {
            if (*name & IMAGE_ORDINAL_FLAG32) continue;
            for (int i = 0; i < (int)(sizeof f / sizeof f[0]); ++i) {
                if (!(f[i].always || ownReader()) || strcmp((const char*)(base + *name + 2), f[i].name) != 0) continue;
                DWORD old;
                if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) break;
                *slot = (DWORD)f[i].ours;
                VirtualProtect(slot, 4, old, &old);
                break;
            }
        }
    }
}

} /* namespace cv4progdir */
#endif
