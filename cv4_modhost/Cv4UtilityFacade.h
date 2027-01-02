/* Cv4UtilityFacade — the CvDLLUtilityIFaceBase that ModHost hands to the
 * mod DLL via setDLLIFace.
 *
 * Derives from the generated Cv4UtilityDefault (each method answers with
 * nothing) and overrides:
 *   - iface getters → return host-local sub-iface impl pointers (NEVER NULL,
 *     because the DLL dispatches method calls through these
 *     pointers and a NULL would AV)
 *   - memory, logging, names and paths, texts
 */
#ifndef CV4_MODHOST_UTILITY_FACADE_H
#define CV4_MODHOST_UTILITY_FACADE_H

#include "cv4_iface_defaults.h"
#include "Cv4Replays.h"
#include "Cv4XmlIFaceImpl.h"
#include "Cv4SaveRequests.h"
#include "Cv4Sounds.h"
#include "Cv4Diplomacy.h"

class Cv4UtilityFacade : public Cv4UtilityDefault {
public:
    /* All 13 sub-iface pointers are required and must be non-NULL. */
    Cv4UtilityFacade(cv4_ipc_conn*               conn,
                     Cv4EntityDefault*          entity,
                     Cv4EngineDefault*          engine,
                     Cv4InterfaceDefault*       iface,
                     Cv4XmlIFaceImpl*            xml,
                     Cv4IniParserDefault*       iniparser,
                     Cv4SymbolDefault*          symbol,
                     Cv4FeatureDefault*         feature,
                     Cv4RouteDefault*           route,
                     Cv4PlotBuilderDefault*     plot_builder,
                     Cv4RiverDefault*           river,
                     CvDLLFAStarIFaceBase*       fa_star,
                     Cv4FlagEntityDefault*      flag_entity,
                     Cv4PythonDefault*          python)
        :
          m_entity(entity), m_engine(engine), m_iface(iface), m_xml(xml),
          m_iniparser(iniparser), m_symbol(symbol), m_feature(feature),
          m_route(route), m_plot_builder(plot_builder), m_river(river),
          m_fa_star(fa_star), m_flag_entity(flag_entity), m_python(python) {}

    /* Sub-iface getters — all return real instance pointers, never NULL. */
    virtual CvDLLEntityIFaceBase*       getEntityIFace()      { return m_entity;       }
    virtual CvDLLInterfaceIFaceBase*    getInterfaceIFace()   { return m_iface;        }
    virtual CvDLLEngineIFaceBase*       getEngineIFace()      { return m_engine;       }
    virtual CvDLLIniParserIFaceBase*    getIniParserIFace()   { return m_iniparser;    }
    virtual CvDLLSymbolIFaceBase*       getSymbolIFace()      { return m_symbol;       }
    virtual CvDLLFeatureIFaceBase*      getFeatureIFace()     { return m_feature;      }
    virtual CvDLLRouteIFaceBase*        getRouteIFace()       { return m_route;        }
    virtual CvDLLPlotBuilderIFaceBase*  getPlotBuilderIFace() { return m_plot_builder; }
    virtual CvDLLRiverIFaceBase*        getRiverIFace()       { return m_river;        }
    virtual CvDLLFAStarIFaceBase*       getFAStarIFace()      { return m_fa_star;      }
    virtual CvDLLXmlIFaceBase*          getXMLIFace()         { return m_xml;          }
    virtual CvDLLFlagEntityIFaceBase*   getFlagEntityIFace()  { return m_flag_entity;  }
    virtual CvDLLPythonIFaceBase*       getPythonIFace()      { return m_python;       }

    /* Sound: asked for by number, passed on by name. */
    virtual bool getAudioDisabled()                                   { return false; }
    virtual int  getAudioTagIndex(const TCHAR* szTag, int iScriptType) { return cv4sound::index(szTag, iScriptType); }
    virtual void DoSound(int iScriptId)                { cv4sound::play(cv4sound::name(iScriptId, AUDIOTAG_2DSCRIPT)); }
    virtual void Do3DSound(int iScriptId, NiPoint3 at) { cv4sound::play(cv4sound::name(iScriptId, AUDIOTAG_3DSCRIPT), at); }

