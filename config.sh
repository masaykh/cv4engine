# Where the build finds what this repository cannot contain. Put your own values
# in config.local.sh beside this file (not tracked), or in the environment.
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
[ -f "$ROOT/config.local.sh" ] && . "$ROOT/config.local.sh"

# MSYS2, with its ucrt64 and mingw32 packages (docs/BUILD.md)
: "${MSYS_ROOT:=/c/msys64}"
# the installed game: the folder that contains "Beyond the Sword"
: "${CIV4_DIR:=/c/Program Files (x86)/Steam/steamapps/common/Sid Meier\'s Civilization IV Beyond the Sword}"
CIV4_DIR=${CIV4_DIR//\\\'/\'}
# the Beyond the Sword SDK: the folder with CvDLLUtilityIFaceBase.h
: "${CIV4_SDK:=$CIV4_DIR/Beyond the Sword/CvGameCoreDLL}"
# the include folder of the Microsoft Visual C++ Toolkit 2003
: "${VC71_INCLUDE:=/c/Program Files (x86)/Microsoft Visual C++ Toolkit 2003/include}"

BUILD=$ROOT/build
DEPS=${CV4_DEPS:-$ROOT/build/deps}
UCRT=$MSYS_ROOT/ucrt64
PYTHON=${PYTHON:-$UCRT/bin/python}
JOBS=${JOBS:-$(nproc)}
export PATH=$UCRT/bin:$PATH

need() { [ -e "$1" ] || { echo "missing: $1"; echo "  $2"; exit 1; }; }

# compile <object> <command...>: runs up to $JOBS at a time; finish waits for all.
pids=()
compile() {
    local out=$1; shift
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
    echo "  $(basename "$out")"
    rm -f "$out"
    "$@" -o "$out" & pids+=($!)
}
finish() {
    local bad=0 p
    for p in "${pids[@]}"; do wait "$p" || bad=1; done
    pids=()
    [ $bad = 0 ] || { echo "BUILD FAILED"; exit 1; }
}
