#include "Cv4XmlIFaceImpl.h"
#include "pugixml.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <string>

/* The opaque FXml the DLL sees. Civ4 SDK forward-declares `class FXml;` so
 * we can name our impl whatever — we just cast on the boundary.
 *
 * `frame_stack` tracks descent positions: each SetToChild/SetToChildByTagName
 * pushes the pre-descent cursor; SetToParent pops it. This guarantees that
 * even if read() calls don't perfectly balance SetToChild/SetToParent (the
 * DLL has paths where a successful SetToChild can return early without a
 * matching SetToParent — see GetChildXmlVal's SkipToNextVal-fail branch),
 * a subsequent SetToParent restores to the exact pre-descent cursor.
 *
 * `anchor` is the result of the most recent LocateNode call. When
 * `frame_stack` is empty (DLL has returned to the outer level after a
 * balanced descend/ascend cycle) and the cursor has drifted beneath the
 * anchor's parent, NextSibling walks up to anchor's level before stepping
 * sibling — recovers from the kind of drift that produced 46 religions
 * instead of 8. */
struct Cv4FXml
{
    pugi::xml_document            doc;
    pugi::xml_node                loc;     /* "last located" cursor */
    pugi::xml_node                ins;     /* "last inserted" cursor */
    pugi::xml_node                anchor;  /* result of most recent LocateNode */
    std::vector<pugi::xml_node>   frame_stack;
};

static inline Cv4FXml* as_xml(FXml* x) { return reinterpret_cast<Cv4FXml*>(x); }

/* ── file-path resolution ────────────────────────────────────────────── */
/* The DLL passes paths like "xml/GameInfo/CIV4Foo.xml" relative to the
 * mod install. We register one or more search roots and try them in
 * order; main.cpp sets them at startup. */

