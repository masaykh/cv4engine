// Grid pathfinder (A* and flood fill) driven by the game library's callbacks.
// SPDX-License-Identifier: Apache-2.0
#include "cv4_pathfinder.h"

#include <climits>
#include <cstddef>

namespace
{
	// Straight steps first: cardinal searches use only these, and ties then favour straight paths.
	const int STEP_X[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };
	const int STEP_Y[8] = { 1, 0, -1, 0, 1, -1, -1, 1 };

	// Rules may use huge prices for "avoid this", so sums must not overflow. Both are >= 0.
	int addCapped(int a, int b)
	{
		return a > INT_MAX - b ? INT_MAX : a + b;
	}

	// Moves v by one step on an axis; false when that leaves the grid.
	bool stepAxis(int& v, int step, int size, bool wrap)
	{
		v += step;
		if (v >= 0 && v < size)
			return true;
		if (!wrap)
			return false;
		v = v < 0 ? size - 1 : 0;
		return true;
	}

	// Clears the flag on every way out, exceptions included.
	class BusyMark
	{
	public:
		explicit BusyMark(bool& flag) : m_flag(flag) { m_flag = true; }
		~BusyMark() { m_flag = false; }
	private:
		BusyMark(const BusyMark&);
		BusyMark& operator=(const BusyMark&);
		bool& m_flag;
	};
}

FAStar::FAStar(int cols, int rows, bool wrapX, bool wrapY, FAPointFunc destValid, FAHeuristic h,
	FAStarFunc cost, FAStarFunc valid, FAStarFunc notifyChild, FAStarFunc notifyList,
	const void* data)
	: m_cols(cols > 0 ? cols : 0), m_rows(rows > 0 ? rows : 0), m_wrapX(wrapX), m_wrapY(wrapY),
	m_destValid(destValid), m_heuristic(h), m_cost(cost), m_valid(valid),
	m_notifyChild(notifyChild), m_notifyList(notifyList), m_data(data),
	m_startX(-1), m_startY(-1), m_goalX(-1), m_goalY(-1), m_info(0), m_last(NULL), m_busy(false),
	m_kept(false), m_keptStart(-1), m_keptInfo(0), m_cardinal(false), m_unexpanded(NULL),
	m_nodes(static_cast<std::size_t>(m_cols) * m_rows), m_heapPos(m_nodes.size(), -1)
{
	for (std::size_t i = 0; i < m_nodes.size(); ++i)
	{
		m_nodes[i].clear();
		m_nodes[i].m_iX = static_cast<int>(i) % m_cols;
		m_nodes[i].m_iY = static_cast<int>(i) / m_cols;
	}
}

bool FAStar::generate(int sx, int sy, int gx, int gy, bool cardinalOnly, int info, bool reuse)
{
	if (m_busy)
		return false;
	BusyMark busy(m_busy);

	// Callbacks ask for these, so they are set before the first one can run.
	m_startX = sx;
	m_startY = sy;
	m_goalX = gx;
	m_goalY = gy;
	m_info = info;
	m_last = NULL;

	// The caller considers the old search stale, even if this request is refused below.
	if (!reuse)
		m_kept = false;

	if (!onGrid(sx, sy))
		return false;

	FAStarNode* goal = NULL;
	if (gx != -1 || gy != -1)
	{
		if (!onGrid(gx, gy))
			return false;
		if (m_destValid && !m_destValid(gx, gy, m_data, this))
			return false;
		goal = &m_nodes[gy * m_cols + gx];
	}

	const int start = sy * m_cols + sx;
	if (m_kept && m_keptStart == start && m_keptInfo == info && m_cardinal == cardinalOnly)
	{
		if (goal && goal->m_eFAStarListType == FASTARLIST_CLOSED)
		{
			// Its h may still be the distance to an older goal.
			setCosts(goal, goal->m_iKnownCost);
			m_last = goal;
			return true;
		}
		retarget();
		if (m_unexpanded)
		{
			FAStarNode* node = m_unexpanded;
			m_unexpanded = NULL;
			expand(node);
		}
	}
	else
	{
		// Marked as kept up front, so that a forceReset from a callback is not lost.
		m_kept = true;
		m_keptStart = start;
		m_keptInfo = info;
		m_cardinal = cardinalOnly;
		begin(start);
	}
	return run(goal);
}

void FAStar::begin(int startIndex)
{
	for (std::size_t i = 0; i < m_used.size(); ++i)
		m_nodes[m_used[i]].clear();
	m_used.clear();
	m_heap.clear();
	m_lists[FASTARLIST_OPEN] = List();
	m_lists[FASTARLIST_CLOSED] = List();
	m_unexpanded = NULL;

	FAStarNode* node = &m_nodes[startIndex];
	setCosts(node, 0);
	m_used.push_back(startIndex);
	tellChild(NULL, node, ASNC_INITIALADD);
	link(node, FASTARLIST_OPEN);
	heapPush(node);
	tellList(node, ASNL_STARTOPEN);
}

