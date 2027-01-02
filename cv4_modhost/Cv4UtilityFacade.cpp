#include "Cv4ProgramDir.h"
#include "Cv4UtilityFacade.h"
#include "cv4_gamesetup.h"
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>   /* _msize */
#include <string>
#include <map>
#include <windows.h>
#include "pugixml.hpp"
#include "cv4_tlog.h"   /* MUST be last: timestamps all fprintf(stderr,...) incl. DLL logMsg */

/* ── Host-local memory allocators ────────────────────────────────────── */

void  Cv4UtilityFacade::delMem(void* p) { free(p); }
void* Cv4UtilityFacade::newMem(size_t size) { return malloc(size); }
void  Cv4UtilityFacade::delMem(void* p, const char*, int) { free(p); }
void* Cv4UtilityFacade::newMem(size_t size, const char*, int) { return malloc(size); }
void  Cv4UtilityFacade::delMemArray(void* p, const char*, int) { free(p); }
/* Plain malloc — no slack, no zero-init. Slack was a band-aid hiding the
 * real corruption from diagnosis. With PageHeap enabled on cv4_modhost.exe
 * an out-of-bounds write will trap AT the write instead of later at free,
 * pinpointing the actual offender. */
void* Cv4UtilityFacade::newMemArray(size_t size, const char*, int) {
    return malloc(size);
}
void* Cv4UtilityFacade::reallocMem(void* a, unsigned int n, const char*, int) {
    return realloc(a, n);
}
unsigned int Cv4UtilityFacade::memSize(void* p) {
    /* The DLL uses this for realloc sizing in some code paths. Returning 0
     * causes the caller to allocate zero bytes then overflow → heap
     * corruption. _msize asks msvcr71 for the actual block size. */
    return p ? (unsigned int)_msize(p) : 0;
}

/* ── Host-local logging ─────────────────────────────────────────────── */

void Cv4UtilityFacade::logMsg(const char* pLogFileName, const char* pBuf,
                              bool bWriteToConsole, bool /*bTimeStamp*/)
{
    /* The AI auto-play floods these per-random-call (RandomLogger, BBAI, etc.) —
     * thousands of lines/sec through fprintf(stderr) starves the IPC/update loop
     * and bloats the log to binary. Drop the known high-volume channels; keep
     * the rest for diagnostics. */
    if (pLogFileName) {
        if (strstr(pLogFileName, "RandomLogger") ||
            strstr(pLogFileName, "BBAILog")      ||
            strstr(pLogFileName, "sync")         ||
            strstr(pLogFileName, "MPLog"))
            return;
    }
    if (!pLogFileName || !pBuf) return;
    if (dllLogs()) {
        /* Each log in its own file, as the original keeps them. */
        static std::map<std::string, FILE*> files;
        std::map<std::string, FILE*>::iterator it = files.find(pLogFileName);
        if (it == files.end()) {
            std::string name(pLogFileName);
            for (size_t i = 0; i < name.size(); ++i) if (strchr("\\/:*?\"<>|", name[i])) name[i] = '_';
            CreateDirectoryA(dllLogDir().c_str(), NULL);
            it = files.insert(std::make_pair(std::string(pLogFileName), fopen((dllLogDir() + name).c_str(), "a"))).first;
        }
        if (it->second) {
            fputs(pBuf, it->second);
            if (pBuf[0] && pBuf[strlen(pBuf) - 1] != '\n') fputc('\n', it->second);
            fflush(it->second);
        }
        return;
    }
    /* Not asked for: only what tells of a fault in the mod's files. */
    if (strcmp(pLogFileName, "xml.log") && strcmp(pLogFileName, "assert.log") && strcmp(pLogFileName, "save_corrupt.log")) return;
    fprintf(stderr, "[dll/%s] %s%s", pLogFileName, pBuf,
            (pBuf[0] && pBuf[strlen(pBuf)-1] != '\n') ? "\n" : "");
    (void)bWriteToConsole;
}

