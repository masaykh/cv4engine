/* cv4_py.h — thin resolver over the embedded python24.dll C API.
 *
 * ModHost is the Python host: it LoadLibrary's python24.dll and calls
 * Py_Initialize before the mod DLL's static initializers run (boost.python
 * class_<> registrations need a live interpreter — see main.cpp). Everything
 * that needs to *call into* Python after that goes through here rather than
 * through PyRun_SimpleString + a temp file, because:
 *
 *   - map generation needs real return values (getGridSize -> [w,h],
 *     generatePlotTypes -> a numPlots-long list), not side effects;
 *   - the DLL hands us genuine PyObject* argument arrays (CyArgsList::
 *     makeFunctionArgs -> MakeFunctionArgs), so we must speak the object
 *     protocol, not source text.
 *
 * We link nothing: python24.dll is already in the process (loaded before the
 * mod DLL), so every entry point is a GetProcAddress away. That keeps
 * ModHost free of a python24 import-lib dependency and matches how the rest
 * of the host reaches into the DLL.
 *
 * THREADING: every call here happens on the embedding thread, between DLL
 * update ticks, with the GIL already held (Py_Initialize acquires it and we
 * never release it). No PyGILState juggling.
 *
 * ERRORS: nothing here propagates a Python exception to the caller. Each
 * helper clears the error indicator and reports failure through its return
 * value, stashing the formatted exception in lastError() for logging. A
 * mod's map script raising must never leave the interpreter in an error
 * state when control returns to the DLL.
 */
#ifndef CV4_MODHOST_PY_H
#define CV4_MODHOST_PY_H

#include <set>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

/* python24's PyObject is opaque to us — we only ever pass pointers around.
 * The SDK headers already forward-declare PyObject for the iface
 * signatures, so guard against a redefinition. */
#ifndef CV4_PYOBJECT_DECLARED
#define CV4_PYOBJECT_DECLARED
struct _object;
typedef struct _object PyObject;
#endif

namespace cv4py {

/* Resolved entry points. POD by design: a file-scope instance needs no
 * static-init guard (msvcr71 has no threadsafe-statics helper and the
 * host avoids TLS). */
struct Api
{
    bool resolved;
    bool ok;

