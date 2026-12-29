// Grid pathfinder (A* and flood fill) driven by the game library's callbacks.
// SPDX-License-Identifier: Apache-2.0
#ifndef CV4_PATHFINDER_H
#define CV4_PATHFINDER_H

#include <vector>

#include "FAStarNode.h"
#include "CvDLLFAStarIFaceBase.h"

class FAStar
{
public:
	// Any callback may be NULL: everything is allowed, h is 0, a step costs 1, nobody is notified.
	FAStar(int cols, int rows, bool wrapX, bool wrapY, FAPointFunc destValid, FAHeuristic h,
		FAStarFunc cost, FAStarFunc valid, FAStarFunc notifyChild, FAStarFunc notifyList,
		const void* data);

	// Searches for a path. Goal (-1,-1) visits everything reachable and returns false.
	// Nodes stay readable until the next search that has to start afresh.
	// Calling this from a callback of the same object is refused (false).
	bool generate(int sx, int sy, int gx, int gy, bool cardinalOnly, int info, bool reuse);

	void setData(const void* data) { m_data = data; }
	void forceReset() { m_kept = false; }

	int info() const { return m_info; }
	int startX() const { return m_startX; }
	int startY() const { return m_startY; }
	int goalX() const { return m_goalX; }
	int goalY() const { return m_goalY; }
	FAStarNode* lastNode() const { return m_last; }

private:
	// Copy of a node's sort key, so that heap work does not touch the big nodes.
	struct HeapItem
	{
		int f;
		int g;
		int order; // arrival number, the last tie-break
		int index; // into m_nodes
	};

	struct List
	{
		List() : head(0), tail(0) {}
		FAStarNode* head;
		FAStarNode* tail;
	};

	FAStar(const FAStar&);
	FAStar& operator=(const FAStar&);

	bool onGrid(int x, int y) const;
	int indexOf(const FAStarNode* node) const;
	int neighbours(const FAStarNode* node, FAStarNode** out);

	int stepPrice(FAStarNode* from, FAStarNode* to);
	void setCosts(FAStarNode* node, int g);
	void tellChild(FAStarNode* parent, FAStarNode* node, int code);
	void tellList(FAStarNode* node, int code);

	void begin(int startIndex);
	void retarget();
	bool run(FAStarNode* goal);
	void closeNode(FAStarNode* node);
	void expand(FAStarNode* node);
	void updateDescendants(FAStarNode* top);

	void attach(FAStarNode* parent, FAStarNode* child);
	void detach(FAStarNode* child);
	static bool descendsFrom(const FAStarNode* node, const FAStarNode* ancestor);

	void link(FAStarNode* node, FAStarListType type);
	void unlink(FAStarNode* node);

	static bool before(const HeapItem& a, const HeapItem& b);
	void place(int pos, const HeapItem& item);
	void siftUp(int pos);
	void siftDown(int pos);
	void heapPush(FAStarNode* node);
	FAStarNode* heapPop();
	void heapUpdate(FAStarNode* node);

	const int m_cols;
	const int m_rows;
	const bool m_wrapX;
	const bool m_wrapY;
	const FAPointFunc m_destValid;
	const FAHeuristic m_heuristic;
	const FAStarFunc m_cost;
	const FAStarFunc m_valid;
	const FAStarFunc m_notifyChild;
	const FAStarFunc m_notifyList;
	const void* m_data;

	// The request being answered.
	int m_startX, m_startY, m_goalX, m_goalY, m_info;
	FAStarNode* m_last;
	bool m_busy;

	// The search held in the nodes. Kept apart from the request, because a refused
	// request must not disturb it.
	bool m_kept;
	int m_keptStart;
	int m_keptInfo;
	bool m_cardinal;
	FAStarNode* m_unexpanded; // goal that was closed but whose neighbours were not looked at yet

	std::vector<FAStarNode> m_nodes;
	std::vector<int> m_used; // nodes to clear before the next fresh search
	std::vector<HeapItem> m_heap;
	std::vector<int> m_heapPos; // per node, only meaningful while it is open
	List m_lists[NUM_FASTARLIST_TYPES];
};

#endif
