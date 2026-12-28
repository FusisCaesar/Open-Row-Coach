#!/bin/sh
# Builds and runs the host render of the Map screen (src/map_view.cpp with the real M5GFX software
# renderer). Needs the M5GFX sources (M5GFX_SRC, as for build.sh):
#   tests/host_render/build_map.sh maps/tromp.rmap track.csv out.png [day|night] [metres-per-pixel] [csv-row]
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
$CXX -I$ROOT/tests/stubs -I$S -o "$OBJ/render_map" "$ROOT/tests/host_render/render_map.cpp" \
  $S/map_view.cpp $S/i18n.cpp $S/icons.cpp "$OBJ"/*.o "$OBJ"/fonts/*.o
"$OBJ/render_map" "$1" "$2" "${3%.png}.ppm" "$4" "$5" "$6"
python3 -c "from PIL import Image; Image.open('${3%.png}.ppm').save('$3')"
rm -f "${3%.png}.ppm"
