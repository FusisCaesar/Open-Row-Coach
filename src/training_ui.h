#pragma once

#include <stdint.h>

#include "palette.h"

// The Training screen: menu of saved programs and exercises, program editor, preview with the
// lead-in choice, and the live guidance, recovery and result screens of a running training.
// ui.cpp owns the top bar and the bottom buttons; this draws the area between them and says
// what the five bottom buttons show and do. The recording itself belongs to training::session.
namespace trainingui {

void begin(int x, int y, int w, int h);
void setColors(const Palette& c);

void enter();
void leave();
void draw(bool force);

// A training is armed or running. Remote clicks must not leave the screen then.
bool live();
// The selected tab of the menu or of the exercise editor, whichever is showing.
int tab();
// Steps back inside the screen (keyboard, editor, preview). False when already at the menu, at
// a running training or at the results: the caller leaves the screen then.
bool back();

// Screen coordinates. A tap is a touch without movement; drags scroll the lists.
void tap(int x, int y);
void dragStart(int x, int y);
void dragMove(int x, int y);
void dragEnd(int x, int y);

// The bottom buttons. confirm marks the Stop that needs a second tap; id keeps that confirmation
// tied to this training.
struct Button {
    const char* label = "";
    bool enabled = false;
    bool lit = false;
    bool confirm = false;
    uint32_t id = 0;
};
Button button(int index);
void buttonTap(int index);

}  // namespace trainingui