    /* Memory + log + path + variadic-text — host-local (see .cpp). */
    virtual void  delMem(void* p);
    virtual void* newMem(size_t size);
    virtual void  delMem(void* p, const char* pcFile, int iLine);
    virtual void* newMem(size_t size, const char* pcFile, int iLine);
    virtual void  delMemArray(void* p, const char* pcFile, int iLine);
    virtual void* newMemArray(size_t size, const char* pcFile, int iLine);
    virtual void* reallocMem(void* a, unsigned int uiBytes, const char* pcFile, int iLine);
    virtual unsigned int memSize(void* a);
    virtual void logMsg(const char* pLogFileName, const char* pBuf,
                        bool bWriteToConsole, bool bTimeStamp);
    virtual const char* getModName(bool bFullPath = false) const;
    virtual const char* getDLLPath() const;
    virtual CvWString getText(CvWString szIDTag, ...);
    /* getDescription() on every *Info routes through getObjectText (NOT getText),
     * so without this override all info names (units, buildings, techs...) render
     * empty in the HUD/advisors. Same GameText lookup as getText. */
    virtual CvWString getObjectText(CvWString szIDTag, uint uiForm, bool bNoSubs);
    /* How many forms a name has; links by name compare with each of them. */
    virtual uint getNumForms(CvWString szIDTag);

    /* Map-script identity.
     * CvInitCore::setMapScriptName -> refreshCustomMapOptions consults
     * pythonMapExists() before it will ask Python for a script's custom
     * options, and CvMapGenerator logs getMapScriptName(). With
     * the default answer the chosen script would never be asked. */
    virtual CvWString getMapScriptName();                  /* slot 72 */
    virtual bool      isDescFileName(const char* szFileName);   /* slot 74 */
    virtual bool      pythonMapExists(const char* szMapName);   /* slot 77 */

    /* Time-pacing. These are used as divisors inside the SDK's setInitialItems / starting-
     * plot search code. Returning 0 → integer divide-by-zero. */
    virtual int   getMillisecsPerTurn();   /* slot 66 */
    virtual float getSecsPerTurn();        /* slot 67 */
    virtual int   getTurnsPerSecond();     /* slot 68 */
    virtual int   getTurnsPerMinute();     /* slot 69 */

    /* Single-player loopback. The DLL allocates a message for every player
     * command and hands it over; executing it at once would re-enter the DLL
     * in the middle of the caller, so the live loop runs them between ticks. */
    virtual void sendMessageData(CvMessageData* pData);
    void pumpMessages();

    /* Codes of the text icons that belong to no info class (happy, strength...).
     * The DLL proposes codes that overlap its bonus icons, so we keep our own:
     * see SYMBOL_BASE in Cv4LiveInterface.h. */
    virtual int  getSymbolID(int iID);
    virtual void setSymbolID(int iID, int iValue);
    /* Caveman2Cosmos numbers them itself, by their place in its sheet. */
    static std::vector<int>& symbolIds() { static std::vector<int> v; return v; }
    /* "Detailed city info" of the graphics options, which the DLL asks about for the
     * city bars' texts; post_city_snapshot() sets it. The other options: not yet. */
    static bool& cityDetail() { static bool b = true; return b; }
    virtual bool getGraphicOption(GraphicOptionTypes eGraphicOption) { return eGraphicOption == GRAPHICOPTION_CITY_DETAIL && cityDetail(); }

