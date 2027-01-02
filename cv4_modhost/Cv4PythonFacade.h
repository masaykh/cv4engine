/* Cv4PythonFacade — LOCAL implementation of CvDLLPythonIFaceBase.
 *
 * Two behaviours, chosen per module:
 *
 *  1. DISPATCH (real Python). For modules on the dispatch list — first and
 *     foremost the selected map script — the call is executed against the
 *     embedded python24 interpreter and its return value marshalled into
 *     the out-parameter the DLL passed. This is what makes map generation
 *     work: CvMapGenerator/CvMap drive the ENTIRE pipeline through Python
 *     (beforeInit, getGridSize, generatePlotTypes, generateTerrainTypes,
 *     addRivers, addFeatures, addBonuses, assignStartingPlots, normalize*),
 *     and a facade that answers `false` to all of it leaves the DLL running
 *     its C++ fallbacks — which is why every map came out as a flat
 *     all-PLOT_LAND grid at raw grid-cell dimensions.
 *
 *  2. FORWARD (capture only). Every other module keeps the previous
 *     behaviour: the call is recorded as text and posted to the engine
 *     asynchronously, and `false` is returned so the DLL runs its C++
 *     default. Game events (CvEventInterface, CvGameInterface, ...) stay
 *     here deliberately — turning the mod's whole Python event system on
 *     is a separate, much larger change, and this file is not the place to
 *     do it by accident. `CV4_PY_DISPATCH=Mod1,Mod2` (or
 *     `CV4_PY_DISPATCH_ALL=1`) widens the list without a rebuild.
 *
 * The engine is never asked synchronously: the DLL calls Python from hot paths,
 * and waiting for the other process there can stall the game.
 *
 * ARG OWNERSHIP: MakeFunctionArgs now returns a REAL PyTuple, matching
 * retail — CyArgsList::add() builds genuine PyObject* args (PyInt_FromLong,
 * PyString_FromString, ...) and retail's MakeFunctionArgs steals each ref
 * into the returned tuple. PyTuple_SetItem steals, so building the tuple
 * consumes exactly the references the DLL handed us. Nothing DLL-side ever
 * decrefs the result (verified: all makeFunctionArgs() sites pass it
 * straight into callFunction/genericEvent, and CyArgsList has no dtor
 * cleanup), so we release the tuple in callFunction. Tuples we created are
 * tracked in m_live, which also lets us tell our own pointer from a foreign
 * fxnArg and keeps an unconsumed args list from being freed twice.
 *
 * ARGUMENT SHAPE: every Civ4 map-script hook that takes arguments declares
 * exactly one parameter and indexes it (`def getGridSize(argsList)` ->
 * `argsList[0]`), so the tuple MakeFunctionArgs returns must be delivered as
 * a single positional argument - wrapped in another 1-tuple before
 * PyObject_CallObject. Passing it directly splats it into N arguments and
 * the script indexes a bare int. callPythonFunction builds the wrapped form
 * itself via argsListOfInts, so it must not be wrapped twice.
 *
 * STRINGIFICATION COST: the old code formatted every argument eagerly in
 * MakeFunctionArgs. Map generation calls canPlaceBonusAt once per plot per
 * bonus, so that is thousands of PyObject_Str calls per game start. Text is
 * now built lazily, only on the forward path.
 */
#ifndef CV4_MODHOST_PYTHON_FACADE_H
#define CV4_MODHOST_PYTHON_FACADE_H

#include "Cv4DllProc.h"
#include "cv4_prof.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <set>
#include <utility>

#include "cv4_iface_defaults.h"
#include "cv4_py.h"
#include "cv4_gamesetup.h"

/* True while a pop-up's answer or a widget's click is carried out: the DLL may then open a screen
 * or call a callback in CvScreensInterface, and both need the mod's scripts. */
inline bool& cv4AnsweringPopup() { static bool b = false; return b; }

