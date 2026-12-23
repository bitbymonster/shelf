/* Shelf - a launcher for the ZX Spectrum Next. See README.md and docs/RESEARCH.md.
 *
 * Scans the current directory and its subdirectories for .nex files, shows them as a grid of tiles with
 * a picture each, filters by typed text, sorts, keeps favourites, and on ENTER hands over with
 * M_EXECCMD (".run FILE").
 *
 * Keys: the Next's sixteen "extended" keys (cursors, TRUE VIDEO, INV VIDEO, GRAPH, EDIT...)
 * are read straight from NextReg 0xB0/0xB1, with NR 0x68 bit 4 set so that they no longer
 * also press the classic Spectrum key combinations (CAPS SHIFT+5 and so on). Letters are then
 * free for typing a filter. The NR 0x68 setting is put back before launching anything.
 *
 * Memory: the program sits in $8000-$DFFF and the library is in 8K pages paged through one window at
 * $E000 (far.h). Nothing may keep a pointer into the window across another far_map().
 */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <input.h>
#include <z80.h>
#include <intrinsic.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include "far.h"
#include "video.h"
#include "shelf.h"
#include "version.h"

volatile uint8_t led_hold;
static volatile uint8_t led_shown; /* the red light: lit while this counts down (frames), kept up by every write */
#define LED (led_hold = 4) /* writes to the card light the red light (a few frames each) */

#define PG_OVL 83 /* bank 41's upper half: ovl.c, assembled at $E000 and paged into the window while it runs */
#define PG_NET 82 /* bank 41's lower half: ovl3.c (zxnet and the get-art pass), the same */
#define PG_OVL2 81 /* bank 40's upper half: ovl2.c, the same */
#define MAX_ENTRIES 1024
#define MAX_DIRS 1024
#define MAX_DEPTH 4
#define SHORT_PATH_MAX 32 /* a directory's path made of 8.3 names, "A/B~1/C" */
#define NONE16 0xffffu

/* ---- extended keys (NextReg 0xB0/0xB1, active high) ---- */
#define NR_EXT_KEYS_0 0xb0
#define NR_EXT_KEYS_1 0xb1
#define NR_ULA_CONTROL 0x68
#define NR68_CANCEL_EXTENDED 0x10
#define NR_PERIPH_1 0x05 /* joystick 1's mode is bits 7-6 (low) and 3 (high): 101 is a Mega Drive pad on port $1f; 50/60 Hz and the scandoubler are in it too */
#define joy_orig (*(uint8_t *)0x52f0) /* NextReg 5 as Shelf found it (a fixed address: see IMP_VARS in shelf.h) */


/* The extended keys, with the joystick (Kempston, or a Mega Drive pad in its mode) folded in: its
 * right/left/down/up are bits 0-3 as for the arrow keys, fire is K_FIRE. */
static uint16_t ext_keys(void)
{
    uint8_t j = z80_inp(0x1f);
    uint16_t k;
    if (j == 0xff) /* nothing there: the bus floats */
        j = 0;
    k = (((uint16_t)ZXN_READ_REG(NR_EXT_KEYS_1) << 8) | (ZXN_READ_REG(NR_EXT_KEYS_0) & 0x0f)) | (j & 0x1f);
    if (!(j & 0x10)) { /* the second and third buttons (a Mega Drive pad's C and A) stand for EXTEND and TRUE VIDEO: the heart, and the sort. A plain stick in
                        * that mode reads its one button as both B and A: with fire down they are not taken. */
        if (j & 0x20)
            k |= K_EXTEND;
        if (j & 0x40)
            k |= K_TRUE_VIDEO;
    }
    return k;
}

static void keys_take_over(void)
{
    joy_orig = ZXN_READ_REG(NR_PERIPH_1); /* the joystick as a Mega Drive pad: B, C, A and START are bits 4-7 of port $1f; given back before a game */
    ZXN_WRITE_REG(NR_PERIPH_1, (joy_orig & 0x37) | 0x48);
    ZXN_WRITE_REG(NR_ULA_CONTROL, ZXN_READ_REG(NR_ULA_CONTROL) | NR68_CANCEL_EXTENDED);
}

static void keys_give_back(void)
{
    ZXN_WRITE_REG(NR_PERIPH_1, joy_orig);
    ZXN_WRITE_REG(NR_ULA_CONTROL, ZXN_READ_REG(NR_ULA_CONTROL) & ~NR68_CANCEL_EXTENDED);
}

/* ---- bit sets, one bit per entry ---- */
#define BIT_GET(a, i) ((a)[(i) >> 3] & (1 << ((i) & 7)))
#define BIT_SET(a, i) ((a)[(i) >> 3] |= (1 << ((i) & 7)))
#define BIT_CLR(a, i) ((a)[(i) >> 3] &= ~(1 << ((i) & 7)))

/* 16-bit hash of a name, case-folded: a quick way to rule out most title comparisons. */
static uint16_t hash16(const char *s)
{
    uint16_t h = 0x1505;
    uint8_t c;
    for (; (c = (uint8_t)*s) != 0; s++) {
        if (c >= 'a' && c <= 'z')
            c -= 32;
        h = (h << 5) - h + c;
    }
    return h;
}

/* ---- the library ----
 * Entries are 64-byte records in the entry pages (far.h), 128 to a page. Two tables exist: `cur`, what
 * is on screen (loaded from the cache at start-up), and `nxt`, the rescan being built a directory at a
 * time. When the rescan differs it simply becomes `cur`: only the page numbers swap. The fields
 * from `last` to `art` (and `spare`) belong to the running program (history, atlas record) and are filled in by
 * attach_all(); the others come from the scan and are what is saved in the cache and compared. */
struct entry {
    char title[LFN_SHOW + 1];       /*  0 long name, for display (".nex" removed) */
    uint16_t dir;                   /* 31 index into the folder table */
    uint16_t last, count;           /* 33 launch history */
    uint16_t art;                   /* 37 atlas record, NONE16 = none */
    uint16_t rank;                  /* 39 place in the alphabetical order of titles (rank_all); saved in the cache */
    char file[9];                   /* 41 8.3 name without ".nex", what is launched */
    uint16_t stime, sdate;          /* 50 time and date of a .bmp beside it with the same name; 0, 0 = none */
    uint32_t key;                   /* 54 hash of "folder/FILE.NEX" (the history is kept under it) */
    uint16_t h16;                   /* 58 hash16 of the title */
    uint16_t fdate;                 /* 60 the NEX file's own date (FAT format) */
    uint16_t spare;                 /* 62 run time, from shelf.cus and the history: see SP_ in shelf.h */
};
struct skey { /* the first part of an entry: what sorting looks at */
    char title[LFN_SHOW + 1];
    uint16_t dir;
    uint16_t last, count, art, rank;
};
#define DYN_OFF 33 /* last, count, art: 6 bytes of run-time state (and spare, below) */
#define DYN_LEN 6
typedef char assert_entry_size[sizeof(struct entry) == 64 ? 1 : -1];
typedef char assert_skey_size[sizeof(struct skey) == 41 ? 1 : -1];

/* Scratch buffers in the unused ULA bitmap ($4000-$57ff; the ULA is off), which keeps them out of the
 * program's own memory, where every byte counts. The thumbnail takes $4000-$4a1f, the importer's
 * palette and sums $5320-$57cf. The rest is here; none of these is used across a call to another user. */
#define imp_ent (*(struct entry *)0x4bb0)  /* 64: the game being imported (a copy: the scan cannot change it) */
#define te (*(struct entry *)0x4bf0)       /* 64: draw_tile, scan_same */
#define be (*(struct entry *)0x4c30)       /* 64: draw_bars, scan_same */
#define art_done ((uint8_t *)0x4df0)       /* 128: bit set: its thumbnail is on screen in the ring */
#define sbuf ((char *)0x4f00)              /* 32: a file name's stem (find_sidecar, pair_one), a title (attach_all, imp_finish) */
#define tbuf ((char *)0x4f20)              /* 32: cmp_title */
#define ne (*(struct entry *)0x4f70)       /* 64: add_entry */
#define le (*(struct entry *)0x4fb0)       /* 64: launch */
#define ldbuf ((char *)0x4ff0)             /* 32: launch's folder path */
#define cmdbuf ((char *)0x5010)            /* 18: launch's command */
#define fbuf ((char *)0x4d1c)             /* FILTER_MAX + 1: what is typed to narrow the list (zeroed at start) */
#define home ((char *)0x5030)              /* 48: the folder Shelf started in; a failed launch may leave us elsewhere */
#define scan_path ((char *)0x5060)         /* 32: the folder being scanned */

/* The folders found, in two sets of eight pages (cur and nxt, as with the entries): four of 8.3 paths, 32 bytes
 * apiece ([0] is "."), 256 to a page; and four for the long names, shown in the footer. The first of those has
 * a header (bytes used, u16; the count of folders, u16) and a table of offsets (u16 each, 0 = none kept) into the
 * text after it, long paths like "Games/Ultima V"; a path never straddles a page. */
#define POOL_TEXT (4 + MAX_DIRS * 2)
#define POOL_PGS 4
#define POOL_MAX (POOL_PGS * 8192u)
#define LONG_SHOW 60 /* columns of a long path kept: what the footer has room for */
static const uint8_t dpgs[2][8] = {{84, 85, 86, 87, 88, 89, 90, 91}, {92, 93, 94, 95, 75, 76, 77, 78}};

uint8_t base_cur = PG_ENT_A, base_nxt = PG_ENT_B;
static uint8_t dirs_cur = 0, dirs_nxt = 1; /* which set of folder pages */
uint16_t cur_count; /* (read by src/pick.c too) */
static uint16_t nxt_count;
#define scan_pos (*(uint16_t *)0x57e6)
static uint8_t scanning;
static uint8_t first; /* the first start: nothing kept from an earlier run (the server's pictures are fetched once the scan is done) */

static struct entry *ent_ptr(uint8_t base, uint16_t i) /* in the window: use at once */
{
    far_map((uint8_t)(base + (i >> 7)));
    return (struct entry *)(FAR_WIN + ((i & 127) << 6));
}

static void ent_get(uint8_t base, uint16_t i, struct entry *dst)
{
    memcpy(dst, ent_ptr(base, i), sizeof *dst);
}

static uint8_t *dpg(uint8_t s, uint8_t k) /* page k of folder set s */
{
    far_map(dpgs[s][k]);
    return FAR_WIN;
}

#define ppage(s) dpg(s, 4) /* the long names' first page: header and offsets */

static uint16_t dcount(uint8_t s)
{
    return ((uint16_t *)(ppage(s) + 2))[0];
}

static void set_dcount(uint8_t s, uint16_t n)
{
    ((uint16_t *)(ppage(s) + 2))[0] = n;
}

static void dirset_init(uint8_t s)
{
    uint8_t *p = dpg(s, 0);
    strcpy((char *)p, ".");
    p = ppage(s);
    memset(p, 0, POOL_TEXT);
    *(uint16_t *)p = POOL_TEXT;
    ((uint16_t *)p)[1] = 1;
}

static char *dir_at(uint8_t s, uint16_t d) /* folder d's short path, in the window */
{
    return (char *)dpg(s, d >> 8) + ((d & 255) << 5);
}

static void dir_path(uint8_t s, uint16_t d, char *out)
{
    strcpy(out, dir_at(s, d));
}

/* The folder as the Browser shows it (long names), or its short path if none was kept. `out` holds LONG_SHOW + 1. */
static void dir_long(uint8_t s, uint16_t d, char *out)
{
    uint16_t o = ((uint16_t *)(ppage(s) + 4))[d];
    if (o)
        strcpy(out, (char *)dpg(s, 4 + (o >> 13)) + (o & 8191));
    else
        dir_path(s, d, out);
}

/* One F_READDIR entry in "LFN and short" mode: attr, long name, short name, then time, date, size. */
/* In the ULA bitmap area, out of the way of the stack: the vector table is at $5B00-$5C5F, this is $5D00-$5E1F, the content map starts at $6000. */
#define EBUF_SIZE (1 + 261 + 13 + 8 + 4)

uint8_t ends_with(const char *s, const char *ext) /* ext: "nex" */
{
    size_t n = strlen(s);
    return n > 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == ext[0] && (s[n - 2] | 0x20) == ext[1] &&
           (s[n - 1] | 0x20) == ext[2];
}

/* A game's key: a hash of "folder/FILE.NEX" (djb2, case-folded, never 0); `dir` is "" for the top folder. In ovl.c. */
uint32_t ov_entry_key(const char *dir, const char *file);
static uint32_t entry_key(const char *dir, const char *file)
{
    far_map(PG_OVL);
    return ov_entry_key(dir, file);
}

/* ---- scanning ---- */
#define root_art (*(uint16_t *)0x57e8) /* the top art folder (scanned last) */
static uint8_t art_last; /* whether it is now its turn */
static void scan_long(uint16_t n, const char *lfn); /* below */
static void add_dir(const char *parent, const char *name, uint8_t depth, const char *lfn)
{
    uint16_t n = dcount(dirs_nxt);
    char *p;
    if (n >= MAX_DIRS || depth > MAX_DEPTH)
        return;
    p = dir_at(dirs_nxt, n);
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
    set_dcount(dirs_nxt, n + 1);
    if (parent[0] == '.' && !parent[1] && !strcasecmp(name, "ART"))
        root_art = n; /* the art folder at the top: scanned last, once every game is known */
    scan_long(n, lfn);
}

/* A file name's stem as a title: "ManicMiner" becomes "Manic Miner" (a space before an upper case letter that
 * follows a lower case one, or ends a run of capitals: "HTMLPage" is "HTML Page"). A name that has spaces
 * already is left alone. "manic_miner" (snake case, no spaces) becomes "Manic Miner": underscores are spaces and each word
 * gets a capital. The pictures' names go through it too, so "ManicMiner.bmp" still finds its game. */
