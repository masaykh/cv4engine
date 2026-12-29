#ifndef CV4_DLL_PROC_H
#define CV4_DLL_PROC_H
/* Functions of the rules DLL by name.
 *
 * Most mods export everything the host asks for. Caveman2Cosmos exports only what
 * the original program imports, so what is missing is looked for elsewhere:
 *   1. the export;
 *   2. the mod's symbol file (<name>.pdb beside the DLL), if it was made together
 *      with this very DLL (same GUID and age);
 *   3. objects behind a stand-in: getMap() gives a CvMapExternal, and CvGlobals only
 *      passes calls on to a cvInternalGlobals;
 *   4. plain fields of CvInitCore, found next to a field whose getter is exported.
 * Adapters are a few bytes of machine code made on first use and kept. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <algorithm>

namespace cv4 {

struct DllSymbols
{
    typedef std::pair<unsigned __int64, DWORD> Entry;      /* hash of the name, address in the image */
    HMODULE dll;
    bool tried;
    std::vector<Entry> all;
    std::map<std::string, void*> made;
    std::map<DWORD, std::string> names;                    /* only after a crash */
    BYTE* code; size_t used;
};

inline DllSymbols& dll_symbols() { static DllSymbols* s = 0; if (!s) { s = new DllSymbols; s->dll = 0; s->tried = false; s->code = 0; s->used = 0; } return *s; }

inline unsigned __int64 name_hash(const char* s)
{
    unsigned __int64 h = 14695981039346656037ULL;
    for (; *s; ++s) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
    return h;
}

/* The public symbols of a program database (MSF 7 container). Streams: 1 = GUID and
 * age, 3 = debug information, which names the stream with the symbol records. */
class PdbFile
{
    HANDLE m_f; DWORD m_page; std::vector<DWORD> m_size; std::vector<std::vector<DWORD> > m_pages;
    bool at(DWORD page, void* out, DWORD n)
    {
        LARGE_INTEGER p; p.QuadPart = (LONGLONG)page * m_page; DWORD got = 0;
        return SetFilePointer(m_f, p.LowPart, &p.HighPart, FILE_BEGIN) == p.LowPart && ReadFile(m_f, out, n, &got, 0) && got == n;
    }
    bool gather(const std::vector<DWORD>& pages, DWORD size, std::vector<BYTE>& out)
    {
        out.resize(size);
        for (DWORD i = 0, done = 0; done < size; ++i) {
            const DWORD n = size - done < m_page ? size - done : m_page;
            if (i >= pages.size() || !at(pages[i], &out[done], n)) return false;
            done += n;
        }
        return true;
    }
    DWORD count(DWORD bytes) const { return (bytes + m_page - 1) / m_page; }
public:
    PdbFile() : m_f(INVALID_HANDLE_VALUE), m_page(0) {}
    ~PdbFile() { if (m_f != INVALID_HANDLE_VALUE) CloseHandle(m_f); }
    bool open(const char* path)
    {
        m_f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (m_f == INVALID_HANDLE_VALUE) return false;
        BYTE head[56]; DWORD got = 0;
        if (!ReadFile(m_f, head, sizeof head, &got, 0) || got != sizeof head || memcmp(head, "Microsoft C/C++ MSF 7.00", 24) != 0) return false;
        const DWORD* h = (const DWORD*)(head + 32);
        m_page = h[0];
        const DWORD dirSize = h[3], mapPage = h[5];
        if (m_page < 512 || m_page > 65536 || dirSize > 64u << 20) return false;
        std::vector<DWORD> mapPages, dirPages;
        std::vector<BYTE> raw, dir;
        for (DWORD i = 0; i < count(count(dirSize) * 4); ++i) mapPages.push_back(mapPage + i);
        if (!gather(mapPages, count(dirSize) * 4, raw) || raw.empty()) return false;
        dirPages.assign((DWORD*)&raw[0], (DWORD*)&raw[0] + raw.size() / 4);
        if (!gather(dirPages, dirSize, dir) || dir.size() < 4) return false;
        const DWORD* d = (const DWORD*)&dir[0]; const DWORD words = dirSize / 4, n = d[0];
        if (n > words) return false;
        DWORD at = 1 + n;
        for (DWORD s = 0; s < n; ++s) {
            const DWORD size = d[1 + s] == 0xffffffff ? 0 : d[1 + s], k = count(size);
            if (k > words || at + k > words) return false;
            m_size.push_back(size);
            m_pages.push_back(std::vector<DWORD>(d + at, d + at + k));
            at += k;
        }
        return true;
    }
    bool stream(DWORD i, std::vector<BYTE>& out) { return i < m_size.size() && gather(m_pages[i], m_size[i], out); }
};

