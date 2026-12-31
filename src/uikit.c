#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "osd.h"
#include "ui.h"
#include "uikit.h"

static struct {
    int x0, y0, x1, y1;
    int on;
    int canvas_w, canvas_h;
} g_clip;

float uk_scale(int H) { return (float)H / 720.0f; }
int uk_px(int H, float v) { return (int)lroundf(v * (float)H / 720.0f); }
int uk_font(int H, float logical_px)
{
    int px = (int)lroundf(logical_px * (float)H / 720.0f);
    return px < 6 ? 6 : px;
}

static void clip_box(int W, int H, int *x0, int *y0, int *x1, int *y1)
{
    if (*x0 < 0) *x0 = 0;
    if (*y0 < 0) *y0 = 0;
    if (*x1 > W) *x1 = W;
    if (*y1 > H) *y1 = H;
    if (g_clip.on) {
        if (*x0 < g_clip.x0) *x0 = g_clip.x0;
        if (*y0 < g_clip.y0) *y0 = g_clip.y0;
        if (*x1 > g_clip.x1) *x1 = g_clip.x1;
        if (*y1 > g_clip.y1) *y1 = g_clip.y1;
    }
    if (*x0 > W) *x0 = W;
    if (*y0 > H) *y0 = H;
    if (*x1 < 0) *x1 = 0;
    if (*y1 < 0) *y1 = 0;
}

void uk_clip(int W, int H, float x, float y, float w, float h)
{
    float s = uk_scale(H);

    g_clip.x0 = (int)lroundf(x * s);
    g_clip.y0 = (int)lroundf(y * s);
    g_clip.x1 = (int)lroundf((x + w) * s);
    g_clip.y1 = (int)lroundf((y + h) * s);
    g_clip.canvas_w = W;
    g_clip.canvas_h = H;
    if (g_clip.x0 < 0) g_clip.x0 = 0;
    if (g_clip.y0 < 0) g_clip.y0 = 0;
    if (g_clip.x1 > W) g_clip.x1 = W;
    if (g_clip.y1 > H) g_clip.y1 = H;
    g_clip.on = 1;
    ui_set_clip(g_clip.x0, g_clip.y0, g_clip.x1 - g_clip.x0, g_clip.y1 - g_clip.y0);
}

void uk_clip_reset(void)
{
    g_clip.on = 0;
    ui_clear_clip();
}

void uk_clip_bounds(int W, int H, int *x0, int *y0, int *x1, int *y1)
{
    if (!g_clip.on) {
        *x0 = *y0 = 0;
        *x1 = W;
        *y1 = H;
        return;
    }
    *x0 = g_clip.x0;
    *y0 = g_clip.y0;
    *x1 = g_clip.x1;
    *y1 = g_clip.y1;
}

void uk_clip_reapply(void)
{
    if (g_clip.on)
        ui_set_clip(g_clip.x0, g_clip.y0, g_clip.x1 - g_clip.x0, g_clip.y1 - g_clip.y0);
    else
        ui_clear_clip();
}

static inline uint32_t blend_px(uint32_t d, uint32_t col, unsigned a)
{
    if (a >= 256)
        return 0xFF000000u | (col & 0x00FFFFFFu);
    if (a == 0)
        return d;
    unsigned ia = 256 - a;
    unsigned dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
    unsigned sr = (col >> 16) & 255, sg = (col >> 8) & 255, sb = col & 255;
    unsigned r = (dr * ia + sr * a) >> 8;
    unsigned g = (dg * ia + sg * a) >> 8;
    unsigned b = (db * ia + sb * a) >> 8;
    return 0xFF000000u | r << 16 | g << 8 | b;
}

void uk_rect(uint32_t *fb, int W, int H, float x, float y, float w, float h,
             uint32_t col, int alpha)
{
    float s = uk_scale(H);
    int x0 = (int)lroundf(x * s), y0 = (int)lroundf(y * s);
    int x1 = (int)lroundf((x + w) * s), y1 = (int)lroundf((y + h) * s);

    if (alpha <= 0 || x1 <= x0 || y1 <= y0)
        return;
    clip_box(W, H, &x0, &y0, &x1, &y1);
    if (x1 <= x0 || y1 <= y0)
        return;
    if (alpha >= 255) {
        osd_fill(fb, W, H, x0, y0, x1 - x0, y1 - y0, 0xFF000000u | (col & 0x00FFFFFFu));
        return;
    }
    unsigned a = (unsigned)alpha * 256u / 255u;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        for (int px = x0; px < x1; px++)
            row[px] = blend_px(row[px], col, a);
    }
}

