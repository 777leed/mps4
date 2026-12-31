#include <stdio.h>
#include <string.h>

#include "menu.h"
#include "osd.h"
#include "plat.h"
#include "ui.h"

#define COL_TEXT    0xFFFAF6EFu         /* Paper */
#define COL_INK     0xFF101012u         /* Ink */
#define COL_BOX     0xFF212124u         /* Raised */
#define COL_EDGE    0xFF35353Au         /* quiet edge on solid ink */
#define COL_SOFT    0xFFCBC8C4u         /* Secondary */
#define COL_APRICOT 0xFFF2AB79u         /* Apricot */
#define MAX_ROWS    10                  /* lines of a list that fit on the screen */

/* Sizes are written for a 720-line picture and follow the real one. */
typedef struct {
    uint32_t *fb;
    int W, H, R, font, title_font;      /* R: the height sizes are measured from */
    int box_w, row_h, pad, title_h, x, y, h;
} Box;

static int scaled(int v, int R) { int s = v * R / 720; return s < 1 ? 1 : s; }

/* Paints the standing picture and an empty dialog with its title. `width`
 * is the dialog's, written for a 720-line picture; `wider`, if larger than
 * that in pixels, is used instead. */
static Box open_box(const Still *still, const char *title, int rows, int width, int wider)
{
    Box b;

    b.fb = plat_backbuffer();
    b.W = plat_width();
    b.H = plat_height();
    b.R = ui_ref(b.W, b.H);
    b.font = scaled(24, b.R);
    b.title_font = b.font;
    b.box_w = scaled(width, b.R);
    if (wider > b.box_w)
        b.box_w = wider;
    b.row_h = scaled(50, b.R);
    b.pad = scaled(28, b.R);
    b.title_h = scaled(64, b.R);
    b.h = b.title_h + rows * b.row_h + b.pad;
    b.x = (b.W - b.box_w) / 2;
    b.y = (b.H - b.h) / 2;

    ui_stretch(b.fb, b.W, b.H, still->px, still->w, still->h);
    int radius=scaled(14,b.R);
    ui_round_box(b.fb,b.W,b.H,b.x,b.y,b.box_w,b.h,radius,COL_EDGE);
    ui_round_box(b.fb,b.W,b.H,b.x+1,b.y+1,b.box_w-2,b.h-2,radius-1,COL_BOX);
    ui_text(b.fb, b.W, b.H, (b.W - ui_text_width(b.title_font, title)) / 2, b.y + scaled(44, b.R),
            b.title_font, title, COL_TEXT);
    osd_fill(b.fb, b.W, b.H, b.x + b.pad, b.y + b.title_h - scaled(8, b.R), b.box_w - 2 * b.pad, 1, COL_EDGE);
    return b;
}

static int row_y(const Box *b, int row) { return b->y + b->title_h + row * b->row_h; }
static int row_base(const Box *b, int row) { return row_y(b, row) + b->row_h * 35 / 50; }

/* The row of the list the point is on, or -1. */
static int row_at(const Box *b, int rows, int x, int y)
{
    if (x < b->x + b->pad || x >= b->x + b->box_w - b->pad || y < row_y(b, 0))
        return -1;
    int row = (y - row_y(b, 0)) / b->row_h;
    return row < rows ? row : -1;
}

static int inside(const Box *b, int x, int y)
{
    return x >= b->x && x < b->x + b->box_w && y >= b->y && y < b->y + b->h;
}

