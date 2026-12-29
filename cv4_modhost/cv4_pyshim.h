/* cv4_pyshim.h — the `_cv4host` Python extension module.
 *
 * WHY THIS EXISTS
 * ---------------
 * Civ4's Python surface is published from TWO places, and only one of them
 * is the mod DLL:
 *
 *   DLL (boost.python, already available to us): CyGlobalContext, CyGame,
 *   CyMap, CyPlot, CyUnit, CyCity, CyArea, CyPlayer, CyTeam, CyInfo*, ...
 *
 *   RETAIL EXE (gone — we are the EXE now): CyFractal, CyTranslator,
 *   CyEngine, CyPythonMgr. None of these appear anywhere in the DLL: the
 *   SDK has no CyFractal*.cpp / CyTranslator*.cpp / CyEngine*.cpp, and the
 *   shipped CvGameCoreDLL.dll contains none of those strings.
 *
 * That second list is not optional trivia — a map script cannot generate a
 * map without CyFractal. ErebusContinent.py + MapScriptTools.py between
 * them construct 12 CyFractal objects and take 30-odd height samples off
 * them; that IS the terrain. So running a real map script means providing
 * these four ourselves.
 *
 * CyFractal is the only one that needs native backing, and happily
 * CvFractal lives in the DLL and every method we need is DllExport and
 * flagged "Exposed to Python" — retail's CyFractal was a thin wrapper over
 * exactly these entry points. So we wrap the REAL fractal generator rather
 * than reimplementing diamond-square and hoping it matches.
 *
 * MECHANISM: Py_InitModule4 (what the Py_InitModule macro expands to) is a
 * plain export of python24.dll, so we can register a module with a
 * PyMethodDef table through GetProcAddress alone — no python24 import lib,
 * no boost.python template instantiation under clang against 1.32-era
 * headers. Arguments are pulled out by hand with PySequence_GetItem rather
 * than PyArg_ParseTuple, deliberately: PyArg_ParseTuple is variadic and
 * clang -O2 has already burned this project once on hand-rolled va_list
 * argument passing.
 *
 * The Python-visible classes (CyFractal etc.) are thin wrappers around
 * these free functions, written in cv4_mapenv.py — object semantics belong
 * in Python where they are readable and hot-editable, not here.
 *
 * RANDOMNESS: CyFractal.fracInit takes a CyRandom (the game's map rand).
 * We cannot unwrap a boost.python object to its CvRandom* without boost
 * headers and a stable holder layout, and CvGame::getMapRand() is inline —
 * not exported — so it can't be fetched directly either. Instead we own a
 * CvRandom seeded from CvInitCore::getMapRandSeed(), the same seed retail
 * feeds the map rand, and ignore the Python-side rand argument. Maps are
 * therefore deterministic per seed for US, but the draw sequence
 * interleaves differently with the DLL's own map-rand draws than retail's
 * does, so the same seed will not reproduce a retail map byte-for-byte.
 * That is a known, contained trade-off: generation is correct and varied,
 * just not retail-identical.
 */
#ifndef CV4_MODHOST_PYSHIM_H
#define CV4_MODHOST_PYSHIM_H

#include "Cv4DllProc.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <string>
#include <vector>

#include "cv4_py.h"

namespace cv4shim {

/* GameText lookup, implemented in Cv4UtilityFacade.cpp — the SAME map the
 * DLL's gDLL->getText() resolves against, so a TXT_KEY means the same thing
 * to a map script (CyTranslator) as it does to the DLL. Returns a pointer to
 * a caller-transient buffer; copy before the next call. */
extern "C" const wchar_t* cv4_gametext_lookup(const char* key);

/* Python 2.4's PYTHON_API_VERSION. Py_InitModule4 rejects a mismatch, so
 * this must track the interpreter we host (python24.dll). */
enum { kPythonApiVersion = 1012 };
enum { kMethVarargs = 0x0001 };

typedef PyObject* (__cdecl *PyCFunc)(PyObject* self, PyObject* args);

struct MethodDef
{
    const char* ml_name;
    PyCFunc     ml_meth;
    int         ml_flags;
    const char* ml_doc;
};

/* ── Host state ──
 * POD + explicit init so no static-init guard is emitted (msvcr71 lacks the
 * threadsafe-statics helper). */
struct State
{
    bool     inited;
    HMODULE  dll;

