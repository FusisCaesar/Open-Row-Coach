#!/bin/sh
# Builds and runs the host render of the Training screens (needs the M5GFX sources that PlatformIO
# downloads under .pio/libdeps, or M5GFX_SRC pointing at them):
#   tests/host_render/build.sh <scene> out.png [day|night] [en|nl]
# Scenes: overview overview9 overview-armed menu menu-exercises menu-history history-results menu-new exercise exercise-goal exercise-secondary preview edit step step-repeats lead work recovery results
# selftest drives the screens by touch and exits non-zero on a failed check.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
G=${M5GFX_SRC:-$ROOT/.pio/libdeps/tab5_sim/M5GFX/src}
OBJ=${HOST_RENDER_OBJ:-/tmp/host_render_obj}
mkdir -p "$OBJ/fonts"
CXX="g++ -std=gnu++17 -O1 -w -DLGFX_LINUX_FB -I$ROOT/tests/host_render/shim -I$G"
if [ ! -f "$OBJ/lgfx.done" ]; then
  for f in LGFXBase lgfx_v1 lgfx_fonts lgfx_v1_platforms lgfx_v1_panel lgfx_v1_touch; do
    $CXX -c "$G/lgfx/v1/$f.cpp" -o "$OBJ/$f.o"
  done
  for f in "$G"/lgfx/utility/*.c; do gcc -w -c -I"$G" "$f" -o "$OBJ/$(basename "$f" .c).o"; done
  for f in $(find "$G/lgfx/Fonts" -name '*.c'); do gcc -w -c -I"$G" "$f" -o "$OBJ/fonts/$(basename "$f" .c).o"; done
  touch "$OBJ/lgfx.done"
fi
S=$ROOT/src
$CXX -I$ROOT/tests/stubs -I$S -o "$OBJ/render" "$ROOT/tests/host_render/render.cpp" \
  $S/training_ui.cpp $S/training_store.cpp $S/training.cpp $S/training_session.cpp $S/training_history.cpp $S/i18n.cpp $S/icons.cpp $S/keyboard.cpp \
  "$OBJ"/*.o "$OBJ"/fonts/*.o
"$OBJ/render" "$1" "${2%.png}.ppm" "$3" "$4"
python3 -c "from PIL import Image; import sys; Image.open('${2%.png}.ppm').save('$2')"
rm -f "${2%.png}.ppm"