namespace {
enum { MAX_ROOTS = 8 };
static char  g_roots[MAX_ROOTS][MAX_PATH];
static int   g_n_roots = 0;

static bool file_exists(const char* p) {
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* In-place: convert '/' to '\', collapse repeated separators. The DLL's
 * string-concat habits produce paths like "Assets//xml/foo" — pugi's
 * fopen handles that fine but our diagnostics get noisy. */
static void normalize(char* p) {
    char* w = p;
    int prev_sep = 0;
    for (; *p; ++p) {
        char c = (*p == '/') ? '\\' : *p;
        if (c == '\\') { if (prev_sep) continue; prev_sep = 1; }
        else prev_sep = 0;
        *w++ = c;
    }
    *w = 0;
}

static bool resolve_path(const char* rel, char* out, size_t out_sz) {
    if (!rel || !*rel) return false;
    /* Absolute path → trust it. */
    if (rel[1] == ':' && (rel[2] == '\\' || rel[2] == '/')) {
        lstrcpynA(out, rel, (int)out_sz);
        normalize(out);
        return file_exists(out);
    }
    for (int i = 0; i < g_n_roots; ++i) {
        _snprintf(out, out_sz, "%s\\%s", g_roots[i], rel);
        out[out_sz - 1] = 0;
        normalize(out);
        if (file_exists(out)) return true;
    }
    /* Fall back to bare path so diagnostics show what we tried. */
    lstrcpynA(out, rel, (int)out_sz);
    normalize(out);
    return file_exists(out);
}
} /* anon namespace */

/* Where the XML interface finds this file. */
extern "C" bool cv4_xml_resolve(const char* rel, char* out, size_t size) { return resolve_path(rel, out, size); }

extern "C" void cv4_xml_add_search_root(const char* path) {
    if (!path || g_n_roots >= MAX_ROOTS) return;
    lstrcpynA(g_roots[g_n_roots], path, sizeof g_roots[g_n_roots]);
    fprintf(stderr, "[xml] search-root[%d] = %s\n", g_n_roots, g_roots[g_n_roots]);
    ++g_n_roots;
}

/* Element-only navigation. The Civ4 SDK semantics treat comment / text /
 * pi nodes as transparent: NextSibling skips them. */
static pugi::xml_node next_element(pugi::xml_node n)
{
    n = n.next_sibling();
    while (n && n.type() != pugi::node_element) n = n.next_sibling();
    return n;
}
static pugi::xml_node prev_element(pugi::xml_node n)
{
    n = n.previous_sibling();
    while (n && n.type() != pugi::node_element) n = n.previous_sibling();
    return n;
}
static pugi::xml_node first_child_element(pugi::xml_node n)
{
    pugi::xml_node c = n.first_child();
    while (c && c.type() != pugi::node_element) c = c.next_sibling();
    return c;
}

/* (Removed hand-rolled path walker — pugixml's first_element_by_path
 * with '/' separator is simpler and correct for Civ4 XML paths like
 * "Civ4UnitInfos/UnitInfos/UnitInfo".) */

/* ── document lifecycle ────────────────────────────────────────────── */

FXml* Cv4XmlIFaceImpl::CreateFXml(FXmlSchemaCache*) {
    return reinterpret_cast<FXml*>(new Cv4FXml());
}
void Cv4XmlIFaceImpl::DestroyFXml(FXml*& xml) {
    delete as_xml(xml); xml = 0;
}
void  Cv4XmlIFaceImpl::DestroyFXmlSchemaCache(FXmlSchemaCache*&) { /* no-op */ }
FXmlSchemaCache* Cv4XmlIFaceImpl::CreateFXmlSchemaCache() { return 0; }

/* ── load / validate ───────────────────────────────────────────────── */

bool Cv4XmlIFaceImpl::LoadXml(FXml* xml, const TCHAR* pszXmlFile) {
    Cv4FXml* x = as_xml(xml);
    if (!x || !pszXmlFile) return false;
    char path[MAX_PATH];
    if (!resolve_path(pszXmlFile, path, sizeof path)) {
        fprintf(stderr, "[xml] LoadXml: cannot resolve '%s'\n", pszXmlFile);
        return false;
    }
    fprintf(stderr, "[xml] LoadXml: %s\n", path);
    pugi::xml_parse_result r = x->doc.load_file(path);
    if (!r) {
        fprintf(stderr, "[xml]   parse failed at offset %td: %s\n",
                r.offset, r.description());
        return false;
    }
    /* Initial cursor is the document root element. Clear any prior
     * frame stack / anchor — this is a fresh document load. */
    x->loc = x->doc.first_child();
    while (x->loc && x->loc.type() != pugi::node_element) x->loc = x->loc.next_sibling();
    x->anchor = pugi::xml_node();
    x->frame_stack.clear();
    return true;
}
bool Cv4XmlIFaceImpl::Validate(FXml*, TCHAR*) { return true; }  /* no schema */

/* ── navigation ────────────────────────────────────────────────────── */

bool Cv4XmlIFaceImpl::LocateNode(FXml* xml, const TCHAR* pszXmlNode) {
    Cv4FXml* x = as_xml(xml);
    if (!x || !pszXmlNode) return false;
    pugi::xml_node hit = x->doc.first_element_by_path(pszXmlNode, '/');
    if (!hit) return false;
    x->loc = hit;
    x->anchor = hit;             /* outer-loop anchor for drift recovery */
    x->frame_stack.clear();
    return true;
}
bool Cv4XmlIFaceImpl::LocateFirstSiblingNodeByTagName(FXml* xml, TCHAR* tag) {
    Cv4FXml* x = as_xml(xml);
    if (!x || !x->loc.parent()) return false;
    pugi::xml_node sib = first_child_element(x->loc.parent());
    while (sib) {
        if (strcmp(sib.name(), tag) == 0) {
            x->loc = sib;
            x->anchor = sib;     /* this is an outer-level locate too */
            x->frame_stack.clear();
            return true;
        }
        sib = next_element(sib);
    }
    return false;
}
bool Cv4XmlIFaceImpl::LocateNextSiblingNodeByTagName(FXml* xml, TCHAR* tag) {
    Cv4FXml* x = as_xml(xml);
    if (!x) return false;
    pugi::xml_node sib = next_element(x->loc);
    while (sib) {
        if (strcmp(sib.name(), tag) == 0) { x->loc = sib; return true; }
        sib = next_element(sib);
    }
    return false;
}

bool Cv4XmlIFaceImpl::NextSibling(FXml* xml) {
    /* Recovery from cursor drift: when the SDK's outer SetGlobalClassInfo
     * loop calls NextSibling after `read()` returns, the cursor SHOULD be
     * at the anchor's level (same parent as the most recent LocateNode).
     * If a balanced descend/ascend cycle left frame_stack empty, walk up
     * the tree until cursor's parent matches anchor's parent — then step
     * sibling. Inner loops (frame_stack non-empty) walk normally so we
     * don't break value-iteration patterns. */
    Cv4FXml* x = as_xml(xml);
    if (!x || !x->loc) return false;
    if (x->frame_stack.empty() && x->anchor) {
        pugi::xml_node target_parent = x->anchor.parent();
        if (target_parent) {
            while (x->loc && x->loc.parent() != target_parent) {
                pugi::xml_node up = x->loc.parent();
                if (!up) return false;
                x->loc = up;
            }
        }
    }
    pugi::xml_node n = next_element(x->loc);
    if (!n) return false;
    x->loc = n;
    return true;
}
bool Cv4XmlIFaceImpl::PrevSibling(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    pugi::xml_node n = prev_element(x->loc);
    if (!n) return false;
    x->loc = n; return true;
}
bool Cv4XmlIFaceImpl::SetToChild(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    pugi::xml_node c = first_child_element(x->loc);
    /* In retail the text of a leaf is its child too. The module list (MLF) is
     * read that way; without it the DLL falls back to loading "Modules" as one
     * piece, and the original can't match such a save to its own modules. */
    if (!c && strcmp(x->loc.name(), "DefaultConfiguration") == 0) c = x->loc;
    if (!c) return false;
    x->frame_stack.push_back(x->loc);   /* save pre-descent for SetToParent */
    x->loc = c;
    return true;
}
bool Cv4XmlIFaceImpl::SetToChildByTagName(FXml* xml, const TCHAR* tag) {
    Cv4FXml* x = as_xml(xml);
    pugi::xml_node c = first_child_element(x->loc);
    while (c) {
        if (strcmp(c.name(), tag) == 0) {
            x->frame_stack.push_back(x->loc);
            x->loc = c;
            return true;
        }
        c = next_element(c);
    }
    return false;
}
bool Cv4XmlIFaceImpl::SetToParent(FXml* xml) {
    /* Pop saved frame from descent stack if available. Falls back to pugi's
     * tree-parent walk if the stack is empty (DLL called SetToParent without
     * a matching SetToChild, or our tracking missed a push). */
    Cv4FXml* x = as_xml(xml);
    if (!x->frame_stack.empty()) {
        x->loc = x->frame_stack.back();
        x->frame_stack.pop_back();
        return !!x->loc;
    }
    pugi::xml_node p = x->loc.parent();
    if (!p) return false;
    x->loc = p; return true;
}

/* ── mutation (not used during init/load) ──────────────────────────── */

bool Cv4XmlIFaceImpl::AddChildNode(FXml*, TCHAR*)         { return false; }
bool Cv4XmlIFaceImpl::AddSiblingNodeBefore(FXml*, TCHAR*) { return false; }
bool Cv4XmlIFaceImpl::AddSiblingNodeAfter(FXml*, TCHAR*)  { return false; }
bool Cv4XmlIFaceImpl::WriteXml(FXml*, TCHAR*)             { return false; }
bool Cv4XmlIFaceImpl::SetInsertedNodeAttribute(FXml*, TCHAR*, TCHAR*) { return false; }

/* ── value readers ─────────────────────────────────────────────────── */

int Cv4XmlIFaceImpl::GetLastNodeTextSize(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    return t ? (int)strlen(t) + 1 : 0;
}
bool Cv4XmlIFaceImpl::GetLastNodeText(FXml* xml, TCHAR* pszText) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t) { if (pszText) pszText[0] = 0; return false; }
    /* Caller is responsible for buffer size (per GetLastNodeTextSize). */
    strcpy(pszText, t);
    return true;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, std::string& s) {
    Cv4FXml* x = as_xml(xml);
    s = x->loc.child_value() ? x->loc.child_value() : "";
    return !s.empty();
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, std::wstring& s) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    s.clear();
    if (!t) return false;
    while (*t) s.push_back((wchar_t)(unsigned char)*t++);
    return !s.empty();
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, char* dst) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t) { if (dst) dst[0] = 0; return false; }
    strcpy(dst, t);
    return true;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, wchar* dst) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t) { if (dst) dst[0] = 0; return false; }
    while (*t) *dst++ = (wchar)(unsigned char)*t++;
    *dst = 0;
    return true;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, bool* pb) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t || !pb) return false;
    /* Civ4 boolean XML uses "0"/"1" mostly, sometimes "true"/"false". */
    if (t[0] == '1' && t[1] == 0)               { *pb = true;  return true; }
    if (t[0] == '0' && t[1] == 0)               { *pb = false; return true; }
    if (!_stricmp(t, "true"))                   { *pb = true;  return true; }
    if (!_stricmp(t, "false"))                  { *pb = false; return true; }
    return false;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, int* pi) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t || !pi) return false;
    *pi = atoi(t);
    return true;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, float* pf) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t || !pf) return false;
    *pf = (float)atof(t);
    return true;
}
bool Cv4XmlIFaceImpl::GetLastNodeValue(FXml* xml, unsigned int* pu) {
    Cv4FXml* x = as_xml(xml);
    const char* t = x->loc.child_value();
    if (!t || !pu) return false;
    *pu = (unsigned int)strtoul(t, NULL, 10);
    return true;
}

