/* Cv4XmlIFaceImpl — host-local XML iface implementation, backed by pugixml.
 *
 * XML loading stays on the host side
 * (no IPC), so this impl runs entirely inside ModHost. The DLL sees us as
 * a CvDLLXmlIFaceBase* via Cv4UtilityFacade::getXMLIFace().
 *
 * FXml is opaque on the SDK side; we cast it to our own struct that
 * holds (a) a pugi::xml_document, (b) a "last located" cursor, (c) a
 * "last inserted" cursor. The DLL navigates the document by issuing
 * cursor-update calls (SetToChild, LocateNode, etc.) and then reading
 * via GetLastNode{Text,Value}.
 *
 * What the DLL relies on:
 *   - Element-only navigation: NextSibling/PrevSibling/SetToChild skip
 *     comment / text / whitespace nodes.
 *   - NumOfElementsByTagName interprets pszTagName as a last-path-component
 *     (so callers passing "Foo/Bar" still match a tree of <Bar> elements).
 *   - No 1024-byte buffer cap on text reads — caller's buffer must be sized
 *     correctly (GetLastNodeTextSize tells them).
 */
#ifndef CV4_MODHOST_XML_IFACE_IMPL_H
#define CV4_MODHOST_XML_IFACE_IMPL_H

/* CvDLLXmlIFaceBase declaration comes via the SDK header. */
#include "CvDLLXMLIFaceBase.h"

/* Register a directory to search when the DLL passes a relative XML path.
 * Call this AFTER constructing Cv4XmlIFaceImpl but BEFORE any LoadXml
 * traffic. Tries roots in registration order; first match wins.
 *
 * Example: cv4_xml_add_search_root("D:\\MyMod\\Assets");
 * then LoadXml(xml, "xml/GameInfo/CIV4Foo.xml") resolves to
 *      D:\MyMod\Assets\xml\GameInfo\CIV4Foo.xml. */
extern "C" void cv4_xml_add_search_root(const char* path);

class Cv4XmlIFaceImpl : public CvDLLXmlIFaceBase {
public:
    Cv4XmlIFaceImpl()  {}
    virtual ~Cv4XmlIFaceImpl() {}

    virtual FXml* CreateFXml(FXmlSchemaCache* pSchemaCache=0);
    virtual void  DestroyFXml(FXml*& xml);
    virtual void  DestroyFXmlSchemaCache(FXmlSchemaCache*&);
    virtual FXmlSchemaCache* CreateFXmlSchemaCache();

    virtual bool LoadXml(FXml* xml, const TCHAR* pszXmlFile);
    virtual bool Validate(FXml* xml, TCHAR* pszError=NULL);

    virtual bool LocateNode(FXml* xml, const TCHAR* pszXmlNode);
    virtual bool LocateFirstSiblingNodeByTagName(FXml* xml, TCHAR* pszTagName);
    virtual bool LocateNextSiblingNodeByTagName(FXml* xml, TCHAR* pszTagName);

    virtual bool NextSibling(FXml* xml);
    virtual bool PrevSibling(FXml* xml);
    virtual bool SetToChild(FXml* xml);
    virtual bool SetToChildByTagName(FXml* xml, const TCHAR* szTagName);
    virtual bool SetToParent(FXml* xml);

    virtual bool AddChildNode(FXml* xml, TCHAR* pszNewNode);
    virtual bool AddSiblingNodeBefore(FXml* xml, TCHAR* pszNewNode);
    virtual bool AddSiblingNodeAfter(FXml* xml, TCHAR* pszNewNode);
    virtual bool WriteXml(FXml* xml, TCHAR* pszXmlFile);
    virtual bool SetInsertedNodeAttribute(FXml* xml, TCHAR* pszAttributeName, TCHAR* pszAttributeValue);

    virtual int  GetLastNodeTextSize(FXml* xml);
    virtual bool GetLastNodeText(FXml* xml, TCHAR* pszText);
    virtual bool GetLastNodeValue(FXml* xml, std::string& pszText);
    virtual bool GetLastNodeValue(FXml* xml, std::wstring& pszText);
    virtual bool GetLastNodeValue(FXml* xml, char* pszText);
    virtual bool GetLastNodeValue(FXml* xml, wchar* pszText);
    virtual bool GetLastNodeValue(FXml* xml, bool* pbVal);
    virtual bool GetLastNodeValue(FXml* xml, int* piVal);
    virtual bool GetLastNodeValue(FXml* xml, float* pfVal);
    virtual bool GetLastNodeValue(FXml* xml, unsigned int* puiVal);

    virtual int  GetInsertedNodeTextSize(FXml* xml);
    virtual bool GetInsertedNodeText(FXml* xml, TCHAR* pszText);
    virtual bool SetInsertedNodeText(FXml* xml, TCHAR* pszText);

    virtual bool GetLastLocatedNodeType(FXml* xml, TCHAR* pszType);
    virtual bool GetLastInsertedNodeType(FXml* xml, TCHAR* pszType);
    virtual bool IsLastLocatedNodeCommentNode(FXml* xml);

    virtual int  NumOfElementsByTagName(FXml* xml, TCHAR* pszTagName);
    virtual int  NumOfChildrenByTagName(FXml* xml, const TCHAR* pszTagName);
    virtual int  GetNumSiblings(FXml* xml);
    virtual int  GetNumChildren(FXml* xml);

    virtual bool GetLastLocatedNodeTagName(FXml* xml, TCHAR* pszTagName);
    virtual bool IsAllowXMLCaching();
    virtual void MapChildren(FXml*);
};

#endif
