#ifndef DIVIRC_GRAPHICS_H
#define DIVIRC_GRAPHICS_H

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { UI_DEFAULT_WIDTH = 960, UI_DEFAULT_HEIGHT = 600, UI_MAX_WIDTH = 1920, UI_MAX_HEIGHT = 1080, FONT_WIDTH = 8, FONT_HEIGHT = 11 };
extern int ui_width, ui_height;
#define UI_WIDTH ui_width
#define UI_HEIGHT ui_height
typedef uint8_t byte;
typedef uint16_t word;
typedef struct { byte an; word dir; } sscar;
enum { c0, c1, c2, c3, c4, c_b_low = 16, c_r_low = 32 };

enum { CLOCK_THEMES = 7, CLOCK_PALETTE = 128, GRADIENT_SHADES = 8 };

extern byte *text_font;
extern sscar glyphs[256];
extern char cbs[65], cbn, cgs[65], cgn, crs[65], crn;

void wbox(byte *, int, int, byte, int, int, int, int);
void wbox_in_box(byte *, int, int, int, byte, int, int, int, int);
void wgra(byte *, int, int, byte, int, int, int, int);
void wrectangulo(byte *, int, int, byte, int, int, int, int);
int text_len(byte *);
void wwrite(byte *, int, int, int, int, int, byte *, byte);
void wwrite_in_box(byte *, int, int, int, int, int, int, byte *, byte);
void wtexn(byte *, int, byte *, int, int, byte, int, byte);
void wtexc(byte *, int, int, int, byte *, int, int, byte, int, byte);

int graphics_init(void);
void graphics_palette(Uint32 palette[256]);
static inline int graphics_font_height(int width)
{
    return (width * FONT_HEIGHT + FONT_WIDTH / 2) / FONT_WIDTH;
}
void graphics_text_scaled(byte *, int, int, const char *, byte, size_t, int);
void graphics_text(byte *pixels, int x, int y, const char *text, byte color, size_t columns);

#endif
