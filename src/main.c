/* Shelf - handover prototype, round 2.
 *
 * Scans the current directory and its subdirectories for .nex files, shows their long names
 * (as the Browser does), moves the selection with the cursor keys and, on ENTER, hands over with
 * M_EXECCMD (".run FILE"). See docs/RESEARCH.md.
 *
 * Keys: the Next's sixteen "extended" keys (cursors, TRUE VIDEO, INV VIDEO, GRAPH, EDIT...)
 * are read straight from NextReg 0xB0/0xB1, with NR 0x68 bit 4 set so that they no longer
 * also press the classic Spectrum key combinations (CAPS SHIFT+5 and so on). Letters are then
 * free for typing a filter. The NR 0x68 setting is put back before launching anything.
 */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <input.h>
#include <intrinsic.h>
#include <stdio.h>
#include <string.h>
#include "video.h"

#define MAX_ENTRIES 64
#define MAX_DIRS 24
#define MAX_DEPTH 4
#define SHORT_PATH_MAX 48 /* a directory's path made of 8.3 names, "A/B~1/C" */
#define LFN_SHOW 30       /* columns of the long name the 32-column screen has room for */

/* ---- extended keys (NextReg 0xB0/0xB1, active high) ---- */
#define NR_EXT_KEYS_0 0xb0
#define NR_EXT_KEYS_1 0xb1
#define NR_ULA_CONTROL 0x68
#define NR68_CANCEL_EXTENDED 0x10

#define K_UP 0x0008u       /* B0 bit 3 */
#define K_DOWN 0x0004u     /* B0 bit 2 */
#define K_LEFT 0x0002u     /* B0 bit 1 */
#define K_RIGHT 0x0001u    /* B0 bit 0 */
#define K_DELETE 0x8000u   /* B1 bit 7 */
#define K_EDIT 0x4000u     /* B1 bit 6 */
#define K_BREAK 0x2000u    /* B1 bit 5 */
#define K_INV_VIDEO 0x1000u /* B1 bit 4 */
#define K_TRUE_VIDEO 0x0800u /* B1 bit 3 */
#define K_GRAPH 0x0400u    /* B1 bit 2 */
#define K_CAPS_LOCK 0x0200u /* B1 bit 1 */
#define K_EXTEND 0x0100u   /* B1 bit 0 */

static uint16_t ext_keys(void)
{
    return ((uint16_t)ZXN_READ_REG(NR_EXT_KEYS_1) << 8) | ZXN_READ_REG(NR_EXT_KEYS_0);
}

static void keys_take_over(void)
{
    ZXN_WRITE_REG(NR_ULA_CONTROL, ZXN_READ_REG(NR_ULA_CONTROL) | NR68_CANCEL_EXTENDED);
}

static void keys_give_back(void)
{
    ZXN_WRITE_REG(NR_ULA_CONTROL, ZXN_READ_REG(NR_ULA_CONTROL) & ~NR68_CANCEL_EXTENDED);
}

/* ---- the library ---- */
struct entry {
    char title[LFN_SHOW + 1];       /* long name, for display (".nex" removed) */
    char file[13];                  /* 8.3 name, what is launched */
    uint8_t dir;                    /* index into dirs[] */
};

/* Everything the scan finds. Two copies exist: `cur` is what is on screen (loaded from the cache
 * at start-up), `nxt` is the rescan being built a directory at a time. It is zeroed before a scan,
 * so the whole struct can be compared and written to the cache file as one block. */
struct lib {
    uint8_t count;
    uint8_t dir_count;
    uint8_t dir_depth[MAX_DIRS];
    char dirs[MAX_DIRS][SHORT_PATH_MAX]; /* short path of each directory; [0] is "." */
    struct entry entries[MAX_ENTRIES];
};
static struct lib cur, nxt;
static uint8_t scan_pos, scanning;

/* One F_READDIR entry in "LFN and short" mode: attr, long name, short name, then time, date, size. */
static uint8_t ebuf[1 + 261 + 13 + 8 + 4];
#define OPENDIR_LFN_AND_SHORT 0x18

static uint8_t ends_with_nex(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == 'n' && (s[n - 2] | 0x20) == 'e' &&
           (s[n - 1] | 0x20) == 'x';
}

