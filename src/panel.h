/* The settings panel drawn over the screen in the emulator window
 * (docs/emulator-design.md, "Front ends"). One implementation is linked,
 * chosen with make PANEL=...: panel_nuklear.c, or panel_none.c for a build
 * without a panel. gui.c is the only caller; it owns the window, and while
 * the panel is shown it gives the panel every input event instead of the
 * emulated keyboard and mouse. */
#ifndef PANEL_H
#define PANEL_H

#include <stdbool.h>

#include <SDL.h>

bool panel_init(SDL_Window *win, SDL_Renderer *ren); /* false: no panel; the window works without it */
void panel_open(void);                  /* about to be shown: take the current settings */
void panel_input_begin(void);           /* before a frame's events */
void panel_event(SDL_Event *e);         /* an input event while shown (renderer logical coordinates) */
bool panel_draw(void);                  /* after the screen, before present; false: the user closed it */
void panel_shutdown(void);

#endif