/* ── inserted-node accessors (we never insert; return defaults) ─────── */

int  Cv4XmlIFaceImpl::GetInsertedNodeTextSize(FXml*)             { return 0;     }
bool Cv4XmlIFaceImpl::GetInsertedNodeText(FXml*, TCHAR* p)       { if (p) p[0]=0; return false; }
bool Cv4XmlIFaceImpl::SetInsertedNodeText(FXml*, TCHAR*)         { return false; }

/* ── type queries ──────────────────────────────────────────────────── */

/* Civ4 XML uses Hungarian-prefixed tag names. In retail, MSXML+XSD reports
 * the schema-declared type ("int", "float", "boolean", "string") and the
 * SDK's CvXMLLoadUtilitySet dispatches setDefineINT/FLOAT/BOOL/STRING on
 * it. Without XSD we derive the same answer from the tag: iVar→int,
 * fVar→float, bVar→boolean, else string. Returning a pugixml node-type
 * name here ("element"/"text"/etc.) makes the SDK treat every define as
 * a string — getDefineINT later reads back the C-string pointer cast to
 * int, which is catastrophic. */
namespace {
static const char* infer_xsd_type(const char* tag) {
    if (!tag || !*tag) return "string";
    char c0 = tag[0], c1 = tag[1];
    if ((c0 == 'i' || c0 == 'I') && c1 >= 'A' && c1 <= 'Z') return "int";
    if ((c0 == 'f' || c0 == 'F') && c1 >= 'A' && c1 <= 'Z') return "float";
    if ((c0 == 'b' || c0 == 'B') && c1 >= 'A' && c1 <= 'Z') return "boolean";
    return "string";
}
}