static void add_dir(struct lib *l, const char *parent, const char *name, uint8_t depth)
{
    char *p;
    if (l->dir_count >= MAX_DIRS || depth > MAX_DEPTH)
        return;
    p = l->dirs[l->dir_count];
    if (parent[0] == '.' && !parent[1])
        p[0] = 0;
    else {
        if (strlen(parent) + 1 + strlen(name) >= SHORT_PATH_MAX)
            return;
        strcpy(p, parent);
        strcat(p, "/");
    }
    if (strlen(p) + strlen(name) >= SHORT_PATH_MAX)
        return;
    strcat(p, name);
    l->dir_depth[l->dir_count++] = depth;
}

static void scan_dir(struct lib *l, uint8_t d)
{
    uint8_t h = esx_f_opendir_ex(l->dirs[d], OPENDIR_LFN_AND_SHORT);
    if (h == 0xff)
        return;
    while (esx_f_readdir(h, ebuf) > 0) {
        const char *lfn = (const char *)ebuf + 1;
        const char *sfn = lfn + strlen(lfn) + 1;
        if (lfn[0] == '.') /* . and .. (and hidden dotfiles) */
            continue;
        if (ebuf[0] & ESX_DIR_A_DIR) {
            add_dir(l, l->dirs[d], sfn, l->dir_depth[d] + 1);
        } else if (l->count < MAX_ENTRIES && ends_with_nex(lfn) && strcasecmp(sfn, "shelf.nex")) {
            struct entry *e = &l->entries[l->count++];
            size_t n = strlen(lfn) - 4;
            if (n > LFN_SHOW)
                n = LFN_SHOW;
            memcpy(e->title, lfn, n);
            strcpy(e->file, sfn);
            e->dir = d;
        }
    }
    esx_f_closedir(h);
}

/* A rescan is done one directory per call, so the keys stay live while it runs. */
static void scan_begin(void)
{
    memset(&nxt, 0, sizeof nxt);
    strcpy(nxt.dirs[0], ".");
    nxt.dir_count = 1;
    scan_pos = 0;
    scanning = 1;
}

static void scan_step(void)
{
    scan_dir(&nxt, scan_pos); /* dir_count grows as subdirectories are found */
    if (++scan_pos >= nxt.dir_count)
        scanning = 0;
}

/* ---- the cache file ----
 * shelf.idx sits in the folder Shelf was started from. A reset can land at any time and FAT has no
 * journal, so it is only ever a cache: bad or missing means rescan. Only written when it changed. */
#define IDX_NAME "shelf.idx"
struct idx_file {
    char magic[4]; /* "SHLF" */
    uint16_t size; /* sizeof(struct lib), so a rebuilt Shelf with a new layout ignores an old file */
    struct lib lib;
};
static struct idx_file idxf;
static char home[64]; /* the folder Shelf started in; a failed launch may leave us elsewhere */

static void go_home(void)
{
    esx_f_chdir(home);
}