    /* The mod's own logs (CvDLLUtilityIFaceBase::logMsg). As in the original they are only
     * kept when the player asks for them, LoggingEnabled = 1, and then each in its own file
     * in a Logs folder beside the host's log. Without that only what tells of a fault in the
     * mod's files goes on, into the host's log. dllLogDir(): that folder, with a slash. */
    static int& dllLogs() { static int n = 0; return n; }
    static std::string& dllLogDir() { static std::string s; return s; }
    /* "Allow cheats" in Game Details; asked for every random number. */
    static int& cheats() { static int n = 0; return n; }
    virtual int  getChtLvl()        { return cheats(); }
    virtual void setChtLvl(int n)   { cheats() = n; }
    /* The DLL has already changed the names; nobody else has to hear of it. */
    virtual void sendPlayerInfo(PlayerTypes) { m_iface->makeInterfaceDirty(); }
    virtual void sendGameInfo(const CvWString& szGameName, const CvWString& szAdminPassword);
    virtual char* md5String(char* s)
    { static std::string t; t = cv4::md5_text(s ? s : ""); return (char*)t.c_str(); }
    virtual int  loadReplays(std::vector<CvReplayInfo*>& list);
    /* Held in the engine's window when the player last did something. */
    static int& keys() { static int k = 0; return k; }   /* 1 shift, 2 ctrl, 4 alt */
    virtual bool altKey()   { return (keys() & 4) != 0; }
    virtual bool shiftKey() { return (keys() & 1) != 0; }
    virtual bool ctrlKey()  { return (keys() & 2) != 0; }

    static bool& editing() { static bool b = false; return b; }
    virtual bool GetWorldBuilderMode() { return editing(); }

    /* "Exit to desktop": the engine is told, and its closing ends the game. */
    static bool& done() { static bool b = false; return b; }
    virtual void SaveGame(SaveGameTypes) { cv4saves::asked() |= cv4saves::ASK_SAVE; }
    virtual void LoadGame()  { cv4saves::asked() |= cv4saves::ASK_LOAD; }
    /* Diplomacy: see Cv4Diplomacy.h. */
    virtual bool isDiplomacy()        { return cv4diplo::active(); }
    virtual int  getDiplomacyPlayer() { return cv4diplo::active() ? cv4diplo::st().who : -1; }
    virtual void endDiplomacy()       { if (cv4diplo::active()) cv4diplo::st().end = true; }
    virtual void beginDiplomacy(CvDiploParameters* p, PlayerTypes ePlayer) { cv4diplo::queue(p, (int)ePlayer); }
    virtual void sendDiploEvent(PlayerTypes eWho, DiploEventTypes e, int a, int b) { cv4diplo::sendEvent((int)eWho, (int)e, a, b); }
    virtual void sendImplementDealMessage(PlayerTypes eWho, CLinkList<TradeData>* pOurs, CLinkList<TradeData>* pTheirs)
    { cv4diplo::sendImplement((int)eWho, pOurs, pTheirs); }
    virtual void sendKillDeal(int iDeal, bool bFromDiplomacy) { cv4diplo::sendKill(iDeal, bFromDiplomacy); }
    virtual void updateDiplomacyAttitude(bool) { if (cv4diplo::active()) m_iface->makeInterfaceDirty(); }
    virtual bool isMPDiplomacy()         { return false; }
    virtual bool isMPDiplomacyScreenUp() { return false; }
    virtual void QuickSave() { cv4saves::asked() |= cv4saves::ASK_QUICK; }
    virtual void SetDone(bool b) { done() = b; m_iface->makeInterfaceDirty(); }

private:
    std::vector<CvMessageData*> m_messages;
    Cv4EntityDefault*      m_entity;
    Cv4EngineDefault*      m_engine;
    Cv4InterfaceDefault*   m_iface;
    Cv4XmlIFaceImpl*        m_xml;
    Cv4IniParserDefault*   m_iniparser;
    Cv4SymbolDefault*      m_symbol;
    Cv4FeatureDefault*     m_feature;
    Cv4RouteDefault*       m_route;
    Cv4PlotBuilderDefault* m_plot_builder;
    Cv4RiverDefault*       m_river;
    /* Base type, not the IPC stub: FAStar is served locally by
     * Cv4FAStarIFaceImpl (real A* / flood-fill). */
    CvDLLFAStarIFaceBase*   m_fa_star;
    Cv4FlagEntityDefault*  m_flag_entity;
    Cv4PythonDefault*      m_python;
};

#endif