const char* Cv4UtilityFacade::getModName(bool /*bFullPath*/) const {
    if (cv4replays::naming()) return cv4saves::modName().c_str();    /* a replay is signed with it */
    /* The mod's folder is already the "program folder" (Cv4ProgramDir.h). Not NULL:
     * the DLL makes a string of it. */
    return cv4progdir::ownReader() ? cv4progdir::modName().c_str() : "";
}

const char* Cv4UtilityFacade::getDLLPath() const {
    return "";
}

/* ── GameText (TXT_KEY -> English) ───────────────────────────────────────
 * The DLL routes ALL translated text through gDLL->getText() — every
 * info.getDescription(), every screen column header, every label. Returning
 * the raw tag (or empty) is why the 3D HUD/advisor screens render with no
 * names or headers. We parse the CIV4GameText XML ourselves (same files the
 * EXE would load) into a wstring map and serve real translations from it.
 * Loaded once, lazily, on first getText(). Mirrors ui_bootstrap.py's Python
 * translator so both the C++ path (getDescription) and the Python path
 * (CyTranslator().getText) resolve identically. */
static std::wstring _utf8_to_w(const char* s) {
    if (!s || !*s) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w;
    w.resize(n - 1);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

static void _scan_gametext_dir(const std::string& dir,
                               std::map<std::wstring, std::wstring>& m,
                               bool byName = false) {   /* only *GameText*.xml */
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.') continue;
        std::string full = dir + "\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            _scan_gametext_dir(full, m, byName);
            continue;
        }
        size_t L = full.size();
        if (L < 5) continue;
        std::string ext = full.substr(L - 4);
        if (ext != ".xml" && ext != ".XML" && ext != ".Xml") continue;
        if (byName) {
            std::string n = fd.cFileName;
            for (size_t i = 0; i < n.size(); ++i) n[i] = (char)tolower((unsigned char)n[i]);
            if (n.find("gametext") == std::string::npos) continue;
        }
        pugi::xml_document doc;
        /* pugixml auto-detects the ISO-8859-1 declaration and transcodes the
         * node text to UTF-8 (char mode); we widen with CP_UTF8 below. */
        if (!doc.load_file(full.c_str())) continue;
        pugi::xml_node root = doc.first_child();
        while (root && !root.child("TEXT")) root = root.next_sibling();
        for (pugi::xml_node t = root.child("TEXT"); t; t = t.next_sibling("TEXT")) {
            const char* tag = t.child_value("Tag");
            if (!tag || !*tag) continue;
            pugi::xml_node eng = t.child("English");
            const char* val = "";
            if (eng) {
                pugi::xml_node tx = eng.child("Text");     /* <English><Text>..</Text>.. */
                if (!tx) tx = eng.child("TEXT");            /* Final Frontier */
                if (tx) val = tx.child_value();
                else    val = eng.child_value();
            }
            if (!val || !*val) continue;
            m[_utf8_to_w(tag)] = _utf8_to_w(val);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* The folders the texts come from: mod, expansion, base game. */
static std::string g_root[3];
extern "C" void cv4_util_set_roots(const char* mod, const char* bts, const char* base)
{
    g_root[0] = mod; g_root[1] = bts; g_root[2] = base;
}

static const std::map<std::wstring, std::wstring>& _gametext() {
    static std::map<std::wstring, std::wstring> m;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        const std::string R = g_root[2], bts = g_root[1], mod = g_root[0];
        /* vanilla -> warlords -> bts -> mod; mod loaded LAST so its overrides win */
        _scan_gametext_dir(R + "/Assets/XML/Text", m);
        _scan_gametext_dir(R + "/Warlords/Assets/XML/Text", m);
        _scan_gametext_dir(bts + "/Assets/XML/Text", m);
        _scan_gametext_dir(mod + "/Assets/XML/Text", m);
        _scan_gametext_dir(mod + "/Assets/XML/GameText", m);       /* Caveman2Cosmos */
        /* The modules keep their texts beside their other files. */
        _scan_gametext_dir(mod + "/Assets/Modules", m, true);
        fprintf(stderr, "[getText] loaded %u GameText keys\n", (unsigned)m.size());
    }
    return m;
}

/* Variadic class-return — compiler handles the cdecl-variadic ABI through the
 * virtual override. Look the tag up in the GameText map; return the real
 * translation if present, else fall back to the tag itself (NON-EMPTY: an
 * empty CvWString makes the DLL's `len+1` sizing allocate 1 wchar then overrun).
 */
/* Shared GameText lookup: real translation if the tag is in the map, else the
 * tag itself (NON-EMPTY -- an empty CvWString makes the DLL's len+1 sizing
 * allocate 1 wchar then overrun). Used by both getText and getObjectText. */
static CvWString _gtLookup(const CvWString& szIDTag) {
    const std::map<std::wstring, std::wstring>& m = _gametext();
    std::map<std::wstring, std::wstring>::const_iterator it = m.find(szIDTag);
    if (it != m.end() && !it->second.empty())
        return CvWString(it->second.c_str());
    return szIDTag;
}

/* One of several forms of a word: "Warrior:Warriors", form 0 or 1. Text with a
 * space after the colon is a sentence, not a list of forms. */
static std::wstring _gtForm(const std::wstring& s, unsigned form)
{
    if (s.find(L':') == std::wstring::npos || s.find(L": ") != std::wstring::npos ||
        s.find(L'<') != std::wstring::npos || s.find(L'[') != std::wstring::npos) return s;
    std::wstring part, first;
    unsigned n = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i < s.size() && s[i] != L':') { part += s[i]; continue; }
        if (n == 0) first = part;
        if (n++ == form && !part.empty()) return part;
        part.erase();
    }
    return first.empty() ? s : first;
}