static uint8_t idx_load(void)
{
    uint8_t h = esx_f_open(IDX_NAME, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    uint16_t n;
    if (h == 0xff)
        return 0;
    n = esx_f_read(h, &idxf, sizeof idxf);
    esx_f_close(h);
    if (n != sizeof idxf || memcmp(idxf.magic, "SHLF", 4) || idxf.size != sizeof(struct lib))
        return 0;
    memcpy(&cur, &idxf.lib, sizeof cur);
    return 1;
}

static void idx_save(void)
{
    uint8_t h;
    go_home();
    h = esx_f_open(IDX_NAME, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    memcpy(idxf.magic, "SHLF", 4);
    idxf.size = sizeof(struct lib);
    memcpy(&idxf.lib, &cur, sizeof cur);
    esx_f_write(h, &idxf, sizeof idxf);
    esx_f_close(h);
}

/* Before handing over: is the file still where the cache says? */
static uint8_t still_there(const struct entry *e)
{
    static char path[SHORT_PATH_MAX + 1 + 13];
    struct esx_stat st;
    path[0] = 0;
    if (e->dir) {
        strcpy(path, cur.dirs[e->dir]);
        strcat(path, "/");
    }
    strcat(path, e->file);
    return !esx_f_stat(path, &st);
}

/* ---- screen ----
 * A grid of tiles, GRID_COLS across and GRID_ROWS visible, between a header and a footer bar.
 * Panels are Layer 2 rectangles, text is tilemap characters (80 columns, so 4 pixels each in the
 * 320-pixel space). Thumbnails will be sprites later; for now each tile has a tint made from its name. */
#define GRID_COLS 4
#define GRID_ROWS 3
#define CELL_W 80
#define CELL_H 64
#define GRID_Y 16 /* below the header (two text rows) */
#define TILE_CHARS 17 /* text columns inside a tile */

static uint8_t top_row; /* first visible grid row */

static void tile_pos(uint8_t i, uint16_t *x, uint8_t *y)
{
    uint8_t slot = i - top_row * GRID_COLS;
    *x = (slot % GRID_COLS) * CELL_W;
    *y = GRID_Y + (slot / GRID_COLS) * CELL_H;
}

static uint8_t tile_visible(uint8_t i)
{
    uint8_t r = i / GRID_COLS;
    return r >= top_row && r < top_row + GRID_ROWS;
}

static void draw_tile(uint8_t i, uint8_t selected)
{
    const struct entry *e = &cur.entries[i];
    uint16_t x;
    uint8_t y, h = 0, n, c, col, row, brk;
    const char *p;
    tile_pos(i, &x, &y);
    for (p = e->title; *p; p++)
        h += (uint8_t)*p;
    l2_rect(x + 2, y + 2, CELL_W - 4, CELL_H - 4, selected ? C_PANEL_SEL : C_PANEL);
    l2_rect(x + 4, y + 4, CELL_W - 8, 34, C_ART0 + (h & 7));
    col = x / 4 + 1; /* text columns are 4 pixels wide; one column of padding inside the panel */
    row = y / 8 + 5;
    tm_clear_rect(col, row, TILE_CHARS, 2);
    /* two lines, the break at the last space that fits */
    n = strlen(e->title);
    brk = n;
    if (n > TILE_CHARS) {
        brk = TILE_CHARS;
        for (c = TILE_CHARS; c > 0; c--)
            if (e->title[c] == ' ') {
                brk = c;
                break;
            }
    }
    tm_text(col, row, e->title, selected ? T_HILITE : T_WHITE, brk);
    p = e->title + brk;
    while (*p == ' ')
        p++;
    tm_text(col, row + 1, p, selected ? T_HILITE : T_DIM, TILE_CHARS);
}

static void draw_bars(uint8_t sel)
{
    char num[8];
    uint8_t i;
    l2_rect(0, 0, SCR_W, GRID_Y, C_BAR);
    l2_rect(0, GRID_Y + GRID_ROWS * CELL_H, SCR_W, SCR_H - (GRID_Y + GRID_ROWS * CELL_H), C_BAR);
    tm_clear_rect(0, 0, TM_COLS, 2);
    tm_clear_rect(0, 26, TM_COLS, 2);
    tm_text(2, 0, "SHELF", T_HILITE, 5);
    /* item count, then the scan state */
    i = cur.count;
    num[0] = i >= 100 ? '0' + i / 100 : ' ';
    num[1] = i >= 10 ? '0' + (i / 10) % 10 : ' ';
    num[2] = '0' + i % 10;
    strcpy(num + 3, i == 1 ? " item" : " items");
    tm_text(2, 1, num, T_BAR, 9);
    if (scanning)
        tm_text(14, 1, "scanning...", T_BAR, 11);
    if (cur.count) {
        const struct entry *e = &cur.entries[sel];
        tm_text(2, 26, e->title, T_WHITE, 76);
        tm_text(2, 27, cur.dirs[e->dir][0] ? cur.dirs[e->dir] : ".", T_BAR, 60);
    } else
        tm_text(2, 26, scanning ? "Looking..." : "No .nex files found", T_WHITE, 40);
}

static void draw(uint8_t sel)
{
    uint8_t i, first = top_row * GRID_COLS;
    l2_rect(0, GRID_Y, SCR_W, GRID_ROWS * CELL_H, C_BG);
    tm_clear_rect(0, 2, TM_COLS, 24);
    for (i = first; i < cur.count && i < first + GRID_COLS * GRID_ROWS; i++)
        draw_tile(i, i == sel);
    draw_bars(sel);
}

static void move_sel(uint8_t *sel, uint8_t to)
{
    uint8_t row = to / GRID_COLS;
    uint8_t old = *sel;
    *sel = to;
    if (row < top_row || row >= top_row + GRID_ROWS) {
        top_row = row < top_row ? row : row - GRID_ROWS + 1;
        draw(to);
        return;
    }
    draw_tile(old, 0);
    draw_tile(to, 1);
    draw_bars(to);
}

/* The rescan has finished: swap it in if it differs from the cache, keeping the same item selected. */
static uint8_t finish_scan(uint8_t sel)
{
    if (memcmp(&cur, &nxt, sizeof cur)) {
        static char title[LFN_SHOW + 1];
        static char file[13];
        static char dir[SHORT_PATH_MAX];
        uint8_t i, had = sel < cur.count;
        if (had) {
            strcpy(title, cur.entries[sel].title);
            strcpy(file, cur.entries[sel].file);
            strcpy(dir, cur.dirs[cur.entries[sel].dir]);
        }
        memcpy(&cur, &nxt, sizeof cur);
        sel = 0;
        for (i = 0; had && i < cur.count; i++)
            if (!strcmp(cur.entries[i].file, file) && !strcmp(cur.dirs[cur.entries[i].dir], dir)) {
                sel = i;
                break;
            }
        idx_save();
    }
    return sel;
}

static void launch(uint8_t sel)
{
    static char cmd[13 + 4 + 1];
    struct entry *e = &cur.entries[sel];
    /* The cache can be out of date: make sure it is really there. If not, rescan instead. */
    if (!still_there(e)) {
        scan_begin();
        return;
    }
    /* A real launcher saves its state (last-launched, launch count) HERE, first. */
    video_done();
    keys_give_back();
    intrinsic_ei();
    if (e->dir)
        esx_f_chdir(cur.dirs[e->dir]);
    strcpy(cmd, "run ");
    strcat(cmd, e->file);
    esx_m_execcmd(cmd); /* does not return on success */
    go_home();
    intrinsic_di();
    video_init();
    keys_take_over();
}

static void show_sel(uint8_t sel)
{
    uint8_t row = sel / GRID_COLS;
    if (!tile_visible(sel))
        top_row = row >= GRID_ROWS ? row - GRID_ROWS + 1 : 0;
}

void main(void)
{
    uint8_t sel = 0;
    uint16_t k, last = 0xffff;
    esx_f_getcwd(home);
    idx_load();   /* the last known list, drawn at once... */
    scan_begin(); /* ...while the real directory is read behind it */
    /* Shelf polls; with the ROM's interrupt running, a key press makes it scan the keyboard and
     * write to system variables as if BASIC were running (and in JNext ends up at the BASIC
     * prompt). Interrupts go back on before anything is launched. */
    intrinsic_di();
    video_init();
    keys_take_over();
    draw(sel);
    for (;;) {
        if (scanning) {
            scan_step();
            if (!scanning) {
                sel = finish_scan(sel);
                show_sel(sel);
                draw(sel);
            }
        }
        k = ext_keys();
        if (k != last) { /* act on a key going down, not on it being held */
            last = k;
            if ((k & K_UP) && sel >= GRID_COLS)
                move_sel(&sel, sel - GRID_COLS);
            else if ((k & K_DOWN) && sel + GRID_COLS < cur.count)
                move_sel(&sel, sel + GRID_COLS);
            else if ((k & K_DOWN) && sel / GRID_COLS < (cur.count - 1) / GRID_COLS)
                move_sel(&sel, cur.count - 1); /* short last row */
            else if ((k & K_LEFT) && sel > 0)
                move_sel(&sel, sel - 1);
            else if ((k & K_RIGHT) && sel + 1 < cur.count)
                move_sel(&sel, sel + 1);
            else if ((k & K_BREAK) && !scanning) { /* force a rescan */
                scan_begin();
                draw(sel);
            }
        }
        if (cur.count && in_inkey() == 13) {
            launch(sel);
            draw(sel);
            if (!scanning)
                tm_text(2, 27, "launch failed", T_HILITE, 13);
        }
    }
}
