#!/bin/bash
# Build GlideFPS with Visual C++ 6.0 (tools/vc6.sh)
#   -> build/GlideFPS.exe + build/GlideFPS.dll   (both are needed, side by side)
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
V="$HERE/tools/vc6.sh"
mkdir -p "$HERE/build/obj"
"$V" rc /r /dFPS_DLL '/foobj\fpshook.res' '..\src\glidefps.rc'
"$V" cl /W3 /O2 /ML /LD '/FeGlideFPS.dll' '/Foobj\fpshook.obj' '..\src\fpshook.c' 'obj\fpshook.res' \
    /link /DLL /BASE:0x6A000000 '/IMPLIB:obj\fpshook.lib' user32.lib gdi32.lib kernel32.lib
"$V" rc /r '/foobj\glidefps.res' '..\src\glidefps.rc'
"$V" cl /W3 /O2 /ML '/FeGlideFPS.exe' '/Foobj\glidefps.obj' '..\src\glidefps.c' 'obj\glidefps.res' \
    /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib advapi32.lib version.lib
ls -l "$HERE/build/GlideFPS.exe" "$HERE/build/GlideFPS.dll"