inline void load_symbols(DllSymbols& s, bool names = false)
{
    s.tried = true;
    char path[MAX_PATH];
    const DWORD n = GetModuleFileNameA(s.dll, path, MAX_PATH);
    if (n < 4 || n >= MAX_PATH) return;
    strcpy(path + n - 4, ".pdb");
    PdbFile f;
    std::vector<BYTE> info, dbi, sym;
    if (!f.open(path) || !f.stream(1, info) || info.size() < 28 || !f.stream(3, dbi) || dbi.size() < 24) return;

    const BYTE* base = (const BYTE*)s.dll;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    bool same = false;
    for (DWORD i = 0; dd.VirtualAddress && i < dd.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++i) {
        const IMAGE_DEBUG_DIRECTORY& e = ((const IMAGE_DEBUG_DIRECTORY*)(base + dd.VirtualAddress))[i];
        if (e.Type != IMAGE_DEBUG_TYPE_CODEVIEW || !e.AddressOfRawData) continue;
        const BYTE* cv = base + e.AddressOfRawData;                /* "RSDS", GUID, age */
        same = memcmp(cv, "RSDS", 4) == 0 && memcmp(cv + 4, &info[12], 16) == 0;
    }
    if (!same) { fprintf(stderr, "[symbols] %s belongs to another build of the DLL, not used\n", path); return; }

    if (!f.stream(*(const WORD*)&dbi[20], sym)) return;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (size_t o = 0; o + 4 <= sym.size(); ) {
        const WORD len = *(const WORD*)&sym[o], type = *(const WORD*)&sym[o + 2];
        if (len < 2 || o + 2 + len > sym.size()) break;
        if (type == 0x110e && len > 13) {                          /* a public symbol */
            const DWORD off = *(const DWORD*)&sym[o + 8]; const WORD seg = *(const WORD*)&sym[o + 12];
            const char* name = (const char*)&sym[o + 14];
            if (name[0] == '?' && seg >= 1 && seg <= nt->FileHeader.NumberOfSections && memchr(name, 0, len - 12)) {
                if (names) { s.names[sec[seg - 1].VirtualAddress + off] = name; o += 2 + len; continue; }
                s.all.push_back(DllSymbols::Entry(name_hash(name), sec[seg - 1].VirtualAddress + off));
            }
        }
        o += 2 + len;
    }
    if (names) return;
    std::sort(s.all.begin(), s.all.end());
    fprintf(stderr, "[symbols] %u names from %s\n", (unsigned)s.all.size(), path);
}

inline void* find_symbol(DllSymbols& s, const std::string& name)
{
    if (void* p = (void*)GetProcAddress(s.dll, name.c_str())) return p;
    if (!s.tried) load_symbols(s);
    const DllSymbols::Entry key(name_hash(name.c_str()), 0);
    std::vector<DllSymbols::Entry>::iterator i = std::lower_bound(s.all.begin(), s.all.end(), key);
    return i != s.all.end() && i->first == key.first ? (BYTE*)s.dll + i->second : 0;
}

inline void* make_code(DllSymbols& s, const BYTE* bytes, size_t n)
{
    if (!s.code) s.code = (BYTE*)VirtualAlloc(0, 16384, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!s.code || s.used + n > 16384) return 0;
    BYTE* p = s.code + s.used;
    memcpy(p, bytes, n);
    s.used += (n + 15) & ~(size_t)15;
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return p;
}

/* The same function with const added or taken away. */
inline std::string other_const(std::string n)
{
    size_t p = n.find("@@QAE");
    if (p != std::string::npos) { n[p + 3] = 'B'; return n; }
    p = n.find("@@QBE");
    if (p != std::string::npos) { n[p + 3] = 'A'; return n; }
    return std::string();
}

/* this = the object behind CvGlobals, then the real function. */
inline void* behind_globals(DllSymbols& s, const std::string& name)
{
    const size_t p = name.find("@CvGlobals@@");
    void* object = p == std::string::npos ? 0 : find_symbol(s, "?gGlobals@@3PAVcvInternalGlobals@@A");
    if (!object) return 0;
    if (name == "?setDefineINT@CvGlobals@@QAEXPBDH@Z") {           /* there with a third argument: tell the other players */
        void* f = find_symbol(s, "?setDefineINT@cvInternalGlobals@@QAEXPBDH_N@Z");
        if (!f) return 0;
        BYTE c[] = { 0x6a,0, 0xff,0x74,0x24,0x0c, 0xff,0x74,0x24,0x0c, 0x8b,0x0d,0,0,0,0, 0xb8,0,0,0,0, 0xff,0xd0, 0xc2,8,0 };
        memcpy(c + 12, &object, 4); memcpy(c + 17, &f, 4);
        return make_code(s, c, sizeof c);
    }
    std::string inner = name;
    inner.replace(p, 12, "@cvInternalGlobals@@");
    void* f = find_symbol(s, inner);
    if (!f) { inner = other_const(inner); if (!inner.empty()) f = find_symbol(s, inner); }
    if (!f) return 0;
    BYTE c[] = { 0x8b,0x0d,0,0,0,0, 0xb8,0,0,0,0, 0xff,0xe0 };
    memcpy(c + 2, &object, 4); memcpy(c + 7, &f, 4);
    return make_code(s, c, sizeof c);
}