    PyObject*  (__cdecl *ImportModule)(const char*);
    PyObject*  (__cdecl *AddModule)(const char*);
    PyObject*  (__cdecl *ModuleGetDict)(PyObject*);
    PyObject*  (__cdecl *DictGetItemString)(PyObject*, const char*);
    int        (__cdecl *DictSetItemString)(PyObject*, const char*, PyObject*);
    int        (__cdecl *ObjectHasAttrString)(PyObject*, const char*);
    PyObject*  (__cdecl *ObjectGetAttrString)(PyObject*, const char*);
    int        (__cdecl *ObjectSetAttrString)(PyObject*, const char*, PyObject*);
    PyObject*  (__cdecl *ObjectCallObject)(PyObject*, PyObject*);
    PyObject*  (__cdecl *ObjectStr)(PyObject*);
    PyObject*  (__cdecl *ObjectUnicode)(PyObject*);
    int        (__cdecl *ObjectIsTrue)(PyObject*);
    int        (__cdecl *CallableCheck)(PyObject*);
    PyObject*  (__cdecl *TupleNew)(int);
    int        (__cdecl *TupleSetItem)(PyObject*, int, PyObject*);
    PyObject*  (__cdecl *IntFromLong)(long);
    long       (__cdecl *IntAsLong)(PyObject*);
    long       (__cdecl *LongAsLong)(PyObject*);
    double     (__cdecl *FloatAsDouble)(PyObject*);
    char*      (__cdecl *StringAsString)(PyObject*);
    PyObject*  (__cdecl *StringFromString)(const char*);
    int        (__cdecl *SequenceCheck)(PyObject*);
    int        (__cdecl *SequenceSize)(PyObject*);
    PyObject*  (__cdecl *SequenceGetItem)(PyObject*, int);
    int        (__cdecl *UnicodeAsWideChar)(PyObject*, wchar_t*, int);
    PyObject*  (__cdecl *UnicodeFromWideChar)(const wchar_t*, int);
    PyObject*  (__cdecl *ErrOccurred)(void);
    void       (__cdecl *ErrFetch)(PyObject**, PyObject**, PyObject**);
    void       (__cdecl *ErrNormalize)(PyObject**, PyObject**, PyObject**);
    void       (__cdecl *ErrClear)(void);
    void       (__cdecl *IncRef)(PyObject*);
    void       (__cdecl *DecRef)(PyObject*);
    int        (__cdecl *RunSimpleString)(const char*);
    PyObject*  None;
};

inline Api* api()
{
    static Api s;                       /* POD -> no guard variable emitted */
    if (s.resolved) return &s;
    memset(&s, 0, sizeof s);
    s.resolved = true;

    HMODULE h = GetModuleHandleA("python24.dll");
    if (!h) {
        fprintf(stderr, "[py] python24.dll not in process - Python disabled\n");
        return &s;
    }
    #define CV4PY_R(field, name)                                               \
        do { *(FARPROC*)&s.field = GetProcAddress(h, name);                    \
             if (!s.field) { fprintf(stderr, "[py] missing %s\n", name);        \
                             return &s; } } while (0)
    CV4PY_R(ImportModule,         "PyImport_ImportModule");
    CV4PY_R(AddModule,            "PyImport_AddModule");
    CV4PY_R(ModuleGetDict,        "PyModule_GetDict");
    CV4PY_R(DictGetItemString,    "PyDict_GetItemString");
    CV4PY_R(DictSetItemString,    "PyDict_SetItemString");
    CV4PY_R(ObjectHasAttrString,  "PyObject_HasAttrString");
    CV4PY_R(ObjectGetAttrString,  "PyObject_GetAttrString");
    CV4PY_R(ObjectSetAttrString,  "PyObject_SetAttrString");
    CV4PY_R(ObjectCallObject,     "PyObject_CallObject");
    CV4PY_R(ObjectStr,            "PyObject_Str");
    CV4PY_R(ObjectUnicode,        "PyObject_Unicode");
    CV4PY_R(ObjectIsTrue,         "PyObject_IsTrue");
    CV4PY_R(CallableCheck,        "PyCallable_Check");
    CV4PY_R(TupleNew,             "PyTuple_New");
    CV4PY_R(TupleSetItem,         "PyTuple_SetItem");
    CV4PY_R(IntFromLong,          "PyInt_FromLong");
    CV4PY_R(IntAsLong,            "PyInt_AsLong");
    CV4PY_R(LongAsLong,           "PyLong_AsLong");
    CV4PY_R(FloatAsDouble,        "PyFloat_AsDouble");
    CV4PY_R(StringAsString,       "PyString_AsString");
    CV4PY_R(StringFromString,     "PyString_FromString");
    CV4PY_R(SequenceCheck,        "PySequence_Check");
    CV4PY_R(SequenceSize,         "PySequence_Size");
    CV4PY_R(SequenceGetItem,      "PySequence_GetItem");
    /* Unicode entry points are name-mangled by the interpreter unicode
     * width: a UCS2 build -- which Civ4 python24.dll is -- exports
     * PyUnicodeUCS2_AsWideChar, a UCS4 build PyUnicodeUCS4_*, and only a
     * narrow build the unsuffixed name. Try all three, and treat a miss as
     * NON-fatal: wide-string marshalling serves a handful of text results,
     * and losing it must not take map generation down with it. Written out
     * rather than macro-ised because these are the only optional symbols. */
    {
        static const char* kAsWide[3]   = { "PyUnicode_AsWideChar",
                                            "PyUnicodeUCS2_AsWideChar",
                                            "PyUnicodeUCS4_AsWideChar" };
        static const char* kFromWide[3] = { "PyUnicode_FromWideChar",
                                            "PyUnicodeUCS2_FromWideChar",
                                            "PyUnicodeUCS4_FromWideChar" };
        for (int i = 0; i < 3 && !s.UnicodeAsWideChar; ++i)
            *(FARPROC*)&s.UnicodeAsWideChar = GetProcAddress(h, kAsWide[i]);
        for (int i = 0; i < 3 && !s.UnicodeFromWideChar; ++i)
            *(FARPROC*)&s.UnicodeFromWideChar = GetProcAddress(h, kFromWide[i]);
        if (!s.UnicodeAsWideChar || !s.UnicodeFromWideChar)
            fprintf(stderr, "[py] (optional) no PyUnicode wide-char bridge; text results fall back to narrow\n");
    }
    CV4PY_R(ErrOccurred,          "PyErr_Occurred");
    CV4PY_R(ErrFetch,             "PyErr_Fetch");
    CV4PY_R(ErrNormalize,         "PyErr_NormalizeException");
    CV4PY_R(ErrClear,             "PyErr_Clear");
    CV4PY_R(IncRef,               "Py_IncRef");
    CV4PY_R(DecRef,               "Py_DecRef");
    CV4PY_R(RunSimpleString,      "PyRun_SimpleString");
    #undef CV4PY_R
    /* None is a data export, not a function. */
    s.None = (PyObject*)GetProcAddress(h, "_Py_NoneStruct");

    s.ok = true;
    fprintf(stderr, "[py] python24 C API resolved\n");
    return &s;
}

inline bool ready() { return api()->ok; }

/* Last formatted Python exception. Overwritten by every clearError(). */
inline std::string& lastErrorBuf()
{
    static std::string s;
    return s;
}
inline const char* lastError() { return lastErrorBuf().c_str(); }

/* Pass debugger breakpoints through — a catch-all SEH filter that swallows
 * 0x80000003/4 / 0x40010005 makes cdb breakpoints vanish silently. */
inline int sehFilter(unsigned long code)
{
    if (code == 0x80000003ul || code == 0x80000004ul || code == 0x40010005ul)
        return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_EXECUTE_HANDLER;
}

/* ── SEH-isolated primitives ──
 * Each is a free function with no unwindable locals so __try can wrap the
 * raw C-API call. A mod script that corrupts the interpreter shouldn't take
 * the DLL tick down with it. */

inline PyObject* sehCall(Api* a, PyObject* fn, PyObject* args)
{
    __try { return a->ObjectCallObject(fn, args); }
    __except (sehFilter(GetExceptionCode())) { return 0; }
}
inline PyObject* sehImport(Api* a, const char* name)
{
    __try { return a->ImportModule(name); }
    __except (sehFilter(GetExceptionCode())) { return 0; }
}
inline PyObject* sehGetAttr(Api* a, PyObject* o, const char* n)
{
    __try { return a->ObjectGetAttrString(o, n); }
    __except (sehFilter(GetExceptionCode())) { return 0; }
}
inline int sehStr(Api* a, PyObject* o, char* buf, int cap)
{
    __try {
        PyObject* s = a->ObjectStr(o);
        if (!s) return 0;
        const char* c = a->StringAsString(s);
        int ok = 0;
        if (c) { lstrcpynA(buf, c, cap); ok = 1; }
        a->DecRef(s);
        return ok;
    } __except (sehFilter(GetExceptionCode())) { return -1; }
}

/* Defined below, once toNarrow/toLong exist. Formats the tail of a Python
 * traceback so a logged exception says WHERE it came from. Without this a
 * map-script failure reads as a bare message with no file or line, which is
 * near-useless when the DLL's own fallback then hides the failure entirely. */
inline std::string formatTracebackTail(PyObject* t, PyObject* v, PyObject* tb);

/* Drain the error indicator into lastError(). Always leaves the interpreter
 * error-free. */
inline void clearError(const char* ctx)
{
    Api* a = api();
    lastErrorBuf().clear();
    if (!a->ok) return;
    if (!a->ErrOccurred()) return;
    PyObject *t = 0, *v = 0, *tb = 0;
    a->ErrFetch(&t, &v, &tb);
    if (a->ErrNormalize) a->ErrNormalize(&t, &v, &tb);
    char buf[512];
    buf[0] = 0;
    if (v && sehStr(a, v, buf, sizeof buf) == 1) {
        char tn[128]; tn[0] = 0;
        if (t) {
            PyObject* nm = sehGetAttr(a, t, "__name__");
            if (nm) { sehStr(a, nm, tn, sizeof tn); a->DecRef(nm); }
        }
        std::string m;
        if (ctx && ctx[0]) { m += ctx; m += ": "; }
        if (tn[0]) { m += tn; m += ": "; }
        m += buf;
        lastErrorBuf() = m;
    } else if (ctx && ctx[0]) {
        lastErrorBuf() = std::string(ctx) + ": <unformattable exception>";
    }
    if (tb) {
        std::string where = formatTracebackTail(t, v, tb);
        if (!where.empty()) lastErrorBuf() += " | " + where;
    }
    if (t)  a->DecRef(t);
    if (v)  a->DecRef(v);
    if (tb) a->DecRef(tb);
    a->ErrClear();
}

/* ── Object helpers (all return NEW references unless noted) ── */

/* Import a module by name. Returns 0 (error cleared) if it doesn't exist or
 * raised on import — for a map script that usually means a syntax error or
 * a missing dependency on sys.path. */
inline PyObject* import(const char* module)
{
    Api* a = api();
    if (!a->ok || !module || !module[0]) return 0;
    PyObject* m = sehImport(a, module);
    if (!m) clearError(module);
    return m;
}

/* Look up module.function. Returns 0 WITHOUT setting an error if the module
 * imports but has no such attribute — that is the ordinary "map script
 * doesn't override this hook" case, not a failure. */
inline PyObject* getFunction(PyObject* mod, const char* fxn)
{
    Api* a = api();
    if (!a->ok || !mod || !fxn) return 0;
    if (!a->ObjectHasAttrString(mod, fxn)) { a->ErrClear(); return 0; }
    PyObject* f = sehGetAttr(a, mod, fxn);
    if (!f) { clearError(fxn); return 0; }
    if (!a->CallableCheck(f)) { a->DecRef(f); return 0; }
    return f;
}

inline void decref(PyObject* o) { Api* a = api(); if (a->ok && o) a->DecRef(o); }
inline void incref(PyObject* o) { Api* a = api(); if (a->ok && o) a->IncRef(o); }

inline bool isNone(PyObject* o)
{
    Api* a = api();
    return !o || (a->None && o == a->None);
}

/* ── Result extraction. Each returns false if the object isn't coercible. ── */

inline bool toLong(PyObject* o, long* out)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    long v = a->IntAsLong(o);
    if (a->ErrOccurred()) {
        a->ErrClear();
        v = a->LongAsLong(o);
        if (a->ErrOccurred()) {
            a->ErrClear();
            int t = a->ObjectIsTrue(o);          /* bools and truthy objects */
            if (t < 0) { a->ErrClear(); return false; }
            v = t;
        }
    }
    *out = v;
    return true;
}