    /* CvFractal, all __thiscall. `CvRandom&` is an ordinary pointer at the
     * ABI level, so it types as void*. */
    void  (__thiscall *fracCtor)(void*);
    void  (__thiscall *fracDtor)(void*);
    void  (__thiscall *fracInit)(void*, int, int, int, void*, int, void*, int, int);
    void  (__thiscall *fracInitHinted)(void*, int, int, int, void*,
                                       const unsigned char*, int, int, void*, int, int);
    int   (__thiscall *fracHeight)(void*, int, int);
    int   (__thiscall *fracHeightPct)(void*, int);

    /* CvRandom */
    void  (__thiscall *randCtor)(void*);
    void  (__thiscall *randInit)(void*, unsigned int);

    void*                 rand;       /* our owned CvRandom */
    std::vector<void*>*   fractals;   /* handle -> CvFractal* (0 = freed) */
    unsigned              seed;
};

inline State* st()
{
    static State s;
    if (!s.inited) { memset(&s, 0, sizeof s); s.inited = true; }
    return &s;
}

/* CvFractal is a vptr + 10 ints + 1 pointer (~48 bytes); CvRandom is a vptr
 * + a seed. We allocate zeroed slabs rather than trusting a compile-time
 * sizeof we cannot verify against the shipped binary — the same approach
 * main.cpp already uses for CvXMLLoadUtility. Zeroed also happens to be the
 * safe initial state for CvRandom's optional thread-check flag. */
enum { kFractalSlab = 256, kRandomSlab = 256 };

inline void setDll(HMODULE h)
{
    State* s = st();
    s->dll = h;
    if (!h) return;
    #define CV4SH_R(field, mangled)                                            \
        do { *(FARPROC*)&s->field = cv4::proc(h, mangled);                \
             if (!s->field)                                                    \
                 fprintf(stderr, "[shim] missing export %s\n", mangled);       \
        } while (0)
    CV4SH_R(fracCtor,       "??0CvFractal@@QAE@XZ");
    CV4SH_R(fracDtor,       "??1CvFractal@@UAE@XZ");
    CV4SH_R(fracInit,       "?fracInit@CvFractal@@QAEXHHHAAVCvRandom@@HPAV1@HH@Z");
    CV4SH_R(fracInitHinted, "?fracInitHinted@CvFractal@@QAEXHHHAAVCvRandom@@PAEHHPAV1@HH@Z");
    CV4SH_R(fracHeight,     "?getHeight@CvFractal@@QAEHHH@Z");
    CV4SH_R(fracHeightPct,  "?getHeightFromPercent@CvFractal@@QAEHH@Z");
    CV4SH_R(randCtor,       "??0CvRandom@@QAE@XZ");
    CV4SH_R(randInit,       "?init@CvRandom@@QAEXK@Z");
    #undef CV4SH_R
}

/* Seed (or reseed) the fractal random source. Called from the boot path
 * once CvInitCore knows the map seed. */
inline void seedRandom(unsigned int seed)
{
    State* s = st();
    if (!s->rand) {
        s->rand = calloc(1, kRandomSlab);
        if (!s->rand) return;
        if (s->randCtor) s->randCtor(s->rand);
    }
    s->seed = seed;
    if (s->randInit) s->randInit(s->rand, seed);
    fprintf(stderr, "[shim] fractal random seeded with 0x%08x\n", seed);
}

/* ── Argument helpers (no variadics) ── */

inline int argCount(PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok || !args) return 0;
    int n = a->SequenceSize(args);
    if (n < 0) { a->ErrClear(); return 0; }
    return n;
}

inline bool argLong(PyObject* args, int i, long* out, long dflt)
{
    cv4py::Api* a = cv4py::api();
    *out = dflt;
    if (!a->ok || !args) return false;
    if (i >= argCount(args)) return false;
    PyObject* o = a->SequenceGetItem(args, i);
    if (!o) { a->ErrClear(); return false; }
    bool ok = cv4py::toLong(o, out);
    a->DecRef(o);
    if (!ok) *out = dflt;
    return ok;
}

inline PyObject* retNone()
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return 0;
    a->IncRef(a->None);
    return a->None;
}

