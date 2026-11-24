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
#include <ctype.h>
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
struct idx_head {
    char magic[4]; /* "SHLF" */
    uint16_t size; /* sizeof(struct lib), so a rebuilt Shelf with a new layout ignores an old file */
};
static char home[64]; /* the folder Shelf started in; a failed launch may leave us elsewhere */

static void go_home(void)
{
    esx_f_chdir(home);
}

static uint8_t idx_load(void)
{
    struct idx_head hd;
    uint8_t h = esx_f_open(IDX_NAME, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    uint16_t n = 0;
    if (h == 0xff)
        return 0;
    if (esx_f_read(h, &hd, sizeof hd) == sizeof hd && !memcmp(hd.magic, "SHLF", 4) && hd.size == sizeof(struct lib))
        n = esx_f_read(h, &cur, sizeof cur);
    esx_f_close(h);
    if (n != sizeof cur) {
        memset(&cur, 0, sizeof cur);
        return 0;
    }
    return 1;
}

static void idx_save(void)
{
    struct idx_head hd;
    uint8_t h;
    go_home();
    h = esx_f_open(IDX_NAME, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    memcpy(hd.magic, "SHLF", 4);
    hd.size = sizeof(struct lib);
    esx_f_write(h, &hd, sizeof hd);
    esx_f_write(h, &cur, sizeof cur);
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

/* ---- launch history ----
 * shelf.dat: per-game last-launched and launch count (NEX programs don't return, so there is no
 * play time), plus the sort order. Separate from shelf.idx so a rescan never touches it; written
 * just before a launch, which is when it changes. Keyed by "folder/FILE.NEX" in 8.3 form. */
#define MAX_STATE 64
#define KEY_MAX 64
struct rec {
    char key[KEY_MAX];
    uint16_t last; /* launch sequence number; 0 = never */
    uint16_t count;
    uint8_t fav; /* 1 = favourite: pinned to the top of the list */
};
struct state {
    char magic[4]; /* "SHLD" */
    uint16_t seq;
    uint8_t n, sort, rev, pad;
    struct rec recs[MAX_STATE];
};
static struct state st;
static uint16_t e_last[MAX_ENTRIES], e_count[MAX_ENTRIES];
static uint8_t e_fav[MAX_ENTRIES]; /* st, looked up for each entry of cur */

enum { SORT_NAME, SORT_RECENT, SORT_PLAYED, SORT_FOLDER, SORT_N };
static const char *const sort_names[SORT_N] = {"name", "recent", "most played", "folder"};
static uint8_t sort_mode, sort_rev;

static void entry_key(const struct entry *e, char *out)
{
    out[0] = 0;
    if (e->dir) {
        strcpy(out, cur.dirs[e->dir]);
        strcat(out, "/");
    }
    strcat(out, e->file);
}

static struct rec *find_rec(const char *key)
{
    uint8_t i;
    for (i = 0; i < st.n; i++)
        if (!strcmp(st.recs[i].key, key))
            return &st.recs[i];
    return 0;
}

static void state_load(void)
{
    uint8_t h = esx_f_open("shelf.dat", ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    uint16_t n = 0;
    if (h != 0xff) {
        n = esx_f_read(h, &st, sizeof st);
        esx_f_close(h);
    }
    if (n != sizeof st || memcmp(st.magic, "SHLD", 4) || st.n > MAX_STATE) {
        memset(&st, 0, sizeof st);
        return;
    }
    if (st.sort < SORT_N) {
        sort_mode = st.sort;
        sort_rev = st.rev & 1;
    }
}

static void state_save(void)
{
    uint8_t h;
    memcpy(st.magic, "SHLD", 4);
    st.sort = sort_mode;
    st.rev = sort_rev;
    go_home();
    h = esx_f_open("shelf.dat", ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    esx_f_write(h, &st, sizeof st);
    esx_f_close(h);
}

/* The record for a game, made if it has none. When the table is full the one launched longest ago
 * goes, but never a favourite. */
static struct rec *rec_for(const struct entry *e)
{
    char key[KEY_MAX];
    struct rec *r;
    uint8_t i;
    entry_key(e, key);
    r = find_rec(key);
    if (r)
        return r;
    if (st.n < MAX_STATE)
        r = &st.recs[st.n++];
    else {
        r = 0;
        for (i = 0; i < st.n; i++)
            if (!st.recs[i].fav && (!r || st.recs[i].last < r->last))
                r = &st.recs[i];
        if (!r)
            r = &st.recs[0]; /* all favourites: the table is full of them, so lose the first */
    }
    memset(r, 0, sizeof *r);
    strcpy(r->key, key);
    return r;
}

/* Record a launch: last-launched is a running number, so no clock is needed. */
static void note_launch(const struct entry *e)
{
    struct rec *r = rec_for(e);
    r->last = ++st.seq;
    r->count++;
    state_save();
}

static void attach_state(void)
{
    char key[KEY_MAX];
    struct rec *r;
    uint8_t i;
    for (i = 0; i < cur.count; i++) {
        entry_key(&cur.entries[i], key);
        r = find_rec(key);
        e_last[i] = r ? r->last : 0;
        e_count[i] = r ? r->count : 0;
        e_fav[i] = r ? r->fav : 0;
    }
}

/* ---- the view: which entries show, in which order ----
 * view[] holds indices into cur.entries[]. Typing builds `filter`; every space-separated word of it
 * must appear in the title as a subsequence (so "mnr" finds "Manic Miner"), in any case. */
#define FILTER_MAX 24
static uint8_t view[MAX_ENTRIES], view_count;
static char filter[FILTER_MAX + 1];
static uint8_t flen;

static uint8_t matches(const char *title)
{
    const char *f = filter, *t;
    while (*f) {
        if (*f == ' ') {
            f++;
            continue;
        }
        t = title;
        while (*f && *f != ' ') {
            while (*t && tolower(*t) != tolower(*f))
                t++;
            if (!*t)
                return 0;
            t++;
            f++;
        }
    }
    return 1;
}

static int8_t cmp_entries(uint8_t a, uint8_t b)
{
    const struct entry *x = &cur.entries[a], *y = &cur.entries[b];
    int8_t r = 0;
    int c;
    if (e_fav[a] != e_fav[b]) /* favourites are pinned to the top, whatever the order */
        return e_fav[a] ? -1 : 1;
    switch (sort_mode) {
    case SORT_RECENT: /* newest first */
        r = e_last[a] == e_last[b] ? 0 : e_last[a] > e_last[b] ? -1 : 1;
        break;
    case SORT_PLAYED: /* most first */
        r = e_count[a] == e_count[b] ? 0 : e_count[a] > e_count[b] ? -1 : 1;
        break;
    case SORT_FOLDER:
        c = strcasecmp(cur.dirs[x->dir], cur.dirs[y->dir]);
        r = c < 0 ? -1 : c > 0;
        break;
    }
    if (sort_rev)
        r = -r;
    if (!r) { /* ties, and the whole of "name", by title, always A-Z */
        c = strcasecmp(x->title, y->title);
        r = c < 0 ? -1 : c > 0;
        if (sort_mode == SORT_NAME && sort_rev)
            r = -r;
    }
    return r;
}

/* Rebuild view[] from the filter and sort order; the entry `keep` stays selected if it is still shown. */
static uint8_t selected; /* position in view[] */
static void rebuild_view(uint8_t keep)
{
    uint8_t i, j, v;
    view_count = 0;
    for (i = 0; i < cur.count; i++)
        if (!flen || matches(cur.entries[i].title))
            view[view_count++] = i;
    for (i = 1; i < view_count; i++) { /* insertion sort: stable, and 64 items is nothing */
        v = view[i];
        for (j = i; j > 0 && cmp_entries(view[j - 1], v) > 0; j--)
            view[j] = view[j - 1];
        view[j] = v;
    }
    selected = 0;
    for (i = 0; keep != 0xff && i < view_count; i++)
        if (view[i] == keep) {
            selected = i;
            break;
        }
}

static uint8_t selected_entry(void)
{
    return view_count ? view[selected] : 0xff;
}

/* ---- thumbnails ----
 * shelf.art (see tools/mkart.py) holds a 72x36 picture per game, stored column by column exactly
 * as Layer 2 wants it, so showing one is a read and 72 small copies. Its table of titles is read
 * once; a picture is read from the card only when its tile is about to be seen. The buffers sit in
 * the ULA bitmap area ($4000-$57FF) - the ULA is off, and the program's own RAM is nearly full. */
#define ART_W 72
#define ART_H 36
#define ART_BYTES (ART_W * ART_H)
#define ART_MAX 96
#define ART_TITLE 32
#define ART_THUMB ((uint8_t *)0x4000)             /* 2592 bytes */
#define ART_KEYS ((char *)0x4a20)                 /* ART_MAX * 32 = 3072 bytes, ends at $5620 */
#define ART_KEY(j) (ART_KEYS + (j) * ART_TITLE)
static uint8_t art_fh = 0xff;
static uint8_t art_count;
static uint32_t art_data_off;
static uint8_t art_rec[MAX_ENTRIES];  /* atlas record for each entry of cur, 0xff = none */
static uint8_t art_done[MAX_ENTRIES]; /* its thumbnail is on screen in the ring */

static void art_open(void)
{
    uint8_t hd[8];
    go_home();
    art_fh = esx_f_open("shelf.art", ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (art_fh == 0xff)
        return;
    if (esx_f_read(art_fh, hd, 8) != 8 || memcmp(hd, "SART", 4) || hd[6] != ART_W || hd[7] != ART_H || hd[4] > ART_MAX ||
        esx_f_read(art_fh, ART_KEYS, hd[4] * ART_TITLE) != hd[4] * ART_TITLE) {
        esx_f_close(art_fh);
        art_fh = 0xff;
        return;
    }
    art_count = hd[4];
    art_data_off = 8 + (uint32_t)art_count * ART_TITLE;
}

/* Which atlas picture, if any, belongs to each scanned game: by title, ignoring case. */
static void art_attach(void)
{
    uint8_t i, j;
    memset(art_rec, 0xff, sizeof art_rec);
    memset(art_done, 0, sizeof art_done);
    if (art_fh == 0xff)
        return;
    for (i = 0; i < cur.count; i++)
        for (j = 0; j < art_count; j++)
            if (!strcasecmp(cur.entries[i].title, ART_KEY(j))) {
                art_rec[i] = j;
                break;
            }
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
#define GRID_TOP 16 /* screen line where the grid starts */
#define TILE_CHARS 17 /* text columns inside a tile */
#define SCROLL_STEP 8 /* pixels per frame */

static uint16_t scroll_px, scroll_to;
static uint8_t drawn[4]; /* which grid row each ring slot holds; 0xff = none */

/* A favourite wears a small star badge in the top right of its picture. The picture is drawn over
 * the badge's place, so this is called after the picture, whichever way it got there. */
#define BADGE_W 12
#define BADGE_H 10
static void draw_badge(uint8_t i)
{
    uint8_t slot = (i / GRID_COLS) & 3;
    uint16_t x = (i % GRID_COLS) * CELL_W + 4 + ART_W - BADGE_W;
    uint8_t col = x / 4 + 1; /* text cell inside the badge */
    tm_clear_rect(col, slot * 8 + 1, 2, 1);
    if (!e_fav[view[i]])
        return;
    l2_rect(x, slot * CELL_H + 8, BADGE_W, BADGE_H, C_BG);
    tm_text(col, slot * 8 + 1, "*", T_HILITE, 1);
}

static const uint8_t tints[8] = {0x90, 0x34, 0x2a, 0xb4, 0x6e, 0x92, 0x1b, 0x8d}; /* for tiles without a picture */

/* A tile: panel, picture area, two lines of title. `fresh` paints the picture area (a tint; the real
 * picture follows from art_pump) - without it only what depends on the selection is repainted, so
 * moving the selection never touches, or re-reads, the pictures. */
static void draw_tile(uint8_t i, uint8_t fresh)
{
    const struct entry *e = &cur.entries[view[i]];
    uint8_t row = i / GRID_COLS, slot = row & 3, sel = i == selected, pc = sel ? C_PANEL_SEL : C_PANEL;
    uint16_t x = (i % GRID_COLS) * CELL_W;
    uint8_t y = slot * CELL_H, h = 0, n, c, tcol, trow, brk;
    const char *p;
    if (fresh) {
        for (p = e->title; *p; p++)
            h += (uint8_t)*p;
        l2_rect(x + 2, y + 2, CELL_W - 4, CELL_H - 4, pc);
        l2_rect(x + 4, y + 4, ART_W, ART_H, tints[h & 7]);
        art_done[view[i]] = 0;
        draw_badge(i);
    } else {
        l2_rect(x + 2, y + 2, CELL_W - 4, 2, pc);          /* the panel round the picture */
        l2_rect(x + 2, y + 4, 2, ART_H, pc);
        l2_rect(x + 4 + ART_W, y + 4, 2, ART_H, pc);
        l2_rect(x + 2, y + 4 + ART_H, CELL_W - 4, CELL_H - 6 - ART_H, pc);
    }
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
    for (i = r * GRID_COLS; i < r * GRID_COLS + GRID_COLS && i < view_count; i++)
        draw_tile(i, 1);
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

/* One thumbnail per call: the first visible tile that has a picture and does not show it yet. */
static void art_pump(void)
{
    uint8_t r, last, i, e;
    if (art_fh == 0xff)
        return;
    last = (scroll_px + VIEW_H - 1) / CELL_H;
    for (r = scroll_px / CELL_H; r <= last; r++) {
        if (drawn[r & 3] != r)
            continue;
        for (i = r * GRID_COLS; i < r * GRID_COLS + GRID_COLS && i < view_count; i++) {
            e = view[i];
            if (art_rec[e] != 0xff && !art_done[e]) {
                esx_f_seek(art_fh, art_data_off + (uint32_t)art_rec[e] * ART_BYTES, ESX_SEEK_SET);
                esx_f_read(art_fh, ART_THUMB, ART_BYTES);
                l2_blit_cols((i % GRID_COLS) * CELL_W + 4, (r & 3) * CELL_H + 4, ART_W, ART_H, ART_THUMB);
                draw_badge(i);
                art_done[e] = 1;
                return;
            }
        }
    }
}

static void redraw_tile(uint8_t i)
{
    if (drawn[(i / GRID_COLS) & 3] == i / GRID_COLS)
        draw_tile(i, 0);
}

/* Header and footer text. The tilemap's rows 0-1 and 2-3 are never used by the grid (its text is in
 * rows 5-6 of each 8-row cell), and the Copper shows them at the top and bottom of the screen. */
static char *put_num(char *p, uint8_t n)
{
    if (n >= 100)
        *p++ = '0' + n / 100;
    if (n >= 10)
        *p++ = '0' + n / 10 % 10;
    *p++ = '0' + n % 10;
    return p;
}

static void draw_bars(void)
{
    char buf[40], *p;
    tm_target(1);
    tm_clear_rect(0, 0, TM_COLS, 4);
    tm_text(2, 0, "SHELF", T_HILITE, 5);
    strcpy(buf, "sort: ");
    strcat(buf, sort_names[sort_mode]);
    if (sort_rev)
        strcat(buf, " (reversed)");
    tm_text(14, 0, buf, T_BAR, 30);
    tm_text(52, 0, "TRUE/INV: sort  EXTEND: fav", T_DIM, 27);
    /* second line: the filter being typed, and how many it leaves */
    strcpy(buf, "find: ");
    strcat(buf, filter);
    strcat(buf, "_");
    tm_text(2, 1, buf, T_WHITE, 34);
    p = buf;
    if (flen) {
        p = put_num(p, view_count);
        strcpy(p, " of ");
        p += 4;
    }
    p = put_num(p, cur.count);
    strcpy(p, " items");
    tm_text(44, 1, buf, T_BAR, 18);
    if (scanning)
        tm_text(64, 1, "scanning...", T_BAR, 11);
    if (view_count) {
        const struct entry *e = &cur.entries[view[selected]];
        tm_text(2, 2, e->title, T_WHITE, 76);
        tm_text(2, 3, cur.dirs[e->dir][0] ? cur.dirs[e->dir] : ".", T_BAR, 60);
        if (e_fav[view[selected]])
            tm_text(66, 3, "* favourite", T_HILITE, 11);
    } else
        tm_text(2, 2, !cur.count ? (scanning ? "Looking..." : "No .nex files found") : "No matches", T_WHITE, 40);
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

/* The selection frame slides to the selected tile instead of jumping. Its position is kept in grid
 * coordinates (so it scrolls with the grid, exactly) and eased towards the selected cell. */
static int16_t frame_vx, frame_vy;
static uint8_t frame_phase, frame_ticks;

static void ease(int16_t *v, int16_t t)
{
    int16_t d = t - *v, s = d / 3;
    if (d && !s)
        s = d > 0 ? 1 : -1;
    *v += s;
}

static void frame_place(void)
{
    if (view_count)
        video_frame(frame_vx, GRID_TOP + frame_vy - (int16_t)scroll_px);
    else
        video_frame_hide();
}

static void frame_snap(void)
{
    frame_vx = (selected % GRID_COLS) * CELL_W;
    frame_vy = (int16_t)(selected / GRID_COLS) * CELL_H;
    frame_place();
}

static void frame_update(void)
{
    ease(&frame_vx, (selected % GRID_COLS) * CELL_W);
    ease(&frame_vy, (int16_t)(selected / GRID_COLS) * CELL_H);
    if (!(frame_ticks++ & 3))
        video_frame_colour(frame_phase++);
    frame_place();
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
    frame_snap();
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
    frame_update();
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
    static char file[13];
    static char dir[SHORT_PATH_MAX];
    uint8_t i, keep = 0xff, had = view_count != 0;
    if (!memcmp(&cur, &nxt, sizeof cur))
        return;
    if (had) {
        const struct entry *e = &cur.entries[view[selected]];
        strcpy(file, e->file);
        strcpy(dir, cur.dirs[e->dir]);
    }
    memcpy(&cur, &nxt, sizeof cur);
    for (i = 0; had && i < cur.count; i++)
        if (!strcmp(cur.entries[i].file, file) && !strcmp(cur.dirs[cur.entries[i].dir], dir)) {
            keep = i;
            break;
        }
    idx_save();
    attach_state();
    art_attach();
    rebuild_view(keep);
}

static void launch(void)
{
    static char cmd[13 + 4 + 1];
    struct entry *e = &cur.entries[view[selected]];
    /* The cache can be out of date: make sure it is really there. If not, rescan instead. */
    if (!still_there(e)) {
        scan_begin();
        return;
    }
    note_launch(e); /* last-launched and count are saved before handing over: NEX does not come back */
    if (art_fh != 0xff)
        esx_f_close(art_fh);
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
    art_open(); /* it was closed for the handover */
}

/* EXTEND: toggle the selected game as a favourite. It moves to (or from) the pinned block at the top;
 * the selection goes with it. Saved at once, since a favourite should not depend on launching. */
static void toggle_favourite(void)
{
    uint8_t e = selected_entry();
    struct rec *r;
    if (e == 0xff)
        return;
    r = rec_for(&cur.entries[e]);
    r->fav ^= 1;
    e_fav[e] = r->fav;
    state_save();
    rebuild_view(e);
    draw_all();
}

/* Re-filter or re-sort, keeping the same game selected where it survives. */
static void refresh_view(void)
{
    rebuild_view(selected_entry());
    draw_all();
}

void main(void)
{
    uint16_t k, last = 0, pressed;
    uint8_t c, last_c = 0;
    esx_f_getcwd(home);
    idx_load();   /* the last known list, drawn at once... */
    state_load();
    attach_state();
    art_open();
    art_attach();
    rebuild_view(0xff);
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
        pressed = k & ~last; /* act on a key going down, not on it being held */
        last = k;
        if ((pressed & K_UP) && selected >= GRID_COLS)
            move_sel(selected - GRID_COLS);
        if (pressed & K_DOWN) {
            if (selected + GRID_COLS < view_count)
                move_sel(selected + GRID_COLS);
            else if (view_count && selected / GRID_COLS < (view_count - 1) / GRID_COLS)
                move_sel(view_count - 1); /* short last row */
        }
        if ((pressed & K_LEFT) && selected > 0)
            move_sel(selected - 1);
        if ((pressed & K_RIGHT) && selected + 1 < view_count)
            move_sel(selected + 1);
        if (pressed & K_TRUE_VIDEO) { /* next sort order */
            sort_mode = (sort_mode + 1) % SORT_N;
            refresh_view();
        }
        if (pressed & K_EXTEND)
            toggle_favourite();
        if (pressed & K_INV_VIDEO) { /* reverse it */
            sort_rev ^= 1;
            refresh_view();
        }
        if (pressed & K_DELETE && flen) {
            filter[--flen] = 0;
            refresh_view();
        }
        if (pressed & K_BREAK) {
            if (flen) { /* clear the filter... */
                flen = 0;
                filter[0] = 0;
                refresh_view();
            } else if (!scanning) { /* ...or, with none, rescan the folders */
                scan_begin();
                draw_bars();
            }
        }
        if (scroll_px != scroll_to)
            scroll_step();
        else if (video_tick())
            frame_update();
        art_pump();
        c = in_inkey(); /* typing: letters and digits build the filter, ENTER launches */
        if (c != last_c) {
            last_c = c;
            if (c == 13 && view_count) {
                launch();
                draw_all();
                if (!scanning) {
                    tm_target(1);
                    tm_text(2, 3, "launch failed", T_HILITE, 13);
                    tm_target(0);
                }
            } else if (c > ' ' && c < 127 && flen < FILTER_MAX) {
                filter[flen++] = c;
                filter[flen] = 0;
                refresh_view();
            } else if (c == ' ' && flen && filter[flen - 1] != ' ' && flen < FILTER_MAX) {
                filter[flen++] = ' ';
                filter[flen] = 0;
                draw_bars();
            }
        }
    }
}