inline bool toDouble(PyObject* o, double* out)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    double d = a->FloatAsDouble(o);
    if (a->ErrOccurred()) { a->ErrClear(); return false; }
    *out = d;
    return true;
}

inline bool toNarrow(PyObject* o, std::string* out)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    char buf[1024];
    buf[0] = 0;
    if (sehStr(a, o, buf, sizeof buf) != 1) { a->ErrClear(); return false; }
    *out = buf;
    return true;
}

inline bool toWide(PyObject* o, std::wstring* out)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    if (!a->UnicodeAsWideChar) {
        /* No wide-char bridge in this interpreter build: fall back to the
         * narrow form widened byte-wise. Correct for the ASCII TXT_KEYs and
         * type names this is used for. */
        std::string narrow;
        if (!toNarrow(o, &narrow)) return false;
        out->clear();
        for (size_t i = 0; i < narrow.size(); ++i)
            *out += (wchar_t)(unsigned char)narrow[i];
        return true;
    }
    PyObject* u = a->ObjectUnicode(o);
    if (!u) { clearError("unicode()"); return false; }
    wchar_t buf[1024];
    int n = a->UnicodeAsWideChar(u, buf, 1023);
    a->DecRef(u);
    if (n < 0) { a->ErrClear(); return false; }
    if (n > 1023) n = 1023;
    buf[n] = 0;
    out->assign(buf, (size_t)n);
    return true;
}

