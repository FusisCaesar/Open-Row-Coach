// The tablet pushes sprites to its DSI panel through the PPA. Here the display is another canvas, so a
// push is an ordinary sprite copy.
#include "display_fb.h"

namespace fb {
bool map(int, int, int, int, Target&) { return false; }
ppa_srm_rotation_angle_t angle(const Target&, int) { return 0; }
void push(M5Canvas& canvas, int x, int y) { canvas.pushSprite(&M5.Display, x, y); }
void syncForRead() {}
}  // namespace fb
