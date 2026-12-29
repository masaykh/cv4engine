/* cv4_modhost_prelude.h - what the SDK's interface headers expect to find.
 *
 * Force-included in every C++ file of the host. The SDK headers name types of the
 * engine and of the graphics library without declaring them; the host only passes
 * most of them on, so a declaration is enough. Those that travel by value need the
 * right size.
 */
#ifndef CV4_MODHOST_PRELUDE_H
#define CV4_MODHOST_PRELUDE_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tchar.h>
#include <math.h>
#include <assert.h>
#include <vector>
#include <list>
#include <map>
#include <hash_map>

#define DllExport

/* Passed by value. */
struct NiPoint3 { float x, y, z; NiPoint3() {} NiPoint3(float a, float b, float c) : x(a), y(b), z(c) {} };
struct NiPoint2 { float x, y; };
struct NiColor  { float r, g, b; };
struct NiColorA { float r, g, b, a; NiColorA() {} NiColorA(float x, float y, float z, float w) : r(x), g(y), b(z), a(w) {} };
namespace NiAnimationKey { enum KeyType { NOINTERP }; }

typedef unsigned char    byte;
typedef unsigned short   word;
typedef unsigned int     uint;
typedef unsigned long    dword;
typedef unsigned __int64 qword;
typedef wchar_t          wchar;

/* The SDK's own checks are not ours to report. */
#define FAssertMsg(expr, msg) ((void)0)
#define FAssert(expr)         ((void)0)
#define SAFE_DELETE(p)        { delete (p);   (p) = 0; }
#define SAFE_DELETE_ARRAY(p)  { delete[] (p); (p) = 0; }

enum { MAX_INT = 0x7fffffff };

/* Handled only by pointer or reference. */
class CvAudioGame;
class CvCacheObject;
class CvCity;
class CvDiploParameters;
class CvEntity;
class CvFont;
class CvMessageData;
class CvMissionDefinition;
class CvPlot;
class CvPopup;
class CvPopupInfo;
class CvReplayInfo;
class CvRiver;
class CvSelectionGroup;
class CvSymbol;
class CvTalkingHeadMessage;
class CvUnit;
class CvUnitEntity;
class FDataStreamBase;
struct ProfileSample;
class CvDLLEngineIFaceBase;
class CvDLLEntityIFaceBase;
class CvDLLInterfaceIFaceBase;
class CvDLLUtilityIFaceBase;

struct FFreeList { enum { INVALID_INDEX = -1 }; };

/* Some interfaces have default bodies that go through the game's globals. Ours
 * override all of them, so the names only have to compile. This guard keeps the
 * SDK's CvGlobals.h, with everything it pulls in, out. */
#define CIV4_GLOBALS_H
class CvGlobals;
#define gDLL ((CvDLLUtilityIFaceBase*)0)
#define GC   (*(CvGlobals*)0)

#include "CvString.h"
#include "CvEnums.h"
#include "CvStructs.h"

#endif