static void rrect_impl(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                       float r, uint32_t col, int alpha, int line, float thick)
{
    float s = uk_scale(H);
    int x0 = (int)floorf(x * s) - 1, y0 = (int)floorf(y * s) - 1;
    int x1 = (int)ceilf((x + w) * s) + 1, y1 = (int)ceilf((y + h) * s) + 1;

    if (alpha <= 0 || w <= 0 || h <= 0)
        return;
    clip_box(W, H, &x0, &y0, &x1, &y1);
    if (x1 <= x0 || y1 <= y0)
        return;

    float cx = (x + w * 0.5f) * s, cy = (y + h * 0.5f) * s;
    float hw = w * s * 0.5f, hh = h * s * 0.5f;
    float rad = r * s;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    if (rad < 0.0f) rad = 0.0f;
    float inner_x = hw - rad, inner_y = hh - rad;
    float th = thick * s;
    unsigned base_a = (unsigned)alpha * 256u / 255u;

    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        float dy = fabsf((float)py + 0.5f - cy) - inner_y;
        for (int px = x0; px < x1; px++) {
            float dx = fabsf((float)px + 0.5f - cx) - inner_x;
            float ax = dx > 0.0f ? dx : 0.0f, ay = dy > 0.0f ? dy : 0.0f;
            float outside = sqrtf(ax * ax + ay * ay);
            float m = dx > dy ? dx : dy;
            float sd = outside + (m < 0.0f ? m : 0.0f) - rad;
            float cov;
            if (!line) {
                cov = 0.5f - sd;
                if (cov <= 0.0f) continue;
                if (cov > 1.0f) cov = 1.0f;
            } else {
                float outer = 0.5f - sd;
                float inner = 0.5f + sd + th;
                if (outer <= 0.0f || inner <= 0.0f) continue;
                if (outer > 1.0f) outer = 1.0f;
                if (inner > 1.0f) inner = 1.0f;
                cov = outer * inner;
            }
            unsigned a = (unsigned)((float)base_a * cov + 0.5f);
            if (a > 256) a = 256;
            row[px] = blend_px(row[px], col, a);
        }
    }
}

void uk_rrect(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r,
              uint32_t col, int alpha)
{
    rrect_impl(fb, W, H, x, y, w, h, r, col, alpha, 0, 0.0f);
}

void uk_rrect_line(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r,
                   float thick, uint32_t col, int alpha)
{
    rrect_impl(fb, W, H, x, y, w, h, r, col, alpha, 1, thick);
}

static void gradient_impl(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                          uint32_t col, int a0, int a1, int horizontal)
{
    float s = uk_scale(H);
    int x0 = (int)lroundf(x * s), y0 = (int)lroundf(y * s);
    int x1 = (int)lroundf((x + w) * s), y1 = (int)lroundf((y + h) * s);
    int len;

    if (x1 <= x0 || y1 <= y0)
        return;
    clip_box(W, H, &x0, &y0, &x1, &y1);
    if (x1 <= x0 || y1 <= y0)
        return;
    len = horizontal ? x1 - x0 : y1 - y0;
    if (len <= 0)
        return;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        float t = (float)(py - y0 + 0.5f) / (float)len;
        for (int px = x0; px < x1; px++) {
            float u = horizontal ? (float)(px - x0 + 0.5f) / (float)len : t;
            float a = (float)a0 + ((float)a1 - (float)a0) * u;
            if (a <= 0.0f) continue;
            unsigned ai = (unsigned)(a * 256.0f / 255.0f + 0.5f);
            row[px] = blend_px(row[px], col, ai);
        }
    }
}

void uk_gradient_v(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                   uint32_t col, int alpha_top, int alpha_bottom)
{
    gradient_impl(fb, W, H, x, y, w, h, col, alpha_top, alpha_bottom, 0);
}

void uk_gradient_h(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                   uint32_t col, int alpha_left, int alpha_right)
{
    gradient_impl(fb, W, H, x, y, w, h, col, alpha_left, alpha_right, 1);
}