class Cv4PythonFacade : public Cv4PythonDefault {
public:
    Cv4PythonFacade(cv4_ipc_conn* conn)
        :
          m_dropped(0), m_lastUsedDefault(false), m_dispatchAll(false),
          m_rules(false), m_always(false),
          m_mgrDict(0), m_calls(0), m_dispatched(0), m_pyResolved(false),
          m_pyStr(0), m_pyAsStr(0), m_pyDecRef(0), m_pyErrClear(0)
    {
        const char* all = getenv("CV4_PY_DISPATCH_ALL");
        if (all && all[0] && all[0] != '0') m_dispatchAll = true;
        const char* extra = getenv("CV4_PY_DISPATCH");
        if (extra && extra[0]) addDispatchModules(extra);
    }

    /* ── Host-side control ────────────────────────────────────────────── */

    /* Comma/semicolon-separated module names to dispatch for real. */
    void addDispatchModules(const char* list)
    {
        if (!list) return;
        std::string cur;
        for (const char* p = list; ; ++p) {
            if (*p == ',' || *p == ';' || *p == 0) {
                if (!cur.empty()) {
                    m_dispatch.insert(lower(cur));
                    fprintf(stderr, "[py] dispatch module: %s\n", cur.c_str());
                    cur.clear();
                }
                if (*p == 0) break;
            } else if (*p != ' ' && *p != '\t') {
                cur += *p;
            }
        }
    }

    /* Cache the Cv4PyMgr dict that backs allowDefaultImpl(). Call once the
     * environment script has run (cv4_mapenv.py creates the module). */
    void bindDefaultImplFlag()
    {
        cv4py::Api* a = cv4py::api();
        if (!a->ok) return;
        PyObject* m = a->AddModule("Cv4PyMgr");        /* borrowed */
        if (!m) { a->ErrClear(); return; }
        m_mgrDict = a->ModuleGetDict(m);               /* borrowed */
        fprintf(stderr, "[py] allowDefaultImpl flag bound (%p)\n",
                (void*)m_mgrDict);
    }

    /* The mod's scripts are imported: from now on they answer the rules in
     * isRule(). Before that ruleFallback() does. */
    void enableRules(bool on = true) { m_rules = on || m_always; }
    /* As in the original, from the menu on: Caveman2Cosmos sets up its interface
     * scripts while the map is made. */
    void alwaysRules() { m_always = m_rules = true; }

    /* AoE counts experience in hundredths. */
    static int& xpScale() { static int n = 100; return n; }

    unsigned callCount()       const { return m_calls; }
    unsigned dispatchedCount() const { return m_dispatched; }

    /* ── CvDLLPythonIFaceBase ─────────────────────────────────────────── */

    /* Gates one thing: whether the DLL reports events (CvDllPythonEvents::
     * preEvent). Off until the mod's scripts are up; what it calls per event
     * (altKey, getChtLvl, ...) is answered in this process, so an event costs
     * no round trip. CV4_PY_EVENTS=0 turns them off. */
    virtual bool isInitialized()
    {
        static int enabled = -1;
        if (enabled < 0) {
            const char* e = getenv("CV4_PY_EVENTS");
            enabled = (e && e[0] == '0') ? 0 : 1;
        }
        return enabled && m_rules && cv4py::ready();
    }

    /* Retail returns the map script module chosen in the setup screen; the
     * DLL then drives generation through it. Empty string = no script, in
     * which case every callFunction misses and the DLL uses its own
     * fallbacks (the pre-setup-screen behaviour). */
    virtual const char* getMapScriptModule()
    {
        /* A scenario has none: looking for one each time a plot is rated took minutes. */
        return cv4setup::current().scenario.empty() ? cv4setup::current().script.c_str() : "";
    }

