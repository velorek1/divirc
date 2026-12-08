#include "graphics.h"
#include "unicode_font.h"
#include "utf8.h"

int ui_width = UI_DEFAULT_WIDTH, ui_height = UI_DEFAULT_HEIGHT;

static byte editor_font[256 * FONT_WIDTH * FONT_HEIGHT];

static size_t read_asset(const char *base, const char *name, byte *bytes, size_t capacity)
{
    char *path = SDL_malloc(strlen(base) + strlen(name) + sizeof "assets/");
    if (!path) return 0;
    sprintf(path, "%sassets/%s", base, name);
    FILE *file = fopen(path, "rb");
    SDL_free(path);
    if (!file) return 0;
    size_t size = fread(bytes, 1, capacity, file);
    int complete = !ferror(file) && fgetc(file) == EOF;
    fclose(file);
    return complete ? size : 0;
}

int graphics_init(void)
{
    static byte title_font[65536];
    char *base = SDL_GetBasePath();
    if (!base) return 0;
    size_t editor_size = read_asset(base, "SYS08X11.BIN", editor_font, sizeof editor_font);
    size_t title_size = read_asset(base, "grande.fon", title_font, sizeof title_font);
    SDL_free(base);

    if (editor_size != sizeof editor_font || title_size < 1025 || title_font[0] != 14)
        return 0;
    for (int i = 0; i < 256; i++) {
        const byte *entry = title_font + 1 + 4 * i;
        glyphs[i].an = entry[0];
        glyphs[i].dir = (word)(entry[2] | entry[3] << 8);
        if (!glyphs[i].an || 1025u + glyphs[i].dir + 14u * glyphs[i].an > title_size)
            return 0;
    }
    text_font = title_font;
    cbn = cgn = crn = 8;
    for (int i = 0; i < 8; i++) {
        cbs[i] = 16 + i;
        cgs[i] = 1 + i % 4;
        crs[i] = 32 + i;
    }
    return 1;
}

void graphics_palette(Uint32 palette[256])
{
    const Uint32 colors[] = {
        0x0f1319, 0x2b3139, 0x626c75, 0xaebac1, 0xf1eed5,
        0x191f26, 0x23373f, 0x2c4248, 0x78c0ff, 0x85ae82, 0xe9be7b,
        0x0b1115, 0x424e59, 0x8597a4, 0xfff8e6, 0x233d57,
        [40] = 0x202830, 0x1e252e, 0xe7a9bb
    };
    for (unsigned i = 0; i < sizeof colors / sizeof colors[0]; i++)
        palette[i] = 0xff000000u | colors[i];
    for (unsigned i = 0; i < 8; i++) {
        palette[16 + i] = 0xff000000u | ((22 + i * 5) << 16) | ((40 + i * 9) << 8) | (76 + i * 14);
        palette[32 + i] = 0xff000000u | ((70 + i * 17) << 16) | (25 << 8) | 32;
    }
    static const byte clock_colors[CLOCK_THEMES - 1][2][3] = {
        {{16, 50, 49}, {49, 124, 112}},    /* Teal */
        {{24, 49, 32}, {66, 122, 70}},     /* Green */
        {{61, 43, 19}, {149, 101, 42}},    /* Amber */
        {{65, 33, 39}, {154, 76, 82}},     /* Rose */
        {{49, 36, 68}, {119, 87, 155}},    /* Violet */
        {{39, 47, 57}, {97, 113, 132}}     /* Slate */
    };
    for (int theme = 0; theme < CLOCK_THEMES - 1; theme++) {
        for (int shade = 0; shade < GRADIENT_SHADES; shade++) {
            Uint32 rgb = 0, dim = 0;
            for (int channel = 0; channel < 3; channel++) {
                int dark = clock_colors[theme][0][channel], light = clock_colors[theme][1][channel];
                Uint32 value = (Uint32)(dark + (light - dark) * shade / (GRADIENT_SHADES - 1));
                rgb = (rgb << 8) | value;
                dim = (dim << 8) | (value * 2 / 3);
            }
            int index = CLOCK_PALETTE + theme * GRADIENT_SHADES + shade;
            palette[index] = 0xff000000u | rgb;
            palette[index + 64] = 0xff000000u | dim;
        }
    }
    for (unsigned i = 0; i < 64; i++) {
        Uint32 rgb = palette[i];
        Uint32 red = ((rgb >> 16) & 255) * 2 / 3;
        Uint32 green = ((rgb >> 8) & 255) * 2 / 3;
        Uint32 blue = (rgb & 255) * 2 / 3;
        palette[i + 64] = 0xff000000u | (red << 16) | (green << 8) | blue;
    }
}

/* The clipped bitmap drawing and fallback lookup are adapted from DivSeed's ui.c. */
void wtexc(byte *dst, int stride, int width, int height, byte *src,
           int x, int y, byte sw, int sh, byte color)
{
    for (int j = 0; j < sh; j++)
        for (int i = 0; i < sw; i++)
            if (x + i >= 0 && x + i < width && y + j >= 0 && y + j < height && src[j * sw + i])
                dst[(y + j) * stride + x + i] = color;
}

static const byte *bitmap(uint32_t cp)
{
    if (cp < 128) return editor_font + cp * FONT_WIDTH * FONT_HEIGHT;
    size_t count = sizeof unicode_glyphs / sizeof unicode_glyphs[0];
    size_t low = 0, high = count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (unicode_glyphs[mid].cp < cp) low = mid + 1;
        else high = mid;
    }
    if (low < count && unicode_glyphs[low].cp == cp) return unicode_glyphs[low].pixels;
    return editor_font + '?' * FONT_WIDTH * FONT_HEIGHT;
}

void graphics_text_scaled(byte *pixels, int x, int y, const char *text, byte color,
                          size_t columns, int width)
{
    size_t offset = 0, length = strlen(text);
    int height = graphics_font_height(width);
    for (size_t column = 0; column < columns && offset < length; column++) {
        const byte *glyph = bitmap(utf8_decode(text, length, &offset));
        int left = x + (int)column * width;
        if (width == FONT_WIDTH) {
            wtexc(pixels, UI_WIDTH, UI_WIDTH, UI_HEIGHT, (byte *)glyph,
                  left, y, FONT_WIDTH, FONT_HEIGHT, color);
            continue;
        }
        for (int row = 0; row < height; row++) {
            int py = y + row;
            if (py < 0 || py >= UI_HEIGHT) continue;
            const byte *source = glyph + (2 * row + 1) * FONT_HEIGHT / (2 * height) * FONT_WIDTH;
            for (int col = 0; col < width; col++) {
                int px = left + col;
                if (px >= 0 && px < UI_WIDTH && source[(2 * col + 1) * FONT_WIDTH / (2 * width)])
                    pixels[py * UI_WIDTH + px] = color;
            }
        }
    }
}

void graphics_text(byte *pixels, int x, int y, const char *text, byte color, size_t columns)
{
    graphics_text_scaled(pixels, x, y, text, color, columns, FONT_WIDTH);
}