void uk_circle(uint32_t *fb, int W, int H, float cx, float cy, float r,
               uint32_t col, int alpha)
{
    float s = uk_scale(H);
    int x0 = (int)floorf((cx - r) * s) - 1, y0 = (int)floorf((cy - r) * s) - 1;
    int x1 = (int)ceilf((cx + r) * s) + 1, y1 = (int)ceilf((cy + r) * s) + 1;
    float pcx = cx * s, pcy = cy * s, pr = r * s;
    unsigned base = (unsigned)alpha * 256u / 255u;

    if (alpha <= 0 || r <= 0.0f)
        return;
    clip_box(W, H, &x0, &y0, &x1, &y1);
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        float dy = (float)py + 0.5f - pcy;
        for (int px = x0; px < x1; px++) {
            float dx = (float)px + 0.5f - pcx;
            float cov = pr - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            unsigned a = (unsigned)((float)base * cov + 0.5f);
            if (a > 256) a = 256;
            row[px] = blend_px(row[px], col, a);
        }
    }
}

float uk_text(uint32_t *fb, int W, int H, float x, float baseline, float px,
              const char *text, uint32_t col)
{
    ui_typeface(px >= 20 ? FONT_DISPLAY : px == 16 ? FONT_MONO : FONT_BODY);
    float s = uk_scale(H);
    int end = ui_text(fb, W, H, (int)lroundf(x * s), (int)lroundf(baseline * s),
                      uk_font(H, px), text, col);
    return (float)end / s;
}

float uk_text_w(int H, float px, const char *text)
{
    ui_typeface(px >= 20 ? FONT_DISPLAY : px == 16 ? FONT_MONO : FONT_BODY);
    return (float)ui_text_width(uk_font(H, px), text) / uk_scale(H);
}

float uk_text_fit(uint32_t *fb, int W, int H, float x, float baseline, float px,
                  const char *text, float max_w, uint32_t col)
{
    ui_typeface(px >= 20 ? FONT_DISPLAY : px == 16 ? FONT_MONO : FONT_BODY);
    char line[2048];
    float s = uk_scale(H);
    int fpx = uk_font(H, px);

    ui_fit(fpx, text, (int)floorf(max_w * s), line, sizeof(line));
    int end = ui_text(fb, W, H, (int)lroundf(x * s), (int)lroundf(baseline * s), fpx, line, col);
    return (float)end / s;
}

int uk_text_wrap(uint32_t *fb, int W, int H, float x, float baseline, float px,
                 const char *text, float max_w, int max_lines, float line_h, uint32_t col)
{
    ui_typeface(px >= 20 ? FONT_DISPLAY : px == 16 ? FONT_MONO : FONT_BODY);
    float s = uk_scale(H);
    int fpx = uk_font(H, px), max_px = (int)floorf(max_w * s);
    int drawn = 0, xpx = (int)lroundf(x * s), bpx = (int)lroundf(baseline * s), lhpx = uk_px(H, line_h);
    const char *p = text ? text : "";
    char line[1600], cand[2048], word[512];

    if (max_lines <= 0)
        return 0;
    while (*p && drawn < max_lines) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (!*p)
            break;
        if (drawn == max_lines - 1) {
            ui_fit(fpx, p, max_px, line, sizeof(line));
            ui_text(fb, W, H, xpx, bpx + drawn * lhpx, fpx, line, col);
            drawn++;
            break;
        }
        line[0] = '\0';
        int first = 1;
        while (*p && *p != '\n') {
            while (*p == ' ' || *p == '\t' || *p == '\r')
                p++;
            if (!*p || *p == '\n')
                break;
            const char *ws = p;
            while (*p && !isspace((unsigned char)*p))
                p++;
            size_t wl = (size_t)(p - ws);
            if (wl > sizeof(word) - 1)
                wl = sizeof(word) - 1;
            memcpy(word, ws, wl);
            word[wl] = '\0';
            if (first)
                snprintf(cand, sizeof(cand), "%s", word);
            else
                snprintf(cand, sizeof(cand), "%s %s", line, word);
            if (first || ui_text_width(fpx, cand) <= max_px) {
                snprintf(line, sizeof(line), "%s", cand);
                first = 0;
                if (ui_text_width(fpx, line) > max_px) {
                    /* a single very long word: cut it and move on */
                    ui_fit(fpx, line, max_px, cand, sizeof(cand));
                    snprintf(line, sizeof(line), "%s", cand);
                    while (*p && !isspace((unsigned char)*p))
                        p++;
                }
            } else {
                p = ws;             /* the word starts the next line */
                break;
            }
        }
        if (*p == '\n')
            p++;
        if (line[0]) {
            ui_text(fb, W, H, xpx, bpx + drawn * lhpx, fpx, line, col);
            drawn++;
        }
    }
    return drawn;
}