    virtual PyObject* MakeFunctionArgs(void** args, int argc)
    {
        cv4py::Api* a = cv4py::api();
        if (!a->ok) return 0;
        if (argc < 0) argc = 0;
        PyObject* t = a->TupleNew(argc);
        if (!t) { a->ErrClear(); return 0; }
        for (int i = 0; i < argc; ++i) {
            PyObject* o = args ? (PyObject*)args[i] : 0;
            if (!o) {
                /* A NULL slot must still become a real tuple entry or the
                 * tuple is malformed; None is the faithful stand-in. */
                o = a->None;
                a->IncRef(o);
            }
            /* An argument list inside another (generic events). Retail's lists
             * are wrapped once, ((a, b),), and the scripts read args[0][0]. */
            else if (m_live.erase(o)) {
                if (PyObject* outer = a->TupleNew(1)) { a->TupleSetItem(outer, 0, o); o = outer; }
            }
            a->TupleSetItem(t, i, o);      /* steals the DLL's reference */
        }
        m_live.insert(t);
        return t;
    }

    virtual bool moduleExists(const char* moduleName, bool bLoadIfNecessary)
    {
        if (!moduleName || !moduleName[0]) return false;
        if (!shouldDispatch(moduleName)) return false;
        if (!bLoadIfNecessary) {
            /* Already-imported check only: look in sys.modules rather than
             * triggering an import (retail honours the flag). */
            return moduleImported(moduleName);
        }
        PyObject* m = cv4py::import(moduleName);
        if (!m) {
            fprintf(stderr, "[py] moduleExists(%s) failed: %s\n",
                    moduleName, cv4py::lastError());
            return false;
        }
        cv4py::decref(m);
        return true;
    }

    /* ── The eight callFunction overloads ──
     * Each resolves the target, dispatches or forwards, and marshals the
     * result into its out-parameter. Returning true means "Python handled
     * it"; the DLL then also consults pythonUsingDefaultImpl() to see
     * whether the script deferred back to the C++ default. */