/* An argument string, translated if it is a text key. The DLL sometimes passes
 * fewer arguments than the text has placeholders, so the pointer may be junk. */
static std::wstring _gtArg(const wchar_t* p, unsigned form)
{
    if (!p || (size_t)p < 0x10000 || IsBadStringPtrW(p, 8192)) return std::wstring();
    std::wstring s(p);
    if (s.size() < 128 && s.find(L' ') == std::wstring::npos)
        s = _gtLookup(CvWString(s.c_str())).c_str();
    return _gtForm(s, form);
}

/* Civ4 text placeholders: %s1_Name string, %d2_Num number, %D3_Change signed
 * number, %f4 decimal, %F4 a text icon's character code, %s1:2_Name second form of the string,
 * [NUM1:turn:turns] singular or plural by argument 1. The name may also stand
 * in brackets, so that letters can follow it: %[s3_leader]'s, %[s2_adj]e. */
struct GtArg { wchar_t type; int i; double f; const wchar_t* s; };

static bool _gtPlace(const std::wstring& t, size_t i, wchar_t* type, int* arg)
{
    if (i + 2 >= t.size() || t[i] != L'%') return false;
    if (t[i + 1] == L'[') {
        if (i + 4 >= t.size() || t.find(L']', i) == std::wstring::npos) return false;
        ++i;
    }
    const wchar_t c = t[i + 1], d = t[i + 2];
    if (!(c == L's' || c == L'd' || c == L'D' || c == L'f' || c == L'F' || c == L'c')) return false;
    if (d < L'1' || d > L'9') return false;
    *type = c; *arg = d - L'1';
    return true;
}

/* Where the blank's name ends: "_Name", or right after the number as in
 * %s1Unit_Name and %s2PromotionName. Not in %d1HP or %d1s. */
static size_t _gtNameEnd(const std::wstring& t, size_t i)
{
    size_t e = i;
    bool line = false;
    while (e < t.size() && (iswalnum(t[e]) || t[e] == L'_')) { if (t[e] == L'_') line = true; ++e; }
    if (e == i) return i;
    return line || (e > i + 1 && iswupper(t[i]) && iswlower(t[i + 1])) ? e : i;
}