inline PyObject* retLong(long v)
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return 0;
    return a->IntFromLong(v);
}

/* Resolve a fractal handle to its CvFractal*, or 0. */
inline void* frac(long handle)
{
    State* s = st();
    if (!s->fractals) return 0;
    if (handle < 0 || (size_t)handle >= s->fractals->size()) return 0;
    return (*s->fractals)[(size_t)handle];
}

/* ── Exposed functions ── */

inline PyObject* __cdecl fn_fractal_new(PyObject*, PyObject*)
{
    State* s = st();
    if (!s->fracCtor) return retLong(-1);
    if (!s->fractals) s->fractals = new std::vector<void*>();
    void* f = calloc(1, kFractalSlab);
    if (!f) return retLong(-1);
    s->fracCtor(f);
    /* Reuse a freed slot so a script that churns fractals per-region
     * doesn't grow the table without bound. */
    for (size_t i = 0; i < s->fractals->size(); ++i) {
        if (!(*s->fractals)[i]) { (*s->fractals)[i] = f; return retLong((long)i); }
    }
    s->fractals->push_back(f);
    return retLong((long)(s->fractals->size() - 1));
}

inline PyObject* __cdecl fn_fractal_free(PyObject*, PyObject* args)
{
    State* s = st();
    long h = -1;
    argLong(args, 0, &h, -1);
    void* f = frac(h);
    if (f) {
        if (s->fracDtor) s->fracDtor(f);
        free(f);
        (*s->fractals)[(size_t)h] = 0;
    }
    return retNone();
}

/* fractal_init(handle, xs, ys, grain, flags, riftsHandle, xExp, yExp)
 * riftsHandle < 0 means no rifts (the pRifts=NULL default). */
inline PyObject* __cdecl fn_fractal_init(PyObject*, PyObject* args)
{
    State* s = st();
    long h, xs, ys, grain, flags, rifts, xe, ye;
    argLong(args, 0, &h,     -1);
    argLong(args, 1, &xs,     0);
    argLong(args, 2, &ys,     0);
    argLong(args, 3, &grain,  0);
    argLong(args, 4, &flags,  0);
    argLong(args, 5, &rifts, -1);
    argLong(args, 6, &xe,     7);   /* DEFAULT_FRAC_X_EXP */
    argLong(args, 7, &ye,     6);   /* DEFAULT_FRAC_Y_EXP */

    void* f = frac(h);
    if (!f || !s->fracInit || !s->rand) {
        fprintf(stderr, "[shim] fractal_init(%ld): unavailable "
                        "(f=%p init=%p rand=%p)\n",
                h, f, (void*)s->fracInit, s->rand);
        return retNone();
    }
    s->fracInit(f, (int)xs, (int)ys, (int)grain, s->rand, (int)flags,
                frac(rifts), (int)xe, (int)ye);
    return retNone();
}

/* fractal_init_hinted(handle, xs, ys, grain, flags, hintsSeq, xExp, yExp) */
inline PyObject* __cdecl fn_fractal_init_hinted(PyObject*, PyObject* args)
{
    State* s = st();
    cv4py::Api* a = cv4py::api();
    long h, xs, ys, grain, flags, xe, ye;
    argLong(args, 0, &h,     -1);
    argLong(args, 1, &xs,     0);
    argLong(args, 2, &ys,     0);
    argLong(args, 3, &grain,  0);
    argLong(args, 4, &flags,  0);
    argLong(args, 6, &xe,     7);
    argLong(args, 7, &ye,     6);

    void* f = frac(h);
    if (!f || !s->fracInitHinted || !s->rand || !a->ok) return retNone();

    std::vector<unsigned char> hints;
    if (argCount(args) > 5) {
        PyObject* seq = a->SequenceGetItem(args, 5);
        if (seq) {
            std::vector<long> v;
            if (cv4py::toLongVector(seq, &v, 0)) {
                hints.reserve(v.size());
                for (size_t i = 0; i < v.size(); ++i)
                    hints.push_back((unsigned char)(v[i] & 0xff));
            }
            a->DecRef(seq);
        } else a->ErrClear();
    }
    s->fracInitHinted(f, (int)xs, (int)ys, (int)grain, s->rand,
                      hints.empty() ? (const unsigned char*)0 : &hints[0],
                      (int)hints.size(), (int)flags, (void*)0,
                      (int)xe, (int)ye);
    return retNone();
}

