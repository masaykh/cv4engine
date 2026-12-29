#ifndef CV4_PROGRAM_DIR_H
#define CV4_PROGRAM_DIR_H
/* Where the rules DLL believes the program is.
 *
 * Mods with modular loading (Ashes of Erebus) make up paths themselves:
 * <folder of the exe><getModName()>Assets\..., and once with the current folder in
 * place of the first part. Our exe is not in the game's folder, so both questions
 * are answered with the mod's folder, and getModName() is empty. Only the DLL sees
 * this: the real current folder stays, or files would be written into the game. */
#include <windows.h>
#include <string.h>
#include <string>

namespace cv4progdir {

inline std::string& folder() { static std::string s; return s; }     /* without a slash at the end */

inline DWORD WINAPI current_directory(DWORD size, char* out)
{
    const std::string& f = folder();
    if (!out || size <= f.size()) return (DWORD)f.size() + 1;
    memcpy(out, f.c_str(), f.size() + 1);
    return (DWORD)f.size();
}

/* Before the DLL is loaded: _pgmptr of the C runtime it shares with us. */
inline void set(const std::string& mod_root)
{
    folder() = mod_root;
    for (size_t i = 0; i < folder().size(); ++i) if (folder()[i] == '/') folder()[i] = '\\';
    while (!folder().empty() && folder()[folder().size() - 1] == '\\') folder().erase(folder().size() - 1);
    static std::string exe;
    exe = folder() + "\\Civ4BeyondSword.exe";
    HMODULE crt = GetModuleHandleA("msvcr71.dll");
    char** p = crt ? (char**)GetProcAddress(crt, "_pgmptr") : 0;
    if (p) *p = &exe[0];
}

/* After it is loaded: its import of GetCurrentDirectoryA. */
inline bool hook(HMODULE dll)
{
    BYTE* base = (BYTE*)dll;
    const IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (const IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; ++d) {
        if (!d->OriginalFirstThunk) continue;
        const DWORD* name = (DWORD*)(base + d->OriginalFirstThunk);
        DWORD* slot = (DWORD*)(base + d->FirstThunk);
        for (; *name; ++name, ++slot) {
            if (*name & IMAGE_ORDINAL_FLAG32) continue;
            if (strcmp((const char*)(base + *name + 2), "GetCurrentDirectoryA") != 0) continue;
            DWORD old;
            if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return false;
            *slot = (DWORD)&current_directory;
            VirtualProtect(slot, 4, old, &old);
            return true;
        }
    }
    return false;
}

} /* namespace cv4progdir */
#endif
