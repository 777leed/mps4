/* The file browser: a simple folder view rooted at /data/video. Videos are
 * copied to the console by FTP or a file manager; the player only reads local
 * files. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "art.h"
#include "backdrop.h"
#include "browser.h"
#include "osd.h"
#include "plat.h"
#include "ui.h"

#define MAX_DEPTH   64
#define PATH_LEN    1200

#define COL_TEXT    0xFFFFF4E8u
#define COL_MUTED   0xFFBFAE9Fu
#define COL_ACCENT  0xFFF2A7B5u
#define COL_ERROR   0xFFFF9C9Cu

typedef struct {
    char name[256];
    int  is_dir;
} Item;

static struct {
    char  root[PATH_LEN];               /* /data/video (or CINNAMONROLL_LOCAL on a PC) */
    char  cur[PATH_LEN];                /* the folder shown now */
    Item *items;
    int   n_items;
    int   sel, top;
    int   sel_stack[MAX_DEPTH], depth;
    char  message[300];
    int   loaded;
} B;

static const char *local_root(void)
{
    const char *env = getenv("CINNAMONROLL_LOCAL");
    if (env && *env)
        return env;
    return "/data/video";
}

static int is_video(const char *name)
{
    static const char *exts[] = { ".mkv", ".mp4", ".avi", ".m4v", ".mov", ".ts", ".m2ts", ".webm",
                                  ".mpg", ".mpeg", ".vob", ".wmv", ".flv", ".ogm", ".divx" };
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (strcasecmp(dot, exts[i]) == 0)
            return 1;
    return 0;
}

static int by_name(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;               /* folders first */
    return strcasecmp(x->name, y->name);
}

static void load(void)
{
    DIR *d;

    free(B.items);
    B.items = NULL;
    B.n_items = 0;
    B.message[0] = '\0';
    B.loaded = 1;

    d = opendir(B.cur);
    if (!d) {
        snprintf(B.message, sizeof(B.message), "Cannot open %s: %s", B.cur, strerror(errno));
        osd_log("%s", B.message);
        return;
    }

    int cap = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL; ) {
        char full[PATH_LEN + 300];
        struct stat st;

        if (e->d_name[0] == '.')
            continue;
        snprintf(full, sizeof(full), "%s/%s", B.cur, e->d_name);
        if (stat(full, &st) != 0)
            continue;
        int is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !is_video(e->d_name))
            continue;
        if (B.n_items == cap) {
            cap = cap ? cap * 2 : 128;
            Item *grown = realloc(B.items, (size_t)cap * sizeof(Item));
            if (!grown)
                break;
            B.items = grown;
        }
        snprintf(B.items[B.n_items].name, sizeof(B.items[0].name), "%s", e->d_name);
        B.items[B.n_items].is_dir = is_dir;
        B.n_items++;
    }
    closedir(d);

    if (B.n_items > 1)
        qsort(B.items, (size_t)B.n_items, sizeof(Item), by_name);
}

/* --- drawing ------------------------------------------------------------- */

#define MX          64                  /* left and right margin (1280x720 menu) */
#define ROW_Y       206
#define ROW_PITCH   36
#define ROW_ROWS    11
#define ROW_KEEP    176                 /* darken the list panel */

/* The current location as "Library / Show / Season 1". A path longer than
 * the room loses its beginning; the end says where we are. */
static void place_text(char *out, size_t out_size)
{
    const char *rel = B.cur;
    size_t root_len = strlen(B.root);

    if (strncmp(B.cur, B.root, root_len) == 0)
        rel = B.cur + root_len;
    while (*rel == '/')
        rel++;
    if (!*rel) {
        snprintf(out, out_size, "Library");
        return;
    }
    snprintf(out, out_size, "Library / %s", rel);
}

static void draw_error_or_empty(uint32_t *fb, int W, int H, int y)
{
    if (B.message[0]) {
        char line[PATH_LEN];
        ui_fit(UI_FONT_TEXT, B.message, W - 2 * MX, line, sizeof(line));
        ui_text(fb, W, H, MX, y, UI_FONT_TEXT, line, COL_ERROR);
    } else if (B.n_items == 0) {
        ui_text(fb, W, H, MX, y, UI_FONT_TEXT, "This folder is empty.", COL_TEXT);
        ui_text(fb, W, H, MX, y + 38, UI_FONT_TEXT,
                "Copy MKV or MP4 files and folders into /data/video.", COL_MUTED);
        ui_text(fb, W, H, MX, y + 76, UI_FONT_TEXT,
                "Then press Square to refresh this list.", COL_MUTED);
    }
}