void camel(char *d, const char *s, uint8_t n); /* pick.c */
uint8_t imp_open_nex(uint32_t *off);
uint8_t imp_open_bmp(uint32_t *offp);
uint8_t imp_open_sl2(uint32_t *offp);
uint8_t imp_step(void);
void dlg_rect(void);
void ov_bars(uint8_t foot);
uint8_t ov_matches(const char *f, const char *title);
void ov_data_dir(const char *dir, char *buf);
void grp_next(void);
void grp_account(uint8_t keep);
static void camel_in(char *d, const char *s, uint8_t n)
{
    far_map(PG_PICK);
    camel(d, s, n);
}

#define scan_first (*(uint16_t *)0x57ea) /* the first entry of the folder being scanned */
static void add_entry(uint16_t d, const char *dpath, const char *lfn, const char *sfn)
{
    size_t n = strlen(lfn) - 4;
    uint16_t j;
    memset(&ne, 0, sizeof ne);
    camel_in(ne.title, lfn, n);
    memcpy(ne.file, sfn, strlen(sfn) - 4); /* without ".NEX" */
    ne.fdate = sfn[strlen(sfn) + 4] << 8 | (uint8_t)sfn[strlen(sfn) + 3]; /* readdir: time, then date, after the names */
    ne.dir = d;
    ne.art = NONE16;
    ne.key = entry_key(d ? dpath : "", sfn);
    for (j = scan_first; j < nxt_count; j++) /* the same file listed twice is one game (the key is its folder and file) */
        if (ent_ptr(base_nxt, j)->key == ne.key)
            return;
    ne.h16 = hash16(ne.title);
    memcpy(ent_ptr(base_nxt, nxt_count), &ne, sizeof ne);
    nxt_count++;
}

/* The folder's .bmp files, matched to the games just found in it (entries first..nxt_count-1) by long
 * name. The folder is read a second time for them, since readdir order is arbitrary and a picture may
 * be listed before its game; a hash of the name keeps the search cheap. */
#define ART_FLAG 0x8000u /* in an entry's sdate: its picture is in an art folder, not beside it (years past 2087 do not occur) */
static uint16_t pair_dir = NONE16; /* only entries of this folder; NONE16 = any */
static uint8_t scan_phase, scan_sl2;
#define pair_flag (*(uint16_t *)0x57ec)
static void pair_one(uint16_t first)
{
    char *stem = sbuf;
    const char *lfn = (const char *)ebuf + 1;
    const char *sfn = lfn + strlen(lfn) + 1;
    const uint8_t *tp = (const uint8_t *)sfn + strlen(sfn) + 1; /* time, date */
    uint16_t hs, j;
    struct entry *e;
    uint8_t sl2 = ends_with(lfn, "sl2");
    if ((ebuf[0] & ESX_DIR_A_DIR) || (!sl2 && !ends_with(lfn, "bmp")))
        return;
    if (sl2 != (scan_phase == 2)) { /* phase 1 pairs the .bmp files, phase 2 the .sl2 files of the games still without */
        if (sl2)
            scan_sl2 = 1;
        return;
    }
    camel_in(stem, lfn, strlen(lfn) - 4);
    hs = hash16(stem);
    for (j = first; j < nxt_count; j++) {
        e = ent_ptr(base_nxt, j);
        if (e->h16 == hs && !e->stime && !e->sdate && (pair_dir == NONE16 || e->dir == pair_dir) && !strcasecmp(e->title, stem)) {
            e->stime = tp[0] | (tp[1] << 8);
            e->sdate = (tp[2] | (tp[3] << 8)) | pair_flag;
            break;
        }
    }
}

/* A rescan is done in small steps (SCAN_BATCH directory entries per call, one folder after another), so
 * a folder of a thousand games never holds the main loop for more than a moment. The directory handle
 * stays open between steps (scan_h). Phase 0 reads the folder, phase 1 reads it again for the .bmp files. */
#define SCAN_BATCH 12
static uint8_t scan_h = 0xff, scan_depth, scan_bmps;

static void scan_abort(void)
{
    if (scan_h != 0xff)
        esx_f_closedir(scan_h);
    scan_h = 0xff;
}

/* Keep folder n's long path: its parent's (the folder being scanned), a slash, its own long name. */
static void scan_long(uint16_t n, const char *lfn)
{
    char *lb = (char *)bounce;
    uint8_t *p;
    uint16_t l, used;
    lb[0] = 0;
    if (scan_pos) {
        dir_long(dirs_nxt, scan_pos, lb);
        strcat(lb, "/");
    }
    for (l = strlen(lb); *lfn && l < LONG_SHOW;)
        lb[l++] = *lfn++;
    lb[l++] = 0;
    p = ppage(dirs_nxt);
    used = *(uint16_t *)p;
    if ((used & 8191) + l > 8192) /* the next page */
        used = (used + 8191) & ~8191;
    if ((uint32_t)used + l <= POOL_MAX) {
        memcpy(dpg(dirs_nxt, 4 + (used >> 13)) + (used & 8191), lb, l);
        p = ppage(dirs_nxt);
        ((uint16_t *)(p + 4))[n] = used;
        *(uint16_t *)p = used + l;
    }
}

static void scan_begin(void)
{
    scan_abort();
    dirset_init(dirs_nxt);
    nxt_count = 0;
    scan_pos = 0;
    root_art = art_last = 0;
    scanning = 1;
}

static void scan_next_dir(void)
{
    scan_abort();
    if (art_last) { /* the top art folder was the last thing to do: the folders after it were scanned long ago */
        scanning = 0;
        return;
    }
    scan_pos++;
    if (scan_pos == root_art && !art_last)
        scan_pos++;
    if (scan_pos >= dcount(dirs_nxt)) {
        if (root_art && !art_last) { /* now the top art folder, against all the games */
            art_last = 1;
            scan_pos = root_art;
        } else
            scanning = 0;
    }
}

static void scan_step(void)
{
    uint8_t n = SCAN_BATCH;
    if (scan_h == 0xff) { /* start the next folder */
        const char *q;
        dir_path(dirs_nxt, scan_pos, scan_path);
        scan_depth = scan_pos != 0;
        for (q = scan_path; *q; q++)
            if (*q == '/')
                scan_depth++;
        scan_first = nxt_count;
        scan_bmps = scan_sl2 = 0;
        scan_phase = 0;
        pair_dir = NONE16;
        pair_flag = 0;
        q = strrchr(scan_path, '/');
        if (!strcasecmp(q ? q + 1 : scan_path, "ART")) { /* an art folder: its pictures go to the games of its parent */
            scan_phase = 1;
            scan_first = 0;
            pair_flag = ART_FLAG;
            if (q) { /* ...in that folder only; the top one pairs with every game */
                char *t = (char *)bounce;
                uint16_t d, nd = dcount(dirs_nxt);
                for (d = 0; d < nd; d++) {
                    dir_path(dirs_nxt, d, t);
                    if (strlen(t) == (size_t)(q - scan_path) && !strncmp(t, scan_path, q - scan_path))
                        pair_dir = d;
                }
            }
        }
        scan_h = esx_f_opendir_ex(scan_path, OPENDIR_LFN_AND_SHORT);
        if (scan_h == 0xff)
            scan_next_dir();
        return;
    }
    while (n--) {
        if (esx_f_readdir(scan_h, ebuf) <= 0) { /* end of the folder */
            esx_f_closedir(scan_h);
            scan_h = 0xff;
            if ((scan_phase == 0 && scan_bmps && nxt_count > scan_first) || (scan_phase == 1 && scan_sl2)) {
                scan_phase++; /* the folder is read again: for its .bmp files, then for .sl2 files */
                scan_h = esx_f_opendir_ex(scan_path, OPENDIR_LFN_AND_SHORT);
            }
            if (scan_h == 0xff)
                scan_next_dir();
            return;
        }
        if (scan_phase) {
            pair_one(scan_first);
        } else {
            const char *lfn = (const char *)ebuf + 1;
            const char *sfn = lfn + strlen(lfn) + 1;
            if (lfn[0] == '.') /* . and .. (and hidden dotfiles) */
                continue;
            if (ebuf[0] & ESX_DIR_A_DIR)
                add_dir(scan_path, sfn, scan_depth + 1, lfn);
            else if (nxt_count < MAX_ENTRIES && ends_with(lfn, "nex") && strcasecmp(sfn, "shelf.nex"))
                add_entry(scan_pos, scan_path, lfn, sfn);
            else if (ends_with(lfn, "bmp") || ends_with(lfn, "sl2"))
                scan_bmps = 1;
        }
    }
}

/* ---- the cache file ----
 * shelf.idx sits in the folder Shelf was started from: a header, the folder table, then the entries.
 * A reset can land at any time and FAT has no journal, so it is only ever a cache: bad or missing
 * means rescan. Only written when it changed. */
static const char IDX_NAME[] = "shelf.d/shelf.idx", F_DAT[] = "shelf.d/shelf.dat", F_CUS[] = "shelf.d/shelf.cus", F_ART[] = "shelf.d/shelf.art";
struct idx_head {
    char magic[4];  /* "SHX7" */
    uint16_t esize; /* sizeof(struct entry): a rebuilt Shelf with a new layout ignores an old file */
    uint16_t count;
    uint16_t pool;  /* bytes of the long-name pool in use */
    uint16_t ndirs;
};

static void go_home(void)
{
    esx_f_chdir(home);
}

/* Read or write `len` bytes of page `pg` from `off`, 4K at a time: a transfer must not run up to the very
 * top of memory ($E000 + 8192 wraps to 0), and half a page is as quick as a whole one. */
static uint8_t far_io(uint8_t h, uint8_t pg, uint16_t off, uint16_t len, uint8_t write)
{
    uint16_t n;
    while (len) {
        n = len > 4096 ? 4096 : len;
        far_map(pg);
        if (write)
            LED;
        if ((write ? esx_f_write(h, FAR_WIN + off, n) : esx_f_read(h, FAR_WIN + off, n)) != n)
            return 0;
        off += n;
        len -= n;
    }
    return 1;
}

/* `count` records of `size` bytes, `per` to a page, in consecutive pages from `base`, to or from the file. */
static uint8_t blk_io(uint8_t h, uint8_t base, uint16_t count, uint16_t per, uint8_t size, uint8_t write)
{
    uint16_t i, n;
    for (i = 0; i < count; i += n, base++) {
        n = count - i < per ? count - i : per;
        if (!far_io(h, base, 0, n * size, write))
            return 0;
    }
    return 1;
}
#define ent_io(h, count, write) blk_io(h, base_cur, count, 128, 64, write)

/* A folder set's paths (32 bytes each) and its pool (`pool` bytes of it), page by page. */
static uint8_t dirs_io(uint8_t h, uint8_t s, uint16_t nd, uint16_t pool, uint8_t write)
{
    uint8_t k;
    uint16_t n;
    for (k = 0; k < 4 && nd; k++, nd -= n) {
        n = nd > 256 ? 256 : nd;
        if (!far_io(h, dpgs[s][k], 0, n << 5, write))
            return 0;
    }
    for (k = 0; k < POOL_PGS && pool; k++, pool -= n) {
        n = pool > 8192 ? 8192 : pool;
        if (!far_io(h, dpgs[s][4 + k], 0, n, write))
            return 0;
    }
    return 1;
}

static void idx_load(void)
{
    struct idx_head hd;
    uint8_t h = esx_f_open(IDX_NAME, ESX_MODE_R | ESX_MODE_OPEN_EXIST), ok = 0;
    cur_count = 0;
    dirset_init(dirs_cur);
    if (h == 0xff)
        return;
    if (esx_f_read(h, &hd, sizeof hd) == sizeof hd && !memcmp(hd.magic, "SHX7", 4) && hd.esize == sizeof(struct entry) &&
        hd.count <= MAX_ENTRIES && hd.ndirs && hd.ndirs <= MAX_DIRS && hd.pool >= POOL_TEXT) {
        ok = dirs_io(h, dirs_cur, hd.ndirs, hd.pool, 0) && ent_io(h, hd.count, 0);
        set_dcount(dirs_cur, hd.ndirs);
    }
    esx_f_close(h);
    if (ok)
        cur_count = hd.count;
    else
        dirset_init(dirs_cur);
}