/* The place in the object a plain getter reads: mov eax,[ecx+n]; ret. */
inline int getter_offset(void* f)
{
    const BYTE* c = (const BYTE*)f;
    if (!c || c[0] != 0x8b) return -1;
    if (c[1] == 0x41 && c[3] == 0xc3) return c[2];
    if (c[1] == 0x81 && c[6] == 0xc3) return *(const int*)(c + 2);
    return -1;
}

/* Setup values every DLL keeps in the same order: after the game type four texts and
 * a flag, then world size to calendar; and the turn numbers around the pitboss time. */
inline void* setup_field(DllSymbols& s, const std::string& name)
{
    static const struct { const char* name; int block, index; } f[] = {
        { "WorldSize", 0, 0 }, { "Climate", 0, 1 }, { "SeaLevel", 0, 2 }, { "Era", 0, 3 }, { "GameSpeed", 0, 4 },
        { "TurnTimer", 0, 5 }, { "Calendar", 0, 6 },
        { "GameTurn", 1, -2 }, { "MaxTurns", 1, -1 }, { "TargetScore", 1, 1 }, { "MaxCityElimination", 1, 2 },
        { "NumAdvancedStartPoints", 1, 3 } };
    const size_t p = name.find("@CvInitCore@@");
    if (p == std::string::npos || p < 5 || name[0] != '?') return 0;
    const std::string verb = name.substr(1, 3), field = name.substr(4, p - 4);
    if (verb != "get" && verb != "set") return 0;
    if (verb == "set" && name.find("CvWString") != std::string::npos) return 0;
    for (int i = 0; i < (int)(sizeof f / sizeof f[0]); ++i) {
        if (field != f[i].name) continue;
        int at = getter_offset(find_symbol(s, f[i].block ? "?getPitbossTurnTime@CvInitCore@@QBEHXZ" : "?getType@CvInitCore@@QBE?AW4GameType@@XZ"));
        if (at < 0) return 0;
        at += (f[i].block ? 0 : 4 + 4 * 28 + 4) + 4 * f[i].index;
        BYTE set[] = { 0x8b,0x44,0x24,4, 0x89,0x81,0,0,0,0, 0xc2,4,0 }, get[] = { 0x8b,0x81,0,0,0,0, 0xc3 };
        memcpy(set + 6, &at, 4); memcpy(get + 2, &at, 4);
        return verb == "set" ? make_code(s, set, sizeof set) : make_code(s, get, sizeof get);
    }
    return 0;
}

/* Inline in every DLL; CvDLLEntity is a vtable and this one pointer. */
inline void __fastcall set_entity(void* self, void*, void* entity) { ((void**)self)[1] = entity; }

inline FARPROC proc(HMODULE h, const char* name)
{
    DllSymbols& s = dll_symbols();
    if (h != s.dll) return GetProcAddress(h, name);
    const char* map = strstr(name, "@CvMap@@");
    if (!map) if (FARPROC p = GetProcAddress(h, name)) return p;
    std::map<std::string, void*>::iterator known = s.made.find(name);
    if (known != s.made.end()) return (FARPROC)known->second;
    void* p = 0;
    if (map) {                          /* what getMap() returned may be the stand-in */
        std::string outer = name;
        outer.replace(map - name, 8, "@CvMapExternal@@");
        p = find_symbol(s, outer);
    }
    if (!p) p = find_symbol(s, name);
    if (!p) p = behind_globals(s, name);
    if (!p) p = setup_field(s, name);
    if (!p && !strcmp(name, "?setEntity@CvDLLEntity@@QAEXPAVCvEntity@@@Z")) p = (void*)&set_entity;
    if (!p) { const std::string o = other_const(name); if (!o.empty()) p = find_symbol(s, o); }
    s.made[name] = p;
    return (FARPROC)p;
}

/* For crash reports: the function an address lies in, and how far. */
inline std::string name_of(const void* address)
{
    DllSymbols& s = dll_symbols();
    if (!s.dll) return std::string();
    if (!s.tried) load_symbols(s, true);
    const DWORD rva = (DWORD)((const BYTE*)address - (const BYTE*)s.dll);
    if (s.names.empty()) load_symbols(s, true);
    std::map<DWORD, std::string>::iterator i = s.names.upper_bound(rva);
    if (i == s.names.begin()) return std::string();
    --i;
    char more[24];
    _snprintf(more, sizeof more, "+0x%lx", (unsigned long)(rva - i->first));
    return i->second + more;
}

/* Once, for the rules DLL. */
inline void use_dll(HMODULE h) { dll_symbols().dll = h; }

} /* namespace cv4 */
#endif