static void draw(void)
{
    uint32_t *fb = plat_backbuffer();
    int W = plat_width(), H = plat_height();
    char text[PATH_LEN + 128], line[PATH_LEN + 128];

    backdrop_draw(fb, W, H);

    /* Header: brand mark and name on the left, version and location. */
    ui_image(fb, W, H, 104, 77, UI_IMG_LOGO);
    int x = ui_text(fb, W, H, 166, 92, UI_FONT_TITLE, "cinnamonroll", COL_TEXT);
    ui_text(fb, W, H, x + 12, 92, UI_FONT_TEXT, "v" APP_VERSION, COL_MUTED);
    osd_fill(fb, W, H, MX, 132, W - 2 * MX, 1, 0x33FFF4E8u);

    place_text(text, sizeof(text));
    if (ui_text_width(UI_FONT_TEXT, text) > W - 2 * MX) {
        const char *p = text;
        do {
            p++;
            while ((*p & 0xC0) == 0x80)
                p++;
            snprintf(line, sizeof(line), "\xE2\x80\xA6%s", p);
        } while (*p && ui_text_width(UI_FONT_TEXT, line) > W - 2 * MX);
    } else {
        snprintf(line, sizeof(line), "%s", text);
    }
    ui_text(fb, W, H, MX, 178, UI_FONT_TEXT, line, COL_ACCENT);

    /* Keep the selection inside the visible part of the list. */
    if (B.sel < B.top)
        B.top = B.sel;
    if (B.sel >= B.top + ROW_ROWS)
        B.top = B.sel - ROW_ROWS + 1;
    if (B.top < 0)
        B.top = 0;

    if (B.n_items == 0) {
        draw_error_or_empty(fb, W, H, ROW_Y + 26);
    } else {
        ui_dim(fb, W, H, MX, ROW_Y, W - 2 * MX, ROW_ROWS * ROW_PITCH, ROW_KEEP);
        for (int i = B.top; i < B.n_items && i < B.top + ROW_ROWS; i++) {
            int y = ROW_Y + (i - B.top) * ROW_PITCH;

            if (B.items[i].is_dir) {
                snprintf(text, sizeof(text), "%s", B.items[i].name);
                x = ui_text(fb, W, H, MX + 20, y + 26, UI_FONT_TEXT, text, COL_TEXT);
                ui_text(fb, W, H, x + 12, y + 25, UI_FONT_TEXT, "folder", COL_MUTED);
            } else {
                snprintf(text, sizeof(text), "%s", B.items[i].name);
                ui_fit(UI_FONT_TEXT, text, W - 2 * MX - 40, line, sizeof(line));
                ui_text(fb, W, H, MX + 20, y + 26, UI_FONT_TEXT, line, COL_TEXT);
            }
            if (i == B.sel)
                ui_frame(fb, W, H, MX, y, W - 2 * MX, ROW_PITCH, 2, COL_ACCENT);
        }
    }

    /* Footer hints and list position. */
    x = ui_hint(fb, W, H, MX - 1, UI_IMG_CROSS, "Open");
    x = ui_hint(fb, W, H, x, UI_IMG_CIRCLE, "Back");
    (void)ui_hint(fb, W, H, x, UI_IMG_SQUARE, "Refresh");
    if (B.n_items > 0) {
        snprintf(text, sizeof(text), "%d / %d", B.sel + 1, B.n_items);
        ui_text(fb, W, H, W - MX - ui_text_width(UI_FONT_TEXT, text), 644, UI_FONT_TEXT, text, COL_MUTED);
    }

    plat_flip();
}

/* --- moving around ------------------------------------------------------- */

static void enter(const char *location)
{
    if (B.depth < MAX_DEPTH)
        B.sel_stack[B.depth++] = B.sel;
    snprintf(B.cur, sizeof(B.cur), "%s", location);
    B.sel = B.top = 0;
    load();
}

static void go_up(void)
{
    char *slash;

    if (strcmp(B.cur, B.root) == 0)
        return;
    slash = strrchr(B.cur, '/');
    if (!slash || (size_t)(slash - B.cur) < strlen(B.root))
        snprintf(B.cur, sizeof(B.cur), "%s", B.root);
    else
        *slash = '\0';
    load();
    B.sel = B.depth > 0 ? B.sel_stack[--B.depth] : 0;
    if (B.sel >= B.n_items)
        B.sel = B.n_items > 0 ? B.n_items - 1 : 0;
    B.top = 0;
}

int browser_pick(char *out, size_t out_size)
{
    unsigned prev = plat_pad();                     /* ignore buttons still held */
    uint64_t repeat_at = 0;

    plat_video_size(1280, 720);                     /* the menu's size; a film may have left 1080p behind */
    if (!B.loaded) {
        snprintf(B.root, sizeof(B.root), "%s", local_root());
        size_t n = strlen(B.root);
        while (n > 1 && B.root[n - 1] == '/')
            B.root[--n] = '\0';
        snprintf(B.cur, sizeof(B.cur), "%s", B.root);
        B.sel = B.top = 0;
        load();
    }

    for (;;) {
        draw();

        unsigned pad = plat_pad();
        unsigned pressed = pad & ~prev;
        uint64_t now = plat_time_us();
        const unsigned moves = PAD_UP | PAD_DOWN | PAD_L1 | PAD_R1 | PAD_LEFT | PAD_RIGHT;

        /* Holding a direction repeats it. */
        if (pressed & moves) {
            repeat_at = now + 350000;
        } else if ((pad & moves) && now >= repeat_at) {
            pressed |= pad & moves;
            repeat_at = now + 50000;
        }
        prev = pad;

        int n = B.n_items;
        if (pressed & PAD_UP)                 B.sel--;
        if (pressed & PAD_DOWN)               B.sel++;
        if (pressed & (PAD_L1 | PAD_LEFT))    B.sel -= ROW_ROWS;
        if (pressed & (PAD_R1 | PAD_RIGHT))   B.sel += ROW_ROWS;
        if (B.sel >= n) B.sel = n - 1;
        if (B.sel < 0)  B.sel = 0;

        if (pressed & PAD_SQUARE) {
            load();
        } else if (pressed & PAD_CIRCLE) {
            go_up();
        } else if ((pressed & PAD_CROSS) && n > 0) {
            char target[PATH_LEN + 300];
            snprintf(target, sizeof(target), "%s/%s", B.cur, B.items[B.sel].name);
            if (B.items[B.sel].is_dir) {
                enter(target);
            } else {
                snprintf(out, out_size, "%s", target);
                return 1;
            }
        }
    }
}