static void idx_save(void)
{
    struct idx_head hd;
    uint8_t h;
    go_home();
    h = esx_f_open(IDX_NAME, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    memcpy(hd.magic, "SHX7", 4);
    hd.esize = sizeof(struct entry);
    hd.count = cur_count;
    hd.ndirs = dcount(dirs_cur);
    hd.pool = *(uint16_t *)ppage(dirs_cur);
    esx_f_write(h, &hd, sizeof hd);
    dirs_io(h, dirs_cur, hd.ndirs, hd.pool, 1);
    ent_io(h, cur_count, 1);
    esx_f_close(h);
}

/* Before handing over: is the file still where the cache says? */
static uint8_t still_there(const struct entry *e)
{
    char *path = pbuf;
    struct esx_stat st;
    path[0] = 0;
    if (e->dir) {
        dir_path(dirs_cur, e->dir, path);
        strcat(path, "/");
    }
    strcat(path, e->file);
    strcat(path, ".nex");
    return !esx_f_stat(path, &st);
}

/* ---- launch history ----
 * shelf.dat: per-game last-launched and launch count (NEX programs don't return, so there is no
 * play time), favourites, plus the sort order. Separate from shelf.idx so a rescan never touches it;
 * written just before a launch, which is when it changes. Keyed by the game's hash (entry_key), which
 * keeps a record to 9 bytes. The records are in their own page; the header is here.
 * Files: "SHL3" (below) and the older "SHL2" (the same header with a one-byte count, 64 records at most). */
#define MAX_STATE 1024
struct rec {
    uint32_t key;
    uint16_t last; /* launch sequence number; 0 = never */
    uint16_t count;
    uint8_t fav; /* 1 = favourite: pinned to the top of the list */
    uint16_t date; /* FAT date of the last launch, 0 if the clock looked unset */
};
#define REC_SIZE 11
struct state_head {
    char magic[4]; /* "SHL3" */
    uint16_t seq;
    uint16_t n;
    uint8_t sort, rev;
};
static struct state_head st;

enum { SORT_NAME, SORT_RECENT, SORT_PLAYED, SORT_FOLDER, SORT_ADDED, SORT_N };
static const char *const sort_names[SORT_N] = {"name", "recently played", "most played", "folder", "recently added"};
static uint8_t sort_mode, sort_rev;

#define REC_PER_PG 512 /* 5632 bytes of a page: the records are in two pages */
static struct rec *recp(uint16_t i) /* record i, in the window */
{
    far_map(PG_STATE + (i >> 9));
    return (struct rec *)FAR_WIN + (i & (REC_PER_PG - 1));
}

/* A hash table over the records (slot -> record number, 0xffff = empty), in a page of its own: a lookup is a
 * few probes instead of a scan, which matters when attach_all asks once per game. */
#define ST_SLOTS 2048
static void rec_hash_add(uint16_t i, uint32_t key)
{
    uint16_t *t, h = (uint16_t)key & (ST_SLOTS - 1);
    far_map(PG_STATEH);
    t = (uint16_t *)FAR_WIN;
    while (t[h] != NONE16)
        h = (h + 1) & (ST_SLOTS - 1);
    t[h] = i;
}

static void rec_hash_build(void)
{
    uint16_t i;
    far_map(PG_STATEH);
    memset(FAR_WIN, 0xff, ST_SLOTS * 2);
    for (i = 0; i < st.n; i++)
        rec_hash_add(i, recp(i)->key);
}

static struct rec *find_rec(uint32_t key) /* in the window: use at once */
{
    uint16_t h = (uint16_t)key & (ST_SLOTS - 1), i;
    struct rec *r;
    for (;;) {
        far_map(PG_STATEH);
        i = ((uint16_t *)FAR_WIN)[h];
        if (i == NONE16)
            return 0;
        r = recp(i);
        if (r->key == key)
            return r;
        h = (h + 1) & (ST_SLOTS - 1);
    }
}

#define rec_io(h, n, write) blk_io(h, PG_STATE, n, REC_PER_PG, REC_SIZE, write)

static void state_load(void)
{
    uint8_t h = esx_f_open(F_DAT, ESX_MODE_R | ESX_MODE_OPEN_EXIST), hd[10];
    uint16_t n = 0, ok = 0;
    memset(&st, 0, sizeof st);
    rec_hash_build(); /* empty */
    if (h == 0xff)
        return;
    if (esx_f_read(h, hd, 10) == 10 && !memcmp(hd, "SHL4", 4)) {
        st.seq = hd[4] | (hd[5] << 8);
        n = hd[6] | (hd[7] << 8);
        st.sort = hd[8];
        st.rev = hd[9];
        if (n <= MAX_STATE)
            ok = rec_io(h, n, 0);
    }
    esx_f_close(h);
    if (!ok) {
        memset(&st, 0, sizeof st);
        return;
    }
    st.n = n;
    rec_hash_build();
    if (st.sort < SORT_N) {
        sort_mode = st.sort;
        sort_rev = st.rev & 1;
        if ((st.rev >> 1) <= GRP_NONE)
            grp_f = st.rev >> 1; /* the tag shown last time (dropped by rebuild_view if nobody has it now) */
    }
}

static void state_save(void)
{
    uint8_t h;
    memcpy(st.magic, "SHL4", 4);
    st.sort = sort_mode;
    st.rev = sort_rev | (grp_f << 1);
    go_home();
    h = esx_f_open(F_DAT, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    esx_f_write(h, &st, sizeof st);
    rec_io(h, st.n, 1);
    esx_f_close(h);
}

/* The record for a game, made if it has none. When the table is full the one launched longest ago
 * goes, but never a favourite. */
static struct rec *rec_for(uint32_t key)
{
    struct rec *r = find_rec(key);
    uint16_t i, v = NONE16, best = 0;
    uint8_t added = 0;
    if (r)
        return r;
    if (st.n < MAX_STATE) {
        v = st.n++;
        added = 1;
    } else {
        for (i = 0; i < st.n; i++) {
            r = recp(i);
            if (!r->fav && (v == NONE16 || r->last < best))
                v = i, best = r->last;
        }
        if (v == NONE16)
            v = 0; /* all favourites: the table is full of them, so lose the first */
    }
    r = recp(v);
    memset(r, 0, sizeof *r);
    r->key = key;
    if (added)
        rec_hash_add(v, key);
    else
        rec_hash_build(); /* a record was replaced: its old key is still in the table */
    return recp(v);
}

/* A FAT date (year - 1980 in bits 15-9, month, day) that could be real: from 1980 + min_y, not an unset clock's. */
static uint8_t sane_date(uint16_t d, uint8_t min_y)
{
    uint8_t m = (d >> 5) & 15;
    return (d >> 9) >= min_y && (d >> 9) < 120 && m >= 1 && m <= 12 && (d & 31) >= 1;
}

/* Record a launch: last-launched is a running number (what the sort uses), plus the date if the clock is set. */
static void note_launch(uint32_t key)
{
    struct rec *r = rec_for(key);
    struct dos_tm now;
    r->last = ++st.seq;
    r->count++;
    r->date = 0;
    if (!esx_m_getdate(&now) && sane_date(now.date, 40)) /* only if the clock looks set: from 2020 on */
        r->date = now.date;
    state_save();
}

/* ---- customisations ----
 * shelf.cus: what the edit screen sets per game, kept under the game's key (as the history is): a panel
 * colour, which window of the picture to take (crop) and a display name. Up to MAX_CUS games, in their own
 * page. attach_all copies colour, crop and "has a name" into each entry's `spare`. */
#define MAX_CUS 1024
#define CUS_PER_PG 73 /* records of 112 bytes in a page (8176 of 8192 bytes) */
#define SAVE_SYS 7680 /* in page PG_CUS: the system variables the interrupt table overwrites (rt_start) */
static uint16_t cus_n;
uint8_t grp_f, gtyping; /* the groups: members of each, the one shown, and the dialog's typing */

/* what attach_all and the dialog put in an entry's `spare` */
static uint16_t cus_flags(const struct cus *c)
{
    return c->colour | (c->name[0] ? SP_NAME : 0) | (c->pic[0] == 2 ? SP_NOPIC : c->pic[0] ? SP_PIC : 0) | ((uint16_t)c->group << 5) | (c->crop | c->cx | c->zoom ? SP_WIN : 0);
}

static struct cus *cus_at(uint16_t i)
{
    far_map((uint8_t)(PG_CUSR + i / CUS_PER_PG));
    return (struct cus *)(FAR_WIN + (i % CUS_PER_PG) * sizeof(struct cus));
}

/* The records are found by a hash table of 2048 slots (record number + 1, 0 = empty) in a page of its own. */
static void cus_hash_add(uint16_t i, uint32_t key)
{
    uint16_t *t, h = (uint16_t)key & 2047;
    far_map(PG_CUSH);
    t = (uint16_t *)FAR_WIN;
    while (t[h])
        h = (h + 1) & 2047;
    t[h] = i + 1;
}

static void cus_hash_build(void)
{
    uint16_t i;
    far_map(PG_CUSH);
    memset(FAR_WIN, 0, 4096);
    for (i = 0; i < cus_n; i++)
        cus_hash_add(i, cus_at(i)->key);
}

static struct cus *cus_find(uint32_t key) /* in the window: use at once */
{
    uint16_t h = (uint16_t)key & 2047, v;
    struct cus *c;
    if (!cus_n)
        return 0;
    for (;;) {
        far_map(PG_CUSH);
        v = ((uint16_t *)FAR_WIN)[h];
        if (!v)
            return 0;
        c = cus_at(v - 1);
        if (c->key == key)
            return c;
        h = (h + 1) & 2047;
    }
}

/* shelf.cus: "SHC4", u16 count, the groups' names, the records. */
#define cus_io(h, write) blk_io(h, PG_CUSR, cus_n, CUS_PER_PG, sizeof(struct cus), write)

static void cus_load(void)
{
    uint8_t h = esx_f_open(F_CUS, ESX_MODE_R | ESX_MODE_OPEN_EXIST), hd[6];
    uint16_t n;
    cus_n = 0;
    if (h == 0xff)
        return;
    if (esx_f_read(h, hd, 6) == 6 && !memcmp(hd, "SHC4", 4) && esx_f_read(h, gnames, GROUPS * GNAME) == GROUPS * GNAME) {
        n = hd[4] | (hd[5] << 8);
        if (n && n <= MAX_CUS) {
            cus_n = n;
            if (!cus_io(h, 0))
                cus_n = 0;
            if (cus_n)
                cus_hash_build();
        }
    }
    esx_f_close(h);
}

static void cus_save(void)
{
    uint8_t h;
    go_home();
    h = esx_f_open(F_CUS, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    esx_f_write(h, "SHC4", 4);
    esx_f_write(h, &cus_n, 2);
    esx_f_write(h, gnames, GROUPS * GNAME);
    cus_io(h, 1);
    esx_f_close(h);
}

/* ---- thumbnails ----
 * shelf.art is the atlas: one 72x36 picture per game, which Shelf reads and, from .bmp files beside
 * the games, also builds. Layout:
 *     0      "SAR4", u16 count, u8 72, u8 36
 *     8      ART_MAX titles, 32 bytes each: the game's file name without ".nex", padded with NULs
 *     32776  ART_MAX stamps, 4 bytes each: time and date of the .bmp the picture came from (0 = unknown)
 *     36872  ART_MAX pictures of 72*36 bytes, row by row, one byte RRRGGGBB each
 * The tables have fixed room so an import only appends a picture and then updates the table: the
 * count is written last, so a reset part-way through just loses that one picture.
 * Shelf keeps the titles and stamps in pages (far.h) with a hash table over the titles; a picture is
 * read when it is shown, through a buffer in the ULA bitmap area ($4000-$57FF): the ULA is off. */
/* In the stamp page: stamps (2 words each) from 0, then the 16-bit hash of each title from ART_H16. */
#define ART_H16 4096
#define ART_HASH 2048 /* slots in the hash table page; a slot holds record+1, 0 = empty */
uint8_t art_fh = 0xff;
static uint16_t art_count;
static uint8_t imp_idle;                  /* nothing to import: no need to look again until something changes */

static char *art_title(uint16_t j) /* in the window */
{
    far_map((uint8_t)(PG_ART_T + (j >> 8)));
    return (char *)(FAR_WIN + ((j & 255) << 5));
}

static uint16_t *art_stamp(uint16_t j) /* in the window */
{
    far_map(PG_ART_S);
    return (uint16_t *)(FAR_WIN + (j << 2));
}

static void art_hash_add(uint16_t j, uint16_t h)
{
    uint16_t *tab, i = h & (ART_HASH - 1);
    far_map(PG_ART_S);
    ((uint16_t *)(FAR_WIN + ART_H16))[j] = h;
    far_map(PG_ART_H);
    tab = (uint16_t *)FAR_WIN;
    while (tab[i])
        i = (i + 1) & (ART_HASH - 1);
    tab[i] = j + 1;
}

/* A game's name in the atlas: its title and four hex digits of its key (its folder and file), so that two games with the same title,
 * in different folders, have a picture each. At most 31 characters. */
static void art_key(const struct entry *e, char *out)
{
    uint8_t n = strlen(e->title), i;
    uint16_t k = (uint16_t)e->key;
    if (n > 26)
        n = 26;
    memcpy(out, e->title, n);
    out[n++] = '~';
    for (i = 0; i < 4; i++, k <<= 4)
        out[n++] = "0123456789abcdef"[k >> 12];
    out[n] = 0;
}

static uint16_t art_find(const char *title, uint16_t h)
{
    uint16_t i = h & (ART_HASH - 1), v;
    for (;;) {
        far_map(PG_ART_H);
        v = ((uint16_t *)FAR_WIN)[i];
        if (!v)
            return NONE16;
        far_map(PG_ART_S);
        if (((uint16_t *)(FAR_WIN + ART_H16))[v - 1] == h && !strcasecmp(title, art_title(v - 1)))
            return v - 1;
        i = (i + 1) & (ART_HASH - 1);
    }
}

static void art_reset_tables(void)
{
    far_map(PG_ART_H);
    memset(FAR_WIN, 0, ART_HASH * 2);
    far_map(PG_ART_S);
    memset(FAR_WIN, 0, 8192);
    art_count = 0;
}

static void art_open(void)
{
    uint8_t hd[8], p;
    uint16_t j, left, chunk;
    struct esx_stat st;
    go_home();
    art_reset_tables();
    imp_idle = 0;
    art_fh = esx_f_open(F_ART, ESX_MODE_RW | ESX_MODE_OPEN_EXIST);
    if (art_fh == 0xff)
        return;
    j = 0;
    if (esx_f_read(art_fh, hd, 8) != 8 || memcmp(hd, "SAR4", 4) || hd[6] != ART_W || hd[7] != ART_H ||
        (j = hd[4] | (hd[5] << 8)) > ART_MAX)
        goto bad;
    /* a picture appended but never flushed (the card was pulled or the machine reset) is not in the file: its title is */
    if (!esx_f_fstat(art_fh, &st))
        while (j && st.size < ART_DATA_OFF + (uint32_t)j * ART_BYTES)
            j--;
    for (p = 0, left = j; left; p++, left -= chunk) {
        chunk = left > 128 ? 128 : left; /* half a page at a time: see ent_io */
        far_map(PG_ART_T + (p >> 1));
        if (esx_f_read(art_fh, FAR_WIN + ((p & 1) << 12), chunk * ART_TITLE) != chunk * ART_TITLE)
            goto bad;
    }
    esx_f_seek(art_fh, ART_STAMPS_OFF, ESX_SEEK_SET);
    far_map(PG_ART_S);
    if (esx_f_read(art_fh, FAR_WIN, j * 4) != j * 4)
        goto bad;
    for (art_count = 0; art_count < j; art_count++)
        art_hash_add(art_count, hash16(art_title(art_count)));
    return;
bad:
    esx_f_close(art_fh);
    art_fh = 0xff;
    art_reset_tables();
}

/* Make an empty atlas, the first time there is something to put in it. */
static void art_create(void)
{
    uint32_t left = ART_DATA_OFF - 8;
    uint16_t n;
    go_home();
    art_fh = esx_f_open(F_ART, ESX_MODE_RW | ESX_MODE_OPEN_CREAT_TRUNC);
    if (art_fh == 0xff)
        return;
    memcpy(ART_THUMB, "SAR4\0\0\x48\x24", 8); /* 72 = 0x48, 36 = 0x24 */
    esx_f_write(art_fh, ART_THUMB, 8);
    memset(ART_THUMB, 0, ART_BYTES);
    while (left) { /* the tables, zeroed, so the pictures that follow are appended not seeked to */
        n = left > ART_BYTES ? ART_BYTES : (uint16_t)left;
        LED;
        esx_f_write(art_fh, ART_THUMB, n);
        left -= n;
    }
    art_reset_tables();
}

/* ---- the view: which entries show, in which order ----
 * `order` lists every entry in the current sort order (sorting is the slow part, and only needed when
 * the sort, the favourites or the library change); `view` is `order` filtered by what has been typed
 * (cheap, so it can be redone at every key). Both are in the index page. Typing builds the filter; every
 * space-separated word of it must appear in the title as a subsequence (so "mnr" finds "Manic Miner"),
 * in any case. */
#define FILTER_MAX 24
/* page PG_KEY: the sort keys (below), then the order and the merge scratch */
#define KEY_ORD 4096
#define KEY_TMP 6144
#define IDX_VIEW 0     /* in page PG_IDX */
uint16_t view_count; /* (these two are read by src/pick.c too) */
static uint8_t flen;

static uint16_t *idx_arr(uint8_t page, uint16_t off) /* in the window */
{
    far_map(page);
    return (uint16_t *)(FAR_WIN + off);
}
#define ORD(i) idx_arr(PG_KEY, KEY_ORD)[i]
#define VIEW(i) idx_arr(PG_IDX, IDX_VIEW)[i]
#define TMP(i) idx_arr(PG_KEY, KEY_TMP)[i]

static uint16_t view_at(uint16_t i)
{
    return VIEW(i);
}

/* The alphabetical place of each folder (for the "folder" sort): a merge sort of the folders' numbers by path, in the
 * view's page after the view itself; rank_dirs fills the ranks, dir_rank_of reads one. */
#define DR_RANK 2048
#define DR_ORD 4096
#define DR_TMP 6144
static uint16_t dir_rank_of(uint16_t d)
{
    far_map(PG_IDX);
    return ((uint16_t *)(FAR_WIN + DR_RANK))[d];
}

static void rank_dirs(void)
{
    uint16_t n = dcount(dirs_cur), w, lo, mid, hi, a, b, k, x, y, *ord, *tmp;
    char *pa = sbuf, *pb = tbuf;
    far_map(PG_IDX);
    ord = (uint16_t *)(FAR_WIN + DR_ORD);
    tmp = (uint16_t *)(FAR_WIN + DR_TMP);
    for (x = 0; x < n; x++)
        ord[x] = x;
    for (w = 1; w < n; w <<= 1) {
        for (lo = 0; lo < n; lo += w << 1) {
            mid = lo + w < n ? lo + w : n;
            hi = lo + (w << 1) < n ? lo + (w << 1) : n;
            a = lo;
            b = mid;
            k = lo;
            while (a < mid && b < hi) {
                far_map(PG_IDX);
                x = ord[a];
                y = ord[b];
                dir_path(dirs_cur, y, pb);
                dir_path(dirs_cur, x, pa);
                far_map(PG_IDX);
                tmp[k++] = strcasecmp(pb, pa) < 0 ? ord[b++] : ord[a++]; /* a tie keeps the lower number first */
            }
            while (a < mid)
                tmp[k++] = ord[a++];
            while (b < hi)
                tmp[k++] = ord[b++];
        }
        memcpy(ord, tmp, n * 2);
    }
    for (x = 0; x < n; x++)
        ((uint16_t *)(FAR_WIN + DR_RANK))[ord[x]] = x;
}

static uint8_t by_title; /* sorting alphabetically by title (rank_all) rather than by key */

/* Alphabetical, for rank_all (the only place titles are compared to sort). */
static int8_t cmp_title(uint16_t a, uint16_t b)
{
    char *ta = tbuf;
    int c;
    strcpy(ta, ent_ptr(base_cur, a)->title);
    c = strcasecmp(ta, ent_ptr(base_cur, b)->title);
    return c < 0 ? -1 : c > 0;
}

/* Every sort but the alphabetical one compares a key per entry, kept with the order and the scratch in
 * one page: hi = favourites first (bit 15), then the mode's value (15 bits: newest, most played, folder
 * place); lo = the alphabetical rank, which is distinct, so there are no ties. Reversing flips the mode's
 * value (and the rank for "name"); favourites stay on top. */
#define KEY_HI 0
#define KEY_LO 2048
static void build_keys(void)
{
    uint16_t i, prim, rk, hi;
    struct entry *e;
    for (i = 0; i < cur_count; i++) {
        e = ent_ptr(base_cur, i);
        rk = e->rank; /* (the folder sort maps another page: take these first) */
        hi = e->spare & SP_FAV ? 0 : 0x8000;
        switch (sort_mode) {
        case SORT_RECENT:
            prim = 0x7fff - (e->last > 0x7fff ? 0x7fff : e->last);
            break;
        case SORT_PLAYED:
            prim = 0x7fff - (e->count > 0x7fff ? 0x7fff : e->count);
            break;
        case SORT_FOLDER:
            prim = dir_rank_of(e->dir);
            break;
        case SORT_ADDED: /* by the file's own date; an unset or implausible one counts as oldest */
            prim = 0x7fff;
            if (sane_date(e->fdate, 37)) {
                prim = (e->fdate >> 9) - 20; /* years since 2000, at most 2060 */
                prim = ((prim > 60 ? 60 : prim) * 12 + ((e->fdate >> 5) & 15)) * 31 + (e->fdate & 31);
                prim = 0x7fff - prim;
            }
            break;
        default:
            prim = 0;
        }
        if (sort_rev) {
            prim = 0x7fff - prim;
            if (sort_mode == SORT_NAME)
                rk = 1023 - rk;
        }
        far_map(PG_KEY);
        ((uint16_t *)(FAR_WIN + KEY_HI))[i] = hi | prim;
        ((uint16_t *)(FAR_WIN + KEY_LO))[i] = rk;
    }
}

/* Bottom-up merge sort of the order (stable), in the key page. Each pass merges runs of w into runs of
 * 2w through the scratch. With by_title (rank_all) it compares titles, which pages the entries in. */
static void sort_order(void)
{
    uint16_t *ord, *tmp, *kh, *kl, n = cur_count, w, lo, mid, hi, a, b, k, x, y, i;
    uint8_t lt;
    if (!by_title)
        build_keys();
    far_map(PG_KEY);
    kh = (uint16_t *)(FAR_WIN + KEY_HI);
    kl = (uint16_t *)(FAR_WIN + KEY_LO);
    ord = (uint16_t *)(FAR_WIN + KEY_ORD);
    tmp = (uint16_t *)(FAR_WIN + KEY_TMP);
    for (i = 0; i < n; i++)
        ord[i] = i;
    for (w = 1; w < n; w <<= 1) {
        for (lo = 0; lo < n; lo += w << 1) {
            mid = lo + w < n ? lo + w : n;
            hi = lo + (w << 1) < n ? lo + (w << 1) : n;
            a = lo;
            b = mid;
            k = lo;
            while (a < mid && b < hi) {
                x = ord[a];
                y = ord[b];
                if (by_title) {
                    lt = cmp_title(y, x) < 0;
                    far_map(PG_KEY);
                } else
                    lt = kh[y] != kh[x] ? kh[y] < kh[x] : kl[y] < kl[x];
                if (lt) {
                    tmp[k++] = y;
                    b++;
                } else {
                    tmp[k++] = x;
                    a++;
                }
            }
            while (a < mid)
                tmp[k++] = ord[a++];
            while (b < hi)
                tmp[k++] = ord[b++];
        }
        memcpy(ord, tmp, n * 2);
    }
}

/* Give every entry its alphabetical place: one title sort when the library changes, so that every
 * later sort (by played, recent, folder, favourites, reverse) compares numbers. */
static void rank_all(void)
{
    uint16_t i;
    by_title = 1;
    sort_order();
    by_title = 0;
    for (i = 0; i < cur_count; i++)
        ent_ptr(base_cur, ORD(i))->rank = i;
}

/* The alphabetical place of each folder (for the "folder" sort), and which entries have which of
 * the history and the atlas: attach_all() fills in the run-time fields of every entry of cur. */
static void attach_all(void)
{
    char *title = sbuf;
    struct rec *r;
    uint32_t key;
    uint16_t i, a, h16, last, count, sp;
    uint8_t fav;
    struct entry *e;
    struct cus *cu;
    rank_dirs();
    memset(gcount, 0, sizeof gcount);
    memset(art_done, 0, MAX_ENTRIES / 8);
    memset(imp_bad, 0, MAX_ENTRIES / 8);
    memset(imp_redo, 0, MAX_ENTRIES / 8);
    imp_idle = 0;
    for (i = 0; i < cur_count; i++) {
        e = ent_ptr(base_cur, i);
        key = e->key;
        h16 = e->h16;
        art_key(e, title);
        h16 = hash16(title);
        r = find_rec(key);
        last = r ? r->last : 0;
        count = r ? r->count : 0;
        fav = r ? r->fav : 0;
        a = art_find(title, h16);
        sp = 0;
        if (cus_n && (cu = cus_find(key)) != 0)
            sp = cus_flags(cu);
        gcount[SP_GROUP(sp) ? SP_GROUP(sp) - 1 : GROUPS]++; /* [GROUPS] counts the games in no group */
        e = ent_ptr(base_cur, i);
        e->spare = sp | (fav ? SP_FAV : 0);
        e->last = last;
        e->count = count;
        e->art = a;
    }
}

/* Rebuild view[] from the filter (and, if asked, the sort order); the entry `keep` stays selected if it is still shown. */
static uint16_t selected; /* position in view[] */
static void rebuild_view(uint16_t keep, uint8_t resort)
{
    uint16_t i, e, n;
    struct entry *p;
    char *nm = (char *)bounce;
    struct cus *c;
    if (resort)
        sort_order();
    view_count = 0;
    if (grp_f && !gcount[grp_f == GRP_NONE ? GROUPS : grp_f - 1])
        grp_f = 0; /* nobody is left in it */
    if (!flen && !grp_f) {
        view_count = cur_count;
        for (i = 0; i < cur_count; i += 64) { /* order is in another page: copy through main memory */
            n = cur_count - i < 64 ? cur_count - i : 64;
            far_map(PG_KEY);
            memcpy(bounce, FAR_WIN + KEY_ORD + i * 2, n * 2);
            far_map(PG_IDX);
            memcpy(FAR_WIN + IDX_VIEW + i * 2, bounce, n * 2);
        }
    } else
        for (i = 0; i < cur_count; i++) {
            e = ORD(i);
            p = ent_ptr(base_cur, e);
            if (!grp_f || SP_GROUP(p->spare) == (grp_f == GRP_NONE ? 0 : grp_f)) {
                strcpy(nm, p->title); /* the name as shown: the game's own if it has one */
                if ((p->spare & SP_NAME) && (c = cus_find(p->key)) != 0)
                    strcpy(nm, c->name);
                far_map(PG_OVL);
                if (ov_matches(fbuf, nm))
                    VIEW(view_count++) = e;
            }
        }
    selected = 0;
    for (i = 0; keep != NONE16 && i < view_count; i++)
        if (view_at(i) == keep) {
            selected = i;
            break;
        }
}

static uint16_t selected_entry(void)
{
    return view_count ? view_at(selected) : NONE16;
}

/* ---- importing .bmp pictures ----
 * Reads an uncompressed 8-, 24- or 32-bit BMP of any size up to 2048 square, crops a 2:1 band from the top,
 * box-filters it to 72x36 and dithers it to RRRGGGBB. It is done a few
 * source rows at a time, so the caller can carry on with other things between steps: nothing here
 * waits for the card for more than one small read or write. Each finished output row goes straight
 * to the atlas, so no picture-sized buffer is needed.
 * A game's picture comes from, in this order: a .bmp beside it, a .bmp in an art folder (its own, or the
 * top one; the scan pairs them and marks the stamp with ART_FLAG), or the loading screen inside the
 * NEX itself (Layer 2 256x192, ULA or LoRes; the screens are at fixed places in the file). */
static uint8_t imp_active, imp_new, imp_nex, imp_sl2;
/* The edit dialog keeps two pictures aside in page PG_STASH while it is open: the game's own as it was (BREAK puts it back, stamp
 * and all) and the server's, once there is one (the Internet source shows it again without fetching it again). */
#define PG_STASH 56
#define STASH_NET ART_BYTES
static uint8_t st_undo, st_net, st_back, st_moved; /* st_moved: the source or file was changed */
#define st_stamp ((uint16_t *)0x57da) /* 2 words */
static uint8_t edit_netpic(void);
static uint16_t imp_e;
uint8_t imp_fh = 0xff;
uint8_t imp_a_n, imp_a_bpp, imp_a_gl; /* (the rest of the importer's state is at fixed addresses: shelf.h) */
uint16_t imp_a_src, imp_a_ap, imp_a_cx;
static void imp_abort(void)
{
    if (imp_fh != 0xff)
        esx_f_close(imp_fh);
    imp_fh = 0xff;
    imp_active = 0;
    /* every write of a picture to the atlas ends here: the cache's copy goes. (Through MMU1: imp_fail calls this from the
     * overlay, which is in the window.) */
    ZXN_WRITE_MMU1(PG_CACHE_T);
    ((uint16_t *)(0x2000 + CT_REC))[imp_rec] = NONE16;
    ZXN_WRITE_MMU1(0xff);
}

/* (a preview that fails says nothing about the thumbnail) */
static void mark_bad(void)
{
    if (!imp_pv)
        BIT_SET(imp_bad, imp_e);
}

void imp_fail(void)
{
    mark_bad();
    imp_abort();
}

/* The 8.3 name of the .bmp beside a game: the folder is read for it, since a long name's short form
 * cannot be worked out. Only done when a picture is about to be imported. */
static uint8_t find_sidecar(const char *dirpath, const char *title, char *out, const char *ext)
{
    uint8_t h = esx_f_opendir_ex(dirpath, OPENDIR_LFN_AND_SHORT), found = 0;
    char *stem = sbuf;
    if (h == 0xff)
        return 0;
    while (!found && esx_f_readdir(h, ebuf) > 0) {
        const char *lfn = (const char *)ebuf + 1;
        if (!(ebuf[0] & ESX_DIR_A_DIR) && ends_with(lfn, ext)) {
            camel_in(stem, lfn, strlen(lfn) - 4);
            if (!strcasecmp(stem, title)) {
                strcpy(out, lfn + strlen(lfn) + 1);
                found = 1;
            }
        }
    }
    esx_f_closedir(h);
    return found;
}

/* The full path of the picture for imp_ent: a .bmp beside the game or in an art folder. */
static uint8_t find_pic(char *out)
{
    char *sfn = find_pic_sfn;
    char *c = (char *)bounce;
    uint16_t d = imp_ent.dir;
    uint8_t art = (imp_ent.sdate & ART_FLAG) != 0, k;
    uint16_t f;
    for (k = art; k <= art * 2; k++) { /* 0: beside; 1: the game's own art folder; 2: the top one */
        f = k == 2 ? 0 : d;
        if (k == 1 && !d)
            continue;
        dir_path(dirs_cur, f, c);
        if (art) {
            if (f)
                strcat(c, "/art");
            else
                strcpy(c, "art");
        }
        if (find_sidecar(c, imp_ent.title, sfn, "bmp") || find_sidecar(c, imp_ent.title, sfn, "sl2")) { /* (a .bmp first) */
            out[0] = 0;
            if (strcmp(c, ".")) {
                strcpy(out, c);
                strcat(out, "/");
            }
            strcat(out, sfn);
            return 1;
        }
    }
    return 0;
}

static uint8_t art_store(uint16_t e, uint16_t s0, uint16_t s1);
static uint8_t imp_start(uint16_t e, uint8_t pv)
{
    char *path = pbuf;
    struct cus *cp;
    uint32_t off;
    imp_e = e;
    imp_pv = pv;
    if (!pv)
        BIT_CLR(imp_redo, e);
    ent_get(base_cur, e, &imp_ent);
    if (imp_ent.spare & SP_NOPIC)
        return 0;
    imp_nex = !imp_ent.stime && !imp_ent.sdate; /* no .bmp found by the scan: the game's own loading screen */
    if (pv && edit_netpic()) /* the dialog shows the server's picture: nothing to preview */
        return 0;
    cp = imp_ent.spare & SP_PIC ? cus_find(imp_ent.key) : 0; /* a picture chosen in the dialog */
    if (cp && cp->pic[0] == PIC_NET)
        cp = 0;
    if (cp && cp->pic[0] == 1) { /* ...the game's own loading screen, whatever else there is */
        imp_nex = 1;
        cp = 0;
    }
    if (cp) {
        imp_nex = 0;
        strcpy(path, cp->pic);
    } else if (imp_nex) {
        path[0] = 0;
        if (imp_ent.dir) {
            dir_path(dirs_cur, imp_ent.dir, path);
            strcat(path, "/");
        }
        strcat(path, imp_ent.file);
        strcat(path, ".nex");
    } else if (!find_pic(path)) {
        mark_bad();
        return 0;
    }
    imp_fh = esx_f_open(path, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (imp_fh == 0xff) {
        mark_bad();
        return 0;
    }
    imp_active = 1;
    far_map(PG_OVL2);
    imp_sl2 = !imp_nex && ends_with(path, "sl2");
    imp_cols = 0; /* (a 320x256 .sl2 is stored a column at a time) */
    if (!(imp_nex ? imp_open_nex(&off) : imp_sl2 ? imp_open_sl2(&off) : imp_open_bmp(&off))) {
        imp_fail();
        if (imp_nex && !pv && imp_ent.art == NONE16) { /* nothing of its own: the picture of another version of the game (src/pick.c), kept like a loading
                                                         * screen's, with a zero stamp: a .bmp, or the server's picture, replaces it */
            far_map(PG_PICK);
            if (ov_borrow(e))
                art_store(e, 0, 0);
        }
        return 0;
    }
    imp_ow = pv ? PV_W : ART_W;
    imp_oh = pv ? PV_H : ART_H;
    if (pv) { /* the whole picture; the dialog outlines the window on it */
        imp_x0 = imp_y0 = 0;
        imp_cw = imp_w;
        imp_ch = imp_h;
    } else { /* the window: 2:1 like the thumbnail, the top middle unless the edit screen set it */
        uint16_t o[4];
        uint8_t xi = 8, yi = 0, z = 0;
        if ((imp_ent.spare & SP_WIN) && (cp = cus_find(imp_ent.key)) != 0) {
            xi = cp->cx ? cp->cx - 1 : 8;
            yi = cp->crop ? cp->crop - 1 : 0;
            z = cp->zoom;
        }
        far_map(PG_OVL);
        win_calc(xi, yi, z, o);
        imp_x0 = o[0];
        imp_cw = o[1];
        imp_y0 = o[2];
        imp_ch = o[3];
    }
    far_map(PG_OVL2);
    ov_imp_setup();
    if (imp_cols) { /* work in groups of output columns, left to right, from the window's first source column */
        imp_r = 0;
        imp_re = imp_ow;
        esx_f_seek(imp_fh, off + (uint32_t)imp_x0 * 256, ESX_SEEK_SET);
    } else
        esx_f_seek(imp_fh, off + (uint32_t)imp_r * imp_stride, ESX_SEEK_SET);
    imp_new = !pv && imp_ent.art == NONE16;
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
        LED;
        if (esx_f_write(art_fh, ART_THUMB, ART_BYTES) != ART_BYTES) {
            imp_fail();
            return 0;
        }
    } else
        imp_rec = imp_ent.art;
    return 1;
}

/* The picture is complete: record its title and stamp, then (last) the count. */
static void imp_finish(void)
{
    uint8_t hd[2];
    char *title = sbuf;
    uint16_t stamp[2], *sp;
    if (imp_pv) { /* the dialog's preview is on the screen */
        pv_state = 2;
        imp_abort();
        return;
    }
    memset(title, 0, ART_TITLE);
    art_key(&imp_ent, title);
    stamp[0] = imp_ent.stime;
    stamp[1] = imp_ent.sdate;
    esx_f_seek(art_fh, ART_KEYS_OFF + (uint32_t)imp_rec * ART_TITLE, ESX_SEEK_SET);
    LED;
    esx_f_write(art_fh, title, ART_TITLE);
    esx_f_seek(art_fh, ART_STAMPS_OFF + (uint32_t)imp_rec * 4, ESX_SEEK_SET);
    esx_f_write(art_fh, stamp, 4);
    memcpy(art_title(imp_rec), title, ART_TITLE);
    sp = art_stamp(imp_rec);
    sp[0] = stamp[0];
    sp[1] = stamp[1];
    if (imp_new) {
        art_hash_add(imp_rec, hash16(title));
        art_count++;
        hd[0] = (uint8_t)art_count;
        hd[1] = (uint8_t)(art_count >> 8);
        esx_f_seek(art_fh, 4, ESX_SEEK_SET);
        esx_f_write(art_fh, hd, 2);
    }
    ent_ptr(base_cur, imp_e)->art = imp_rec;
    BIT_CLR(art_done, imp_e); /* so it is shown */
    esx_f_sync(art_fh); /* the file's length is only on the card once it is flushed */
    imp_abort();
}

/* The network pass (ovl3.c) has a picture for game e in ART_THUMB: straight into the atlas, no .bmp (the record of a loading
 * screen is replaced). Called from the overlay in the window, so MMU7 is put back. 1 if it was stored. */
static uint8_t art_store(uint16_t e, uint16_t s0, uint16_t s1)
{
    uint8_t ok = 0;
    uint16_t n;
    if (imp_active)
        imp_abort();
    if (art_fh == 0xff)
        art_create();
    ent_get(base_cur, e, &imp_ent);
    imp_new = imp_ent.art == NONE16; /* a loading screen's record is replaced in place */
    n = imp_new ? art_count : imp_ent.art;
    if (art_fh != 0xff && n < ART_MAX) {
        imp_ent.stime = s0;
        imp_ent.sdate = s1;
        imp_e = e;
        imp_pv = 0;
        imp_rec = n;
        BIT_CLR(imp_redo, e);
        esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)n * ART_BYTES, ESX_SEEK_SET);
        LED;
        ok = esx_f_write(art_fh, ART_THUMB, ART_BYTES) == ART_BYTES;
        if (ok)
            imp_finish();
    }
    return ok;
}

uint8_t art_put(uint16_t e, uint8_t stem)
{
    uint8_t w = ZXN_READ_REG(NR_MMU7), ok;
    uint16_t z = stem && !edit_on ? 0 : 0xffff;
    ok = art_store(e, st_back ? st_stamp[0] : z, st_back ? st_stamp[1] : z); /* the stamp that says "from the server": it stays until a .bmp turns up */
    far_map(w);
    return ok;
}

/* The next game whose .bmp has not been imported yet (or has changed since), nearest the top of the
 * screen first, as entry numbers: view[first_pos..] then wrapping. NONE16 if there is none. */
static uint16_t imp_pick(uint16_t first_pos)
{
    uint16_t i, n = view_count, e, pos, stime, sdate, art, *sp;
    struct entry *p;
    if (!n)
        return NONE16;
    for (i = 0; i < n; i++) {
        pos = first_pos + i;
        if (pos >= n)
            pos -= n;
        e = view_at(pos);
        if (BIT_GET(imp_redo, e))
            return e;
        if (BIT_GET(imp_bad, e))
            continue;
        p = ent_ptr(base_cur, e);
        if (p->spare & SP_NOPIC)
            continue;
        stime = p->stime;
        sdate = p->sdate;
        art = p->art;
        if (art == NONE16)
            return e;
        sp = art_stamp(art);
        if ((sp[0] != stime || sp[1] != sdate) && !(sp[0] == 0xffff && ((!stime && !sdate) || (sp[1] == 0xffff && (p->spare & SP_PIC))))) /* (0xffff: from the server) */
            return e;
    }
    return NONE16;
}

/* ---- screen ----
 * A grid of tiles, GRID_COLS across, scrolling smoothly under a fixed header and footer (see video.c).
 * The grid lives in a 256-line ring: grid row r is drawn at ring lines (r % 4) * 64, which is both
 * where its Layer 2 panels and where its tilemap text go, so four rows fill the ring. The scroll
 * position is just a number of pixels; the Copper turns it into the two Y offsets. A row is drawn
 * into the ring before it scrolls into view and is never touched while it is visible. */
#define GRID_COLS 4
#define GRID_ROWS 3 /* rows that fit between the bars */
#define VIEW_H 192 /* lines between the header and the footer */
#define GRID_TOP (SCR_TOP + 24) /* screen line where the grid starts */
#define TILE_CHARS 18 /* text columns inside a tile: the panel is 20, a column of padding on the left */
#define SCROLL_STEP 8 /* pixels per frame */
#define SCROLL_FAST 24 /* when more than a row is left to go */

/* Realtime state. The interrupt (rt_tick, once per frame) owns scroll_px and the frame's position and
 * reads scroll_to and the targets; the main loop (drawing, the card) writes the latter through publish(). */
/* (these few are at fixed addresses in the ULA area, zeroed at start with the importer's: main.c has no room for them) */
#define scroll_want (*(uint16_t *)0x52e6)           /* main's own idea of where the grid should be */
#define scroll_px (*(volatile uint16_t *)0x52e8)
#define scroll_to (*(volatile uint16_t *)0x52ea)
#define drawn ((volatile uint16_t *)0x52de)         /* 4: which grid row each ring slot holds; NONE16 = none */
#define tgt_x (*(volatile int16_t *)0x52ec)         /* the selected cell, in grid coordinates */
#define tgt_y (*(volatile int16_t *)0x52ee)
static volatile uint8_t tgt_show;
/* (these are at fixed addresses in the ULA attribute area's unused end, $57d0-$57ed: zeroed at start with the rest of $5200-$5aff by video_init) */
#define frame_vx (*(volatile int16_t *)0x57d0) /* where the selection frame is now (eased towards the target) */
#define frame_vy (*(volatile int16_t *)0x57d2)
#define frame_lx (*(volatile uint16_t *)0x57d4) /* what the sprites were last placed for (rt_start sets it to 0xffff) */
#define frame_ly (*(volatile uint16_t *)0x57d6)
#define frame_lp (*(volatile uint16_t *)0x57d8)
static volatile uint8_t rt_on;              /* is the interrupt running? */
static volatile uint16_t keys_new;          /* extended keys that went down since the main loop last looked */
#define chq ((volatile uint8_t *)0x57de) /* 8: typed characters */
static volatile uint8_t chq_r, chq_w;
static uint8_t frame_ticks, frame_phase;
extern void isr_start(void);
extern void isr_stop(void);

void tile_deco(uint16_t x, uint8_t y, uint8_t pc, uint8_t fav); /* ovl.c: rounded corners, bevel, the heart */

static const uint8_t tints[8] = {0x90, 0x34, 0x2a, 0xb4, 0x6e, 0x92, 0x1b, 0x8d}; /* for tiles without a picture */

/* A tile: panel, picture area, two lines of title. `fresh` paints the picture area (a tint; the real
 * picture follows from art_pump) - without it only what depends on the selection is repainted, so
 * moving the selection never touches, or re-reads, the pictures. */
const uint8_t panel_col[8][2] = {{C_PANEL, C_PANEL_SEL}, {0x84, 0xe0}, {0x14, 0x1c}, {0x02, 0x03}, {0x61, 0xa3}, {0x0d, 0x17}, {0x68, 0xa8}, {0x6d, 0xb6}};

/* A game with its own name shows that instead of the file's. */
static void show_name(struct entry *e)
{
    struct cus *c;
    if ((e->spare & SP_NAME) && (c = cus_find(e->key)) != 0)
        strcpy(e->title, c->name);
}

static void draw_tile(uint16_t i, uint8_t fresh)
{
    uint16_t ei = view_at(i);
    uint16_t row = i / GRID_COLS;
    uint8_t slot = row & 3, sel = i == selected, pc;
    uint16_t x = (i % GRID_COLS) * CELL_W;
    uint8_t y = slot * CELL_H, h = 0, n, c, tcol, trow, brk;
    const char *p;
    ent_get(base_cur, ei, &te);
    pc = panel_col[te.spare & 7][sel];
    if (fresh) {
        for (p = te.title; *p; p++)
            h += (uint8_t)*p;
        l2_rect(x + 2, y + 2, CELL_W - 4, CELL_H - 4, pc);
        l2_rect(x + 4, y + 4, ART_W, ART_H, tints[h & 7]);
        BIT_CLR(art_done, ei);
    } else {
        l2_rect(x + 2, y + 2, CELL_W - 4, 2, pc);          /* the panel round the picture */
        l2_rect(x + 2, y + 4, 2, ART_H, pc);
        l2_rect(x + 4 + ART_W, y + 4, 2, ART_H, pc);
        l2_rect(x + 2, y + 4 + ART_H, CELL_W - 4, CELL_H - 6 - ART_H, pc);
    }
    far_map(PG_OVL);
    tile_deco(x, y, pc, (te.spare & SP_FAV) != 0);
    show_name(&te);
    tcol = x / 4 + 1; /* text columns are 4 pixels wide; one column of padding inside the panel */
    trow = slot * 8 + 5;
    tm_clear_rect(tcol, trow, TILE_CHARS, 2);
    /* two lines, the break at the last space that fits */
    n = strlen(te.title);
    brk = n;
    if (n > TILE_CHARS) {
        brk = TILE_CHARS;
        for (c = TILE_CHARS; c > 0; c--)
            if (te.title[c] == ' ') {
                brk = c;
                break;
            }
    }
    tm_text(tcol, trow, te.title, sel ? T_HILITE : T_WHITE, brk);
    p = te.title + brk;
    while (*p == ' ')
        p++;
    tm_text(tcol, trow + 1, p, sel ? T_HILITE : T_WHITE, TILE_CHARS);
}

static void draw_row(uint16_t r)
{
    uint8_t slot = r & 3;
    uint16_t i;
    drawn[slot] = NONE16; /* the interrupt must not scroll to it while it is half drawn */
    l2_rect(0, slot * CELL_H, SCR_W, CELL_H, C_BG);
    tm_clear_rect(0, slot * 8, TM_COLS, 8);
    for (i = r * GRID_COLS; i < r * GRID_COLS + GRID_COLS && i < view_count; i++)
        draw_tile(i, 1);
    drawn[slot] = r;
}

/* Draw the rows that the scroll position `px` shows, where there is a free slot to draw them in: a
 * slot still holding a row that is on screen is left alone (the scroll is a whole number of rows
 * away from freeing it, and the interrupt does not scroll on until the rows are there). */
static uint8_t row_shown(uint16_t row, uint16_t px)
{
    return row >= px / CELL_H && row <= (px + VIEW_H - 1) / CELL_H;
}

static void rows_for(uint16_t px)
{
    uint16_t r, last = (px + VIEW_H - 1) / CELL_H, old;
    uint8_t slot;
    for (r = px / CELL_H; r <= last; r++) {
        slot = r & 3;
        if (drawn[slot] == r)
            continue;
        old = drawn[slot];
        drawn[slot] = NONE16;
        if (old != NONE16 && row_shown(old, scroll_px)) { /* still on screen: not yet */
            drawn[slot] = old;
            continue;
        }
        draw_row(r);
    }
}

/* The next scroll position. Only four rows have a slot, and a view can span four: a step must not need a fifth row
 * while the one it replaces is still shown, so a fast step stops at the next row boundary (a step of 8 never crosses
 * one unaligned). */
static uint16_t next_px(uint16_t px, uint16_t to)
{
    uint8_t down = px < to, o = px & (CELL_H - 1); /* o: pixels into the row */
    uint16_t d = down ? to - px : px - to, room = down ? CELL_H - o : (o ? o : CELL_H);
    uint16_t step = d > CELL_H ? SCROLL_FAST : SCROLL_STEP;
    if (step > room)
        step = room;
    if (step > d)
        step = d;
    return down ? px + step : px - step;
}

/* The main loop's part of scrolling: have the rows for the next step drawn. If the card or the
 * drawing is slow the scroll waits at a row boundary, but nothing else does. */
static void pump_rows(void)
{
    uint16_t px = scroll_px, to = scroll_to;
    rows_for(px);
    if (px != to)
        rows_for(next_px(px, to));
}

/* One thumbnail per call: the first visible tile that has a picture and does not show it yet. 1 if one was drawn
 * (there may be more: the folder scan waits for them). With none left to draw, one picture from the rows around the
 * screen is read into the memory cache instead, so scrolling finds it there. src/pick.c finds them. */
static uint8_t art_pump(void)
{
    uint16_t i, e, a;
    uint8_t ahead, got;
    if (art_fh == 0xff)
        return 0;
    for (ahead = 0; ahead < 2; ahead++) {
        far_map(PG_PICK);
        if ((i = ov_pick(ahead)) == NONE16)
            continue;
        e = view_at(i);
        a = ent_ptr(base_cur, e)->art;
        far_map(PG_OVL2); /* from the cache, or the card */
        got = ov_thumb(a, (i % GRID_COLS) * CELL_W + 4, ahead ? 0xff : ((i / GRID_COLS) & 3) * CELL_H + 4);
        if (ahead)
            return 0;
        if (!got && !BIT_GET(imp_bad, e)) { /* the picture is not all there: never show what the buffer held last */
            BIT_SET(imp_redo, e);
            imp_idle = 0;
        }
        return 1;
    }
    return 0;
}

static void redraw_tile(uint16_t i)
{
    if (drawn[(i / GRID_COLS) & 3] == i / GRID_COLS)
        draw_tile(i, 0);
}

/* Header and footer text. The tilemap's rows 0-1 and 2-3 are never used by the grid (its text is in
 * rows 5-6 of each 8-row cell), and the Copper shows them at the top and bottom of the screen. */
char *ov_put_num(char *p, uint16_t n); /* in ovl.c: numbers and dates as text */
char *ov_put_date(char *p, uint16_t d);
static char *put_num(char *p, uint16_t n)
{
    far_map(PG_OVL);
    return ov_put_num(p, n);
}
static char *put_date(char *p, uint16_t d)
{
    far_map(PG_OVL);
    return ov_put_date(p, d);
}

/* What the header and footer show (src/ovl.c makes the text: the program has no room). Filled in here, where the
 * window is ours, then handed over. */

static void bars_draw(uint8_t foot)
{
    struct entry *e = &be;
    struct rec *r;
    bars.sortname = sort_names[sort_mode];
    bars.rev = sort_rev;
    bars.filter = fbuf;
    bars.flen = flen;
    bars.view_count = view_count;
    bars.cur_count = cur_count;
    bars.busy = scanning ? 1 : imp_active ? 2 : 0;
    bars.has = view_count != 0;
    if (view_count) {
        ent_get(base_cur, view_at(selected), e);
        dir_long(dirs_cur, e->dir, (char *)bounce);
        r = find_rec(e->key); /* the date of the last launch is in the history */
        bars.rd = r ? r->date : 0;
        bars.dir = (char *)bounce;
        bars.count = e->count;
    }
    far_map(PG_OVL);
    ov_bars(foot);
}

static void draw_bars(void)
{
    bars_draw(0);
}

/* Scroll so that the selected row is in view (publish() hands the result to the interrupt). */
static void scroll_target(void)
{
    uint16_t row = selected / GRID_COLS, top = scroll_want / CELL_H;
    if (row < top)
        scroll_want = row * CELL_H;
    else if (row >= top + GRID_ROWS)
        scroll_want = (row - GRID_ROWS + 1) * CELL_H;
}

/* Give the interrupt its targets: the scroll position and the selected cell. */
static void publish(void)
{
    int16_t x = (selected % GRID_COLS) * CELL_W, y = (int16_t)(selected / GRID_COLS) * CELL_H;
    uint8_t show = view_count != 0, en = rt_on;
    intrinsic_di();
    tgt_x = x;
    tgt_y = y;
    tgt_show = show;
    scroll_to = scroll_want;
    if (en)
        intrinsic_ei();
}

/* The realtime half, called from the interrupt once per frame: keys, the scroll and the selection
 * frame. It touches registers and the Copper, never Layer 2 or the card, and leaves the NextReg
 * select as it found it, because the main loop may be in the middle of a register write. */
static uint16_t keys_last;
static uint8_t chr_last;

/* The first typed character held down, from the keyboard matrix (the library's in_inkey crashes in an
 * interrupt). Letters, digits, space and ENTER, and with SYMBOL SHIFT the punctuation. */
static uint8_t scan_key(void)
{
    static const uint8_t keys[2][8][5] = {
        {{0, 'z', 'x', 'c', 'v'}, {'a', 's', 'd', 'f', 'g'}, {'q', 'w', 'e', 'r', 't'}, {'1', '2', '3', '4', '5'},
         {'0', '9', '8', '7', '6'}, {'p', 'o', 'i', 'u', 'y'}, {13, 'l', 'k', 'j', 'h'}, {' ', 0, 'm', 'n', 'b'}},
        /* with SYMBOL SHIFT: the punctuation printed on the keys (and [ ] for Y U, as on the +) */
        {{0, ':', 0, '?', '/'}, {'~', '|', '\\', '{', '}'}, {0, 0, 0, '<', '>'}, {'!', '@', '#', '$', '%'},
         {'_', ')', '(', '\'', '&'}, {'"', ';', 0, ']', '['}, {13, '=', '+', '-', '^'}, {0, 0, '.', ',', '*'}}};
    uint8_t row, bit, v, c, up = !(z80_inp(0xfefe) & 1), sym = !(z80_inp(0x7ffe) & 2); /* CAPS SHIFT: capitals */
    for (row = 0; row < 8; row++) {
        v = ~z80_inp(((uint16_t)(uint8_t)~(1 << row) << 8) | 0xfe);
        for (bit = 0; bit < 5; bit++)
            if ((v & (1 << bit)) && (c = keys[sym][row][bit]) != 0)
                return up && c >= 'a' && c <= 'z' ? c - 32 : c;
    }
    return 0;
}

/* Sound effects: short quiet blips on AY channel B (the centre one), one step a frame from the interrupt. Each effect is a list of
 * (tone period, volume) steps ending in period 0; snd_p is the next step to play, 0 = silent. */
#define FX_MOVE 1
#define FX_TYPE 6
#define FX_LAUNCH 11
static const uint8_t snd_data[] = {0, 110, 13, 110, 8, 0, 160, 11, 160, 6, 0, 200, 15, 150, 15, 110, 14, 80, 12, 60, 9, 60, 5, 0};
static volatile uint8_t snd_p;

static void ay(uint8_t reg, uint8_t v)
{
    z80_outp(0xfffd, reg);
    z80_outp(0xbffd, v);
}

static void rt_scroll(void)
{
    uint16_t px = scroll_px, to = scroll_to, nx, r, last;
    if (px != to) {
        nx = next_px(px, to);
        last = (nx + VIEW_H - 1) / CELL_H;
        for (r = nx / CELL_H; r <= last; r++)
            if (drawn[r & 3] != r)
                return; /* not drawn yet: wait here, the main loop is on it */
        scroll_px = px = nx;
    }
}

static int16_t ease(int16_t v, int16_t t)
{
    int16_t d = t - v, s = d / 3;
    if (d && !s)
        s = d > 0 ? 1 : -1;
    return v + s;
}

void rt_tick(void)
{
    uint8_t sel = z80_inp(0x243b), c;
    uint16_t k = ext_keys();
    int16_t vx, vy;
    static uint8_t rep;
    uint8_t d = k & 15;
    keys_new |= k & ~keys_last;
    if (d != (keys_last & 15)) /* a direction held down repeats: after a pause, then steadily */
        rep = 0;
    else if (d && ++rep >= 20) {
        rep = 14;
        keys_new |= d;
    }
    keys_last = k;
    c = scan_key();
    if (c != chr_last) {
        chr_last = c;
        if (c && ((chq_w + 1) & 7) != chq_r) {
            chq[chq_w] = c;
            chq_w = (chq_w + 1) & 7;
        }
    }
    if (snd_p) {
        if (snd_data[snd_p]) {
            ay(2, snd_data[snd_p]);
            ay(9, snd_data[snd_p + 1]);
            snd_p += 2;
        } else {
            ay(9, 0);
            snd_p = 0;
        }
    }
    rt_scroll();
    video_set_scroll(scroll_px);
    vx = frame_vx = ease(frame_vx, tgt_x);
    vy = frame_vy = ease(frame_vy, tgt_y);
    if (!(frame_ticks++ & 3))
        video_frame_colour(frame_phase++);
    if (!tgt_show) {
        if (frame_lx != 0xfffe) {
            video_frame_hide();
            frame_lx = 0xfffe;
        }
    } else if (vx != (int16_t)frame_lx || vy != (int16_t)frame_ly || scroll_px != frame_lp) {
        video_frame(vx, GRID_TOP + vy - (int16_t)scroll_px);
        frame_lx = vx;
        frame_ly = vy;
        frame_lp = scroll_px;
    }
    if (led_hold) {
        led_hold--;
        if (!led_shown)
            video_led(led_shown = 1);
    } else if (led_shown)
        video_led(led_shown = 0);
    z80_outp(0x243b, sel);
}

/* Main-loop side of the key and character queues. */
uint16_t take_keys(void)
{
    uint16_t k;
    intrinsic_di();
    k = keys_new;
    keys_new = 0;
    if (rt_on)
        intrinsic_ei();
    return k;
}

static uint8_t take_char(void)
{
    uint8_t c = 0;
    if (chq_r != chq_w) {
        c = chq[chq_r];
        chq_r = (chq_r + 1) & 7;
    }
    return c;
}

static void rt_start(void)
{
    frame_lx = 0xffff; /* place the sprites again */
    chr_last = scan_key(); /* a key still held from before (the ENTER that started us) is not a press */
    keys_last = ext_keys();
    keys_new = 0;
    rt_on = 1;
    ay(7, 0x3d); /* the mixer: tone on channel B only */
    ay(3, 0);
    ay(9, 0);
    far_map(PG_CUS); /* the interrupt's vector table overwrites system variables ($5b00-$5c5f): keep them, and put them back */
    memcpy(FAR_WIN + SAVE_SYS, (void *)0x5b00, 0x160);
    isr_start();
}

static void rt_stop(void)
{
    isr_stop();
    ay(9, 0);
    ay(7, 0x3f);
    rt_on = 0;
    far_map(PG_CUS);
    memcpy((void *)0x5b00, FAR_WIN + SAVE_SYS, 0x160);
}

static void draw_all(void)
{
    uint16_t r, last;
    uint8_t en = rt_on;
    memset((void *)drawn, 0xff, 8); /* (4 words) */
    scroll_want = 0;
    scroll_target();
    intrinsic_di();
    scroll_px = scroll_to = scroll_want;
    frame_vx = tgt_x = (selected % GRID_COLS) * CELL_W;
    frame_vy = tgt_y = (int16_t)(selected / GRID_COLS) * CELL_H;
    tgt_show = view_count != 0;
    frame_lx = 0xffff;
    if (en)
        intrinsic_ei();
    last = (scroll_want + VIEW_H - 1) / CELL_H;
    for (r = scroll_want / CELL_H; r <= last; r++)
        draw_row(r);
    draw_bars();
}

static void move_sel(uint16_t to)
{
    uint16_t old = selected;
    snd_p = FX_MOVE;
    selected = to;
    redraw_tile(old);
    redraw_tile(to);
    scroll_target();
    publish();
    bars_draw(1); /* the footer is the selected game's; the header is not */
}

/* Is the rescan (nxt) the same as what is shown (cur)? Only what the scan itself fills in is compared. */
static uint8_t scan_same(void)
{
    uint16_t i, o;
    uint16_t nd = dcount(dirs_cur);
    if (cur_count != nxt_count || nd != dcount(dirs_nxt))
        return 0;
    for (o = 0; o < nd; o++) { /* the folders' paths (the long names follow from them) */
        dir_path(dirs_cur, o, bounce);
        dir_path(dirs_nxt, o, (char *)bounce + 32);
        if (strcmp(bounce, (char *)bounce + 32))
            return 0;
    }
    for (i = 0; i < cur_count; i++) {
        ent_get(base_cur, i, &te);
        ent_get(base_nxt, i, &be);
        memset((uint8_t *)&te + DYN_OFF, 0, DYN_LEN);
        memset((uint8_t *)&be + DYN_OFF, 0, DYN_LEN);
        te.rank = be.rank = 0; /* only the cache has one */
        te.spare = be.spare = 0;
        if (memcmp(&te, &be, sizeof te))
            return 0;
    }
    return 1;
}

/* Game i of cur has gone and game j of nxt (the same title) has come: what was kept under the old key goes under the new one,
 * unless the new key has its own. Returns 1 history moved, 2 customisations, 4 the atlas picture. */
static uint8_t move_one(uint16_t i, uint16_t j)
{
    uint32_t ka, kb;
    uint16_t a;
    uint8_t m = 0;
    struct rec *r;
    struct cus *c;
    ent_get(base_cur, i, &te);
    ent_get(base_nxt, j, &be);
    ka = te.key;
    kb = be.key;
    if (!find_rec(kb) && (r = find_rec(ka)) != 0) {
        r->key = kb;
        m = 1;
    }
    if (!cus_find(kb) && (c = cus_find(ka)) != 0) {
        c->key = kb;
        m |= 2;
    }
    memset(tbuf, 0, ART_TITLE);
    art_key(&te, sbuf);
    art_key(&be, tbuf);
    a = art_find(sbuf, hash16(sbuf));
    ka = hash16(tbuf);
    if (a != NONE16 && art_find(tbuf, (uint16_t)ka) == NONE16) { /* (no atlas open: nothing found) */
        esx_f_seek(art_fh, ART_KEYS_OFF + (uint32_t)a * ART_TITLE, ESX_SEEK_SET);
        esx_f_write(art_fh, tbuf, ART_TITLE);
        memcpy(art_title(a), tbuf, ART_TITLE);
        art_hash_add(a, (uint16_t)ka);
        m |= 4;
    }
    return m;
}

/* The rescan has finished: swap it in if it differs from the cache, keeping the same item selected. */
static uint8_t finish_scan(void) /* 1 if the list changed (the screen needs drawing again) */
{
    uint16_t i, keep = NONE16;
    uint32_t key = 0;
    uint8_t had = view_count != 0, t;
    uint8_t o;
    if (scan_same())
        return 0;
    if (had)
        key = ent_ptr(base_cur, view_at(selected))->key;
    imp_abort(); /* it indexes into cur */
    if (cur_count && nxt_count) { /* a game moved to another folder keeps its history, customisations and picture */
        for (i = 0, o = 0; (far_map(PG_PICK), i = ov_moved(base_cur, cur_count, base_nxt, nxt_count, i, &keep)) != NONE16; i++)
            o |= move_one(i, keep);
        keep = NONE16;
        if (o & 1) {
            rec_hash_build();
            state_save();
        }
        if (o & 2) {
            cus_hash_build();
            cus_save();
        }
        if (o & 4)
            esx_f_sync(art_fh); /* the file's length is only on the card once it is flushed */
    }
    t = base_cur;
    base_cur = base_nxt;
    base_nxt = t;
    o = dirs_cur;
    dirs_cur = dirs_nxt;
    dirs_nxt = o;
    cur_count = nxt_count;
    rank_all();
    idx_save();
    attach_all();
    rebuild_view(NONE16, 1);
    for (i = 0; had && i < cur_count; i++)
        if (ent_ptr(base_cur, i)->key == key) {
            keep = i;
            break;
        }
    for (i = 0; keep != NONE16 && i < view_count; i++)
        if (view_at(i) == keep) {
            selected = i;
            break;
        }
    return 1;
}

/* The thumbnail cache's pages (src/cache.asm). Not given back on quit: the reset that follows frees them. */
static void cache_on(uint8_t on)
{
    far_map(PG_OVL);
    ov_cache(on);
}

static void launch(void)
{
    char *cmd = cmdbuf;
    char *dbuf = ldbuf;
    ent_get(base_cur, view_at(selected), &le);
    dir_path(dirs_cur, le.dir, dbuf);
    /* The cache can be out of date: make sure it is really there. If not, rescan instead. */
    if (!still_there(&le)) {
        scan_begin();
        return;
    }
    note_launch(le.key); /* last-launched and count are saved before handing over: NEX does not come back */
    imp_abort();
    scan_abort();
    if (art_fh != 0xff)
        esx_f_close(art_fh);
    rt_stop(); /* the ROM's interrupt is about to come back */
    keys_give_back(); /* before video_done: it wipes the ULA area, where joy_orig is kept */
    far_done();
    video_done();
    cache_on(0); /* the system variables are back */
    intrinsic_ei();
    if (le.dir)
        esx_f_chdir(dbuf);
    strcpy(cmd, "run ");
    strcat(cmd, le.file);
    strcat(cmd, ".nex");
    esx_m_execcmd(cmd); /* does not return on success */
    go_home();
    intrinsic_di();
    cache_on(1);
    video_init();
    keys_take_over();
    art_open(); /* it was closed for the handover */
    rt_start();
}

/* BREAK with nothing typed: what is remembered (the tag, the sort) is saved and the Next is soft reset, which is how it leaves
 * a NEX that has nothing to hand over to. */
static void quit_shelf(void)
{
    imp_abort();
    scan_abort();
    state_save();
    if (art_fh != 0xff)
        esx_f_close(art_fh);
    rt_stop();
    keys_give_back(); /* before video_done: it wipes the ULA area, where joy_orig is kept */
    far_done();
    video_done();
    intrinsic_ei();
    ZXN_WRITE_REG(0x02, 1); /* NR 0x02 bit 0: soft reset */
    for (;;)
        ;
}

/* ENTER or the joystick's fire button. launch() returns only if it failed. */
static void launch_selected(void)
{
    snd_p = FX_LAUNCH;
    while (rt_on && snd_p) /* let it finish: the next program may silence the chip */
        ;
    launch();
    draw_all();
    if (!scanning) {
        tm_target(1);
        tm_text(2, 3, "launch failed", T_HILITE, 13);
        tm_target(0);
    }
}

/* ---- the edit dialog ----
 * EDIT on a game opens a box in the middle of the screen: a list of things to change, UP/DOWN to move through
 * it. Name: a text field with an insertion point (LEFT/RIGHT move it; typing and DELETE edit). Picture: LEFT/
 * RIGHT slide the window that is cut out of a picture of the wrong shape (it is imported again; the small
 * diagram shows where the window is). Colour: LEFT/RIGHT choose the tile's panel. ENTER, EDIT or fire keep the
 * changes (saved to shelf.cus), BREAK puts everything back. The box is drawn over the grid's rows, which
 * come back from draw_all when it closes. */
static uint16_t edit_dir;
uint8_t edit_on;
static uint8_t edit_made;
uint8_t pic_dir, pic_none, pic_ready, pic_n, pic_sel;
uint8_t edit_field, edit_pos, edit_art, edit_cropped, dlg_y;
static uint16_t edit_e; /* the entry being edited */

/* The dialog's drawing and key handling (src/ovl.c) are not in the program, which has no room left, but in a page
 * of their own that is mapped over the far window while they run. They must not touch the window themselves: no
 * ent_ptr, view_at, cus_find... They only draw (video.c) and edit the working copy `ec`; this code does the rest. */

void dlg_draw(uint8_t full);
uint8_t dlg_key(uint16_t k);
uint8_t dlg_char(uint8_t c);

uint8_t dlg_dirty; /* which of the dialog's fields to draw again (ovl.c): bit 0 name, 1 picture, 2 source, 3 colour, 4 tag, 5 hint, 6 file */

static void ovl_draw(uint8_t full)
{
    far_map(PG_OVL);
    dlg_draw(full);
}

/* The picture field's source (ec.pic): 0 = automatic (a .bmp, else the server's, else the loading screen), 1 = the loading screen,
 * 2 = "a file" with none chosen yet, else the chosen file's path. The dialog changes the source (pic_dir 2); LEFT/RIGHT on the
 * file row step through the files (pic_dir 1, 255). The list of the .bmp files nearby (the game's folder, its art folder, the top
 * art folder, the top folder) is made and stepped through in ovl2.c (ov_pic_pick), which asks here for the folders one at a time:
 * it runs in the far window, so this puts the window back. 0 when there are no more. */
uint8_t pic_path(uint8_t k, char *dp)
{
    uint8_t w = ZXN_READ_REG(NR_MMU7);
    if (k > 3 || (k >= 2 && !edit_dir))
        return 0;
    if (k == 0)
        dir_path(dirs_cur, edit_dir, dp);
    else if (k == 1) {
        if (edit_dir) {
            dir_path(dirs_cur, edit_dir, dp);
            strcat(dp, "/art");
        } else
            strcpy(dp, "art");
    } else
        strcpy(dp, k == 2 ? "art" : ".");
    far_map(w);
    return 1;
}

static void pic_pick(void)
{
    far_map(PG_OVL2);
    ov_pic_pick();
}

/* Make the working copy `ec` the game's customisation, and show it. */
static void edit_sync(void)
{
    struct cus *c = cus_find(ec.key);
    struct entry *e;
    if (!c) {
        if (cus_n >= MAX_CUS)
            return;
        c = cus_at(cus_n);
        *c = ec;
        cus_hash_add(cus_n++, ec.key);
        edit_made = 1;
    } else
        *c = ec;
    e = ent_ptr(base_cur, edit_e);
    e->spare = (e->spare & SP_FAV) | cus_flags(&ec);
    if (ec.pic[0] == PIC_NET && !st_net) /* looked up, and the server has none */
        e->spare |= SP_NOPIC;
    if (dlg_dirty & 1)
        draw_bars(); /* (the footer shows the name) */
    ovl_draw(0);
}

/* The picture on the dialog's tile comes from the picture file; it is read again when it has been imported. */
static uint8_t edit_load(void)
{
    struct entry *e = ent_ptr(base_cur, edit_e);
    uint16_t a = e->art;
    edit_art = a != NONE16 && !(e->spare & SP_NOPIC);
    if (!edit_art)
        BIT_CLR(art_done, edit_e); /* read again if a picture comes back */
    if (edit_art && art_fh != 0xff && !BIT_GET(art_done, edit_e)) {
        esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)a * ART_BYTES, ESX_SEEK_SET);
        if (esx_f_read(art_fh, ART_THUMB, ART_BYTES) != ART_BYTES)
            edit_art = 0;
        BIT_SET(art_done, edit_e);
        return 1;
    }
    return 0;
}