/* --- controller badges and icons ----------------------------------------- */

static void glyph_segment(uint32_t *fb, int W, int H, float ax, float ay, float bx, float by,
                          float thickness, uint32_t col, int alpha)
{
    float s = uk_scale(H);
    float x0f = (ax < bx ? ax : bx) - thickness, x1f = (ax > bx ? ax : bx) + thickness;
    float y0f = (ay < by ? ay : by) - thickness, y1f = (ay > by ? ay : by) + thickness;
    int x0 = (int)floorf(x0f * s), y0 = (int)floorf(y0f * s);
    int x1 = (int)ceilf(x1f * s), y1 = (int)ceilf(y1f * s);
    float pax = ax * s, pay = ay * s, pbx = bx * s, pby = by * s;
    float vx = pbx - pax, vy = pby - pay, len2 = vx * vx + vy * vy;
    float half = thickness * s * 0.5f;
    unsigned base = (unsigned)alpha * 256u / 255u;

    clip_box(W, H, &x0, &y0, &x1, &y1);
    if (len2 <= 0.0f)
        return;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        for (int px = x0; px < x1; px++) {
            float qx = (float)px + 0.5f - pax, qy = (float)py + 0.5f - pay;
            float t = (qx * vx + qy * vy) / len2;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            float dx = qx - t * vx, dy = qy - t * vy;
            float cov = half - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            unsigned a = (unsigned)((float)base * cov + 0.5f);
            if (a > 256) a = 256;
            row[px] = blend_px(row[px], col, a);
        }
    }
}

void uk_pad_icon(uint32_t *fb, int W, int H, float cx, float cy, float r, int button,
                 uint32_t bg, uint32_t fg)
{
    if (button == UK_BTN_L1 || button == UK_BTN_R1) {
        /* Bumper: a small pill with L1/R1 inside. */
        float s = uk_scale(H);
        float half_w = r * 1.45f, half_h = r * 0.88f;
        uk_rrect(fb, W, H, cx - half_w, cy - half_h, half_w * 2.0f, half_h * 2.0f,
                 half_h, bg, 255);
        const char *tag = button == UK_BTN_L1 ? "L1" : "R1";
        int fpx = uk_font(H, r * 0.98f);
        int tw = ui_text_width(fpx, tag);
        ui_text(fb, W, H, (int)lroundf(cx * s) - tw / 2, (int)lroundf(cy * s) + fpx / 3,
                fpx, tag, fg);
        return;
    }
    uk_circle(fb, W, H, cx, cy, r, bg, 255);
    float g = r * 0.50f, th = r * 0.24f;
    if (button == UK_BTN_CROSS) {
        float d = g * 0.72f;
        glyph_segment(fb, W, H, cx - d, cy - d, cx + d, cy + d, th, fg, 255);
        glyph_segment(fb, W, H, cx - d, cy + d, cx + d, cy - d, th, fg, 255);
    } else if (button == UK_BTN_CIRCLE) {
        float s = uk_scale(H);
        float prad = r * 0.46f;
        int x0 = uk_px(H, cx - r), y0 = uk_px(H, cy - r), x1 = uk_px(H, cx + r), y1 = uk_px(H, cy + r);
        float pr = prad * s, pr_th = th * 0.75f * s, pcx = cx * s, pcy = cy * s;
        clip_box(W, H, &x0, &y0, &x1, &y1);
        for (int py = y0; py < y1; py++) {
            uint32_t *row = fb + (size_t)py * W;
            for (int px = x0; px < x1; px++) {
                float dx = (float)px + 0.5f - pcx, dy = (float)py + 0.5f - pcy;
                float dist = sqrtf(dx * dx + dy * dy);
                float cov1 = pr + pr_th * 0.5f - dist + 0.5f;
                float cov2 = dist - (pr - pr_th * 0.5f) + 0.5f;
                if (cov1 <= 0.0f || cov2 <= 0.0f) continue;
                if (cov1 > 1.0f) cov1 = 1.0f;
                if (cov2 > 1.0f) cov2 = 1.0f;
                unsigned a = (unsigned)(255.0f * cov1 * cov2 + 0.5f);
                row[px] = blend_px(row[px], fg, a * 256u / 255u);
            }
        }
    } else if (button == UK_BTN_SQUARE) {
        float s = uk_scale(H);
        float half = r * 0.40f, pr = r * 0.10f * s, pth = th * s;
        int x0 = uk_px(H, cx - r), y0 = uk_px(H, cy - r), x1 = uk_px(H, cx + r), y1 = uk_px(H, cy + r);
        float pcx = cx * s, pcy = cy * s, hh = half * s;
        clip_box(W, H, &x0, &y0, &x1, &y1);
        for (int py = y0; py < y1; py++) {
            uint32_t *row = fb + (size_t)py * W;
            for (int px = x0; px < x1; px++) {
                float dx = fabsf((float)px + 0.5f - pcx) - (hh - pr);
                float dy = fabsf((float)py + 0.5f - pcy) - (hh - pr);
                float ax = dx > 0 ? dx : 0, ay = dy > 0 ? dy : 0;
                float m = dx > dy ? dx : dy;
                float sd = sqrtf(ax * ax + ay * ay) + (m < 0 ? m : 0) - pr;
                float outer = 0.5f - sd, inner = 0.5f + sd + pth;
                if (outer <= 0.0f || inner <= 0.0f) continue;
                if (outer > 1.0f) outer = 1.0f;
                if (inner > 1.0f) inner = 1.0f;
                unsigned a = (unsigned)(255.0f * outer * inner + 0.5f);
                row[px] = blend_px(row[px], fg, a * 256u / 255u);
            }
        }
    } else if (button == UK_BTN_TRIANGLE) {
        float top = cy - g * 0.95f, bot = cy + g * 0.80f;
        glyph_segment(fb, W, H, cx, top, cx - g * 1.05f, bot, th, fg, 255);
        glyph_segment(fb, W, H, cx, top, cx + g * 1.05f, bot, th, fg, 255);
        glyph_segment(fb, W, H, cx - g * 1.05f, bot, cx + g * 1.05f, bot, th, fg, 255);
    } else {
        /* OPTIONS: three small dots */
        uk_circle(fb, W, H, cx - g * 0.85f, cy, r * 0.15f, fg, 255);
        uk_circle(fb, W, H, cx, cy, r * 0.15f, fg, 255);
        uk_circle(fb, W, H, cx + g * 0.85f, cy, r * 0.15f, fg, 255);
    }
}