int menu_pick(const Still *still, const char *title, const char *const *items, int count, int selected)
{
    unsigned prev = plat_pad();
    int mx = 0, my = 0;
    plat_mouse(&mx, &my);                               /* what the mouse did before the list was there */
    uint64_t repeat_at = 0;
    int rows = count < MAX_ROWS ? count : MAX_ROWS;     /* a longer list scrolls */
    int top = 0;

    if (selected < 0 || selected >= count)
        selected = 0;
    for (;;) {
        Box b = open_box(still, title, rows, 620, 0);
        char shown[300];

        if (selected < top)
            top = selected;
        if (selected >= top + rows)
            top = selected - rows + 1;
        if (top > count - rows)
            top = count - rows;

        for (int r = 0; r < rows; r++) {
            int i = top + r, on = i == selected;
            if (on)
                ui_round_box(b.fb, b.W, b.H, b.x + b.pad, row_y(&b, r) + 2, b.box_w - 2 * b.pad, b.row_h - 4, scaled(8,b.R), COL_TEXT);
            ui_fit(b.font, items[i], b.box_w - 2 * b.pad - 2 * scaled(18, b.R), shown, sizeof(shown));
            ui_text(b.fb, b.W, b.H, b.x + b.pad + scaled(18, b.R), row_base(&b, r), b.font, shown,
                    on ? COL_INK : COL_TEXT);
        }
        if (count > rows) {                             /* where the window is in the list */
            int track_h = rows * b.row_h - 4, bar_w = scaled(4, b.R);
            int bar_h = track_h * rows / count, bar_y = (track_h - bar_h) * top / (count - rows);
            int bar_x = b.x + b.box_w - b.pad / 2 - bar_w / 2;
            osd_fill(b.fb, b.W, b.H, bar_x, row_y(&b, 0) + 2, bar_w, track_h, COL_EDGE);
            osd_fill(b.fb, b.W, b.H, bar_x, row_y(&b, 0) + 2 + bar_y, bar_w, bar_h, COL_APRICOT);
        }
        plat_flip();

        unsigned pad = plat_pad();
        unsigned pressed = pad & ~prev;
        uint64_t now = plat_time_us();
        const unsigned repeating = PAD_UP | PAD_DOWN;

        if (pressed & repeating) {
            repeat_at = now + 400000;
        } else if ((pad & repeating) && now >= repeat_at) {
            pressed |= pad & repeating;
            repeat_at = now + 120000;
        }
        prev = pad;

        if (pressed & PAD_UP)     selected = selected > 0 ? selected - 1 : count - 1;
        if (pressed & PAD_DOWN)   selected = selected + 1 < count ? selected + 1 : 0;
        if ((pressed & PAD_CIRCLE) || plat_leave()) return -1;
        if (pressed & PAD_CROSS)  return selected;

        /* The mouse: the line under the pointer is the chosen one once the
         * pointer moves, a click takes it, the wheel moves a long list. A
         * right click, or a click beside the dialog, goes back. */
        unsigned mouse = plat_mouse(&mx, &my);
        if (mouse & (MOUSE_WHEEL_UP | MOUSE_WHEEL_DOWN)) {
            top += (mouse & MOUSE_WHEEL_UP) ? -1 : 1;
            if (top > count - rows) top = count - rows;
            if (top < 0) top = 0;
            if (selected < top) selected = top;
            if (selected >= top + rows) selected = top + rows - 1;
        }
        int row = row_at(&b, rows, mx, my);
        if (row >= 0 && mouse)
            selected = top + row;
        if (mouse & MOUSE_RIGHT)
            return -1;
        if (mouse & MOUSE_CLICKED) {
            if (row >= 0)
                return selected;
            if (!inside(&b, mx, my))
                return -1;
        }
    }
}

void menu_table(const Still *still, const char *title, const char *const *left,
                const char *const *right, int count)
{
    unsigned prev = plat_pad();
    int mx = 0, my = 0;
    plat_mouse(&mx, &my);

    for (;;) {
        /* The dialog grows with its longest line, up to the window; what
         * does not fit even then loses its end. */
        int R = ui_ref(plat_width(), plat_height()), font = scaled(24, R);
        int edge = scaled(28, R) + scaled(18, R), column = scaled(760, R) * 45 / 100, longest = 0;
        for (int i = 0; i < count; i++) {
            int w = ui_text_width(font, right[i]);
            if (w > longest)
                longest = w;
        }
        int most = plat_width() - 2 * scaled(20, R), wider = column + longest + edge;
        Box b = open_box(still, title, count, 760, wider < most ? wider : most);
        int room = b.box_w - column - edge;

        for (int i = 0; i < count; i++) {
            char cut[512];
            const char *text = right[i];
            if (ui_text_width(b.font, text) > room) {
                snprintf(cut, sizeof(cut) - 3, "%s", text);
                size_t n = strlen(cut);
                do {                                    /* letter by letter, never half a letter */
                    while (n > 0 && ((unsigned char)cut[n - 1] & 0xC0) == 0x80)
                        n--;
                    if (n > 0)
                        n--;
                    strcpy(cut + n, "...");
                } while (n > 0 && ui_text_width(b.font, cut) > room);
                text = cut;
            }
            ui_text(b.fb, b.W, b.H, b.x + b.pad + scaled(18, b.R), row_base(&b, i), b.font, left[i], COL_TEXT);
            ui_text(b.fb, b.W, b.H, b.x + column, row_base(&b, i), b.font, text, COL_SOFT);
        }
        plat_flip();

        unsigned pad = plat_pad();
        unsigned pressed = pad & ~prev;
        prev = pad;
        if ((pressed & (PAD_CROSS | PAD_CIRCLE)) || plat_leave())
            return;
        if (plat_mouse(&mx, &my) & (MOUSE_CLICKED | MOUSE_RIGHT))
            return;
    }
}