static void edit_pump(void)
{
    if (edit_load()) {
        dlg_dirty |= 2; /* a new picture on the tile */
        ovl_draw(0);
    }
    if (pv_state == 2 && !pv_rect) { /* the preview is complete: outline the window on it */
        far_map(PG_OVL);
        dlg_rect();
    }
}

static void stash(uint16_t off, uint8_t save)
{
    far_map(PG_STASH);
    if (save)
        memcpy(FAR_WIN + off, ART_THUMB, ART_BYTES);
    else
        memcpy(ART_THUMB, FAR_WIN + off, ART_BYTES);
}

/* The dialog's picture is the server's: chosen, or (automatic, with no .bmp) there is one to show */
static uint8_t edit_netpic(void)
{
    struct entry *e;
    if (ec.pic[0] == PIC_NET)
        return 1;
    if (ec.pic[0] || !st_net)
        return 0;
    e = ent_ptr(base_cur, edit_e);
    return !e->stime && !e->sdate;
}

/* BREAK: the game's picture as the dialog found it, in the atlas again (art_put, with the stamp it had) */
static void art_undo(void)
{
    if (imp_active)
        imp_abort();
    BIT_CLR(imp_redo, edit_e);
    stash(0, 0);
    st_back = 1;
    art_put(edit_e, 0);
    st_back = 0;
}