void uk_play_icon(uint32_t *fb, int W, int H, float cx, float cy, float r,
                  uint32_t col, int alpha)
{
    float s = uk_scale(H);
    int x0 = (int)floorf((cx - r * 0.75f) * s) - 1, x1 = (int)ceilf((cx + r * 0.95f) * s) + 1;
    int y0 = (int)floorf((cy - r) * s) - 1, y1 = (int)ceilf((cy + r) * s) + 1;
    float pcx = cx * s, pcy = cy * s, pr = r * s;
    unsigned base = (unsigned)alpha * 256u / 255u;

    clip_box(W, H, &x0, &y0, &x1, &y1);
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + (size_t)py * W;
        for (int px = x0; px < x1; px++) {
            float dx = (float)px + 0.5f - (pcx - pr * 0.05f);
            float dy = fabsf((float)py + 0.5f - pcy);
            float left = -pr * 0.55f, right = pr * 0.80f;
            if (dx < left - 0.5f || dx > right + 0.5f) continue;
            float u = (dx - left) / (right - left);
            if (u < 0.0f) u = 0.0f;
            if (u > 1.0f) u = 1.0f;
            float half = pr * (1.0f - u);
            float cov = half - dy + 0.5f;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            /* soften the pointed tip */
            if (dx > left) {
                float side = (pr - dy) - (pr * (dx - left) / (right - left));
                cov = side + 0.5f;
                if (cov <= 0.0f) continue;
                if (cov > 1.0f) cov = 1.0f;
            }
            unsigned a = (unsigned)((float)base * cov + 0.5f);
            if (a > 256) a = 256;
            row[px] = blend_px(row[px], col, a);
        }
    }
}

void uk_hint(uint32_t *fb, int W, int H, float *x, int button, const char *label)
{
    const float cy = 686.0f, r = 8.5f;
    float hw = (button == UK_BTN_L1 || button == UK_BTN_R1) ? r * 1.45f : r;
    uk_pad_icon(fb, W, H, *x + hw, cy, r, button, UK_PAPER, UK_INK);
    float after = uk_text(fb, W, H, *x + hw * 2.0f + 8.0f, 692.0f, UK_T_META, label, UK_QUIET);
    *x = after + 24.0f;
}