/* Coerce a Python sequence of numbers. `expect` > 0 also requires that
 * exact length (getGridSize must be a pair). */
inline bool toLongVector(PyObject* o, std::vector<long>* out, int expect)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    if (!a->SequenceCheck(o)) { a->ErrClear(); return false; }
    int n = a->SequenceSize(o);
    if (n < 0) { a->ErrClear(); return false; }
    if (expect > 0 && n != expect) return false;
    out->clear();
    out->reserve((size_t)n);
    for (int i = 0; i < n; ++i) {
        PyObject* it = a->SequenceGetItem(o, i);
        if (!it) { a->ErrClear(); out->clear(); return false; }
        long v = 0;
        bool ok = toLong(it, &v);
        a->DecRef(it);
        if (!ok) { out->clear(); return false; }
        out->push_back(v);
    }
    return true;
}

inline bool toDoubleVector(PyObject* o, std::vector<double>* out)
{
    Api* a = api();
    if (!a->ok || !o || isNone(o) || !out) return false;
    if (!a->SequenceCheck(o)) { a->ErrClear(); return false; }
    int n = a->SequenceSize(o);
    if (n < 0) { a->ErrClear(); return false; }
    out->clear();
    out->reserve((size_t)n);
    for (int i = 0; i < n; ++i) {
        PyObject* it = a->SequenceGetItem(o, i);
        if (!it) { a->ErrClear(); out->clear(); return false; }
        double v = 0;
        bool ok = toDouble(it, &v);
        a->DecRef(it);
        if (!ok) { out->clear(); return false; }
        out->push_back(v);
    }
    return true;
}