static void edit_begin(void)
{
    struct cus *c;
    struct entry *e;
    if (!view_count || scanning || scroll_px != scroll_to)
        return;
    edit_e = view_at(selected);
    e = ent_ptr(base_cur, edit_e);
    edit_dir = e->dir;
    pic_ready = pic_none = 0;
    strcpy(etitle, e->title);
    memset(&ec, 0, sizeof ec);
    ec.key = e->key;
    strcpy(ec.name, etitle);
    c = cus_find(ec.key);
    if (c)
        ec = *c;
    if (!ec.name[0])
        strcpy(ec.name, etitle);
    edit_old = ec;
    edit_made = 0;
    pv_state = pv_rect = 0;
    edit_field = 0;
    gtyping = 0;
    edit_pos = strlen(ec.name);
    dlg_y = scroll_px + 24;
    BIT_CLR(art_done, edit_e); /* the picture is read for the dialog */
    tgt_show = 0;              /* no selection frame over it */
    edit_on = 1;
    edit_load();
    st_undo = st_net = st_moved = 0;
    if (edit_art) {
        uint16_t *sp = art_stamp(ent_ptr(base_cur, edit_e)->art);
        memcpy(st_stamp, sp, 4);
        stash(0, 1);
        st_undo = 1;
        if (st_stamp[0] == 0xffff && st_stamp[1] == 0xffff) {
            stash(STASH_NET, 1);
            st_net = 1;
        }
    }
    ovl_draw(1);
}

