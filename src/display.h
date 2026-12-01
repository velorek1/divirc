#ifndef DIVIRC_DISPLAY_H
#define DIVIRC_DISPLAY_H
#include <SDL.h>
int display_toggle_fullscreen(SDL_Window *window);
int display_configure(SDL_Renderer *renderer,SDL_Texture *texture);
#endif
