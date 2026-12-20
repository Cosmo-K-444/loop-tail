// ui.h: the screen and the two encoders. Three pages:
//   page 0 "LOOP":   REC TIME, REC MODE, LOOP COUNT / THRESHOLD, LOOP LEVEL
//   page 1 "DELAY":  DELAY TIME, DELAY TAIL, DELAY / DELAY CHAR
//   page 2 "REVERB": REVERB TYPE, REVERB TAIL, REVERB
// Status line on every page: layers active now, current maximum layers.
// SELECTOR turn moves selection across all 12 (wraps, across pages);
// SELECTOR click turns the page; CUSTOMIZE turn changes the value.
#ifndef UI_H
#define UI_H

#include <resona/module.h>
#include <resona/ui.h>
#include <resona/widgets.h>

#include "params.h"

struct Screen {
    resona::ui::Knob knob[7];
    resona::ui::Toggle toggle[2];
    resona::ui::Knob choice[3];
    resona::ui::Form form;
    uint8_t editing_;
    int activeLayers;
    int maxLayers;
};

void screen_init(Screen &s, const char *title);
void screen_set(Screen &s, uint32_t index, float value);
void screen_set_status(Screen &s, int activeLayers, int maxLayers);
void screen_tick(Screen &s);
void screen_draw(const Screen &s, const resona_ui *ui);
int screen_event(Screen &s, const resona_event &e);
float screen_value(const Screen &s, uint32_t index);

#endif