static void edit_end(uint8_t keep)
{
    uint8_t redo = ec.crop != edit_old.crop || ec.cx != edit_old.cx || ec.zoom != edit_old.zoom || strcmp(ec.pic, edit_old.pic);
    if (!keep) {
        ec = edit_old;
        edit_sync();
        if (edit_made && cus_n) { /* it was new: drop it again */
            cus_n--;
            cus_hash_build();
        }
        if (st_undo) {
            if (redo || st_moved)
                art_undo();
        } else if (redo) {
            BIT_SET(imp_redo, edit_e);
            imp_idle = 0;
        }
    } else {
        if (ec.pic[0] == PIC_NET && !st_net) { /* nothing was found: automatic */
            ec.pic[0] = 0;
            BIT_SET(imp_redo, edit_e);
            imp_idle = 0;
        }
        edit_sync(); /* (a new group's name was settled by the key that kept it) */
        far_map(PG_OVL);
        grp_account(1);
        cus_save();
    }
    if (imp_active && imp_pv) /* it draws on the screen */
        imp_abort();
    imp_pv = 0;
    edit_on = 0;
    if (keep)
        rebuild_view(edit_e, 0); /* its group may have changed what is shown */
    draw_all(); /* the grid again, and the frame */
}

/* The Internet source: this game's picture from the server (net_get, below), kept to show again. */
static uint16_t net_get(uint16_t only);
static void edit_fetch(void)
{
    if (net_get(edit_e)) {
        BIT_CLR(art_done, edit_e);
        edit_load();
        stash(STASH_NET, 1);
        st_net = 1;
    }
}