static std::wstring _gtFormat(const std::wstring& t, __builtin_va_list ap)
{
    GtArg args[9];
    int n = 0, k;
    wchar_t c;
    memset(args, 0, sizeof args);
    for (size_t i = 0; i < t.size(); ++i)
        if (_gtPlace(t, i, &c, &k)) { args[k].type = c; if (k + 1 > n) n = k + 1; }
    if (n == 0) return t;
    for (k = 0; k < n; ++k) {
        if (args[k].type == L's') args[k].s = __builtin_va_arg(ap, const wchar_t*);
        else if (args[k].type == L'f') args[k].f = __builtin_va_arg(ap, double);
        else args[k].i = __builtin_va_arg(ap, int);
    }
    std::wstring out;
    wchar_t b[64];
    for (size_t i = 0; i < t.size(); ) {
        if (_gtPlace(t, i, &c, &k)) {
            const bool boxed = t[i + 1] == L'[';
            i += boxed ? 4 : 3;
            unsigned form = 0;
            if (i + 1 < t.size() && t[i] == L':' && t[i + 1] >= L'0' && t[i + 1] <= L'9') {
                form = t[i + 1] - L'0'; i += 2;
                if (form) --form;
            }
            if (boxed) i = t.find(L']', i) + 1;
            else i = _gtNameEnd(t, i);
            if (c == L's') out += _gtArg(args[k].s, form);
            else if (c == L'f') {
                _snwprintf(b, 63, L"%.2f", args[k].f); b[63] = 0;
                std::wstring f(b);
                while (!f.empty() && f[f.size() - 1] == L'0') f.erase(f.size() - 1);
                if (!f.empty() && f[f.size() - 1] == L'.') f.erase(f.size() - 1);
                out += f;
            }
            else if (c == L'F' || c == L'c') { if (args[k].i > 0) out += (wchar_t)args[k].i; }
            else { _snwprintf(b, 63, c == L'D' ? L"%+d" : L"%d", args[k].i); b[63] = 0; out += b; }
            continue;
        }
        if (t[i] == L'%' && i + 1 < t.size() && t[i + 1] == L'%') { out += L'%'; i += 2; continue; }
        if (t.compare(i, 4, L"[NUM") == 0 && i + 5 < t.size() && t[i + 5] == L':') {
            const size_t mid = t.find(L':', i + 6), end = t.find(L']', i);
            k = t[i + 4] - L'1';
            if (end != std::wstring::npos && mid < end && k >= 0 && k < n) {
                const int v = args[k].i < 0 ? -args[k].i : args[k].i;
                out += v == 1 ? t.substr(i + 6, mid - i - 6) : t.substr(mid + 1, end - mid - 1);
                i = end + 1;
                continue;
            }
        }
        out += t[i++];
    }
    return out;
}

CvWString Cv4UtilityFacade::getText(CvWString szIDTag, ...) {
    const std::wstring t = _gtLookup(szIDTag).c_str();
    if (t.find(L'%') == std::wstring::npos) return CvWString(t.c_str());
    /* The builtin, not the VC7.1 header macro: that one takes the address of a
     * copy under clang -O2 and reads garbage. */
    __builtin_va_list ap;
    __builtin_va_start(ap, szIDTag);
    const std::wstring out = _gtFormat(t, ap);
    __builtin_va_end(ap);
    return CvWString(out.empty() ? L" " : out.c_str());
}

/* CvInfoBase::getDescription() -> gDLL->getObjectText(textKey, form), NOT getText.
 * This is the path nearly every info name uses (units/buildings/techs/etc.), so
 * without this override all those names render empty in the HUD/advisors. uiForm
 * selects a gender/plural variant. */
CvWString Cv4UtilityFacade::getObjectText(CvWString szIDTag, uint uiForm,
                                          bool /*bNoSubs*/) {
    return CvWString(_gtForm(_gtLookup(szIDTag).c_str(), uiForm).c_str());
}