    virtual bool callFunction(const char* m, const char* f, void* a)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        cv4py::decref(r);
        return true;
    }

    virtual bool callFunction(const char* m, const char* f, void* a, long* result)
    {
        long fallback = 0;
        const bool rule = result && ruleFallback(m, f, a, &fallback);
        PyObject* r = dispatch(m, f, a);
        if (!r) {
            if (rule) *result = fallback;
            return rule;
        }
        bool ok = true;
        if (result) {
            long v = 0;
            if (cv4py::toLong(r, &v)) *result = v;
            else ok = cv4py::isNone(r) ? false : coerceWarn(m, f, "long");   /* None: the function gave no answer, which is usual */
        }
        cv4py::decref(r);
        return ok;
    }

    virtual bool callFunction(const char* m, const char* f, void* a, CvString* result)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        if (result) {
            std::string s;
            if (cv4py::toNarrow(r, &s)) *result = s.c_str();
            else ok = coerceWarn(m, f, "CvString");
        }
        cv4py::decref(r);
        return ok;
    }

    virtual bool callFunction(const char* m, const char* f, void* a, CvWString* result)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        if (result) {
            std::wstring s;
            if (cv4py::toWide(r, &s)) *result = s.c_str();
            else ok = coerceWarn(m, f, "CvWString");
        }
        cv4py::decref(r);
        return ok;
    }

    virtual bool callFunction(const char* m, const char* f, void* a,
                              std::vector<byte>* pList)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        if (pList) {
            std::vector<long> v;
            if (cv4py::toLongVector(r, &v, 0)) {
                pList->clear();
                pList->reserve(v.size());
                for (size_t i = 0; i < v.size(); ++i)
                    pList->push_back((byte)(v[i] & 0xff));
            } else ok = coerceWarn(m, f, "vector<byte>");
        }
        cv4py::decref(r);
        return ok;
    }

    virtual bool callFunction(const char* m, const char* f, void* a,
                              std::vector<int>* pIntList)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        if (pIntList) {
            std::vector<long> v;
            if (cv4py::toLongVector(r, &v, 0)) {
                pIntList->clear();
                pIntList->reserve(v.size());
                for (size_t i = 0; i < v.size(); ++i)
                    pIntList->push_back((int)v[i]);
            } else ok = coerceWarn(m, f, "vector<int>");
        }
        cv4py::decref(r);
        return ok;
    }

    /* Preallocated-array form. *iListSize is IN (capacity) / OUT (count).
     * No DLL call site uses it today, but an unimplemented override here
     * would silently truncate whichever mod first does. */
    virtual bool callFunction(const char* m, const char* f, void* a,
                              int* pIntList, int* iListSize)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        std::vector<long> v;
        if (cv4py::toLongVector(r, &v, 0)) {
            int cap = (iListSize && *iListSize > 0) ? *iListSize : (int)v.size();
            int n   = (int)v.size();
            if (n > cap) {
                fprintf(stderr, "[py] %s.%s returned %d ints, capacity %d — truncated\n",
                        m ? m : "?", f ? f : "?", n, cap);
                n = cap;
            }
            if (pIntList) for (int i = 0; i < n; ++i) pIntList[i] = (int)v[i];
            if (iListSize) *iListSize = n;
        } else ok = coerceWarn(m, f, "int[]");
        cv4py::decref(r);
        return ok;
    }

    virtual bool callFunction(const char* m, const char* f, void* a,
                              std::vector<float>* pFloatList)
    {
        PyObject* r = dispatch(m, f, a);
        if (!r) return false;
        bool ok = true;
        if (pFloatList) {
            std::vector<double> v;
            if (cv4py::toDoubleVector(r, &v)) {
                pFloatList->clear();
                pFloatList->reserve(v.size());
                for (size_t i = 0; i < v.size(); ++i)
                    pFloatList->push_back((float)v[i]);
            } else ok = coerceWarn(m, f, "vector<float>");
        }
        cv4py::decref(r);
        return ok;
    }

    /* One-int-argument helper. Builds the argsList tuple itself. */
    virtual bool callPythonFunction(const char* m, const char* f, int iArg,
                                    long* result)
    {
        if (!shouldDispatch(m)) {
            m_lastUsedDefault = false;
            char b[16];
            _snprintf(b, sizeof b, "%d", iArg);
            b[sizeof b - 1] = 0;
            queueLine(m, f, b);
            return false;
        }
        long v = iArg;
        PyObject* args = cv4py::argsListOfInts(&v, 1);
        PyObject* r = dispatchTuple(m, f, args);
        cv4py::decref(args);
        if (!r) return false;
        bool ok = true;
        if (result) {
            long out = 0;
            if (cv4py::toLong(r, &out)) *result = out;
            else ok = cv4py::isNone(r) ? false : coerceWarn(m, f, "long");   /* None: the function gave no answer, which is usual */
        }
        cv4py::decref(r);
        return ok;
    }

    /* Whether the last dispatched call ended in CyPythonMgr().
     * allowDefaultImpl() — the script's way of saying "I exist but want the
     * C++ default this time". False for forwarded calls, which is correct:
     * every DLL site guards on callFunction()'s return first. */
    virtual bool pythonUsingDefaultImpl() { return m_lastUsedDefault; }

    /* ── Event drain (forward path) ───────────────────────────────────── */

    void drainEvents(cv4_ipc_conn* c) {
        if (m_dropped) {
            fprintf(stderr, "[pyevent] %u call(s) dropped (queue full)\n",
                    (unsigned)m_dropped);
            m_dropped = 0;
        }
        if (!c || m_events.empty()) return;
        unsigned sent = 0;
        for (size_t i = 0; i < m_events.size(); ++i) {
            std::string payload = m_events[i].first;
            if (m_events[i].second > 1) {
                char rb[24];
                _snprintf(rb, sizeof rb, "\t(x%d)", m_events[i].second);
                rb[sizeof rb - 1] = 0;
                payload += rb;
            }
            if (cv4_ipc_post(c, CV4_IFACE_CONTROL, CV4_CTRL_METHOD_GAME_EVENT,
                             payload.c_str(), (uint32_t)payload.size()) == 0)
                ++sent;
        }
        fprintf(stderr, "[pyevent] forwarded %u/%u python call(s)\n",
                sent, (unsigned)m_events.size());
        m_events.clear();
    }