/* The result of dlg_key or dlg_char */
static void edit_done(uint8_t r)
{
    if (r >= 2 && r != 4)
        edit_end(r == 2);
    else if (r) {
        if (r == 4) { /* another source or file: the preview starts again too */
            pic_pick();
            edit_cropped = st_moved = 1;
            if (imp_active && imp_pv)
                imp_abort();
            pv_state = pv_rect = 0;
            dlg_dirty |= 128; /* the preview's place is cleared */
            if (ec.pic[0] == PIC_NET && !st_net)
                edit_fetch();
        }
        if (ec.pic[0] == 2 || (ec.pic[0] == PIC_NET && !st_net)) { /* nothing there: the coloured tile */
            edit_art = edit_cropped = 0;
            dlg_dirty |= 2;
        } else if (edit_netpic()) {
            if (r == 4) {
                stash(STASH_NET, 0);
                art_put(edit_e, 0); /* (BREAK puts the old one back) */
            }
            edit_cropped = 0; /* (a picture that is already the right size has no window) */
        }
        if (edit_cropped) { /* a new window or file: import again */
            BIT_SET(imp_redo, edit_e);
            imp_idle = 0;
            if (imp_active && imp_e == edit_e && !imp_pv)
                imp_abort();
        }
        edit_sync();
    }
}