uint Cv4UtilityFacade::getNumForms(CvWString szIDTag)
{
    const std::wstring s = _gtLookup(szIDTag).c_str();
    if (_gtForm(s, 0) == s) return 1;
    uint n = 1;
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == L':') ++n;
    return n;
}

/* Narrow-key GameText lookup for the Python shim (_cv4host.get_text, which
 * backs CyTranslator().getText). Deliberately shares _gtLookup so a map
 * script and the DLL resolve a TXT_KEY to the same string. The returned
 * pointer is into a static buffer — the shim copies it into a Python
 * unicode object immediately. */
extern "C" const wchar_t* cv4_gametext_lookup(const char* key)
{
    static std::wstring out;
    if (!key) { out.clear(); return out.c_str(); }
    std::wstring wide;
    for (const char* p = key; *p; ++p)
        wide += (wchar_t)(unsigned char)*p;   /* keys are pure ASCII */
    out = _gtLookup(CvWString(wide.c_str()));
    return out.c_str();
}

/* ── Map-script identity ─────────────────────────────────────────────────
 * Directories the host will look in for <name>.py. Registered from main
 * alongside the XML search roots so nothing here hardcodes an install
 * path. */
static std::vector<std::string> g_map_dirs;

extern "C" void cv4_util_add_map_dir(const char* dir)
{
    if (!dir || !dir[0]) return;
    g_map_dirs.push_back(std::string(dir));
    fprintf(stderr, "[map] script dir[%u] = %s\n",
            (unsigned)g_map_dirs.size() - 1, dir);
}

extern "C" const char* cv4_util_map_dir(unsigned i)
{
    return (i < g_map_dirs.size()) ? g_map_dirs[i].c_str() : 0;
}

extern "C" unsigned cv4_util_map_dir_count()
{
    return (unsigned)g_map_dirs.size();
}

/* Resolve <name>.py across the registered map directories. */
extern "C" bool cv4_util_find_map_script(const char* name, char* out, unsigned outsz)
{
    if (!name || !name[0]) return false;
    for (size_t i = 0; i < g_map_dirs.size(); ++i) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path, "%s\\%s.py", g_map_dirs[i].c_str(), name);
        path[sizeof path - 1] = 0;
        DWORD attr = GetFileAttributesA(path);
        if (attr != INVALID_FILE_ATTRIBUTES &&
            !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            if (out && outsz) { lstrcpynA(out, path, (int)outsz); }
            return true;
        }
    }
    return false;
}

/* The map script the setup screen chose. CvMapGenerator::generateRandomMap
 * logs it; more importantly CvInitCore keeps its own copy which we set via
 * the exported setMapScriptName, and this getter must agree with it. */
CvWString Cv4UtilityFacade::getMapScriptName()
{
    static std::wstring wide;
    const std::string& s = cv4setup::current().script;
    wide.clear();
    for (size_t i = 0; i < s.size(); ++i)
        wide += (wchar_t)(unsigned char)s[i];
    return CvWString(wide.c_str());
}

/* True for a WorldBuilder scenario file rather than a generated map.
 * CvInitCore::getWBMapScript() gates custom-map-option refresh on this, so
 * answering "yes" would suppress every script's user options. We only ever
 * hand it a .py module stem, so: no. */
bool Cv4UtilityFacade::isDescFileName(const char* szFileName)
{
    if (!szFileName || !szFileName[0]) return false;
    size_t n = strlen(szFileName);
    /* Match retail's meaning: a .CivBeyondSwordWBSave-style description
     * file. Anything without that extension is a Python map script. */
    const char* ext = strrchr(szFileName, '.');
    if (!ext) return false;
    (void)n;
    return (_stricmp(ext, ".CivBeyondSwordWBSave") == 0 ||
            _stricmp(ext, ".CivWarlordsWBSave")   == 0 ||
            _stricmp(ext, ".CivBeyondSwordSave")  == 0);
}