bool Cv4XmlIFaceImpl::GetLastLocatedNodeType(FXml* xml, TCHAR* dst) {
    Cv4FXml* x = as_xml(xml);
    if (!dst || !x->loc) { if (dst) dst[0] = 0; return false; }
    strcpy(dst, infer_xsd_type(x->loc.name()));
    return true;
}
bool Cv4XmlIFaceImpl::GetLastInsertedNodeType(FXml* xml, TCHAR* p) {
    Cv4FXml* x = as_xml(xml);
    if (!p || !x->loc) { if (p) p[0] = 0; return false; }
    /* Same source: SDK uses "inserted" interchangeably with "located" here. */
    strcpy(p, infer_xsd_type(x->loc.name()));
    return true;
}
bool Cv4XmlIFaceImpl::IsLastLocatedNodeCommentNode(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    return x->loc.type() == pugi::node_comment;
}

/* ── counts ────────────────────────────────────────────────────────── */

/* pszTagName may be a slash-separated path. Use only the
 * last component for matching. */
static const char* last_component(const char* path) {
    if (!path) return "";
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

int Cv4XmlIFaceImpl::NumOfElementsByTagName(FXml* xml, TCHAR* tagPath) {
    Cv4FXml* x = as_xml(xml);
    if (!x || !tagPath) return 0;
    pugi::xml_node first = x->doc.first_element_by_path(tagPath, '/');
    if (!first) return 0;
    int n = 0;
    for (pugi::xml_node sib = first; sib; sib = sib.next_sibling(first.name()))
        ++n;
    return n;
}
int Cv4XmlIFaceImpl::NumOfChildrenByTagName(FXml* xml, const TCHAR* tag) {
    Cv4FXml* x = as_xml(xml);
    if (!x->loc || !tag) return 0;
    int n = 0;
    pugi::xml_node c = first_child_element(x->loc);
    while (c) {
        if (strcmp(c.name(), tag) == 0) ++n;
        c = next_element(c);
    }
    return n;
}
int Cv4XmlIFaceImpl::GetNumSiblings(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    if (!x->loc || !x->loc.parent()) return 0;
    int n = -1;  /* exclude self */
    pugi::xml_node c = first_child_element(x->loc.parent());
    while (c) { ++n; c = next_element(c); }
    return n < 0 ? 0 : n;
}
int Cv4XmlIFaceImpl::GetNumChildren(FXml* xml) {
    Cv4FXml* x = as_xml(xml);
    int n = 0;
    pugi::xml_node c = first_child_element(x->loc);
    while (c) { ++n; c = next_element(c); }
    return n;
}

bool Cv4XmlIFaceImpl::GetLastLocatedNodeTagName(FXml* xml, TCHAR* dst) {
    Cv4FXml* x = as_xml(xml);
    if (!x->loc || !dst) return false;
    strcpy(dst, x->loc.name());
    return true;
}
bool Cv4XmlIFaceImpl::IsAllowXMLCaching() { return false; }
void Cv4XmlIFaceImpl::MapChildren(FXml*)  { /* cache hint — no-op */ }
