/* The pictures of the menu screens (src/uiart.bin, made from assets/ui/
 * by tools/mkuiart.py) and the two sizes of text the menu uses. All sizes
 * are for the 1280x720 menu. */
#ifndef ART_H
#define ART_H

#include <stdint.h>

/* Pixel sizes for ui_text(): ordinary text and the program's name. */
enum { UI_FONT_TEXT = 24, UI_FONT_TITLE = 42 };

/* The order of the pictures in tools/mkuiart.py. */
enum {
    UI_IMG_LOGO, UI_IMG_DRIVE, UI_IMG_SHARE, UI_IMG_PLUS,
    UI_IMG_CROSS, UI_IMG_CIRCLE, UI_IMG_SQUARE, UI_IMG_TRIANGLE
};

/* Draws a picture with its centre at (cx, cy). */
void ui_image(uint32_t *fb, int fb_w, int fb_h, int cx, int cy, int image);

/* A button picture with its label in the footer; returns where the next one starts. */
int  ui_hint(uint32_t *fb, int fb_w, int fb_h, int x, int image, const char *label);

#endif
