/* cv4_modhost_crt.c - program start and the few symbols the compiler expects
 * that the game's own C runtime (msvcr71.dll) does not export.
 *
 * The host must share msvcr71.dll with the game DLL: both free memory the other
 * one allocated. No Microsoft start-up library is linked, so this file runs the
 * initialisers, calls main() and ends the process. Built without the stack
 * protector, because it sets the protector up.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef void (__cdecl *InitFn)(void);

__declspec(dllimport) void __cdecl _initterm(InitFn* first, InitFn* last);
__declspec(dllimport) int  __cdecl __getmainargs(int* argc, char*** argv, char*** env, int wildcards, void* startup);
__declspec(dllimport) InitFn __cdecl _onexit(InitFn fn);

extern int main(int argc, char** argv);

/* The linker sorts these sections by name. The compiler puts pointers to its
 * initialisers in .CRT$XI? (C) and .CRT$XC? (C++), between our two markers. */
#pragma section(".CRT$XIA", read)
#pragma section(".CRT$XIZ", read)
#pragma section(".CRT$XCA", read)
#pragma section(".CRT$XCZ", read)
__declspec(allocate(".CRT$XIA")) InitFn cv4_c_first[]   = { 0 };
__declspec(allocate(".CRT$XIZ")) InitFn cv4_c_last[]    = { 0 };
__declspec(allocate(".CRT$XCA")) InitFn cv4_cpp_first[] = { 0 };
__declspec(allocate(".CRT$XCZ")) InitFn cv4_cpp_last[]  = { 0 };

/* Referenced by any object that uses floating point. */
int _fltused = 1;

/* ---- stack protector ---------------------------------------------------- */

unsigned long __security_cookie = 0x43563421ul;

static __declspec(noreturn) void die(const char* what, DWORD code)
{
    OutputDebugStringA(what);
    RaiseException(code, EXCEPTION_NONCONTINUABLE, 0, 0);
    TerminateProcess(GetCurrentProcess(), code);
    for (;;) {}
}

__declspec(noreturn) void __cdecl cv4_stack_smashed(void)
{
    die("cv4_modhost: stack buffer overrun\n", 0xC0000409ul);
}

/* The value found on the stack arrives in ECX. */
__declspec(naked) void __fastcall __security_check_cookie(unsigned long found)
{
    __asm {
        cmp ecx, [__security_cookie]
        je  good
        jmp cv4_stack_smashed
    good:
        ret
    }
}

/* ---- C++ ----------------------------------------------------------------- */

/* The host is compiled without exceptions; the library headers still mention them. */
void __stdcall _CxxThrowException(void* object, void* info)
{
    (void)object; (void)info;
    die("cv4_modhost: C++ library error\n", 0xE0000001ul);
}

/* What such an error would have thrown refers to this table. */
void* const cv4_type_info_table[2] __asm__("??_7type_info@@6B@") = { 0, 0 };

int __cdecl atexit(InitFn fn)
{
    return _onexit(fn) ? 0 : -1;
}

/* ---- start --------------------------------------------------------------- */

void __cdecl mainCRTStartup(void)
{
    int    argc = 0, rc;
    char** argv = 0;
    char** env  = 0;
    char   startup[64] = { 0 };
    LARGE_INTEGER t;

    QueryPerformanceCounter(&t);
    __security_cookie ^= t.LowPart ^ (GetCurrentProcessId() << 16);

    _initterm(cv4_c_first, cv4_c_last);
    _initterm(cv4_cpp_first, cv4_cpp_last);
    __getmainargs(&argc, &argv, &env, 0, startup);

    rc = main(argc, argv);

    /* Not exit(): that would run the destructors of the game DLL's globals, and
     * some of those use memory that is already gone. The original ends the same way. */
    ExitProcess((UINT)rc);
}
