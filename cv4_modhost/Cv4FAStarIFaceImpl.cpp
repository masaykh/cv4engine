/* Cv4FAStarIFaceImpl.cpp - hands the DLL's calls to our pathfinder (cv4_pathfinder.h).
 *
 * The DLL gets a handle from create() and configures it later with Initialize(), but
 * our FAStar takes its settings when constructed. So create() returns bare memory and
 * Initialize() constructs in it; m_ready lists the handles that hold an object.
 *
 * Each signature must equal the one in CvDLLFAStarIFaceBase: a near miss compiles, but
 * makes a new virtual method instead of filling the slot the DLL calls.
 */
#include <new>
#include <set>
#include <stdio.h>
#include <stdlib.h>

#include "cv4_pathfinder.h"
#include "cv4_prof.h"
#include "Cv4FAStarIFaceImpl.h"

extern bool g_log_detail;   /* main.cpp: LogDetail = 1 in the settings */
namespace {

class PathfinderIFace : public CvDLLFAStarIFaceBase
{
public:
    PathfinderIFace() : m_searches(0) {}
    unsigned searches() const { return m_searches; }

    virtual FAStar* create() { return (FAStar*)calloc(1, sizeof(FAStar)); }

    virtual void destroy(FAStar*& p, bool)
    {
        clear(p);
        free(p);
        p = 0;
    }

    virtual void Initialize(FAStar* p, int iColumns, int iRows, bool bWrapX, bool bWrapY,
                            FAPointFunc DestValidFunc, FAHeuristic HeuristicFunc, FAStarFunc CostFunc,
                            FAStarFunc ValidFunc, FAStarFunc NotifyChildFunc, FAStarFunc NotifyListFunc, void* pData)
    {
        if (!p) return;
        clear(p);
        new (p) FAStar(iColumns, iRows, bWrapX, bWrapY, DestValidFunc, HeuristicFunc, CostFunc,
                       ValidFunc, NotifyChildFunc, NotifyListFunc, pData);
        m_ready.insert(p);
        if (g_log_detail) fprintf(stderr, "[fastar] Initialize %p: %dx%d wrap=%d/%d\n", (void*)p, iColumns, iRows, (int)bWrapX, (int)bWrapY);
    }

    virtual bool GeneratePath(FAStar* p, int iXstart, int iYstart, int iXdest, int iYdest,
                              bool bCardinalOnly, int iInfo, bool bReuse)
    {
        if (!ready(p)) return false;
        Cv4ProfTag prof(11);            /* path finding for the rules */
        ++m_searches;
        return p->generate(iXstart, iYstart, iXdest, iYdest, bCardinalOnly, iInfo, bReuse);
    }

    virtual void SetData(FAStar* p, const void* pData) { if (ready(p)) p->setData(pData); }
    virtual FAStarNode* GetLastNode(FAStar* p)         { return ready(p) ? p->lastNode() : 0; }
    virtual bool IsPathStart(FAStar* p, int iX, int iY) { return ready(p) && p->startX() == iX && p->startY() == iY; }
    virtual bool IsPathDest(FAStar* p, int iX, int iY)  { return ready(p) && p->goalX() == iX && p->goalY() == iY; }
    virtual int  GetStartX(FAStar* p) { return ready(p) ? p->startX() : -1; }
    virtual int  GetStartY(FAStar* p) { return ready(p) ? p->startY() : -1; }
    virtual int  GetDestX(FAStar* p)  { return ready(p) ? p->goalX() : -1; }
    virtual int  GetDestY(FAStar* p)  { return ready(p) ? p->goalY() : -1; }
    virtual int  GetInfo(FAStar* p)   { return ready(p) ? p->info() : 0; }
    virtual void ForceReset(FAStar* p) { if (ready(p)) p->forceReset(); }

private:
    bool ready(FAStar* p) const { return m_ready.count(p) != 0; }
    void clear(FAStar* p) { if (m_ready.erase(p)) p->~FAStar(); }

    std::set<FAStar*> m_ready;
    unsigned          m_searches;
};

PathfinderIFace* g_iface = 0;

}

CvDLLFAStarIFaceBase* cv4_create_fastar_iface()
{
    if (!g_iface) g_iface = new PathfinderIFace();
    return g_iface;
}

unsigned cv4_fastar_path_count() { return g_iface ? g_iface->searches() : 0; }
