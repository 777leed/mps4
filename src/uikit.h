/* Small immediate-mode drawing toolkit for the Cinnamonroll screens.
 * Coordinates are in a 1280x720 design space and scaled to the real
 * framebuffer (720p or 1080p). Everything draws into the cached staging
 * buffer, so alpha blending and rounded corners are affordable. */
#ifndef UIKIT_H
#define UIKIT_H

#include <stdint.h>

#define UK_CREAM       0xFFFFF2DEu
#define UK_TEXT        0xFFFFF4E8u
#define UK_SOFT        0xFFE8D5C4u
#define UK_MUTED       0xFFC7B5A6u
#define UK_DIM         0xFF927D70u
#define UK_BERRY       0xFFF2A7B5u
#define UK_BERRY_DEEP  0xFFD07085u
#define UK_CINNAMON    0xFFD9986Au
#define UK_ESPRESSO    0xFF160E0Bu
#define UK_COCOA       0xFF231613u
#define UK_PANEL       0xFF2B1C17u
#define UK_PANEL_HI    0xFF3A2620u
#define UK_GREEN       0xFF8FD6A4u

enum { UK_BTN_CROSS = 0, UK_BTN_CIRCLE, UK_BTN_SQUARE, UK_BTN_TRIANGLE, UK_BTN_OPTIONS,
       UK_BTN_L1, UK_BTN_R1 };

float uk_scale(int H);
int   uk_px(int H, float v);
int   uk_font(int H, float logical_px);

/* Rectangle that ui_text() and the helpers below must stay inside. */
void  uk_clip(int W, int H, float x, float y, float w, float h);
void  uk_clip_reset(void);
void  uk_clip_bounds(int W, int H, int *x0, int *y0, int *x1, int *y1);
void  uk_clip_reapply(void);

void  uk_rect(uint32_t *fb, int W, int H, float x, float y, float w, float h,
              uint32_t col, int alpha);
void  uk_rrect(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r,
               uint32_t col, int alpha);
void  uk_rrect_line(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r,
                    float thick, uint32_t col, int alpha);
void  uk_gradient_v(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                    uint32_t col, int alpha_top, int alpha_bottom);
void  uk_gradient_h(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                    uint32_t col, int alpha_left, int alpha_right);
void  uk_circle(uint32_t *fb, int W, int H, float cx, float cy, float r,
                uint32_t col, int alpha);

/* Text; px is the font's pixel size in the 1280x720 design space. The
 * functions that draw return the x position after the text in design units. */
float uk_text(uint32_t *fb, int W, int H, float x, float baseline, float px,
              const char *text, uint32_t col);
float uk_text_w(int H, float px, const char *text);
float uk_text_fit(uint32_t *fb, int W, int H, float x, float baseline, float px,
                  const char *text, float max_w, uint32_t col);
int   uk_text_wrap(uint32_t *fb, int W, int H, float x, float baseline, float px,
                   const char *text, float max_w, int max_lines, float line_h, uint32_t col);

/* Footer hints: a round controller badge followed by its label. */
void  uk_hint(uint32_t *fb, int W, int H, float *x, int button, const char *label);
void  uk_pad_icon(uint32_t *fb, int W, int H, float cx, float cy, float r, int button,
                  uint32_t bg, uint32_t fg);
void  uk_play_icon(uint32_t *fb, int W, int H, float cx, float cy, float r,
                   uint32_t col, int alpha);

#endif