/* Last few traceback frames as "file:line source <- file:line source".
 * Uses traceback.extract_tb, which yields (filename, lineno, name, text)
 * tuples. Best-effort throughout: a failure to format an exception must
 * never itself raise or leave the error indicator set. */
inline std::string formatTracebackTail(PyObject* /*t*/, PyObject* /*v*/, PyObject* tb)
{
    Api* a = api();
    if (!a->ok || !tb) return std::string();

    PyObject* mod = sehImport(a, "traceback");
    if (!mod) { a->ErrClear(); return std::string(); }
    PyObject* fn = sehGetAttr(a, mod, "extract_tb");
    a->DecRef(mod);
    if (!fn) { a->ErrClear(); return std::string(); }

    PyObject* args = a->TupleNew(1);
    if (!args) { a->DecRef(fn); a->ErrClear(); return std::string(); }
    a->IncRef(tb);
    a->TupleSetItem(args, 0, tb);          /* steals the ref we just added */
    PyObject* lst = sehCall(a, fn, args);
    a->DecRef(args);
    a->DecRef(fn);
    if (!lst) { a->ErrClear(); return std::string(); }

    int n = a->SequenceSize(lst);
    if (n < 0) { a->ErrClear(); a->DecRef(lst); return std::string(); }
    /* The innermost frames are the interesting ones. */
    int first = (n > 4) ? n - 4 : 0;
    std::string out;
    for (int i = first; i < n; ++i) {
        PyObject* fr = a->SequenceGetItem(lst, i);
        if (!fr) { a->ErrClear(); continue; }
        std::string file, func, text;
        long line = 0;
        PyObject* e;
        e = a->SequenceGetItem(fr, 0); if (e) { toNarrow(e, &file); a->DecRef(e); } else a->ErrClear();
        e = a->SequenceGetItem(fr, 1); if (e) { toLong(e, &line);   a->DecRef(e); } else a->ErrClear();
        e = a->SequenceGetItem(fr, 2); if (e) { toNarrow(e, &func); a->DecRef(e); } else a->ErrClear();
        e = a->SequenceGetItem(fr, 3); if (e) { toNarrow(e, &text); a->DecRef(e); } else a->ErrClear();
        a->DecRef(fr);

        size_t slash = file.find_last_of("/" "\\");
        if (slash != std::string::npos) file = file.substr(slash + 1);
        char b[320];
        _snprintf(b, sizeof b, "%s%s:%ld %s", out.empty() ? "" : " <- ",
                  file.c_str(), line, text.c_str());
        b[sizeof b - 1] = 0;
        out += b;
    }
    a->DecRef(lst);
    return out;
}

