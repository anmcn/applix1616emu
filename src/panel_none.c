/* A build without a settings panel (make PANEL=none): the window has only
 * its hot keys, and the control socket and config files do the rest. */
#include "panel.h"

bool panel_init(SDL_Window *win, SDL_Renderer *ren) { (void)win; (void)ren; return false; }
void panel_open(void) {}
void panel_input_begin(void) {}
void panel_event(SDL_Event *e) { (void)e; }
bool panel_draw(void) { return false; }
void panel_shutdown(void) {}