// Points the open nodes at the new goal.
void FAStar::retarget()
{
	for (std::size_t i = 0; i < m_heap.size(); ++i)
	{
		FAStarNode* node = &m_nodes[m_heap[i].index];
		setCosts(node, node->m_iKnownCost);
		m_heap[i].f = node->m_iTotalCost;
	}
	for (int pos = static_cast<int>(m_heap.size()) / 2 - 1; pos >= 0; --pos)
		siftDown(pos);
}

bool FAStar::run(FAStarNode* goal)
{
	while (!m_heap.empty())
	{
		FAStarNode* node = heapPop();
		closeNode(node);
		if (node == goal)
		{
			// A later search that continues from here has to look at its neighbours first.
			m_unexpanded = node;
			m_last = node;
			return true;
		}
		expand(node);
	}
	return false;
}

void FAStar::closeNode(FAStarNode* node)
{
	unlink(node);
	tellList(node, ASNL_DELETEOPEN);
	link(node, FASTARLIST_CLOSED);
	tellList(node, ASNL_ADDCLOSED);
}

void FAStar::expand(FAStarNode* node)
{
	FAStarNode* around[8];
	const int count = neighbours(node, around);
	for (int i = 0; i < count; ++i)
	{
		FAStarNode* next = around[i];
		const FAStarListType where = next->m_eFAStarListType;

		// Prices are never negative, so this one cannot get cheaper. Checked first because
		// the callbacks are the expensive part of a search.
		if (where != NO_FASTARLIST && next->m_iKnownCost <= node->m_iKnownCost)
			continue;
		if (m_valid && !m_valid(node, next, 0, m_data, this))
			continue;
		const int g = addCapped(node->m_iKnownCost, stepPrice(node, next));

		if (where == NO_FASTARLIST)
		{
			m_used.push_back(indexOf(next));
			attach(node, next);
			setCosts(next, g);
			tellChild(node, next, ASNC_NEWADD);
			link(next, FASTARLIST_OPEN);
			heapPush(next);
			tellList(next, ASNL_ADDOPEN);
		}
		else if (g >= next->m_iKnownCost)
		{
			continue;
		}
		else if (where == FASTARLIST_OPEN)
		{
			detach(next);
			attach(node, next);
			setCosts(next, g);
			heapUpdate(next);
			tellChild(node, next, ASNC_OPENADD_UP);
		}
		else if (!descendsFrom(node, next))
		{
			detach(next);
			attach(node, next);
			setCosts(next, g);
			tellChild(node, next, ASNC_CLOSEDADD_UP);
			updateDescendants(next);
		}
	}
}

// Brings everything below a changed node up to date, always the parent before its children,
// because prices and callbacks read the parent's data.
void FAStar::updateDescendants(FAStarNode* top)
{
	FAStarNode* stack = top;
	top->m_pStack = NULL;
	top->m_bOnStack = true;
	while (stack)
	{
		FAStarNode* parent = stack;
		stack = parent->m_pStack;
		parent->m_pStack = NULL;
		parent->m_bOnStack = false;

		for (int i = 0; i < parent->m_iNumChildren; ++i)
		{
			FAStarNode* child = parent->m_apChildren[i];
			if (child->m_bOnStack)
				continue;
			setCosts(child, addCapped(parent->m_iKnownCost, stepPrice(parent, child)));
			if (child->m_eFAStarListType == FASTARLIST_OPEN)
				heapUpdate(child);
			tellChild(parent, child, ASNC_PARENTADD_UP);
			child->m_pStack = stack;
			child->m_bOnStack = true;
			stack = child;
		}
	}
}

bool FAStar::onGrid(int x, int y) const
{
	return x >= 0 && x < m_cols && y >= 0 && y < m_rows;
}

int FAStar::indexOf(const FAStarNode* node) const
{
	return node->m_iY * m_cols + node->m_iX;
}

int FAStar::neighbours(const FAStarNode* node, FAStarNode** out)
{
	// Below three cells, both directions of a wrapped axis can lead to the same cell or back home.
	const bool tiny = m_cols < 3 || m_rows < 3;
	const int steps = m_cardinal ? 4 : 8;
	int count = 0;
	for (int i = 0; i < steps; ++i)
	{
		int x = node->m_iX;
		int y = node->m_iY;
		if (!stepAxis(x, STEP_X[i], m_cols, m_wrapX) || !stepAxis(y, STEP_Y[i], m_rows, m_wrapY))
			continue;
		FAStarNode* next = &m_nodes[y * m_cols + x];
		if (tiny)
		{
			bool known = next == node;
			for (int j = 0; j < count && !known; ++j)
				known = out[j] == next;
			if (known)
				continue;
		}
		out[count++] = next;
	}
	return count;
}

int FAStar::stepPrice(FAStarNode* from, FAStarNode* to)
{
	if (!m_cost)
		return 1;
	const int price = m_cost(from, to, 0, m_data, this);
	return price > 0 ? price : 0;
}

