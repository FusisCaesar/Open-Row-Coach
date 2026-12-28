#pragma once

namespace ui {

void splash();
void begin();
void loop();

// Applies changed settings (theme, language) and redraws the whole screen. The browser demo calls it
// when the page switches language or theme.
void refresh();

// Serial equivalents of the buttons: N next screen, G start, X stop, L lap, R reset, M maps,
// t targets, s segments.
void command(char c);

// Simulated touch input (serial testing), in screen coordinates.
void tap(int x, int y);
void hold(int x, int y);
void drag(int x0, int y0, int x1, int y1);

}  // namespace ui