inline PyObject* __cdecl fn_fractal_height(PyObject*, PyObject* args)
{
    State* s = st();
    long h, x, y;
    argLong(args, 0, &h, -1);
    argLong(args, 1, &x,  0);
    argLong(args, 2, &y,  0);
    void* f = frac(h);
    if (!f || !s->fracHeight) return retLong(0);
    return retLong(s->fracHeight(f, (int)x, (int)y));
}

inline PyObject* __cdecl fn_fractal_height_pct(PyObject*, PyObject* args)
{
    State* s = st();
    long h, pct;
    argLong(args, 0, &h,   -1);
    argLong(args, 1, &pct,  0);
    void* f = frac(h);
    if (!f || !s->fracHeightPct) return retLong(0);
    return retLong(s->fracHeightPct(f, (int)pct));
}

/* host_log(msg) — map-generation diagnostics land in modhost's stderr
 * alongside the DLL's own boot trace, which is the only place they are
 * useful when a script fails halfway through generating a map. */
inline PyObject* __cdecl fn_host_log(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    if (a->ok && argCount(args) > 0) {
        PyObject* o = a->SequenceGetItem(args, 0);
        if (o) {
            std::string s;
            if (cv4py::toNarrow(o, &s))
                fprintf(stderr, "[pymap] %s\n", s.c_str());
            a->DecRef(o);
        } else a->ErrClear();
    }
    return retNone();
}

/* ask(kind, i, j, name, arguments...): one function of the rules DLL, by its name in the
 * DLL's symbols, on a plot (index), unit or city (owner, id), a kind of unit, build or
 * action (index), or an object an earlier call returned. Numbers in, a number or text out.
 * Only cv4_compat.py uses it, with names written there. */
