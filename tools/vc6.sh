#!/bin/bash
# Run a Visual C++ 6.0 tool under wine, from the folder build/:   tools/vc6.sh cl ... | tools/vc6.sh rc ...
# DEVTOOLS is the folder with msvc6_0/VC98 and win32sdk (default: Devtools beside this project).
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
DEVTOOLS="${DEVTOOLS:-$HERE/../Devtools}"
VC98="$DEVTOOLS/msvc6_0/VC98"
SDK="$DEVTOOLS/win32sdk"
[ -f "$VC98/Bin/CL.EXE" ] || { echo "Visual C++ 6.0 not found under $DEVTOOLS (set DEVTOOLS)"; exit 1; }
export WINEPREFIX="${WINEPREFIX:-$HOME/work_utility/wineprefix-vc6}"
export WINEDEBUG=${WINEDEBUG:--all}
export WINEDLLOVERRIDES="mscoree,mshtml="
w() { winepath -w "$1"; }
export WINEPATH="$(w "$VC98/Bin");$(w "$SDK/bin")"
export INCLUDE="$(w "$VC98/Include");$(w "$SDK/include")"
export LIB="$(w "$VC98/Lib");$(w "$SDK/lib")"
mkdir -p "$HERE/build"
cd "$HERE/build"
case "$1" in
  cl) shift; wine "$VC98/Bin/CL.EXE" /nologo "$@" ;;
  rc) shift; wine "$SDK/bin/RC.EXE" "$@" ;;
  *)  echo "usage: tools/vc6.sh cl|rc ..."; exit 1 ;;
esac