void FAStar::setCosts(FAStarNode* node, int g)
{
	int h = 0;
	if (m_heuristic && m_goalX >= 0) // a flood fill has nothing to aim at
		h = m_heuristic(node->m_iX, node->m_iY, m_goalX, m_goalY);
	if (h < 0)
		h = 0;
	node->m_iKnownCost = g;
	node->m_iHeuristicCost = h;
	node->m_iTotalCost = addCapped(g, h);
}

void FAStar::tellChild(FAStarNode* parent, FAStarNode* node, int code)
{
	if (m_notifyChild)
		m_notifyChild(parent, node, code, m_data, this);
}

void FAStar::tellList(FAStarNode* node, int code)
{
	if (m_notifyList)
		m_notifyList(node->m_pParent, node, code, m_data, this);
}

// A node has at most eight distinct neighbours, so the child array cannot overflow.
void FAStar::attach(FAStarNode* parent, FAStarNode* child)
{
	child->m_pParent = parent;
	parent->m_apChildren[parent->m_iNumChildren++] = child;
}

void FAStar::detach(FAStarNode* child)
{
	FAStarNode* parent = child->m_pParent;
	child->m_pParent = NULL;
	if (!parent)
		return;
	int kept = 0;
	for (int i = 0; i < parent->m_iNumChildren; ++i)
	{
		if (parent->m_apChildren[i] != child)
			parent->m_apChildren[kept++] = parent->m_apChildren[i];
	}
	for (int i = kept; i < parent->m_iNumChildren; ++i)
		parent->m_apChildren[i] = NULL;
	parent->m_iNumChildren = kept;
}

bool FAStar::descendsFrom(const FAStarNode* node, const FAStarNode* ancestor)
{
	while (node && node != ancestor)
		node = node->m_pParent;
	return node != NULL;
}

void FAStar::link(FAStarNode* node, FAStarListType type)
{
	List& list = m_lists[type];
	node->m_eFAStarListType = type;
	node->m_pNext = NULL;
	node->m_pPrev = list.tail;
	if (list.tail)
		list.tail->m_pNext = node;
	else
		list.head = node;
	list.tail = node;
}

void FAStar::unlink(FAStarNode* node)
{
	List& list = m_lists[node->m_eFAStarListType];
	if (node->m_pPrev)
		node->m_pPrev->m_pNext = node->m_pNext;
	else
		list.head = node->m_pNext;
	if (node->m_pNext)
		node->m_pNext->m_pPrev = node->m_pPrev;
	else
		list.tail = node->m_pPrev;
	node->m_pNext = NULL;
	node->m_pPrev = NULL;
	node->m_eFAStarListType = NO_FASTARLIST;
}

bool FAStar::before(const HeapItem& a, const HeapItem& b)
{
	if (a.f != b.f)
		return a.f < b.f;
	if (a.g != b.g)
		return a.g > b.g;
	return a.order < b.order;
}

void FAStar::place(int pos, const HeapItem& item)
{
	m_heap[pos] = item;
	m_heapPos[item.index] = pos;
}

void FAStar::siftUp(int pos)
{
	const HeapItem item = m_heap[pos];
	while (pos > 0)
	{
		const int up = (pos - 1) / 2;
		if (!before(item, m_heap[up]))
			break;
		place(pos, m_heap[up]);
		pos = up;
	}
	place(pos, item);
}

void FAStar::siftDown(int pos)
{
	const HeapItem item = m_heap[pos];
	const int size = static_cast<int>(m_heap.size());
	for (;;)
	{
		int down = 2 * pos + 1;
		if (down >= size)
			break;
		if (down + 1 < size && before(m_heap[down + 1], m_heap[down]))
			++down;
		if (!before(m_heap[down], item))
			break;
		place(pos, m_heap[down]);
		pos = down;
	}
	place(pos, item);
}

void FAStar::heapPush(FAStarNode* node)
{
	HeapItem item;
	item.f = node->m_iTotalCost;
	item.g = node->m_iKnownCost;
	item.order = static_cast<int>(m_used.size()); // each node is opened right after joining m_used
	item.index = indexOf(node);
	m_heap.push_back(item);
	siftUp(static_cast<int>(m_heap.size()) - 1);
}

FAStarNode* FAStar::heapPop()
{
	const int index = m_heap[0].index;
	const HeapItem last = m_heap.back();
	m_heap.pop_back();
	if (!m_heap.empty())
	{
		m_heap[0] = last;
		siftDown(0);
	}
	return &m_nodes[index];
}

void FAStar::heapUpdate(FAStarNode* node)
{
	const int index = indexOf(node);
	const int pos = m_heapPos[index];
	m_heap[pos].f = node->m_iTotalCost;
	m_heap[pos].g = node->m_iKnownCost;
	siftUp(pos);
	siftDown(m_heapPos[index]); // prices that depend on data can also go up
}