inline long ask_call(void* f, void* object, const long* v, int n)
{
    typedef long (__thiscall *F0)(void*);
    typedef long (__thiscall *F1)(void*, long);
    typedef long (__thiscall *F2)(void*, long, long);
    __try {
        return n == 0 ? ((F0)f)(object) : n == 1 ? ((F1)f)(object, v[0]) : ((F2)f)(object, v[0], v[1]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
inline void* ask_object(HMODULE h, const std::string& kind, long i, long j)
{
    static void* globals = 0;
    if (kind == "object") return (void*)i;
    if (kind == "unit" || kind == "city") {
        typedef void* (__cdecl *Player)(int);
        Player player = (Player)cv4::proc(h, "?getPlayer@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
        void* f = (void*)cv4::proc(h, kind == "unit" ? "?getUnit@CvPlayer@@QBEPAVCvUnit@@H@Z" : "?getCity@CvPlayer@@QBEPAVCvCity@@H@Z");
        return player && f && i >= 0 ? (void*)ask_call(f, player(i), &j, 1) : 0;
    }
    if (!globals) if (void** p = (void**)cv4::proc(h, "?gGlobals@@3PAVcvInternalGlobals@@A")) globals = *p;
    if (!globals) return 0;
    if (kind == "plot") {
        void* map = (void*)cv4::proc(h, "?getMap@cvInternalGlobals@@QBEAAVCvMap@@XZ");
        void* f = (void*)cv4::proc(h, "?plotByIndex@CvMap@@UBEPAVCvPlot@@H@Z");
        void* m = map ? (void*)ask_call(map, globals, 0, 0) : 0;
        return m && f ? (void*)ask_call(f, m, &i, 1) : 0;
    }
    const char* get = kind == "unitinfo"  ? "?getUnitInfo@cvInternalGlobals@@QBEAAVCvUnitInfo@@W4UnitTypes@@@Z"
                    : kind == "buildinfo" ? "?getBuildInfo@cvInternalGlobals@@QBEAAVCvBuildInfo@@W4BuildTypes@@@Z"
                    : kind == "action"    ? "?getActionInfo@cvInternalGlobals@@QBEAAVCvActionInfo@@H@Z" : 0;
    void* f = get && i >= 0 ? (void*)cv4::proc(h, get) : 0;
    return f ? (void*)ask_call(f, globals, &i, 1) : 0;
}
inline PyObject* __cdecl fn_ask(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return 0;
    std::string kind, name;
    long v[6] = { 0 };
    const int n = argCount(args);
    for (int k = 0; k < n && k < 6; ++k) {
        PyObject* o = a->SequenceGetItem(args, k);
        if (!o) { a->ErrClear(); continue; }
        if (k == 0) cv4py::toNarrow(o, &kind); else if (k == 3) cv4py::toNarrow(o, &name); else cv4py::toLong(o, &v[k]);
        a->DecRef(o);
    }
    HMODULE h = cv4::dll_symbols().dll;
    void* f = h ? (void*)cv4::proc(h, name.c_str()) : 0;
    void* object = f ? ask_object(h, kind, v[1], v[2]) : 0;
    const bool text = name.find("PBDXZ") != std::string::npos;
    long r = object ? ask_call(f, object, v + 4, n > 4 ? n - 4 : 0) : 0;
    if (text) return a->StringFromString(r ? (const char*)r : "");
    if (name.find("BE_N") != std::string::npos) r &= 0xff;             /* bool */
    return retLong(r);
}

/* get_text(key) -> unicode. Backs CyTranslator().getText(). */
inline PyObject* __cdecl fn_get_text(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return 0;
    std::string key;
    if (argCount(args) > 0) {
        PyObject* o = a->SequenceGetItem(args, 0);
        if (o) { cv4py::toNarrow(o, &key); a->DecRef(o); }
        else a->ErrClear();
    }
    const wchar_t* t = cv4_gametext_lookup(key.c_str());
    if (!t) t = L"";
    if (!a->UnicodeFromWideChar) return a->StringFromString(key.c_str());
    return a->UnicodeFromWideChar(t, (int)wcslen(t));
}

inline PyObject* __cdecl fn_map_seed(PyObject*, PyObject*)
{
    return retLong((long)st()->seed);
}

/* Install the module. Safe to call once python24 is initialized. */
inline bool install()
{
    cv4py::Api* a = cv4py::api();
    if (!a->ok) return false;

    HMODULE hpy = GetModuleHandleA("python24.dll");
    if (!hpy) return false;

    typedef PyObject* (__cdecl *InitModule4Fn)(const char*, MethodDef*,
                                               const char*, PyObject*, int);
    InitModule4Fn initModule =
        (InitModule4Fn)cv4::proc(hpy, "Py_InitModule4");
    if (!initModule) {
        fprintf(stderr, "[shim] Py_InitModule4 missing — _cv4host unavailable\n");
        return false;
    }

    /* Static table: Python keeps the pointer for the module's lifetime. */
    static MethodDef methods[] = {
        { "fractal_new",         fn_fractal_new,         kMethVarargs, "new CvFractal -> handle" },
        { "fractal_free",        fn_fractal_free,        kMethVarargs, "free a fractal handle" },
        { "fractal_init",        fn_fractal_init,        kMethVarargs, "CvFractal::fracInit" },
        { "fractal_init_hinted", fn_fractal_init_hinted, kMethVarargs, "CvFractal::fracInitHinted" },
        { "fractal_height",      fn_fractal_height,      kMethVarargs, "CvFractal::getHeight" },
        { "fractal_height_pct",  fn_fractal_height_pct,  kMethVarargs, "CvFractal::getHeightFromPercent" },
        { "ask",                 fn_ask,                 kMethVarargs, "a function of the rules DLL" },
        { "host_log",            fn_host_log,            kMethVarargs, "write to modhost stderr" },
        { "get_text",            fn_get_text,            kMethVarargs, "TXT_KEY -> translated text" },
        { "map_seed",            fn_map_seed,            kMethVarargs, "seed the fractals were built from" },
        { 0, 0, 0, 0 }
    };

    PyObject* m = initModule("_cv4host", methods,
                             "Cv4 ModHost natives backing the EXE-side Cy classes",
                             (PyObject*)0, kPythonApiVersion);
    if (!m) {
        cv4py::clearError("Py_InitModule4(_cv4host)");
        fprintf(stderr, "[shim] _cv4host registration failed: %s\n",
                cv4py::lastError());
        return false;
    }
    fprintf(stderr, "[shim] _cv4host module installed\n");
    return true;
}

} /* namespace cv4shim */

#endif /* CV4_MODHOST_PYSHIM_H */
