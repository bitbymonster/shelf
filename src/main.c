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
#define MAX_DIRS 16
#define MAX_DEPTH 4
#define SHORT_PATH_MAX 32 /* a directory's path made of 8.3 names, "A/B~1/C" */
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
    uint16_t stime, sdate;          /* time and date of a .bmp beside it with the same name; 0, 0 = none */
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

static uint8_t ends_with(const char *s, const char *ext) /* ext: "nex" */
{
    size_t n = strlen(s);
    return n > 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == ext[0] && (s[n - 2] | 0x20) == ext[1] &&
           (s[n - 1] | 0x20) == ext[2];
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

/* Pictures seen before the game they belong to (readdir order is arbitrary), for the folder being read. */
#define MAX_PEND 8
static struct pend {
    char stem[LFN_SHOW + 1];
    uint16_t time, date;
} pend[MAX_PEND];
static uint8_t pend_n;

static void set_side(struct entry *e, uint16_t time, uint16_t date)
{
    e->stime = time;
    e->sdate = date;
}

static void scan_dir(struct lib *l, uint8_t d)
{
    uint8_t h = esx_f_opendir_ex(l->dirs[d], OPENDIR_LFN_AND_SHORT), first = l->count, k;
    if (h == 0xff)
        return;
    pend_n = 0;
    while (esx_f_readdir(h, ebuf) > 0) {
        const char *lfn = (const char *)ebuf + 1;
        const char *sfn = lfn + strlen(lfn) + 1;
        const uint8_t *tp = (const uint8_t *)sfn + strlen(sfn) + 1; /* time, date */
        uint16_t time = tp[0] | (tp[1] << 8), date = tp[2] | (tp[3] << 8);
        size_t n;
        if (lfn[0] == '.') /* . and .. (and hidden dotfiles) */
            continue;
        if (ebuf[0] & ESX_DIR_A_DIR) {
            add_dir(l, l->dirs[d], sfn, l->dir_depth[d] + 1);
        } else if (l->count < MAX_ENTRIES && ends_with(lfn, "nex") && strcasecmp(sfn, "shelf.nex")) {
            struct entry *e = &l->entries[l->count++];
            n = strlen(lfn) - 4;
            if (n > LFN_SHOW)
                n = LFN_SHOW;
            memcpy(e->title, lfn, n);
            strcpy(e->file, sfn);
            e->dir = d;
            for (k = 0; k < pend_n; k++) /* its picture may have been listed first */
                if (!strcasecmp(pend[k].stem, e->title)) {
                    set_side(e, pend[k].time, pend[k].date);
                    break;
                }
        } else if (ends_with(lfn, "bmp")) {
            static char stem[LFN_SHOW + 1];
            n = strlen(lfn) - 4;
            if (n > LFN_SHOW)
                n = LFN_SHOW;
            memcpy(stem, lfn, n);
            stem[n] = 0;
            for (k = first; k < l->count; k++) /* or its game already has */
                if (!l->entries[k].stime && !l->entries[k].sdate && !strcasecmp(l->entries[k].title, stem)) {
                    set_side(&l->entries[k], time, date);
                    break;
                }
            if (k == l->count && pend_n < MAX_PEND) {
                strcpy(pend[pend_n].stem, stem);
                pend[pend_n].time = time;
                pend[pend_n].date = date;
                pend_n++;
            }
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
static char home[48]; /* the folder Shelf started in; a failed launch may leave us elsewhere */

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
 * just before a launch, which is when it changes. Keyed by a 32-bit hash of "folder/FILE.NEX" in
 * 8.3 form, which keeps a record to 9 bytes (RAM is tight; the strings were 64 each). */
#define MAX_STATE 64
struct rec {
    uint32_t key;
    uint16_t last; /* launch sequence number; 0 = never */
    uint16_t count;
    uint8_t fav; /* 1 = favourite: pinned to the top of the list */
};
struct state {
    char magic[4]; /* "SHL2" */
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

/* The key of a game: a hash of "folder/FILE.NEX" (djb2, case-folded, never 0). */
static uint32_t entry_key(const struct entry *e)
{
    uint32_t h = 5381;
    const char *p = e->dir ? cur.dirs[e->dir] : "";
    if (e->dir) {
        for (; *p; p++)
            h = h * 33 + (uint8_t)toupper(*p);
        h = h * 33 + '/';
    }
    for (p = e->file; *p; p++)
        h = h * 33 + (uint8_t)toupper(*p);
    return h ? h : 1;
}

static struct rec *find_rec(uint32_t key)
{
    uint8_t i;
    for (i = 0; i < st.n; i++)
        if (st.recs[i].key == key)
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
    if (n != sizeof st || memcmp(st.magic, "SHL2", 4) || st.n > MAX_STATE) {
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
    memcpy(st.magic, "SHL2", 4);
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
    uint32_t key = entry_key(e);
    struct rec *r;
    uint8_t i;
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
    r->key = key;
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
    struct rec *r;
    uint8_t i;
    for (i = 0; i < cur.count; i++) {
        r = find_rec(entry_key(&cur.entries[i]));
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
 * shelf.art is the atlas: one 72x36 picture per game, which Shelf reads and, from .bmp files beside
 * the games, also builds (tools/mkart.py can build one on a PC too). Layout:
 *     0      "SAR2", u16 count, u8 72, u8 36
 *     8      ART_MAX titles, 32 bytes each: the game's file name without ".nex", padded with NULs
 *     3080   ART_MAX stamps, 4 bytes each: time and date of the .bmp the picture came from (0 = unknown)
 *     3464   ART_MAX pictures of 72*36 bytes, row by row, one byte RRRGGGBB each
 * The tables have fixed room so an import only appends a picture and then updates the table: the
 * count is written last, so a reset part-way through just loses that one picture.
 * Showing a picture is one read; its buffer and the tables live in the ULA bitmap area
 * ($4000-$57FF) - the ULA is off, and the program's own RAM is nearly full. */
#define ART_W 72
#define ART_H 36
#define ART_BYTES (ART_W * ART_H)
#define ART_MAX 64
#define ART_TITLE 32
#define ART_KEYS_OFF 8UL
#define ART_STAMPS_OFF (ART_KEYS_OFF + (uint32_t)ART_MAX * ART_TITLE)
#define ART_DATA_OFF (ART_STAMPS_OFF + (uint32_t)ART_MAX * 4)
#define ART_THUMB ((uint8_t *)0x4000)             /* 2592 bytes */
#define ART_KEYS ((char *)0x4a20)                 /* ART_MAX * 32 = 2048 bytes, ends at $5220 */
#define ART_KEY(j) (ART_KEYS + (j) * ART_TITLE)
#define ART_STAMPS ((uint16_t *)0x5220)           /* ART_MAX * 4 = 256 bytes, ends at $5320 */
#define IMP_PAL ((uint8_t *)0x5320)          /* importer: 768 bytes, ends at $5620 */
#define IMP_ACC ((uint16_t *)0x5620)         /* importer: 72 * 3 * 2 = 432 bytes, ends at $57D0 */
static uint8_t art_fh = 0xff;
static uint8_t art_count;
static uint8_t art_rec[MAX_ENTRIES];  /* atlas record for each entry of cur, 0xff = none */
static uint8_t art_done[MAX_ENTRIES]; /* its thumbnail is on screen in the ring */

static void art_open(void)
{
    uint8_t hd[8];
    go_home();
    art_count = 0;
    memset(ART_KEYS, 0, ART_MAX * ART_TITLE);
    memset(ART_STAMPS, 0, ART_MAX * 4);
    art_fh = esx_f_open("shelf.art", ESX_MODE_RW | ESX_MODE_OPEN_EXIST);
    if (art_fh == 0xff)
        return;
    if (esx_f_read(art_fh, hd, 8) != 8 || memcmp(hd, "SAR2", 4) || hd[6] != ART_W || hd[7] != ART_H || hd[4] > ART_MAX ||
        esx_f_read(art_fh, ART_KEYS, hd[4] * ART_TITLE) != hd[4] * ART_TITLE ||
        (esx_f_seek(art_fh, ART_STAMPS_OFF, ESX_SEEK_SET), esx_f_read(art_fh, ART_STAMPS, hd[4] * 4) != hd[4] * 4)) {
        esx_f_close(art_fh);
        art_fh = 0xff;
        memset(ART_KEYS, 0, ART_MAX * ART_TITLE);
        memset(ART_STAMPS, 0, ART_MAX * 4);
        return;
    }
    art_count = hd[4];
}

/* Make an empty atlas, the first time there is something to put in it. */
static void art_create(void)
{
    uint32_t left = ART_DATA_OFF - 8;
    uint16_t n;
    go_home();
    art_fh = esx_f_open("shelf.art", ESX_MODE_RW | ESX_MODE_OPEN_CREAT_TRUNC);
    if (art_fh == 0xff)
        return;
    memcpy(ART_THUMB, "SAR2\0\0\x48\x24", 8); /* 72 = 0x48, 36 = 0x24 */
    esx_f_write(art_fh, ART_THUMB, 8);
    memset(ART_THUMB, 0, ART_BYTES);
    while (left) { /* the tables, zeroed, so the pictures that follow are appended not seeked to */
        n = left > ART_BYTES ? ART_BYTES : (uint16_t)left;
        esx_f_write(art_fh, ART_THUMB, n);
        left -= n;
    }
    art_count = 0;
}

/* Which atlas picture, if any, belongs to each scanned game: by title, ignoring case. */
static uint8_t imp_bad[MAX_ENTRIES]; /* a .bmp that could not be imported; not tried again this run */
static void art_attach(void)
{
    uint8_t i, j;
    memset(art_rec, 0xff, sizeof art_rec);
    memset(art_done, 0, sizeof art_done);
    memset(imp_bad, 0, sizeof imp_bad);
    for (i = 0; i < cur.count; i++)
        for (j = 0; j < art_count; j++)
            if (!strcasecmp(cur.entries[i].title, ART_KEY(j))) {
                art_rec[i] = j;
                break;
            }
}

/* ---- importing .bmp pictures ----
 * Reads an uncompressed 8-, 24- or 32-bit BMP of any size up to 2048 square, crops the middle 2:1 band,
 * box-filters it to 72x36 and dithers it to RRRGGGBB (the same as tools/mkart.py). It is done a few
 * source rows at a time, so the caller can carry on with other things between steps: nothing here
 * waits for the card for more than one small read or write. Each finished output row goes straight
 * to the atlas, so no picture-sized buffer is needed. */
#define IMP_ROWS_PER_STEP 4
#define IMP_CHUNK 240 /* a multiple of 1, 3 and 4 bytes per pixel */
static uint8_t imp_active, imp_e, imp_fh = 0xff;
static uint8_t imp_bpp, imp_topdown, imp_band, imp_rec, imp_new;
static uint16_t imp_w, imp_h, imp_y0, imp_ch, imp_r, imp_re, imp_rows;
static uint32_t imp_stride;
static uint8_t imp_buf[IMP_CHUNK];
static uint8_t imp_cx[ART_W];     /* source columns that fall in each output column */
static uint8_t imp_out[ART_W];
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static uint16_t u16le(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t u32le(const uint8_t *p) { return u16le(p) | ((uint32_t)u16le(p + 2) << 16); }

static void imp_abort(void)
{
    if (imp_fh != 0xff)
        esx_f_close(imp_fh);
    imp_fh = 0xff;
    imp_active = 0;
}

static void imp_fail(void)
{
    imp_bad[imp_e] = 1;
    imp_abort();
}

/* The 8.3 name of the .bmp beside a game: the folder is read for it, since a long name's short form
 * cannot be worked out. Only done when a picture is about to be imported. */
static uint8_t find_sidecar(const struct entry *en, char *out)
{
    uint8_t h = esx_f_opendir_ex(cur.dirs[en->dir], OPENDIR_LFN_AND_SHORT), found = 0;
    static char stem[LFN_SHOW + 1];
    size_t n;
    if (h == 0xff)
        return 0;
    while (!found && esx_f_readdir(h, ebuf) > 0) {
        const char *lfn = (const char *)ebuf + 1;
        if (!(ebuf[0] & ESX_DIR_A_DIR) && ends_with(lfn, "bmp")) {
            n = strlen(lfn) - 4;
            if (n > LFN_SHOW)
                n = LFN_SHOW;
            memcpy(stem, lfn, n);
            stem[n] = 0;
            if (!strcasecmp(stem, en->title)) {
                strcpy(out, lfn + strlen(lfn) + 1);
                found = 1;
            }
        }
    }
    esx_f_closedir(h);
    return found;
}

static uint8_t imp_start(uint8_t e)
{
    static char path[SHORT_PATH_MAX + 1 + 13];
    const struct entry *en = &cur.entries[e];
    uint8_t *b = imp_buf;
    uint16_t dib, clr, i, n;
    uint32_t off;
    int32_t h32;
    static char sfn[13];
    imp_e = e;
    if (!find_sidecar(en, sfn)) {
        imp_bad[e] = 1;
        return 0;
    }
    path[0] = 0;
    if (en->dir) {
        strcpy(path, cur.dirs[en->dir]);
        strcat(path, "/");
    }
    strcat(path, sfn);
    imp_fh = esx_f_open(path, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (imp_fh == 0xff) {
        imp_bad[e] = 1;
        return 0;
    }
    imp_active = 1;
    if (esx_f_read(imp_fh, b, 54) != 54 || b[0] != 'B' || b[1] != 'M') {
        imp_fail();
        return 0;
    }
    off = u32le(b + 10);
    dib = (uint16_t)u32le(b + 14);
    imp_w = (uint16_t)u32le(b + 18);
    h32 = (int32_t)u32le(b + 22);
    imp_bpp = b[28];
    clr = u16le(b + 46);
    imp_topdown = h32 < 0;
    imp_h = (uint16_t)(h32 < 0 ? -h32 : h32);
    if (dib < 40 || u32le(b + 30) > 3 || u32le(b + 30) == 1 || u32le(b + 30) == 2 || (imp_bpp != 8 && imp_bpp != 24 && imp_bpp != 32) ||
        imp_w < 8 || imp_w > 2048 || imp_h < 8 || imp_h > 2048) {
        imp_fail();
        return 0;
    }
    if (imp_bpp == 8) { /* palette: B,G,R,0 quads after the headers */
        n = clr ? clr : 256;
        if (n > 256)
            n = 256;
        esx_f_seek(imp_fh, 14UL + dib, ESX_SEEK_SET);
        for (i = 0; i < n; i += 60) { /* 60 quads = 240 bytes */
            uint16_t k, m = n - i > 60 ? 60 : n - i;
            if (esx_f_read(imp_fh, b, m * 4) != m * 4) {
                imp_fail();
                return 0;
            }
            for (k = 0; k < m; k++) {
                IMP_PAL[(i + k) * 3 + 0] = b[k * 4 + 2];
                IMP_PAL[(i + k) * 3 + 1] = b[k * 4 + 1];
                IMP_PAL[(i + k) * 3 + 2] = b[k * 4];
            }
        }
    }
    imp_stride = imp_bpp == 8 ? ((uint32_t)imp_w + 3) & ~3UL : imp_bpp == 24 ? ((uint32_t)imp_w * 3 + 3) & ~3UL : (uint32_t)imp_w * 4;
    imp_ch = imp_w / 2 < imp_h ? imp_w / 2 : imp_h; /* the middle band, 2:1 like the thumbnail */
    imp_y0 = (imp_h - imp_ch) / 2;
    imp_r = imp_topdown ? imp_y0 : imp_h - imp_y0 - imp_ch; /* file rows to read: bottom-up files go backwards */
    imp_re = imp_r + imp_ch;
    memset(imp_cx, 0, sizeof imp_cx);
    {
        uint16_t sx, carry = 0;
        uint8_t tx = 0;
        for (sx = 0; sx < imp_w; sx++) {
            imp_cx[tx]++;
            carry += ART_W;
            if (carry >= imp_w) {
                carry -= imp_w;
                tx++;
            }
        }
    }
    memset(IMP_ACC, 0, ART_W * 6);
    imp_band = 0xff;
    imp_rows = 0;
    esx_f_seek(imp_fh, off + (uint32_t)imp_r * imp_stride, ESX_SEEK_SET);
    imp_new = art_rec[e] == 0xff;
    if (imp_new) {
        if (art_count >= ART_MAX) {
            imp_fail();
            return 0;
        }
        if (art_fh == 0xff)
            art_create();
        if (art_fh == 0xff) {
            imp_fail();
            return 0;
        }
        imp_rec = art_count;
        /* Bottom-up BMPs give the rows last-first, and a seek past the end of a file fails, so make
         * the picture's room now (at the very end of the file) and fill it in afterwards. */
        memset(ART_THUMB, 0, ART_BYTES);
        esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)imp_rec * ART_BYTES, ESX_SEEK_SET);
        if (esx_f_write(art_fh, ART_THUMB, ART_BYTES) != ART_BYTES) {
            imp_fail();
            return 0;
        }
    } else
        imp_rec = art_rec[e];
    return 1;
}

/* A band of source rows is complete: turn it into one output row and write it to the atlas. */
static void imp_band_done(void)
{
    uint8_t tx, v, brow = imp_band;
    uint16_t n, r, g, b, bay;
    for (tx = 0; tx < ART_W; tx++) {
        n = (uint16_t)imp_cx[tx] * imp_rows;
        if (!n)
            n = 1;
        r = (IMP_ACC[(tx) * 3 + 0] / n) * 4 + 2; /* back to 8 bits */
        g = (IMP_ACC[(tx) * 3 + 1] / n) * 4 + 2;
        b = (IMP_ACC[(tx) * 3 + 2] / n) * 4 + 2;
        bay = bayer[brow & 3][tx & 3] * 2 + 1;
        r = (r * 224 + bay * 255) / 8160;
        g = (g * 224 + bay * 255) / 8160;
        b = (b * 96 + bay * 255) / 8160;
        v = ((r > 7 ? 7 : r) << 5) | ((g > 7 ? 7 : g) << 2) | (b > 3 ? 3 : b);
        imp_out[tx] = v == 0xe3 ? 0xe7 : v; /* 0xE3 is Layer 2's transparent colour */
    }
    esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)imp_rec * ART_BYTES + (uint32_t)brow * ART_W, ESX_SEEK_SET);
    esx_f_write(art_fh, imp_out, ART_W);
    memset(IMP_ACC, 0, ART_W * 6);
    imp_rows = 0;
}

/* The picture is complete: record its title and stamp, then (last) the count. */
static void imp_finish(void)
{
    const struct entry *en = &cur.entries[imp_e];
    uint8_t hd[2];
    static char title[ART_TITLE];
    uint16_t stamp[2];
    memset(title, 0, sizeof title);
    strcpy(title, en->title);
    stamp[0] = en->stime;
    stamp[1] = en->sdate;
    esx_f_seek(art_fh, ART_KEYS_OFF + (uint32_t)imp_rec * ART_TITLE, ESX_SEEK_SET);
    esx_f_write(art_fh, title, ART_TITLE);
    esx_f_seek(art_fh, ART_STAMPS_OFF + (uint32_t)imp_rec * 4, ESX_SEEK_SET);
    esx_f_write(art_fh, stamp, 4);
    memcpy(ART_KEY(imp_rec), title, ART_TITLE);
    ART_STAMPS[imp_rec * 2] = stamp[0];
    ART_STAMPS[imp_rec * 2 + 1] = stamp[1];
    if (imp_new) {
        art_count++;
        hd[0] = art_count;
        hd[1] = 0;
        esx_f_seek(art_fh, 4, ESX_SEEK_SET);
        esx_f_write(art_fh, hd, 2);
    }
    art_rec[imp_e] = imp_rec;
    art_done[imp_e] = 0; /* so it is shown */
    imp_abort();
}

/* A few source rows. Returns after reading at most IMP_ROWS_PER_STEP rows. */
static void imp_step(void)
{
    uint8_t k, tx, bytespp = imp_bpp >> 3;
    uint16_t y, ty, sx, carry, len, got, px, i;
    uint32_t remaining, pixbytes;
    const uint8_t *p;
    uint8_t cr, cg, cb;
    for (k = 0; k < IMP_ROWS_PER_STEP && imp_r < imp_re; k++, imp_r++) {
        y = imp_topdown ? imp_r : imp_h - 1 - imp_r;
        ty = ((y - imp_y0) * ART_H) / imp_ch;
        if (ty != imp_band) {
            if (imp_band != 0xff)
                imp_band_done();
            imp_band = (uint8_t)ty;
        }
        imp_rows++;
        remaining = imp_stride;
        pixbytes = (uint32_t)imp_w * bytespp;
        sx = 0;
        carry = 0;
        tx = 0;
        while (remaining) {
            len = remaining > IMP_CHUNK ? IMP_CHUNK : (uint16_t)remaining;
            got = esx_f_read(imp_fh, imp_buf, len);
            if (got != len) {
                imp_fail();
                return;
            }
            remaining -= len;
            px = pixbytes ? (pixbytes > len ? len : (uint16_t)pixbytes) / bytespp : 0;
            pixbytes -= (uint32_t)px * bytespp;
            p = imp_buf;
            for (i = 0; i < px; i++, sx++) {
                if (bytespp == 1) {
                    cr = IMP_PAL[(*p) * 3 + 0];
                    cg = IMP_PAL[(*p) * 3 + 1];
                    cb = IMP_PAL[(*p) * 3 + 2];
                } else {
                    cb = p[0];
                    cg = p[1];
                    cr = p[2];
                }
                p += bytespp;
                IMP_ACC[(tx) * 3 + 0] += cr >> 2;
                IMP_ACC[(tx) * 3 + 1] += cg >> 2;
                IMP_ACC[(tx) * 3 + 2] += cb >> 2;
                carry += ART_W;
                if (carry >= imp_w) {
                    carry -= imp_w;
                    tx++;
                }
            }
        }
    }
    if (imp_r >= imp_re) {
        if (imp_band != 0xff)
            imp_band_done();
        imp_finish();
    }
}

/* The next game whose .bmp has not been imported yet (or has changed since), nearest the top of the
 * screen first, as view positions: view[first..] then wrapping. 0xff if there is none. */
static uint8_t imp_pick(uint16_t first_pos)
{
    uint8_t i, n = view_count, e, pos;
    if (!n)
        return 0xff;
    for (i = 0; i < n; i++) {
        pos = (uint8_t)((first_pos + i) % n);
        e = view[pos];
        if ((!cur.entries[e].stime && !cur.entries[e].sdate) || imp_bad[e])
            continue;
        if (art_rec[e] == 0xff || ART_STAMPS[art_rec[e] * 2] != cur.entries[e].stime ||
            ART_STAMPS[art_rec[e] * 2 + 1] != cur.entries[e].sdate)
            return e;
    }
    return 0xff;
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
                esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)art_rec[e] * ART_BYTES, ESX_SEEK_SET);
                esx_f_read(art_fh, ART_THUMB, ART_BYTES);
                l2_blit_rows((i % GRID_COLS) * CELL_W + 4, (r & 3) * CELL_H + 4, ART_W, ART_H, ART_THUMB);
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
    else if (imp_active)
        tm_text(64, 1, "importing art...", T_BAR, 16);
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
    imp_abort(); /* it indexes into cur */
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
    imp_abort();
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

/* Background work: importing pictures from .bmp files, a few rows per call, visible tiles first. */
static void imp_work(void)
{
    uint8_t e, was = imp_active;
    if (!imp_active) {
        e = imp_pick((scroll_px / CELL_H) * GRID_COLS);
        if (e == 0xff || !imp_start(e))
            return;
    } else
        imp_step();
    if (was != imp_active) /* started or finished: the header says which */
        draw_bars();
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
        imp_work();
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
