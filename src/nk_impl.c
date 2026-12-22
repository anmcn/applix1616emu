/* The vendored Nuklear library and its SDL renderer backend (vendor/nuklear),
 * compiled on their own without the project's warnings. */
#include <SDL.h>

#include "nk_config.h"
#define NK_IMPLEMENTATION
#define NK_SDL_RENDERER_IMPLEMENTATION
#include "nuklear.h"
#include "nuklear_sdl_renderer.h"
