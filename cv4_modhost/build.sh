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
for f in cv4_pathfinder Cv4FAStarIFaceImpl Cv4UtilityFacade Cv4XmlIFaceImpl Cv4SaveLoad; do
    c $f $f.cpp "${CXX[@]}"
done
c pugixml ../third_party/pugixml/pugixml.cpp "${CXX[@]}" -Dsnprintf=_snprintf   # msvcr71 has no snprintf
# Two hosts come out of this, different in these two files only:
#   cv4_modhost.exe       the Windows package: the named pipe alone, no Winsock
#   cv4_modhost_wine.exe  the Linux package (runs under Wine): pipe and socket
compile "$O/main.o" "${CXX[@]}" -c main.cpp
compile "$O/cv4_ipc_pipe_only.o" "${CC[@]}" -fstack-protector-strong -c ../cv4_ipc/cv4_ipc_pipe_only.c
compile "$O/main_wine.o" "${CXX[@]}" -DCV4_HOST_SOCKETS -c main.cpp
compile "$O/cv4_ipc_sock.o" "${CC[@]}" -fstack-protector-strong -c ../cv4_ipc/cv4_ipc_sock.c
c cv4_modhost_crt cv4_modhost_crt.c "${CC[@]}"
c cv4_chkstk cv4_chkstk.S clang --target=i686-pc-windows-msvc
finish

# Version details and a manifest: a program without them looks anonymous to
# antivirus heuristics (and to the user, in the file properties).
VER=$(tr -d " \r\n" < ../VERSION); VC=$(echo "$VER" | tr . ,),0
cat > cv4_modhost_res.rc <<RC
#include <winver.h>
1 ICON "../tools/cv4engine.ico"
1 24 "cv4_modhost.manifest"
VS_VERSION_INFO VERSIONINFO
FILEVERSION $VC
PRODUCTVERSION $VC
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "cv4engine project"
      VALUE "FileDescription", "cv4engine mod host (runs the game rules DLL)"
      VALUE "FileVersion", "$VER"
      VALUE "InternalName", "cv4_modhost"
      VALUE "LegalCopyright", "Apache License 2.0, https://github.com/masaykh/cv4engine"
      VALUE "OriginalFilename", "cv4_modhost.exe"
      VALUE "ProductName", "cv4engine"
      VALUE "ProductVersion", "$VER"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC
windres --target=pe-i386 -O coff -i cv4_modhost_res.rc -o "$BUILD/cv4_modhost_res.o"
OBJ+=("$BUILD/cv4_modhost_res.o")
# The headers use the C names, msvcr71.dll exports them with an underscore in front.
ALIAS=()
for n in stricmp strdup strnicmp; do ALIAS+=(-Wl,-alternatename:_$n=__$n -Wl,-alternatename:__imp__$n=__imp___$n); done
link() {    # link <name> <objects and libraries of this variant...>
    echo "=== $1.exe ==="
    rm -f $1.exe
    clang --target=i686-pc-windows-msvc -fuse-ld=lld -nostdlib -o $1.exe "${OBJ[@]}" "${@:2}" \
        -Wl,-entry:mainCRTStartup -Wl,-nodefaultlib -Wl,-subsystem:windows -Wl,-largeaddressaware -Wl,-safeseh:no \
        -Wl,-dynamicbase -Wl,-nxcompat -Wl,-release -Wl,-debug -Wl,-pdbaltpath:$1.pdb -Wl,-opt:ref -Wl,-opt:icf "${ALIAS[@]}" \
        "$BUILD/lib32/msvcr71.lib" "$BUILD/lib32/msvcp71.lib" -L "$MSYS_ROOT/mingw32/lib" -lkernel32 -luser32
    ls -la $1.exe
}
link cv4_modhost      "$O/main.o"      "$O/cv4_ipc_pipe_only.o"
link cv4_modhost_wine "$O/main_wine.o" "$O/cv4_ipc_sock.o" -lws2_32