/* Does a Python map script by this name exist? CvInitCore::
 * refreshCustomMapOptions asks this before querying the script for its
 * user-defined options, so a false answer means the setup screen's map
 * options are silently ignored. */
bool Cv4UtilityFacade::pythonMapExists(const char* szMapName)
{
    bool found = cv4_util_find_map_script(szMapName, 0, 0);
    if (!found)
        fprintf(stderr, "[map] pythonMapExists('%s') = false\n",
                szMapName ? szMapName : "(null)");
    return found;
}

/* time-pacing fix — must be non-zero (SDK uses as divisor in
 * setInitialItems' starting-plot search). Sensible defaults match what
 * an engine-driven CvGame::update at 4Hz would imply. */
int   Cv4UtilityFacade::getMillisecsPerTurn() { return 250;  }
float Cv4UtilityFacade::getSecsPerTurn()      { return 0.25f; }
int   Cv4UtilityFacade::getTurnsPerSecond()   { return 4;    }
int   Cv4UtilityFacade::getTurnsPerMinute()   { return 240;  }


/* ── Player commands (single-player loopback) ─────────────────────────── */

/* The DLL's CvMessageData vtable. The class itself is only declared here. */
struct MessageVt
{
    virtual ~MessageVt() {}
    virtual void Debug(char*) = 0;
    virtual void Execute() = 0;
};

void Cv4UtilityFacade::sendMessageData(CvMessageData* pData)
{
    if (pData) m_messages.push_back(pData);
}

/* No C++ objects here: SEH and unwinding don't mix in one function. */
static bool run_message(MessageVt* m)
{
    __try { m->Execute(); delete m; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[msg] player command RAISED 0x%08lx\n", GetExceptionCode());
        return false;
    }
}

void Cv4UtilityFacade::pumpMessages()
{
    /* A command may send further ones; they run in the same pass, in order.
     * The cap only guards against a command that keeps re-sending itself. */
    for (size_t i = 0; i < m_messages.size() && i < 1000; ++i)
        run_message((MessageVt*)m_messages[i]);
    m_messages.clear();
}

int Cv4UtilityFacade::getSymbolID(int iID) { return m_iface->getSymbolID(iID); }
void Cv4UtilityFacade::setSymbolID(int iID, int iValue)
{
    if (!cv4progdir::ownReader() || iID < 0 || iID > 255) return;
    std::vector<int>& v = symbolIds();
    if ((int)v.size() <= iID) v.resize(iID + 1);
    v[iID] = iValue;
}

static void* globals_of_dll()
{
    typedef void* (__cdecl *Get)();
    Get g = (Get)cv4replays::fn("?getInstance@CvGlobals@@SAAAV1@XZ");
    return g ? g() : 0;
}

int Cv4UtilityFacade::loadReplays(std::vector<CvReplayInfo*>& list)
{
    void* g = globals_of_dll();
    return g ? cv4replays::load(list, g) : 0;
}

/* "Game Details". The password comes as its hash; an empty name changes nothing. */
void Cv4UtilityFacade::sendGameInfo(const CvWString& szGameName, const CvWString& szAdminPassword)
{
    typedef void* (__thiscall *Core)(void*);
    typedef void  (__thiscall *SetName)(void*, const CvWString&);
    typedef void  (__thiscall *SetPassword)(void*, const CvWString&, bool);
    Core core = (Core)cv4replays::fn("?getInitCore@CvGlobals@@QAEAAVCvInitCore@@XZ");
    SetName name = (SetName)cv4replays::fn("?setGameName@CvInitCore@@QAEXABVCvWString@@@Z");
    SetPassword word = (SetPassword)cv4replays::fn("?setAdminPassword@CvInitCore@@QAEXABVCvWString@@_N@Z");
    void* g = globals_of_dll();
    if (!g || !core || !name || !word) return;
    if (!szGameName.empty()) name(core(g), szGameName);
    word(core(g), szAdminPassword, false);
    m_iface->makeInterfaceDirty();
}