/* ── Calling ──
 * `args` may be 0 (call with no arguments) and is BORROWED — the caller
 * still owns it. Returns a new reference, or 0 with lastError() set. */
inline PyObject* callFunctionObj(PyObject* fn, PyObject* args, const char* ctx)
{
    Api* a = api();
    if (!a->ok || !fn) return 0;
    PyObject* empty = 0;
    if (!args) {
        empty = a->TupleNew(0);
        if (!empty) { clearError(ctx); return 0; }
        args = empty;
    }
    PyObject* r = sehCall(a, fn, args);
    if (empty) a->DecRef(empty);
    if (!r) clearError(ctx);
    return r;
}

/* module.fxn(*args) in one step. `missing` (optional) is set true when the
 * module or attribute simply isn't there, distinguishing "no override" from
 * "override raised". */
/* Scripts that could not be imported. Said once, and not tried again for each call: the
 * search through all script folders per river plot took minutes. */
inline std::set<std::string>& failedImports() { static std::set<std::string> s; return s; }

inline PyObject* callModuleFunction(const char* module, const char* fxn,
                                    PyObject* args, bool* missing)
{
    if (missing) *missing = false;
    if (module && failedImports().count(module)) { if (missing) *missing = true; return 0; }
    PyObject* m = import(module);
    if (!m) {
        if (missing) *missing = true;
        if (module && failedImports().insert(module).second)
            fprintf(stderr, "[py] %s could not be imported: %s\n", module, lastError());
        return 0;
    }
    PyObject* f = getFunction(m, fxn);
    decref(m);
    if (!f) { if (missing) *missing = true; return 0; }
    char ctx[192];
    _snprintf(ctx, sizeof ctx, "%s.%s", module ? module : "?", fxn ? fxn : "?");
    ctx[sizeof ctx - 1] = 0;
    PyObject* r = callFunctionObj(f, args, ctx);
    decref(f);
    return r;
}

/* Build a tuple of ints. */
inline PyObject* tupleOfInts(const long* vals, int n)
{
    Api* a = api();
    if (!a->ok) return 0;
    PyObject* t = a->TupleNew(n);
    if (!t) { clearError("PyTuple_New"); return 0; }
    for (int i = 0; i < n; ++i) {
        PyObject* v = a->IntFromLong(vals[i]);
        if (!v) { a->DecRef(t); clearError("PyInt_FromLong"); return 0; }
        a->TupleSetItem(t, i, v);        /* steals v */
    }
    return t;
}

/* Civ4 map-script hooks take a single `argsList` tuple, so a one-argument
 * call is a tuple containing a tuple. */
inline PyObject* argsListOfInts(const long* vals, int n)
{
    Api* a = api();
    if (!a->ok) return 0;
    PyObject* inner = tupleOfInts(vals, n);
    if (!inner) return 0;
    PyObject* outer = a->TupleNew(1);
    if (!outer) { a->DecRef(inner); return 0; }
    a->TupleSetItem(outer, 0, inner);    /* steals inner */
    return outer;
}

} /* namespace cv4py */

#endif /* CV4_MODHOST_PY_H */