/* CAPS LOCK: fetch the pictures of the games that have none from the server (ovl3.c); `only` is one game, or NONE16. What
 * comes goes straight into the atlas (art_put), as a game's own loading screen does: no .bmp is kept. */
static uint16_t net_get(uint16_t only)
{
    uint16_t n;
    if (imp_active)
        imp_abort(); /* the pass uses the importer's buffers */
    pv_state = 0;
    if (art_fh == 0xff)
        art_create(); /* (made while a picture is stored, it would clear the one being stored) */
    far_map(PG_PICK);
    n = ov_collect(base_cur, cur_count, only);
    far_map(PG_NET);
    n = ov_net(base_cur, n, home);
    imp_idle = 0;
    draw_bars();
    return n;
}

static void edit_keys(uint16_t k)
{
    if (k & 15)
        snd_p = FX_MOVE;
    far_map(PG_OVL);
    edit_done(dlg_key(k));
}

static void edit_char(uint8_t c)
{
    snd_p = FX_TYPE;
    far_map(PG_OVL);
    edit_done(dlg_char(c));
}

/* EXTEND: toggle the selected game as a favourite. It moves to (or from) the pinned block at the top;
 * the selection goes with it. Saved at once, since a favourite should not depend on launching. */
static void toggle_favourite(void)
{
    uint16_t e = selected_entry();
    if (e == NONE16)
        return;
    rec_for(ent_ptr(base_cur, e)->key)->fav ^= 1;
    ent_ptr(base_cur, e)->spare ^= SP_FAV;
    state_save();
    rebuild_view(e, 1);
    draw_all();
}

/* Background work: importing pictures from .bmp files, a few rows per call, visible tiles first. */
static void imp_work(void)
{
    uint8_t was = imp_active;
    uint16_t e;
    if (!imp_active) {
        if (edit_on && !pv_state) { /* the dialog's preview of the whole picture comes first */
            pv_state = 3;           /* (until it has started) */
            if (imp_start(edit_e, 1))
                pv_state = 1;
        } else {
            if (imp_idle)
                return;
            e = imp_pick((scroll_px / CELL_H) * GRID_COLS);
            if (e == NONE16) {
                imp_idle = 1;
                return;
            }
            if (!imp_start(e, 0))
                return;
        }
    } else {
        far_map(PG_OVL2);
        if (imp_step())
            imp_finish();
    }
    if (was != imp_active) /* started or finished: the header says which */
        draw_bars();
}

/* Re-filter, keeping the same game selected where it survives; `resort` after a change of sort order. */
static void refresh_view(uint8_t resort)
{
    rebuild_view(selected_entry(), resort);
    draw_all();
}

void main(void)
{
    uint16_t pressed;
    uint8_t c, more = 0;
    memset((void *)IMP_VARS, 0, IMP_VARS_LEN); /* the importer's state and the scroll's, in the ULA area */
    esx_f_getcwd(home);
    far_init();
    /* Shelf polls; with the ROM's interrupt running, a key press makes it scan the keyboard and
     * write to system variables as if BASIC were running (and in JNext ends up at the BASIC
     * prompt). Interrupts go back on before anything is launched. */
    intrinsic_di();
    cache_on(1); /* before rt_start covers the system variables */
    video_init(); /* also puts the CPU at 28 MHz: loading and sorting a big library is work */
    keys_take_over();
    scan_begin();
    draw_all();   /* an empty shell while the cache loads... */
    rt_start();  /* from here the keys, the scroll and the selection frame run from the interrupt */
    fbuf[0] = 0;
    far_map(PG_OVL);
    ov_data_dir(home, (char *)ebuf);
    idx_load();   /* ...then the last known list, drawn at once... */
    state_load();
    cus_load();
    art_open();
    first = !cur_count && art_fh == 0xff; /* nothing kept from an earlier run */
    attach_all();
    rebuild_view(NONE16, 1);
    draw_all();   /* ...while the real directory is read behind it */
    for (;;) {
        if (scanning && !more) { /* the pictures on screen come first: they are what is being waited for */
            scan_step();
            if (!scanning) {
                if (finish_scan())
                    draw_all();
                else
                    draw_bars(); /* nothing changed: only the header's "scanning..." goes */
            }
        }
        if (first && !scanning && imp_idle && !edit_on) { /* the first start: when the scan and the imports are done, the server's pictures, once */
            first = 0;
            net_get(QUIET);
        }
        pressed = take_keys(); /* keys that went down since last time */
        if (pressed & K_DELETE) /* DELETE also reads as the left cursor: it is a delete, not a move */
            pressed &= ~K_LEFT;
        if (edit_on) { /* the edit screen has the keys */
            edit_keys(pressed);
            pressed = 0;
        } else if ((pressed & K_EDIT) && view_count)
            edit_begin();
        if (pressed & (K_UP | K_DOWN)) {
            uint8_t pg = !(z80_inp(0xfefe) & 1); /* with CAPS SHIFT the cursors move a page of rows */
            uint16_t step = pg ? GRID_COLS * GRID_ROWS : GRID_COLS;
            if (pressed & K_UP) {
                if (selected >= step)
                    move_sel(selected - step);
                else if (pg && selected >= GRID_COLS)
                    move_sel(selected % GRID_COLS); /* the top row, same column */
            }
            if (pressed & K_DOWN) {
                if (selected + step < view_count)
                    move_sel(selected + step);
                else if (view_count && selected / GRID_COLS < (view_count - 1) / GRID_COLS) {
                    uint16_t t = (view_count - 1) / GRID_COLS * GRID_COLS + selected % GRID_COLS; /* the last row, same column */
                    move_sel(pg && t < view_count ? t : view_count - 1);
                }
            }
        }
        if ((pressed & K_LEFT) && selected > 0)
            move_sel(selected - 1);
        if ((pressed & K_RIGHT) && selected + 1 < view_count)
            move_sel(selected + 1);
        if (pressed & K_GRAPH) { /* the next group */
            snd_p = FX_MOVE;
            far_map(PG_OVL);
            grp_next();
            refresh_view(0);
        }
        if (pressed & K_TRUE_VIDEO) { /* next sort order */
            sort_mode = (sort_mode + 1) % SORT_N;
            refresh_view(1);
        }
        if (pressed & K_EXTEND)
            toggle_favourite();
        if (pressed & K_INV_VIDEO) { /* reverse it */
            sort_rev ^= 1;
            refresh_view(1);
        }
        if (pressed & K_DELETE && flen) {
            fbuf[--flen] = 0;
            snd_p = FX_TYPE;
            refresh_view(0);
        }
        if (pressed & K_CAPS_LOCK)
            net_get(NONE16);
        if (pressed & K_BREAK) {
            if (flen) { /* clear the filter... */
                flen = 0;
                fbuf[0] = 0;
                refresh_view(0);
            } else
                quit_shelf(); /* ...or, with none, save and leave */
        }
        if ((pressed & K_FIRE) && view_count)
            launch_selected();
        pump_rows();
        more = 0;
        if (edit_on)
            edit_pump();
        else
            more = art_pump();
        imp_work();
        while ((c = take_char()) != 0) { /* typing: letters and digits build the filter, ENTER launches */
            if (edit_on)
                edit_char(c);
            else if (c == 13 && view_count)
                launch_selected();
            else if (c > ' ' && c < 127 && flen < FILTER_MAX) {
                fbuf[flen++] = c;
                snd_p = FX_TYPE;
                fbuf[flen] = 0;
                refresh_view(0);
            } else if (c == ' ' && flen && fbuf[flen - 1] != ' ' && flen < FILTER_MAX) {
                fbuf[flen++] = ' ';
                fbuf[flen] = 0;
                draw_bars();
            }
        }
    }
}
