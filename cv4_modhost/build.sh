#!/bin/bash
# build.sh - the 32-bit host, cv4_modhost.exe. See docs/BUILD.md.
#
# clang makes code that is binary compatible with the game DLL (Visual C++ 2003):
# its headers, its C runtime (msvcr71.dll, which comes with the game), no
# Microsoft library at link time.
set -eu
cd "$(dirname "$0")"
. ../config.sh

need "$CIV4_SDK/CvDLLUtilityIFaceBase.h" "set CIV4_SDK to the CvGameCoreDLL folder of the Beyond the Sword SDK"
need "$VC71_INCLUDE/xstring"             "set VC71_INCLUDE to the include folder of the Visual C++ Toolkit 2003"
need "$CIV4_DIR/Beyond the Sword/msvcr71.dll" "set CIV4_DIR to the folder of the installed game"
need "$MSYS_ROOT/mingw32/include/windows.h" "install the MSYS2 packages listed in docs/BUILD.md"

O=$BUILD/host
mkdir -p "$O" "$BUILD/lib32" gen

[ -f "$BUILD/vc71_include/xstring" ] || "$PYTHON" ../tools/patch_vc71_headers.py "$(cygpath -m "$VC71_INCLUDE")" "$(cygpath -m "$BUILD/vc71_include")"
for d in msvcr71 msvcp71; do
    [ -f "$BUILD/lib32/$d.lib" ] && continue
    "$PYTHON" ../tools/gen_import_lib.py "$(cygpath -m "$CIV4_DIR/Beyond the Sword/$d.dll")" "$(cygpath -m "$BUILD/lib32/$d.def")"
    (cd "$BUILD/lib32" && lld-link -lib -def:$d.def -out:$d.lib -machine:x86)
done
"$PYTHON" ../tools/gen_iface_defaults.py "$(cygpath -m "$CIV4_SDK")" gen/cv4_iface_defaults.h

CC=(clang --target=i686-pc-windows-msvc -fms-compatibility-version=13.10 -fms-extensions
    -nostdinc -isystem "$BUILD/vc71_include" -isystem "$MSYS_ROOT/mingw32/include"
    -I . -I compat -I gen -I ../cv4_ipc -I "$CIV4_SDK" -I ../third_party/pugixml
    -DWIN32 -D_WINDOWS -D_X86_ -D_USRDLL -DNDEBUG -D_MT -D_DLL
    -O2 -march=pentium4 -mtune=generic -fno-omit-frame-pointer -gcodeview
    -Wno-everything -Wreturn-type -Werror=return-type -Wuninitialized)
# No exceptions: nothing in the host throws or catches them.
CXX=("${CC[@]}" -fstack-protector-strong -fno-exceptions -fno-rtti -DPUGIXML_NO_XPATH -DPUGIXML_NO_EXCEPTIONS -fdelayed-template-parsing
     -Xclang -fno-wchar -include cv4_modhost_prelude.h)

echo "=== host ==="
OBJ=()
c() { compile "$O/$1.o" "${@:3}" -c "$2"; OBJ+=("$O/$1.o"); }
for f in main cv4_pathfinder Cv4FAStarIFaceImpl Cv4UtilityFacade Cv4XmlIFaceImpl Cv4SaveLoad; do
    c $f $f.cpp "${CXX[@]}"
done
c pugixml ../third_party/pugixml/pugixml.cpp "${CXX[@]}" -Dsnprintf=_snprintf   # msvcr71 has no snprintf
# the pipe and the socket: cv4_ipc_sock.c takes cv4_ipc_pipe_win.c in
c cv4_ipc_sock ../cv4_ipc/cv4_ipc_sock.c "${CC[@]}" -fstack-protector-strong
c cv4_modhost_crt cv4_modhost_crt.c "${CC[@]}"
c cv4_chkstk cv4_chkstk.S clang --target=i686-pc-windows-msvc
finish

echo "=== cv4_modhost.exe ==="
rm -f cv4_modhost.exe
# The headers use the C names, msvcr71.dll exports them with an underscore in front.
ALIAS=()
for n in stricmp strdup strnicmp; do ALIAS+=(-Wl,-alternatename:_$n=__$n -Wl,-alternatename:__imp__$n=__imp___$n); done
clang --target=i686-pc-windows-msvc -fuse-ld=lld -nostdlib -o cv4_modhost.exe "${OBJ[@]}" \
    -Wl,-entry:mainCRTStartup -Wl,-nodefaultlib -Wl,-subsystem:windows -Wl,-largeaddressaware -Wl,-safeseh:no \
    -Wl,-dynamicbase -Wl,-nxcompat -Wl,-debug -Wl,-pdbaltpath:cv4_modhost.pdb -Wl,-opt:ref -Wl,-opt:icf "${ALIAS[@]}" \
    "$BUILD/lib32/msvcr71.lib" "$BUILD/lib32/msvcp71.lib" -L "$MSYS_ROOT/mingw32/lib" -lkernel32 -luser32 -lws2_32
ls -la cv4_modhost.exe