private:
    enum { kMaxQueued = 2048, kMaxShownArgs = 16 };

    typedef PyObject* (__cdecl *PyObjStrFn)(PyObject*);
    typedef char*     (__cdecl *PyStrAsFn)(PyObject*);
    typedef void      (__cdecl *PyRefFn)(PyObject*);
    typedef void      (__cdecl *PyVoidFn)(void);

    std::vector<std::pair<std::string, int> > m_events;
    std::set<void*>                           m_live;
    std::set<std::string>                     m_dispatch;
    unsigned                                  m_dropped;
    bool                                      m_lastUsedDefault;
    bool                                      m_dispatchAll;
    bool                                      m_rules, m_always;
    PyObject*                                 m_mgrDict;   /* borrowed */
    unsigned                                  m_calls;
    unsigned                                  m_dispatched;

    /* Legacy stringify helpers, used only on the forward path. */
    bool       m_pyResolved;
    PyObjStrFn m_pyStr;
    PyStrAsFn  m_pyAsStr;
    PyRefFn    m_pyDecRef;
    PyVoidFn   m_pyErrClear;

    static std::string lower(const std::string& s)
    {
        std::string r(s);
        for (size_t i = 0; i < r.size(); ++i)
            if (r[i] >= 'A' && r[i] <= 'Z') r[i] = (char)(r[i] - 'A' + 'a');
        return r;
    }

    /* CvGameInterface functions the DLL has no answer of its own for. It reads
     * getExtraCost's result uninitialised (absurd upkeep), and takes "no answer"
     * from getExperienceNeeded as 0, which lets AI_promote loop for ever. The
     * other hooks have C++ defaults and stay forwarded. */
    static bool isRule(const char* m, const char* f)
    {
        if (!m || !f) return false;
        if (cv4AnsweringPopup()) return true;
        /* A question the rules ask a screen (Rhye's stability and goals). */
        if (strcmp(m, "CvScreensInterface") == 0 && (strncmp(f, "get", 3) == 0 || strncmp(f, "count", 5) == 0)) return true;
        /* Events, random events, spells and the smaller script modules. Not the
         * screens: the host opens those itself. */
        if (strncmp(m, "Cv", 2) == 0 && strcmp(m, "CvScreensInterface") != 0) return true;
        /* The mod's rule script. The DLL's own defaults are no substitute: for
         * some questions (canBuild, canRazeCity) silence means "no". */
        return m && f && strcmp(m, "CvGameInterface") == 0;
    }

    /* Rules whose result the DLL reads without having set a default. */
    static bool needsAnswer(const char* f)
    {
        return (strcmp(f, "getExtraCost") == 0 || strcmp(f, "getExperienceNeeded") == 0 || strcmp(f, "calculateScore") == 0 || strcmp(f, "getWidgetHelp") == 0 ||
                strcmp(f, "isVictory") == 0 || strcmp(f, "isVictoryTest") == 0 ||
                strcmp(f, "doPillageGold") == 0 || strcmp(f, "doCityCaptureGold") == 0);
    }

    /* Used while the scripts are not up, or if one raises. */
    bool ruleFallback(const char* m, const char* f, void* args, long* out) const
    {
        if (!m || !f || strcmp(m, "CvGameInterface") != 0 || !needsAnswer(f)) return false;
        *out = 0;
        if (strcmp(f, "getExperienceNeeded") == 0) {
            /* CvGameUtils.getExperienceNeeded without the player's modifier. */
            long level = 1;
            cv4py::Api* a = cv4py::api();
            if (a->ok && args && m_live.find(args) != m_live.end()) {
                PyObject* o = a->SequenceGetItem((PyObject*)args, 0);
                if (o) { cv4py::toLong(o, &level); a->DecRef(o); }
                else a->ErrClear();
            }
            *out = xpScale() * (level < 13 ? level * level + 1 : 170 + (level - 13) * 25);
        }
        return true;
    }

    bool shouldDispatch(const char* module) const
    {
        if (!cv4py::ready()) return false;
        if (!module || !module[0]) return false;
        if (m_dispatchAll) return true;
        std::string m = lower(module);
        /* The selected map script is always live — it IS the thing the
         * setup screen chose. */
        const std::string& script = cv4setup::current().script;
        if (cv4setup::current().scenario.empty() && !script.empty() && lower(script) == m) return true;
        return m_dispatch.find(m) != m_dispatch.end();
    }

    bool moduleImported(const char* module) const
    {
        cv4py::Api* a = cv4py::api();
        if (!a->ok) return false;
        PyObject* sys = a->ImportModule("sys");
        if (!sys) { a->ErrClear(); return false; }
        PyObject* mods = a->ObjectGetAttrString(sys, "modules");
        a->DecRef(sys);
        if (!mods) { a->ErrClear(); return false; }
        PyObject* hit = a->DictGetItemString(mods, module);  /* borrowed */
        a->DecRef(mods);
        if (!hit) { a->ErrClear(); return false; }
        return true;
    }

    void resetDefaultImplFlag()
    {
        m_lastUsedDefault = false;
        cv4py::Api* a = cv4py::api();
        if (!a->ok || !m_mgrDict) return;
        PyObject* zero = a->IntFromLong(0);
        if (!zero) { a->ErrClear(); return; }
        a->DictSetItemString(m_mgrDict, "defaultImpl", zero);
        a->DecRef(zero);
    }

    void readDefaultImplFlag()
    {
        cv4py::Api* a = cv4py::api();
        if (!a->ok || !m_mgrDict) return;
        PyObject* v = a->DictGetItemString(m_mgrDict, "defaultImpl"); /* borrowed */
        if (!v) { a->ErrClear(); return; }
        long l = 0;
        if (cv4py::toLong(v, &l)) m_lastUsedDefault = (l != 0);
    }

    bool coerceWarn(const char* m, const char* f, const char* want)
    {
        /* Once for each function: the spell checks ask tens of thousands of times a game. */
        static std::set<std::string> told;
        if ((!m || strcmp(m, "CvEventInterface") != 0) && told.insert(std::string(m ? m : "?") + "." + (f ? f : "?")).second)
            fprintf(stderr, "[py] %s.%s result not coercible to %s — treating as unhandled (said once)\n",
                    m ? m : "?", f ? f : "?", want);
        return false;
    }

    /* Consume an args pointer that came from our MakeFunctionArgs.
     * Returns the tuple (still owned by us) or 0 if `arg` is foreign. */
    PyObject* claimArgs(void* arg)
    {
        if (!arg) return 0;
        std::set<void*>::iterator it = m_live.find(arg);
        if (it == m_live.end()) return 0;
        m_live.erase(it);
        return (PyObject*)arg;
    }

    /* The core: resolve module.fxn, run it (or forward it), release the
     * argument tuple. Returns a NEW reference to the result, or 0 for
     * "not handled by Python". */
    PyObject* dispatch(const char* module, const char* fxn, void* arg)
    {
        Cv4ProfTag prof(10);            /* the mod's scripts, called by the rules */
        ++m_calls;
        PyObject* args = claimArgs(arg);

        if (!shouldDispatch(module) &&
            !(m_rules && cv4py::ready() && isRule(module, fxn))) {
            m_lastUsedDefault = false;
            forward(module, fxn, args, arg);
            return 0;
        }
        /* ARGUMENT SHAPE: Civ4 hooks take ONE parameter that receives the
         * whole argument list -
         *     def getCustomMapOptionDefault(argsList):
         *         optionID = argsList[0]
         * - so the flat N-tuple CyArgsList built has to be handed over as a
         * single positional argument. Passing it straight to
         * PyObject_CallObject splats it into N arguments instead, and the
         * script then indexes an int: "TypeError: unsubscriptable". Hooks
         * taking no arguments arrive with args == 0 and are called with no
         * arguments, unchanged. */
        PyObject* callArgs = 0;
        if (args) {
            cv4py::Api* a = cv4py::api();
            callArgs = a->TupleNew(1);
            if (callArgs) {
                a->TupleSetItem(callArgs, 0, args);   /* steals our ref */
            } else {
                a->ErrClear();
                cv4py::decref(args);
            }
        }
        PyObject* r = dispatchTuple(module, fxn, callArgs);
        if (callArgs) cv4py::decref(callArgs);        /* releases args too */
        return r;
    }

    /* Dispatch with an args tuple we do NOT own (caller releases). */
    PyObject* dispatchTuple(const char* module, const char* fxn, PyObject* args)
    {
        resetDefaultImplFlag();
        bool missing = false;
        PyObject* r = cv4py::callModuleFunction(module, fxn, args, &missing);
        if (!r) {
            /* `missing` = the script simply doesn't override this hook,
             * which is the designed-for case and not worth logging. An
             * actual exception is worth logging loudly — a raising map
             * script otherwise looks identical to a missing one and the
             * map silently falls back to the C++ default. */
            if (!missing && cv4py::lastError()[0])
                fprintf(stderr, "[py] EXCEPTION in %s.%s: %s\n",
                        module ? module : "?", fxn ? fxn : "?",
                        cv4py::lastError());
            return 0;
        }
        ++m_dispatched;
        readDefaultImplFlag();
        return r;
    }

    /* Forward path: record the call for the engine, release the tuple. */
    void forward(const char* module, const char* fxn, PyObject* args, void* rawArg)
    {
        std::string text;
        if (args) {
            text = formatTuple(args);
            cv4py::decref(args);
        } else if (rawArg) {
            /* fxnArg that didn't come from our MakeFunctionArgs — unknown
             * ownership, so record the pointer and leave it alone. */
            char b[32];
            _snprintf(b, sizeof b, "<extern %p>", rawArg);
            b[sizeof b - 1] = 0;
            text = b;
        }
        queueLine(module, fxn, text.c_str());
    }

    void resolvePy() {
        if (m_pyResolved) return;
        m_pyResolved = true;
        HMODULE h = GetModuleHandleA("python24.dll");
        if (!h) return;
        m_pyStr      = (PyObjStrFn)cv4::proc(h, "PyObject_Str");
        m_pyAsStr    = (PyStrAsFn)cv4::proc(h, "PyString_AsString");
        m_pyDecRef   = (PyRefFn)cv4::proc(h, "Py_DecRef");
        m_pyErrClear = (PyVoidFn)cv4::proc(h, "PyErr_Clear");
    }

    /* str() every element of an args tuple, for the event log. */
    std::string formatTuple(PyObject* t)
    {
        resolvePy();
        cv4py::Api* a = cv4py::api();
        if (!a->ok || !m_pyStr || !m_pyAsStr) return std::string();
        int n = a->SequenceSize(t);
        if (n < 0) { a->ErrClear(); return std::string(); }
        std::string out;
        for (int i = 0; i < n; ++i) {
            if (i >= kMaxShownArgs) { out += ", ..."; break; }
            if (i) out += ", ";
            PyObject* it = a->SequenceGetItem(t, i);
            if (!it) { a->ErrClear(); out += "?"; continue; }
            char rb[200];
            rb[0] = 0;
            int rc = cv4py::sehStr(a, it, rb, sizeof rb);
            a->DecRef(it);
            if      (rc == 1)  out += rb;
            else if (rc == 0)  { a->ErrClear(); out += "?"; }
            else               out += "<bad>";
        }
        if (out.size() > 480) { out.resize(480); out += "..."; }
        return out;
    }

    void queueLine(const char* mod, const char* fxn, const char* args) {
        std::string line;
        line += (mod && mod[0]) ? mod : "?";
        line += '\t';
        line += (fxn && fxn[0]) ? fxn : "?";
        line += '\t';
        line += args ? args : "";
        if (!m_events.empty() && m_events.back().first == line) {
            ++m_events.back().second;          /* collapse consecutive repeats */
            return;
        }
        if (m_events.size() >= (size_t)kMaxQueued) { ++m_dropped; return; }
        m_events.push_back(std::make_pair(line, 1));
    }
};

#endif
