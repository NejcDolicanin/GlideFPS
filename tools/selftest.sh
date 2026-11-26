#!/bin/bash
# Test GlideFPS under wine without a Voodoo: fake glide2x / glide3x DLLs and a fake game (selftest/).
# Output in build/selftest: shot_glide2.bmp, shot_glide3.bmp (the display as drawn), fakeglide.log (call counts) and
# Benchmarks/*.txt (the reports of the two runs).
#   MODE=0|1  CORNER=0..3  COLOUR=0..6   the settings to test with
#   FAKE_SHOT=n                          the frame the screenshot is taken at (default 1700)
#   FAKE_WRAP=1                          the fake glide2x.dll calls the fake glide3x.dll, as a wrapper does
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
V="$HERE/tools/vc6.sh"
T="$HERE/build/selftest"
"$HERE/tools/build.sh" >/dev/null
rm -rf "$T"; mkdir -p "$T"
S='..\selftest'
O='selftest'
"$V" cl /W3 /O2 /ML /LD "/Fe$O\\glide3x.dll" "/Fo$O\\fake3.obj" "$S\\fakeglide.c" \
    /link /DLL "/IMPLIB:$O\\fake3.lib" user32.lib gdi32.lib >/dev/null
"$V" cl /W3 /O2 /ML /LD /DFAKE_GLIDE2 "/Fe$O\\glide2x.dll" "/Fo$O\\fake2.obj" "$S\\fakeglide.c" \
    /link /DLL "/IMPLIB:$O\\fake2.lib" user32.lib gdi32.lib >/dev/null
"$V" cl /W3 /O2 /ML "/Fe$O\\testgame.exe" "/Fo$O\\testgame.obj" "$S\\testgame.c" \
    /link /SUBSYSTEM:WINDOWS user32.lib >/dev/null
cp "$HERE/build/GlideFPS.exe" "$HERE/build/GlideFPS.dll" "$T/"
printf '[GlideFPS]\r\nShow=1\r\nMode=%s\r\nCorner=%s\r\nColour=%s\r\n' "${MODE:-1}" "${CORNER:-0}" "${COLOUR:-0}" > "$T/GlideFPS.ini"
export WINEPREFIX="${WINEPREFIX:-$HOME/work_utility/wineprefix-vc6}" WINEDEBUG=-all FAKE_SHOT=${FAKE_SHOT:-1700}
cd "$T"
wine GlideFPS.exe -tray &
sleep 3
timeout 60 wine testgame.exe 3 || echo "testgame 3 failed: $?"
sleep 1
timeout 60 wine testgame.exe 2 || echo "testgame 2 failed: $?"
sleep 1
wine GlideFPS.exe -quit
wait
cat fakeglide.log 2>/dev/null || echo "no fakeglide.log"
ls -l Benchmarks 2>/dev/null || echo "no reports"
