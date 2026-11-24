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
 * A grid of tiles, GRID_COLS across, scrolling smoothly under a fixed header and footer (see video.c).
 * The grid lives in a 256-line ring: grid row r is drawn at ring lines (r % 4) * 64, which is both
 * where its Layer 2 panels and where its tilemap text go, so four rows fill the ring. The scroll
 * position is just a number of pixels; the Copper turns it into the two Y offsets. A row is drawn
 * into the ring before it scrolls into view and is never touched while it is visible. */
#define GRID_COLS 4
#define GRID_ROWS 3 /* rows that fit between the bars */
#define CELL_W 80
#define CELL_H 64
#define VIEW_H 192 /* lines between the header and the footer */
#define TILE_CHARS 17 /* text columns inside a tile */
#define SCROLL_STEP 8 /* pixels per frame */

static uint8_t selected;
static uint16_t scroll_px, scroll_to;
static uint8_t drawn[4]; /* which grid row each ring slot holds; 0xff = none */

static void draw_tile(uint8_t i)
{
    const struct entry *e = &cur.entries[i];
    uint8_t row = i / GRID_COLS, slot = row & 3, sel = i == selected;
    uint16_t x = (i % GRID_COLS) * CELL_W;
    uint8_t y = slot * CELL_H, h = 0, n, c, tcol, trow, brk;
    const char *p;
    for (p = e->title; *p; p++)
        h += (uint8_t)*p;
    l2_rect(x + 2, y + 2, CELL_W - 4, CELL_H - 4, sel ? C_PANEL_SEL : C_PANEL);
    l2_rect(x + 4, y + 4, CELL_W - 8, 34, C_ART0 + (h & 7));
    tcol = x / 4 + 1; /* text columns are 4 pixels wide; one column of padding inside the panel */
    trow = slot * 8 + 5;
    tm_clear_rect(tcol, trow, TILE_CHARS, 2);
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
    tm_text(tcol, trow, e->title, sel ? T_HILITE : T_WHITE, brk);
    p = e->title + brk;
    while (*p == ' ')
        p++;
    tm_text(tcol, trow + 1, p, sel ? T_HILITE : T_DIM, TILE_CHARS);
}

static void draw_row(uint8_t r)
{
    uint8_t slot = r & 3, i;
    l2_rect(0, slot * CELL_H, SCR_W, CELL_H, C_BG);
    tm_clear_rect(0, slot * 8, TM_COLS, 8);
    for (i = r * GRID_COLS; i < r * GRID_COLS + GRID_COLS && i < cur.count; i++)
        draw_tile(i);
    drawn[slot] = r;
}

/* Make sure every row that is (even partly) in view at the current scroll is in the ring. */
static void ensure_rows(void)
{
    uint8_t r, last = (scroll_px + VIEW_H - 1) / CELL_H;
    for (r = scroll_px / CELL_H; r <= last; r++)
        if (drawn[r & 3] != r)
            draw_row(r);
}

static void redraw_tile(uint8_t i)
{
    if (drawn[(i / GRID_COLS) & 3] == i / GRID_COLS)
        draw_tile(i);
}

/* Header and footer text. The tilemap's rows 0-1 and 2-3 are never used by the grid (its text is in
 * rows 5-6 of each 8-row cell), and the Copper shows them at the top and bottom of the screen. */
static void draw_bars(void)
{
    char num[10];
    uint8_t i = cur.count;
    tm_target(1);
    tm_clear_rect(0, 0, TM_COLS, 4);
    tm_text(2, 0, "SHELF", T_HILITE, 5);
    tm_text(20, 0, "sort: name", T_BAR, 10); /* placeholders until sorting and filtering exist */
    tm_text(40, 0, "filter: -", T_BAR, 9);
    num[0] = i >= 100 ? '0' + i / 100 : ' ';
    num[1] = i >= 10 ? '0' + (i / 10) % 10 : ' ';
    num[2] = '0' + i % 10;
    strcpy(num + 3, i == 1 ? " item" : " items");
    tm_text(2, 1, num, T_BAR, 9);
    if (scanning)
        tm_text(14, 1, "scanning...", T_BAR, 11);
    if (cur.count) {
        const struct entry *e = &cur.entries[selected];
        tm_text(2, 2, e->title, T_WHITE, 76);
        tm_text(2, 3, cur.dirs[e->dir][0] ? cur.dirs[e->dir] : ".", T_BAR, 60);
    } else
        tm_text(2, 2, scanning ? "Looking..." : "No .nex files found", T_WHITE, 40);
    tm_target(0);
}

/* Scroll so that the selected row is in view, and draw everything from scratch, no animation. */
static void scroll_target(void)
{
    uint8_t row = selected / GRID_COLS, top = scroll_to / CELL_H;
    if (row < top)
        scroll_to = (uint16_t)row * CELL_H;
    else if (row >= top + GRID_ROWS)
        scroll_to = (uint16_t)(row - GRID_ROWS + 1) * CELL_H;
}

static void draw_all(void)
{
    memset(drawn, 0xff, sizeof drawn);
    scroll_to = 0;
    scroll_target();
    scroll_px = scroll_to;
    ensure_rows();
    draw_bars();
    video_set_scroll(scroll_px);
}

static void scroll_step(void)
{
    if (scroll_px < scroll_to)
        scroll_px = scroll_to - scroll_px < SCROLL_STEP ? scroll_to : scroll_px + SCROLL_STEP;
    else
        scroll_px = scroll_px - scroll_to < SCROLL_STEP ? scroll_to : scroll_px - SCROLL_STEP;
    ensure_rows();
    video_wait_frame();
    video_set_scroll(scroll_px);
}

static void move_sel(uint8_t to)
{
    uint8_t old = selected;
    selected = to;
    redraw_tile(old);
    redraw_tile(to);
    scroll_target();
    draw_bars();
}

/* The rescan has finished: swap it in if it differs from the cache, keeping the same item selected. */
static void finish_scan(void)
{
    uint8_t sel = selected;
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
    selected = sel;
}

static void launch(void)
{
    uint8_t sel = selected;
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

void main(void)
{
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
    draw_all();
    for (;;) {
        if (scanning) {
            scan_step();
            if (!scanning) {
                finish_scan();
                draw_all();
            }
        }
        k = ext_keys();
        if (k != last) { /* act on a key going down, not on it being held */
            last = k;
            if ((k & K_UP) && selected >= GRID_COLS)
                move_sel(selected - GRID_COLS);
            else if ((k & K_DOWN) && selected + GRID_COLS < cur.count)
                move_sel(selected + GRID_COLS);
            else if ((k & K_DOWN) && selected / GRID_COLS < (cur.count - 1) / GRID_COLS)
                move_sel(cur.count - 1); /* short last row */
            else if ((k & K_LEFT) && selected > 0)
                move_sel(selected - 1);
            else if ((k & K_RIGHT) && selected + 1 < cur.count)
                move_sel(selected + 1);
            else if ((k & K_BREAK) && !scanning) { /* force a rescan */
                scan_begin();
                draw_bars();
            }
        }
        if (scroll_px != scroll_to)
            scroll_step();
        if (cur.count && in_inkey() == 13) {
            launch();
            draw_all();
            if (!scanning)
            {
                tm_target(1);
                tm_text(2, 3, "launch failed", T_HILITE, 13);
                tm_target(0);
            }
        }
    }
}
