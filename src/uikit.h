/* Small immediate-mode drawing toolkit for the Cinnamonroll screens.
 * Coordinates are in a 1280x720 design space and scaled to the real
 * framebuffer (720p or 1080p). Everything draws into the cached staging
 * buffer, so alpha blending and rounded corners are affordable. */
#ifndef UIKIT_H
#define UIKIT_H

#include <stdint.h>

/* Semantic palette from DESIGN.md, opaque colours; alpha is passed
 * separately to the drawing helpers. */
#define UK_INK         0xFF101012u
#define UK_RAISED      0xFF212124u
#define UK_GLASS       0xFF29292Du
#define UK_PAPER       0xFFFAF6EFu
#define UK_SECONDARY   0xFFCBC8C4u
#define UK_QUIET       0xFFA6A3A1u
#define UK_APRICOT     0xFFF2AB79u
#define UK_ERROR       0xFFFFADA4u

/* Alpha values used with the roles above (0..255). */
#define UK_GLASS_A     209
#define UK_EDGE_A      41

/* Compatibility aliases for older call sites. */
#define UK_CREAM       UK_PAPER
#define UK_TEXT        UK_PAPER
#define UK_SOFT        UK_SECONDARY
#define UK_MUTED       UK_QUIET
#define UK_DIM         0xFF7A7876u
#define UK_BERRY       UK_APRICOT
#define UK_BERRY_DEEP  0xFFC9845Au
#define UK_CINNAMON    UK_APRICOT
#define UK_ESPRESSO    UK_INK
#define UK_COCOA       0xFF17171Au
#define UK_PANEL       UK_RAISED
#define UK_PANEL_HI    0xFF2C2C30u
#define UK_GREEN       0xFF9BD8ACu

/* Corner radii (design pixels). */
#define UK_R_ART       8.0f
#define UK_R_SHEET     12.0f
#define UK_R_PILL      24.0f

/* Standard type sizes (design pixels). */
#define UK_T_HERO      52.0f
#define UK_T_PAGE      32.0f
#define UK_T_HEADING   24.0f
#define UK_T_ACTION    20.0f
#define UK_T_BODY      17.0f
#define UK_T_META      16.0f

#define UK_L_HERO      56.0f
#define UK_L_PAGE      40.0f
#define UK_L_HEADING   30.0f
#define UK_L_ACTION    26.0f
#define UK_L_BODY      24.0f
#define UK_L_META      22.0f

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

/* Footer hints: a small controller badge followed by its quiet label. */
void  uk_hint(uint32_t *fb, int W, int H, float *x, int button, const char *label);
void  uk_pad_icon(uint32_t *fb, int W, int H, float cx, float cy, float r, int button,
                  uint32_t bg, uint32_t fg);
void  uk_play_icon(uint32_t *fb, int W, int H, float cx, float cy, float r,
                   uint32_t col, int alpha);

#endif
