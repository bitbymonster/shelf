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

#define MAX_ENTRIES 1024
#define MAX_DIRS 255
#define MAX_DEPTH 4
#define SHORT_PATH_MAX 32 /* a directory's path made of 8.3 names, "A/B~1/C" */
#define LFN_SHOW 30       /* columns of the long name the 32-column screen has room for */
#define NONE16 0xffffu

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
#define K_FIRE 0x0010u     /* joystick fire (B0 bit 4 is the "." key, which is masked out) */

/* The extended keys, with the joystick (Kempston, or a Mega Drive pad in its mode) folded in: its
 * right/left/down/up are bits 0-3 as for the arrow keys, fire is K_FIRE. */
static uint16_t ext_keys(void)
{
    uint8_t j = z80_inp(0x1f);
    if (j == 0xff) /* nothing there: the bus floats */
        j = 0;
    return (((uint16_t)ZXN_READ_REG(NR_EXT_KEYS_1) << 8) | (ZXN_READ_REG(NR_EXT_KEYS_0) & 0x0f)) | (j & 0x1f);
}

static void keys_take_over(void)
{
    ZXN_WRITE_REG(NR_ULA_CONTROL, ZXN_READ_REG(NR_ULA_CONTROL) | NR68_CANCEL_EXTENDED);
}

static void keys_give_back(void)
{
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
 * from `fav` to `art` belong to the running program (history, atlas record) and are filled in by
 * attach_all(); the others come from the scan and are what is saved in the cache and compared. */
struct entry {
    char title[LFN_SHOW + 1];       /*  0 long name, for display (".nex" removed) */
    uint8_t dir;                    /* 31 index into the folder table */
    uint8_t fav;                    /* 32 1 = favourite */
    uint16_t last, count;           /* 33 launch history */
    uint16_t art;                   /* 37 atlas record, NONE16 = none */
    uint16_t rank;                  /* 39 place in the alphabetical order of titles (rank_all); saved in the cache */
    char file[9];                   /* 41 8.3 name without ".nex", what is launched */
    uint16_t stime, sdate;          /* 50 time and date of a .bmp beside it with the same name; 0, 0 = none */
    uint32_t key;                   /* 54 hash of "folder/FILE.NEX" (the history is kept under it) */
    uint16_t h16;                   /* 58 hash16 of the title */
    uint16_t fdate;                 /* 60 the NEX file's own date (FAT format) */
    uint16_t spare;                 /* 62 customisation (run time, from shelf.cus): colour 0-7 | 0x10 = has its own name | crop << 8 */
};
struct skey { /* the first part of an entry: what sorting looks at */
    char title[LFN_SHOW + 1];
    uint8_t dir, fav;
    uint16_t last, count, art, rank;
};
#define DYN_OFF 32 /* fav, last, count, art: 7 bytes of run-time state */
#define DYN_LEN 7
typedef char assert_entry_size[sizeof(struct entry) == 64 ? 1 : -1];
typedef char assert_skey_size[sizeof(struct skey) == 41 ? 1 : -1];

/* Scratch buffers in the unused ULA bitmap ($4000-$57ff; the ULA is off), which keeps them out of the
 * program's own memory, where every byte counts. The thumbnail takes $4000-$4a1f, the importer's
 * palette and sums $5320-$57cf. The rest is here; none of these is used across a call to another user. */
#define imp_buf ((uint8_t *)0x4a20)        /* 256: importer's read buffer */
#define imp_cx ((uint8_t *)0x4b20)         /* 72: source columns that fall in each output column */
#define imp_out ((uint8_t *)0x4b68)        /* 72 */
#define imp_ent (*(struct entry *)0x4bb0)  /* 64: the game being imported (a copy: the scan cannot change it) */
#define te (*(struct entry *)0x4bf0)       /* 64: draw_tile, scan_same */
#define be (*(struct entry *)0x4c30)       /* 64: draw_bars, scan_same */
#define bounce ((uint16_t *)0x4c70)        /* 128: scratch for rebuild_view, the scan, the importer's paths */
#define dir_rank ((uint8_t *)0x4cf0)       /* 255: alphabetical place of each of cur's folders */
#define art_done ((uint8_t *)0x4df0)       /* 128: bit set: its thumbnail is on screen in the ring */
#define sbuf ((char *)0x4f00)              /* 32: a file name's stem (find_sidecar, pair_one), a title (attach_all, imp_finish) */
#define tbuf ((char *)0x4f20)              /* 32: cmp_title */
#define pbuf ((char *)0x4f40)              /* 48: a path (still_there, imp_start) */
#define ne (*(struct entry *)0x4f70)       /* 64: add_entry */
#define le (*(struct entry *)0x4fb0)       /* 64: launch */
#define ldbuf ((char *)0x4ff0)             /* 32: launch's folder path */
#define cmdbuf ((char *)0x5010)            /* 18: launch's command */
#define home ((char *)0x5030)              /* 48: the folder Shelf started in; a failed launch may leave us elsewhere */
#define scan_path ((char *)0x5060)         /* 32: the folder being scanned */
#define ec (*(struct cus *)0x5120)         /* 37: the edit screen's working copy of a customisation */
#define edit_old (*(struct cus *)0x5150)   /* 37: ...and the one it started from */
#define etitle ((char *)0x5180)            /* 32: the game's own title */
#define imp_redo ((uint8_t *)0x51b0)       /* 128: bit set: import this picture again (its crop changed) */
#define imp_bad ((uint8_t *)0x4e70)        /* 128: bit set: a picture that could not be imported; not tried again this run */

/* The folders found, in two pages per set (cur and nxt, as with the entries): the 8.3 path of each, 32
 * bytes apiece ([0] is "."), with their count after them; and the long names, for display: a table of
 * offsets (u16 each, 0 = none kept) into a pool of long paths like "Games/Ultima V". */
#define DIR_COUNT 8160 /* offset of the count in the path page: MAX_DIRS * SHORT_PATH_MAX */
#define POOL_TEXT 512  /* the pool's own header: bytes used (u16), then an offset per folder */
#define POOL_MAX 8192
#define LONG_SHOW 60 /* columns of a long path kept: what the footer has room for */
#define DPG(s) ((s) ? PG_DIRS_B : PG_DIRS)
#define PPG(s) ((s) ? PG_POOL_B : PG_POOL)

static uint8_t base_cur = PG_ENT_A, base_nxt = PG_ENT_B;
static uint8_t dirs_cur = 0, dirs_nxt = 1; /* which set of folder pages */
static uint16_t cur_count, nxt_count;
static uint8_t scan_pos, scanning;

static struct entry *ent_ptr(uint8_t base, uint16_t i) /* in the window: use at once */
{
    far_map((uint8_t)(base + (i >> 7)));
    return (struct entry *)(FAR_WIN + ((i & 127) << 6));
}

static void ent_get(uint8_t base, uint16_t i, struct entry *dst)
{
    memcpy(dst, ent_ptr(base, i), sizeof *dst);
}

static uint8_t *dpage(uint8_t s)
{
    far_map(DPG(s));
    return FAR_WIN;
}

static uint8_t *ppage(uint8_t s)
{
    far_map(PPG(s));
    return FAR_WIN;
}

static uint8_t dcount(uint8_t s)
{
    return dpage(s)[DIR_COUNT];
}

static void dirset_init(uint8_t s)
{
    uint8_t *p = dpage(s);
    memset(p, 0, DIR_COUNT + 1);
    strcpy((char *)p, ".");
    p[DIR_COUNT] = 1;
    p = ppage(s);
    memset(p, 0, POOL_TEXT);
    *(uint16_t *)p = POOL_TEXT;
}

static void dir_path(uint8_t s, uint8_t d, char *out)
{
    strcpy(out, (char *)dpage(s) + ((uint16_t)d << 5));
}

/* The folder as the Browser shows it (long names), or its short path if none was kept. `out` holds LONG_SHOW + 1. */
static void dir_long(uint8_t s, uint8_t d, char *out)
{
    uint8_t *p = ppage(s);
    uint16_t o = ((uint16_t *)(p + 2))[d];
    if (o)
        strcpy(out, (char *)p + o);
    else
        dir_path(s, d, out);
}

/* One F_READDIR entry in "LFN and short" mode: attr, long name, short name, then time, date, size. */
/* In the ULA bitmap area, out of the way of the stack: the vector table is at $5B00-$5C5F, this is $5D00-$5E1F, the content map starts at $6000. */
#define ebuf ((uint8_t *)0x5d00)
#define EBUF_SIZE (1 + 261 + 13 + 8 + 4)
#define OPENDIR_LFN_AND_SHORT 0x18

static uint8_t ends_with(const char *s, const char *ext) /* ext: "nex" */
{
    size_t n = strlen(s);
    return n > 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == ext[0] && (s[n - 2] | 0x20) == ext[1] &&
           (s[n - 1] | 0x20) == ext[2];
}

/* A game's key: a hash of "folder/FILE.NEX" (djb2, case-folded, never 0). `dir` is "" for the top folder. */
static uint32_t entry_key(const char *dir, const char *file)
{
    uint32_t h = 5381;
    const char *p;
    if (dir[0]) {
        for (p = dir; *p; p++)
            h = (h << 5) + h + (uint8_t)toupper(*p);
        h = (h << 5) + h + '/';
    }
    for (p = file; *p; p++)
        h = (h << 5) + h + (uint8_t)toupper(*p);
    return h ? h : 1;
}

/* ---- scanning ---- */
static uint8_t root_art, art_last; /* the top art folder (scanned last), and whether it is now its turn */
static void scan_long(uint8_t n, const char *lfn); /* below */
static void add_dir(const char *parent, const char *name, uint8_t depth, const char *lfn)
{
    uint8_t *pg = dpage(dirs_nxt), n = pg[DIR_COUNT];
    char *p = (char *)pg + ((uint16_t)n << 5);
    if (n >= MAX_DIRS || depth > MAX_DEPTH)
        return;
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
    pg[DIR_COUNT] = n + 1;
    if (parent[0] == '.' && !parent[1] && !strcasecmp(name, "ART"))
        root_art = n; /* the art folder at the top: scanned last, once every game is known */
    scan_long(n, lfn);
}

static void add_entry(uint8_t d, const char *dpath, const char *lfn, const char *sfn)
{
    size_t n = strlen(lfn) - 4;
    if (n > LFN_SHOW)
        n = LFN_SHOW;
    memset(&ne, 0, sizeof ne);
    memcpy(ne.title, lfn, n);
    memcpy(ne.file, sfn, strlen(sfn) - 4); /* without ".NEX" */
    ne.fdate = sfn[strlen(sfn) + 4] << 8 | (uint8_t)sfn[strlen(sfn) + 3]; /* readdir: time, then date, after the names */
    ne.dir = d;
    ne.art = NONE16;
    ne.key = entry_key(d ? dpath : "", sfn);
    ne.h16 = hash16(ne.title);
    memcpy(ent_ptr(base_nxt, nxt_count), &ne, sizeof ne);
    nxt_count++;
}

/* The folder's .bmp files, matched to the games just found in it (entries first..nxt_count-1) by long
 * name. The folder is read a second time for them, since readdir order is arbitrary and a picture may
 * be listed before its game; a hash of the name keeps the search cheap. */
#define ART_FLAG 0x8000u /* in an entry's sdate: its picture is in an art folder, not beside it (years past 2087 do not occur) */
static uint8_t pair_dir = 0xff; /* only entries of this folder; 0xff = any */
static uint16_t pair_flag;
static void pair_one(uint16_t first)
{
    char *stem = sbuf;
    const char *lfn = (const char *)ebuf + 1;
    const char *sfn = lfn + strlen(lfn) + 1;
    const uint8_t *tp = (const uint8_t *)sfn + strlen(sfn) + 1; /* time, date */
    size_t n;
    uint16_t hs, j;
    struct entry *e;
    if ((ebuf[0] & ESX_DIR_A_DIR) || !ends_with(lfn, "bmp"))
        return;
    n = strlen(lfn) - 4;
    if (n > LFN_SHOW)
        n = LFN_SHOW;
    memcpy(stem, lfn, n);
    stem[n] = 0;
    hs = hash16(stem);
    for (j = first; j < nxt_count; j++) {
        e = ent_ptr(base_nxt, j);
        if (e->h16 == hs && !e->stime && !e->sdate && (pair_dir == 0xff || e->dir == pair_dir) && !strcasecmp(e->title, stem)) {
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
static uint8_t scan_h = 0xff, scan_phase, scan_depth, scan_bmps;
static uint16_t scan_first;

static void scan_abort(void)
{
    if (scan_h != 0xff)
        esx_f_closedir(scan_h);
    scan_h = 0xff;
}

/* Keep folder n's long path: its parent's (the folder being scanned), a slash, its own long name. */
static void scan_long(uint8_t n, const char *lfn)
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
    if (used + l <= POOL_MAX) {
        memcpy(p + used, lb, l);
        ((uint16_t *)(p + 2))[n] = used;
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
        scan_bmps = 0;
        scan_phase = 0;
        pair_dir = 0xff;
        pair_flag = 0;
        q = strrchr(scan_path, '/');
        if (!strcasecmp(q ? q + 1 : scan_path, "ART")) { /* an art folder: its pictures go to the games of its parent */
            scan_phase = 1;
            scan_first = 0;
            pair_flag = ART_FLAG;
            if (q) { /* ...in that folder only; the top one pairs with every game */
                char *t = (char *)bounce;
                uint8_t d;
                for (d = 0; d < dcount(dirs_nxt); d++) {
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
            if (scan_phase == 0 && scan_bmps && nxt_count > scan_first) {
                scan_phase = 1;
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
            else if (ends_with(lfn, "bmp"))
                scan_bmps = 1;
        }
    }
}

/* ---- the cache file ----
 * shelf.idx sits in the folder Shelf was started from: a header, the folder table, then the entries.
 * A reset can land at any time and FAT has no journal, so it is only ever a cache: bad or missing
 * means rescan. Only written when it changed. */
#define IDX_NAME "shelf.idx"
struct idx_head {
    char magic[4];  /* "SHX6" */
    uint16_t esize; /* sizeof(struct entry): a rebuilt Shelf with a new layout ignores an old file */
    uint16_t count;
    uint16_t pool;  /* bytes of the long-name pool in use */
    uint8_t ndirs;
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
        if ((write ? esx_f_write(h, FAR_WIN + off, n) : esx_f_read(h, FAR_WIN + off, n)) != n)
            return 0;
        off += n;
        len -= n;
    }
    return 1;
}

/* The first `count` entries of cur. */
static uint8_t ent_io(uint8_t h, uint16_t count, uint8_t write)
{
    uint16_t i, n;
    for (i = 0; i < count; i += n) {
        n = 128 - (i & 127);
        if (n > count - i)
            n = count - i;
        if (!far_io(h, (uint8_t)(base_cur + (i >> 7)), (i & 127) << 6, n << 6, write))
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
    if (esx_f_read(h, &hd, sizeof hd) == sizeof hd && !memcmp(hd.magic, "SHX6", 4) && hd.esize == sizeof(struct entry) &&
        hd.count <= MAX_ENTRIES && hd.ndirs && hd.pool >= POOL_TEXT && hd.pool <= POOL_MAX) {
        ok = far_io(h, DPG(dirs_cur), 0, (uint16_t)hd.ndirs << 5, 0) && far_io(h, PPG(dirs_cur), 0, hd.pool, 0) &&
             ent_io(h, hd.count, 0);
        dpage(dirs_cur)[DIR_COUNT] = hd.ndirs;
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
    memcpy(hd.magic, "SHX6", 4);
    hd.esize = sizeof(struct entry);
    hd.count = cur_count;
    hd.ndirs = dcount(dirs_cur);
    hd.pool = *(uint16_t *)ppage(dirs_cur);
    esx_f_write(h, &hd, sizeof hd);
    far_io(h, DPG(dirs_cur), 0, (uint16_t)hd.ndirs << 5, 1);
    far_io(h, PPG(dirs_cur), 0, hd.pool, 1);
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
#define MAX_STATE 512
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
static const char *const sort_names[SORT_N] = {"name", "last played", "most played", "folder", "recently added"};
static uint8_t sort_mode, sort_rev;

static struct rec *recs(void)
{
    far_map(PG_STATE);
    return (struct rec *)FAR_WIN;
}

/* A hash table over the records (slot -> record number, 0xffff = empty), in the same page after them: a
 * lookup is one probe instead of a scan, which matters when attach_all asks once per game. */
#define ST_HASH 5632
#define ST_SLOTS 1024
static void rec_hash_add(uint16_t i, uint32_t key)
{
    uint16_t *t = (uint16_t *)(FAR_WIN + ST_HASH), h = (uint16_t)key & (ST_SLOTS - 1);
    while (t[h] != NONE16)
        h = (h + 1) & (ST_SLOTS - 1);
    t[h] = i;
}

static void rec_hash_build(void)
{
    struct rec *r = recs();
    uint16_t i;
    memset(FAR_WIN + ST_HASH, 0xff, ST_SLOTS * 2);
    for (i = 0; i < st.n; i++)
        rec_hash_add(i, r[i].key);
}

static struct rec *find_rec(uint32_t key) /* in the window: use at once */
{
    struct rec *r = recs();
    uint16_t *t = (uint16_t *)(FAR_WIN + ST_HASH), h = (uint16_t)key & (ST_SLOTS - 1), i;
    while ((i = t[h]) != NONE16) {
        if (r[i].key == key)
            return r + i;
        h = (h + 1) & (ST_SLOTS - 1);
    }
    return 0;
}

static void state_load(void)
{
    uint8_t h = esx_f_open("shelf.dat", ESX_MODE_R | ESX_MODE_OPEN_EXIST), hd[10];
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
            ok = far_io(h, PG_STATE, 0, n * REC_SIZE, 0);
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
    }
}

static void state_save(void)
{
    uint8_t h;
    memcpy(st.magic, "SHL4", 4);
    st.sort = sort_mode;
    st.rev = sort_rev;
    go_home();
    h = esx_f_open("shelf.dat", ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    esx_f_write(h, &st, sizeof st);
    far_io(h, PG_STATE, 0, st.n * REC_SIZE, 1);
    esx_f_close(h);
}

/* The record for a game, made if it has none. When the table is full the one launched longest ago
 * goes, but never a favourite. */
static struct rec *rec_for(uint32_t key)
{
    struct rec *r = find_rec(key), *t;
    uint16_t i;
    if (r)
        return r;
    t = recs();
    if (st.n < MAX_STATE) {
        r = &t[st.n];
        rec_hash_add(st.n++, key);
    } else {
        r = 0;
        for (i = 0; i < st.n; i++)
            if (!t[i].fav && (!r || t[i].last < r->last))
                r = &t[i];
        if (!r)
            r = &t[0]; /* all favourites: the table is full of them, so lose the first */
    }
    memset(r, 0, sizeof *r);
    r->key = key;
    if (st.n >= MAX_STATE && !find_rec(key)) /* a record was replaced: its old key is still in the table */
        rec_hash_build();
    return r;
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
#define MAX_CUS 128
struct cus {
    uint32_t key;
    uint8_t colour; /* 0-7, an index into panel_col */
    uint8_t crop;   /* 0 = the middle; 1-17 = the window's place, from the top of the picture to the bottom */
    char name[LFN_SHOW + 1];
};
static uint8_t cus_n;

static struct cus *cus_at(uint8_t i)
{
    far_map(PG_CUS);
    return (struct cus *)FAR_WIN + i;
}

static struct cus *cus_find(uint32_t key) /* in the window: use at once */
{
    uint8_t i;
    struct cus *c = cus_at(0);
    for (i = 0; i < cus_n; i++, c++)
        if (c->key == key)
            return c;
    return 0;
}

static void cus_load(void)
{
    uint8_t h = esx_f_open("shelf.cus", ESX_MODE_R | ESX_MODE_OPEN_EXIST), hd[5];
    cus_n = 0;
    if (h == 0xff)
        return;
    if (esx_f_read(h, hd, 5) == 5 && !memcmp(hd, "SHC1", 4) && hd[4] <= MAX_CUS &&
        far_io(h, PG_CUS, 0, hd[4] * sizeof(struct cus), 0))
        cus_n = hd[4];
    esx_f_close(h);
}

static void cus_save(void)
{
    uint8_t h;
    go_home();
    h = esx_f_open("shelf.cus", ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return;
    esx_f_write(h, "SHC1", 4);
    esx_f_write(h, &cus_n, 1);
    far_io(h, PG_CUS, 0, cus_n * sizeof(struct cus), 1);
    esx_f_close(h);
}

/* ---- thumbnails ----
 * shelf.art is the atlas: one 72x36 picture per game, which Shelf reads and, from .bmp files beside
 * the games, also builds (tools/mkart.py can build one on a PC too). Layout:
 *     0      "SAR3", u16 count, u8 72, u8 36
 *     8      ART_MAX titles, 32 bytes each: the game's file name without ".nex", padded with NULs
 *     32776  ART_MAX stamps, 4 bytes each: time and date of the .bmp the picture came from (0 = unknown)
 *     36872  ART_MAX pictures of 72*36 bytes, row by row, one byte RRRGGGBB each
 * The tables have fixed room so an import only appends a picture and then updates the table: the
 * count is written last, so a reset part-way through just loses that one picture.
 * Shelf keeps the titles and stamps in pages (far.h) with a hash table over the titles; a picture is
 * read when it is shown, through a buffer in the ULA bitmap area ($4000-$57FF): the ULA is off. */
#define ART_W 72
#define ART_H 36
#define ART_BYTES (ART_W * ART_H)
#define ART_MAX 1024
#define ART_TITLE 32
#define ART_KEYS_OFF 8UL
#define ART_STAMPS_OFF (ART_KEYS_OFF + (uint32_t)ART_MAX * ART_TITLE)
#define ART_DATA_OFF (ART_STAMPS_OFF + (uint32_t)ART_MAX * 4)
#define ART_THUMB ((uint8_t *)0x4000)        /* 2592 bytes */
#define IMP_PAL ((uint8_t *)0x5320)          /* importer: 768 bytes, ends at $5620 */
#define IMP_ACC ((uint16_t *)0x5620)         /* importer: 72 * 3 * 2 = 432 bytes, ends at $57D0 */
/* In the stamp page: stamps (2 words each) from 0, then the 16-bit hash of each title from ART_H16. */
#define ART_H16 4096
#define ART_HASH 2048 /* slots in the hash table page; a slot holds record+1, 0 = empty */
static uint8_t art_fh = 0xff;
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
    go_home();
    art_reset_tables();
    imp_idle = 0;
    art_fh = esx_f_open("shelf.art", ESX_MODE_RW | ESX_MODE_OPEN_EXIST);
    if (art_fh == 0xff)
        return;
    j = 0;
    if (esx_f_read(art_fh, hd, 8) != 8 || memcmp(hd, "SAR3", 4) || hd[6] != ART_W || hd[7] != ART_H ||
        (j = hd[4] | (hd[5] << 8)) > ART_MAX)
        goto bad;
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
    art_fh = esx_f_open("shelf.art", ESX_MODE_RW | ESX_MODE_OPEN_CREAT_TRUNC);
    if (art_fh == 0xff)
        return;
    memcpy(ART_THUMB, "SAR3\0\0\x48\x24", 8); /* 72 = 0x48, 36 = 0x24 */
    esx_f_write(art_fh, ART_THUMB, 8);
    memset(ART_THUMB, 0, ART_BYTES);
    while (left) { /* the tables, zeroed, so the pictures that follow are appended not seeked to */
        n = left > ART_BYTES ? ART_BYTES : (uint16_t)left;
        esx_f_write(art_fh, ART_THUMB, n);
        left -= n;
    }
    art_reset_tables();
}

/* ---- the view: which entries show, in which order ----
 * `order` lists every entry in the current sort order (sorting is the slow part, and only needed when
 * the sort, the favourites or the library change); `view` is `order` filtered by what has been typed
 * (cheap, so it can be redone at every key). Both are in the index page. Typing builds `filter`; every
 * space-separated word of it must appear in the title as a subsequence (so "mnr" finds "Manic Miner"),
 * in any case. */
#define FILTER_MAX 24
/* page PG_KEY: the sort keys (below), then the order and the merge scratch */
#define KEY_ORD 4096
#define KEY_TMP 6144
#define IDX_VIEW 0     /* in page PG_IDX */
static uint16_t view_count;
static char filter[FILTER_MAX + 1];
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
        switch (sort_mode) {
        case SORT_RECENT:
            prim = 0x7fff - (e->last > 0x7fff ? 0x7fff : e->last);
            break;
        case SORT_PLAYED:
            prim = 0x7fff - (e->count > 0x7fff ? 0x7fff : e->count);
            break;
        case SORT_FOLDER:
            prim = dir_rank[e->dir];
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
        rk = e->rank;
        hi = e->fav ? 0 : 0x8000;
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
    const char *dp = (const char *)dpage(dirs_cur);
    uint8_t nd = dp[DIR_COUNT];
    struct rec *r;
    uint32_t key;
    uint16_t i, a, h16, last, count, sp;
    uint8_t fav, b, c;
    struct entry *e;
    struct cus *cu;
    for (b = 0; b < nd; b++) {
        dir_rank[b] = 0;
        for (c = 0; c < nd; c++) {
            int d = strcasecmp(dp + ((uint16_t)c << 5), dp + ((uint16_t)b << 5));
            if (d < 0 || (!d && c < b))
                dir_rank[b]++;
        }
    }
    memset(art_done, 0, MAX_ENTRIES / 8);
    memset(imp_bad, 0, MAX_ENTRIES / 8);
    memset(imp_redo, 0, MAX_ENTRIES / 8);
    imp_idle = 0;
    for (i = 0; i < cur_count; i++) {
        e = ent_ptr(base_cur, i);
        key = e->key;
        h16 = e->h16;
        strcpy(title, e->title);
        r = find_rec(key);
        last = r ? r->last : 0;
        count = r ? r->count : 0;
        fav = r ? r->fav : 0;
        a = art_find(title, h16);
        sp = 0;
        if (cus_n && (cu = cus_find(key)) != 0)
            sp = cu->colour | (cu->name[0] ? 0x10 : 0) | ((uint16_t)cu->crop << 8);
        e = ent_ptr(base_cur, i);
        e->spare = sp;
        e->last = last;
        e->count = count;
        e->fav = fav;
        e->art = a;
    }
}

/* Rebuild view[] from the filter (and, if asked, the sort order); the entry `keep` stays selected if it is still shown. */
static uint16_t selected; /* position in view[] */
static void rebuild_view(uint16_t keep, uint8_t resort)
{
    uint16_t i, e, n;
    if (resort)
        sort_order();
    view_count = 0;
    if (!flen) {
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
            if (matches(ent_ptr(base_cur, e)->title))
                VIEW(view_count++) = e;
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
 * Reads an uncompressed 8-, 24- or 32-bit BMP of any size up to 2048 square, crops the middle 2:1 band,
 * box-filters it to 72x36 and dithers it to RRRGGGBB (the same as tools/mkart.py). It is done a few
 * source rows at a time, so the caller can carry on with other things between steps: nothing here
 * waits for the card for more than one small read or write. Each finished output row goes straight
 * to the atlas, so no picture-sized buffer is needed.
 * A game's picture comes from, in this order: a .bmp beside it, a .bmp in an art folder (its own, or the
 * top one; the scan pairs them and marks the stamp with ART_FLAG), or the loading screen inside the
 * NEX itself (Layer 2 256x192, ULA or LoRes; the screens are at fixed places in the file). */
#define IMP_ROWS_PER_STEP 4
#define IMP_CHUNK 240 /* a multiple of 1, 3 and 4 bytes per pixel */
static uint8_t imp_active, imp_fh = 0xff;
static uint16_t imp_e;
static uint8_t imp_bpp, imp_topdown, imp_band, imp_new, imp_nex, imp_ula;
static uint32_t imp_off; /* a ULA screen's place in the file: its rows are read one at a time */
static uint16_t imp_rec;
static uint16_t imp_w, imp_h, imp_y0, imp_ch, imp_r, imp_re, imp_rows;
static uint32_t imp_stride;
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
    BIT_SET(imp_bad, imp_e);
    imp_abort();
}

/* The 8.3 name of the .bmp beside a game: the folder is read for it, since a long name's short form
 * cannot be worked out. Only done when a picture is about to be imported. */
static uint8_t find_sidecar(const char *dirpath, const char *title, char *out)
{
    uint8_t h = esx_f_opendir_ex(dirpath, OPENDIR_LFN_AND_SHORT), found = 0;
    char *stem = sbuf;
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
    static char sfn[13];
    char *c = (char *)bounce;
    uint8_t d = imp_ent.dir, art = (imp_ent.sdate & ART_FLAG) != 0, k, f;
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
        if (find_sidecar(c, imp_ent.title, sfn)) {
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

/* 3 bits to 8 */
static uint8_t x3(uint8_t v)
{
    return (v << 5) | (v << 2) | (v >> 1);
}

static void pal_nex(uint8_t i, uint8_t b0, uint8_t b1) /* a Next palette entry: RRRGGGBB, then blue's low bit */
{
    IMP_PAL[i * 3 + 0] = x3(b0 >> 5);
    IMP_PAL[i * 3 + 1] = x3((b0 >> 2) & 7);
    IMP_PAL[i * 3 + 2] = x3(((b0 & 3) << 1) | (b1 & 1));
}

/* The NEX's loading screen: sets up the picture's size and place, and the palette. */
static uint8_t imp_open_nex(uint32_t *off)
{
    uint8_t *b = imp_buf, f, i, v, pal;
    uint16_t k, m;
    if (esx_f_read(imp_fh, b, 16) != 16 || memcmp(b, "Next", 4))
        return 0;
    f = b[10];
    imp_w = 256;
    imp_h = 192;
    imp_ula = 0;
    if (!(f & 3)) {
        if (!(f & 4))
            return 0; /* none, or only a screen this does not read */
        imp_w = 128;
        imp_h = 96;
    }
    if (f & 1)
        imp_ula = 0;
    else if (f & 2)
        imp_ula = 1;
    imp_topdown = 1;
    imp_bpp = 8;
    imp_stride = imp_w;
    pal = (f & 5) && !(f & 0x80); /* a palette follows the header */
    *off = pal ? 1024 : 512;
    imp_off = *off;
    if (imp_ula) { /* the 16 Spectrum colours: index = bright * 8 + colour */
        for (i = 0; i < 16; i++) {
            v = i & 8 ? 255 : 197;
            IMP_PAL[i * 3 + 0] = i & 2 ? v : 0;
            IMP_PAL[i * 3 + 1] = i & 4 ? v : 0;
            IMP_PAL[i * 3 + 2] = i & 1 ? v : 0;
        }
    } else if (pal) {
        esx_f_seek(imp_fh, 512, ESX_SEEK_SET);
        for (k = 0; k < 256; k += 120) {
            m = 256 - k > 120 ? 120 : 256 - k;
            if (esx_f_read(imp_fh, b, m * 2) != m * 2)
                return 0;
            for (i = 0; i < m; i++)
                pal_nex(k + i, b[i * 2], b[i * 2 + 1]);
        }
    } else { /* no palette in the file: the default one */
        k = 0;
        do
            pal_nex(k, k, k & 3 ? 1 : 0);
        while (++k < 256);
    }
    return 1;
}

/* A .bmp: sets up the same, from its headers. */
static uint8_t imp_open_bmp(uint32_t *offp)
{
    uint8_t *b = imp_buf;
    uint16_t dib, clr, i, n;
    uint32_t off;
    int32_t h32;
    imp_ula = 0;
    if (esx_f_read(imp_fh, b, 54) != 54 || b[0] != 'B' || b[1] != 'M')
        return 0;
    off = u32le(b + 10);
    dib = (uint16_t)u32le(b + 14);
    imp_w = (uint16_t)u32le(b + 18);
    h32 = (int32_t)u32le(b + 22);
    imp_bpp = b[28];
    clr = u16le(b + 46);
    imp_topdown = h32 < 0;
    imp_h = (uint16_t)(h32 < 0 ? -h32 : h32);
    if (dib < 40 || u32le(b + 30) > 3 || u32le(b + 30) == 1 || u32le(b + 30) == 2 || (imp_bpp != 8 && imp_bpp != 24 && imp_bpp != 32) ||
        imp_w < 8 || imp_w > 2048 || imp_h < 8 || imp_h > 2048)
        return 0;
    if (imp_bpp == 8) { /* palette: B,G,R,0 quads after the headers */
        n = clr ? clr : 256;
        if (n > 256)
            n = 256;
        esx_f_seek(imp_fh, 14UL + dib, ESX_SEEK_SET);
        for (i = 0; i < n; i += 60) { /* 60 quads = 240 bytes */
            uint16_t k, m = n - i > 60 ? 60 : n - i;
            if (esx_f_read(imp_fh, b, m * 4) != m * 4)
                return 0;
            for (k = 0; k < m; k++) {
                IMP_PAL[(i + k) * 3 + 0] = b[k * 4 + 2];
                IMP_PAL[(i + k) * 3 + 1] = b[k * 4 + 1];
                IMP_PAL[(i + k) * 3 + 2] = b[k * 4];
            }
        }
    }
    imp_stride = imp_bpp == 8 ? ((uint32_t)imp_w + 3) & ~3UL : imp_bpp == 24 ? ((uint32_t)imp_w * 3 + 3) & ~3UL : (uint32_t)imp_w * 4;
    *offp = off;
    return 1;
}

static uint8_t imp_start(uint16_t e)
{
    char *path = pbuf;
    uint32_t off;
    imp_e = e;
    BIT_CLR(imp_redo, e);
    ent_get(base_cur, e, &imp_ent);
    imp_nex = !imp_ent.stime && !imp_ent.sdate; /* no .bmp found by the scan: the game's own loading screen */
    if (imp_nex) {
        path[0] = 0;
        if (imp_ent.dir) {
            dir_path(dirs_cur, imp_ent.dir, path);
            strcat(path, "/");
        }
        strcat(path, imp_ent.file);
        strcat(path, ".nex");
    } else if (!find_pic(path)) {
        BIT_SET(imp_bad, e);
        return 0;
    }
    imp_fh = esx_f_open(path, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (imp_fh == 0xff) {
        BIT_SET(imp_bad, e);
        return 0;
    }
    imp_active = 1;
    if (!(imp_nex ? imp_open_nex(&off) : imp_open_bmp(&off))) {
        imp_fail();
        return 0;
    }
    imp_ch = imp_w / 2 < imp_h ? imp_w / 2 : imp_h; /* the middle band, 2:1 like the thumbnail */
    imp_y0 = imp_ent.spare >> 8 ? (imp_h - imp_ch) * ((imp_ent.spare >> 8) - 1) / 16 : (imp_h - imp_ch) / 2; /* the window: the middle, or as set in the edit screen */
    imp_r = imp_topdown ? imp_y0 : imp_h - imp_y0 - imp_ch; /* file rows to read: bottom-up files go backwards */
    imp_re = imp_r + imp_ch;
    memset(imp_cx, 0, ART_W);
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
    imp_new = imp_ent.art == NONE16;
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
        imp_rec = imp_ent.art;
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
    uint8_t hd[2];
    char *title = sbuf;
    uint16_t stamp[2], *sp;
    memset(title, 0, ART_TITLE);
    strcpy(title, imp_ent.title);
    stamp[0] = imp_ent.stime;
    stamp[1] = imp_ent.sdate;
    esx_f_seek(art_fh, ART_KEYS_OFF + (uint32_t)imp_rec * ART_TITLE, ESX_SEEK_SET);
    esx_f_write(art_fh, title, ART_TITLE);
    esx_f_seek(art_fh, ART_STAMPS_OFF + (uint32_t)imp_rec * 4, ESX_SEEK_SET);
    esx_f_write(art_fh, stamp, 4);
    memcpy(art_title(imp_rec), title, ART_TITLE);
    sp = art_stamp(imp_rec);
    sp[0] = stamp[0];
    sp[1] = stamp[1];
    if (imp_new) {
        art_hash_add(imp_rec, imp_ent.h16);
        art_count++;
        hd[0] = (uint8_t)art_count;
        hd[1] = (uint8_t)(art_count >> 8);
        esx_f_seek(art_fh, 4, ESX_SEEK_SET);
        esx_f_write(art_fh, hd, 2);
    }
    ent_ptr(base_cur, imp_e)->art = imp_rec;
    BIT_CLR(art_done, imp_e); /* so it is shown */
    imp_abort();
}

/* One row of a ULA screen as 256 palette indexes (bright * 8 + colour) in imp_buf: its bitmap and attribute rows are far apart. */
static uint8_t ula_row(uint8_t y)
{
    uint8_t *bm = (uint8_t *)bounce, *at = bm + 32, x, bit, a, ink, paper;
    esx_f_seek(imp_fh, imp_off + (((uint16_t)(y & 0xc0) << 5) | ((uint16_t)(y & 7) << 8) | ((uint16_t)(y & 0x38) << 2)), ESX_SEEK_SET);
    if (esx_f_read(imp_fh, bm, 32) != 32)
        return 0;
    esx_f_seek(imp_fh, imp_off + 6144 + ((uint16_t)(y >> 3) << 5), ESX_SEEK_SET);
    if (esx_f_read(imp_fh, at, 32) != 32)
        return 0;
    for (x = 0; x < 32; x++) {
        a = at[x];
        ink = (a & 7) | ((a & 0x40) >> 3);
        paper = ((a >> 3) & 7) | ((a & 0x40) >> 3);
        for (bit = 0; bit < 8; bit++)
            imp_buf[x * 8 + bit] = (bm[x] << bit) & 0x80 ? ink : paper;
    }
    return 1;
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
            len = imp_ula ? 256 : remaining > IMP_CHUNK ? IMP_CHUNK : (uint16_t)remaining;
            got = imp_ula ? (ula_row((uint8_t)y) ? 256 : 0) : esx_f_read(imp_fh, imp_buf, len);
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
        stime = p->stime;
        sdate = p->sdate;
        art = p->art;
        if (art == NONE16)
            return e;
        sp = art_stamp(art);
        if (sp[0] != stime || sp[1] != sdate)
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
#define CELL_W 80
#define CELL_H 64
#define VIEW_H 192 /* lines between the header and the footer */
#define GRID_TOP (SCR_TOP + 16) /* screen line where the grid starts */
#define TILE_CHARS 17 /* text columns inside a tile */
#define SCROLL_STEP 8 /* pixels per frame */

/* Realtime state. The interrupt (rt_tick, once per frame) owns scroll_px and the frame's position and
 * reads scroll_to and the targets; the main loop (drawing, the card) writes the latter through publish(). */
static uint16_t scroll_want;                /* main's own idea of where the grid should be */
static volatile uint16_t scroll_px, scroll_to;
static volatile uint16_t drawn[4];          /* which grid row each ring slot holds; NONE16 = none */
static volatile int16_t tgt_x, tgt_y;       /* the selected cell, in grid coordinates */
static volatile uint8_t tgt_show;
static volatile int16_t frame_vx, frame_vy; /* where the selection frame is now (eased towards the target) */
static volatile uint16_t frame_lx = 0xffff, frame_ly, frame_lp; /* what the sprites were last placed for */
static volatile uint8_t rt_on;              /* is the interrupt running? */
static volatile uint16_t keys_new;          /* extended keys that went down since the main loop last looked */
static volatile uint8_t chq[8], chq_r, chq_w; /* typed characters */
static uint8_t frame_ticks, frame_phase;
extern void isr_start(void);
extern void isr_stop(void);

/* A favourite wears a small star badge in the top right of its picture. The picture is drawn over
 * the badge's place, so this is called after the picture, whichever way it got there. */
#define BADGE_W 12
#define BADGE_H 10
static void draw_badge(uint16_t i)
{
    uint8_t slot = (i / GRID_COLS) & 3;
    uint16_t x = (i % GRID_COLS) * CELL_W + 4 + ART_W - BADGE_W;
    uint8_t col = x / 4 + 1; /* text cell inside the badge */
    tm_clear_rect(col, slot * 8 + 1, 2, 1);
    if (!ent_ptr(base_cur, view_at(i))->fav)
        return;
    l2_rect(x, slot * CELL_H + 8, BADGE_W, BADGE_H, C_BG);
    tm_text(col, slot * 8 + 1, "*", T_HILITE, 1);
}

static const uint8_t tints[8] = {0x90, 0x34, 0x2a, 0xb4, 0x6e, 0x92, 0x1b, 0x8d}; /* for tiles without a picture */

/* A tile: panel, picture area, two lines of title. `fresh` paints the picture area (a tint; the real
 * picture follows from art_pump) - without it only what depends on the selection is repainted, so
 * moving the selection never touches, or re-reads, the pictures. */
static const uint8_t panel_col[8][2] = {{C_PANEL, C_PANEL_SEL}, {0x84, 0xe0}, {0x14, 0x1c}, {0x02, 0x03}, {0x61, 0xa3}, {0x0d, 0x17}, {0x68, 0xa8}, {0x6d, 0xb6}};

/* A game with its own name shows that instead of the file's. */
static void show_name(struct entry *e)
{
    struct cus *c;
    if ((e->spare & 0x10) && (c = cus_find(e->key)) != 0)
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
        draw_badge(i);
    } else {
        l2_rect(x + 2, y + 2, CELL_W - 4, 2, pc);          /* the panel round the picture */
        l2_rect(x + 2, y + 4, 2, ART_H, pc);
        l2_rect(x + 4 + ART_W, y + 4, 2, ART_H, pc);
        l2_rect(x + 2, y + 4 + ART_H, CELL_W - 4, CELL_H - 6 - ART_H, pc);
    }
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
    tm_text(tcol, trow + 1, p, sel ? T_HILITE : T_DIM, TILE_CHARS);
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

static uint16_t next_px(uint16_t px, uint16_t to)
{
    if (px < to)
        return to - px < SCROLL_STEP ? to : px + SCROLL_STEP;
    return px - to < SCROLL_STEP ? to : px - SCROLL_STEP;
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

/* One thumbnail per call: the first visible tile that has a picture and does not show it yet. */
static void art_pump(void)
{
    uint16_t r, last, i, e, a;
    if (art_fh == 0xff)
        return;
    last = (scroll_px + VIEW_H - 1) / CELL_H;
    for (r = scroll_px / CELL_H; r <= last; r++) {
        if (drawn[r & 3] != r)
            continue;
        for (i = r * GRID_COLS; i < r * GRID_COLS + GRID_COLS && i < view_count; i++) {
            e = view_at(i);
            a = ent_ptr(base_cur, e)->art;
            if (a != NONE16 && !BIT_GET(art_done, e)) {
                esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)a * ART_BYTES, ESX_SEEK_SET);
                esx_f_read(art_fh, ART_THUMB, ART_BYTES);
                l2_blit_rows((i % GRID_COLS) * CELL_W + 4, (r & 3) * CELL_H + 4, ART_W, ART_H, ART_THUMB);
                draw_badge(i);
                BIT_SET(art_done, e);
                return;
            }
        }
    }
}

static void redraw_tile(uint16_t i)
{
    if (drawn[(i / GRID_COLS) & 3] == i / GRID_COLS)
        draw_tile(i, 0);
}

/* Header and footer text. The tilemap's rows 0-1 and 2-3 are never used by the grid (its text is in
 * rows 5-6 of each 8-row cell), and the Copper shows them at the top and bottom of the screen. */
static char *put_num(char *p, uint16_t n)
{
    if (n >= 1000)
        *p++ = '0' + n / 1000;
    if (n >= 100)
        *p++ = '0' + n / 100 % 10;
    if (n >= 10)
        *p++ = '0' + n / 10 % 10;
    *p++ = '0' + n % 10;
    return p;
}

static char *put_date(char *p, uint16_t d) /* "24 Nov 2026" */
{
    static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    p = put_num(p, d & 31);
    *p++ = ' ';
    memcpy(p, mon + (((d >> 5) & 15) - 1) * 3, 3);
    p += 3;
    *p++ = ' ';
    return put_num(p, 1980 + (d >> 9));
}

static uint8_t edit_on, edit_had, edit_made; /* the edit screen (below) */

static void draw_bars(void)
{
    char *dbuf = (char *)bounce, buf[40], *p;
    struct rec *r;
    tm_target(1);
    tm_clear_rect(0, 0, TM_COLS, 4);
    if (edit_on) {
        tm_text(14, 0, "EDIT", T_HILITE, 4);
        tm_text(19, 0, "LEFT/RIGHT colour  UP/DOWN picture  ENTER keep  BREAK undo", T_BAR, 61);
        strcpy(buf, "name: ");
        strcat(buf, ec.name);
        strcat(buf, "_");
        tm_text(14, 1, buf, T_WHITE, 40);
    } else {
        strcpy(buf, "sort: ");
        strcat(buf, sort_names[sort_mode]);
        if (sort_rev)
            strcat(buf, " (reversed)");
        tm_text(14, 0, buf, T_BAR, 36);
        tm_text(52, 0, "TRUE/INV: sort  EXTEND: fav", T_DIM, 27);
        /* second line: the filter being typed, and how many it leaves */
        strcpy(buf, "find: ");
        strcat(buf, filter);
        strcat(buf, "_");
        tm_text(14, 1, buf, T_WHITE, 33); /* (the logo, a sprite, is at the left of both lines) */
        p = buf;
        if (flen) {
            p = put_num(p, view_count);
            strcpy(p, " of ");
            p += 4;
        }
        p = put_num(p, cur_count);
        strcpy(p, " items");
        tm_text(47, 1, buf, T_BAR, 17);
        if (scanning)
            tm_text(64, 1, "scanning...", T_BAR, 11);
        else if (imp_active)
            tm_text(64, 1, "importing art...", T_BAR, 16);
    }
    if (view_count) {
        ent_get(base_cur, view_at(selected), &be);
        dir_long(dirs_cur, be.dir, dbuf);
        show_name(&be);
        tm_text(2, 2, be.title, T_WHITE, 32);
        tm_text(2, 3, dbuf[0] ? dbuf : ".", T_BAR, 40);
        r = find_rec(be.key); /* the date of the last launch is in the history */
        p = buf;
        if (!be.count)
            strcpy(p, "never played");
        else {
            strcpy(p, "played ");
            p = put_num(p + 7, be.count);
            *p++ = 'x';
            if (r && sane_date(r->date, 40)) {
                strcpy(p, ", last ");
                p = put_date(p + 7, r->date);
            }
            *p = 0;
        }
        tm_text(44, 2, buf, T_DIM, 34);
        if (sane_date(be.fdate, 37)) {
            strcpy(buf, "file ");
            *put_date(buf + 5, be.fdate) = 0;
            tm_text(44, 3, buf, T_DIM, 20);
        }
        if (be.fav)
            tm_text(66, 3, "* favourite", T_HILITE, 11);
    } else
        tm_text(2, 2, !cur_count ? (scanning ? "Looking..." : "No .nex files found") : "No matches", T_WHITE, 40);
    tm_target(0);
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
 * interrupt). Letters, digits, space and ENTER; nothing while SYMBOL SHIFT is down. */
static uint8_t scan_key(void)
{
    static const uint8_t keys[8][5] = {
        {0, 'z', 'x', 'c', 'v'}, {'a', 's', 'd', 'f', 'g'}, {'q', 'w', 'e', 'r', 't'}, {'1', '2', '3', '4', '5'},
        {'0', '9', '8', '7', '6'}, {'p', 'o', 'i', 'u', 'y'}, {13, 'l', 'k', 'j', 'h'}, {' ', 0, 'm', 'n', 'b'}};
    uint8_t row, bit, v, c, up = !(z80_inp(0xfefe) & 1); /* CAPS SHIFT: capitals */
    if (!(z80_inp(0x7ffe) & 2))
        return 0;
    for (row = 0; row < 8; row++) {
        v = ~z80_inp(((uint16_t)(uint8_t)~(1 << row) << 8) | 0xfe);
        for (bit = 0; bit < 5; bit++)
            if ((v & (1 << bit)) && (c = keys[row][bit]) != 0)
                return up && c >= 'a' && c <= 'z' ? c - 32 : c;
    }
    return 0;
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
    z80_outp(0x243b, sel);
}

/* Main-loop side of the key and character queues. */
static uint16_t take_keys(void)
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
    far_map(PG_CUS); /* the interrupt's vector table overwrites system variables ($5b00-$5c5f): keep them, and put them back */
    memcpy(FAR_WIN + 6144, (void *)0x5b00, 0x160);
    isr_start();
}

static void rt_stop(void)
{
    isr_stop();
    rt_on = 0;
    far_map(PG_CUS);
    memcpy((void *)0x5b00, FAR_WIN + 6144, 0x160);
}

static void draw_all(void)
{
    uint16_t r, last;
    uint8_t en = rt_on;
    memset((void *)drawn, 0xff, sizeof drawn);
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
    selected = to;
    redraw_tile(old);
    redraw_tile(to);
    scroll_target();
    publish();
    draw_bars();
}

/* Is the rescan (nxt) the same as what is shown (cur)? Only what the scan itself fills in is compared. */
static uint8_t scan_same(void)
{
    uint16_t i, o, n;
    uint8_t nd = dcount(dirs_cur);
    if (cur_count != nxt_count || nd != dcount(dirs_nxt))
        return 0;
    for (o = 0; o < (uint16_t)nd << 5; o += n) { /* the folders' paths (the long names follow from them) */
        n = ((uint16_t)nd << 5) - o > 128 ? 128 : ((uint16_t)nd << 5) - o;
        memcpy(bounce, dpage(dirs_cur) + o, n);
        if (memcmp(bounce, dpage(dirs_nxt) + o, n))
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

/* The rescan has finished: swap it in if it differs from the cache, keeping the same item selected. */
static void finish_scan(void)
{
    uint16_t i, keep = NONE16;
    uint32_t key = 0;
    uint8_t had = view_count != 0, t;
    uint8_t o;
    if (scan_same())
        return;
    if (had)
        key = ent_ptr(base_cur, view_at(selected))->key;
    imp_abort(); /* it indexes into cur */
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
    far_done();
    video_done();
    keys_give_back();
    intrinsic_ei();
    if (le.dir)
        esx_f_chdir(dbuf);
    strcpy(cmd, "run ");
    strcat(cmd, le.file);
    strcat(cmd, ".nex");
    esx_m_execcmd(cmd); /* does not return on success */
    go_home();
    intrinsic_di();
    video_init();
    keys_take_over();
    art_open(); /* it was closed for the handover */
    rt_start();
}

/* ENTER or the joystick's fire button. launch() returns only if it failed. */
static void launch_selected(void)
{
    launch();
    draw_all();
    if (!scanning) {
        tm_target(1);
        tm_text(2, 3, "launch failed", T_HILITE, 13);
        tm_target(0);
    }
}

/* ---- the edit screen ----
 * EDIT on a game: LEFT/RIGHT change its panel colour, UP/DOWN move the window the picture is cut from (it is
 * imported again), typing changes its name (letters, digits, space; CAPS SHIFT for capitals; DELETE). Changes
 * show at once. ENTER, EDIT or fire keep them (saved to shelf.cus); BREAK puts everything back. */

/* Make the working copy `ec` the game's customisation, and show it. */
static void edit_sync(void)
{
    uint16_t e = view_at(selected); /* (before cus_find: this moves the window) */
    struct cus *c = cus_find(ec.key);
    if (!c) {
        if (cus_n >= MAX_CUS)
            return;
        c = cus_at(cus_n++);
        edit_made = 1;
    }
    *c = ec;
    ent_ptr(base_cur, e)->spare = ec.colour | (strcmp(ec.name, etitle) ? 0x10 : 0) | ((uint16_t)ec.crop << 8);
    redraw_tile(selected);
    draw_bars();
}

static void edit_begin(void)
{
    struct cus *c;
    struct entry *e;
    if (!view_count)
        return;
    e = ent_ptr(base_cur, view_at(selected));
    strcpy(etitle, e->title);
    memset(&ec, 0, sizeof ec);
    ec.key = e->key;
    strcpy(ec.name, etitle);
    c = cus_find(ec.key);
    if ((edit_had = c != 0) != 0)
        ec = *c;
    if (!ec.name[0])
        strcpy(ec.name, etitle);
    edit_old = ec;
    edit_made = 0;
    edit_on = 1;
    draw_bars();
}

static void edit_end(uint8_t keep)
{
    uint8_t crop = ec.crop;
    if (!keep) {
        ec = edit_old;
        edit_sync();
        if (edit_made && cus_n) /* it was new: drop it again */
            cus_n--;
        if (crop != ec.crop) {
            BIT_SET(imp_redo, view_at(selected));
            imp_idle = 0;
        }
    } else
        cus_save();
    edit_on = 0;
    draw_bars();
}

static void edit_keys(uint16_t k)
{
    uint8_t cr = ec.crop;
    if (k & (K_EDIT | K_FIRE)) {
        edit_end(1);
        return;
    }
    if (k & K_BREAK) {
        edit_end(0);
        return;
    }
    if (k & K_RIGHT)
        ec.colour = (ec.colour + 1) & 7;
    if (k & K_LEFT)
        ec.colour = (ec.colour - 1) & 7;
    if (k & K_DELETE && ec.name[0])
        ec.name[strlen(ec.name) - 1] = 0;
    if (k & (K_UP | K_DOWN)) {
        cr = cr ? cr : 9;
        if ((k & K_UP) && cr > 1)
            cr--;
        if ((k & K_DOWN) && cr < 17)
            cr++;
        ec.crop = cr;
        BIT_SET(imp_redo, view_at(selected));
        imp_idle = 0;
        if (imp_active && imp_e == view_at(selected))
            imp_abort(); /* start again with the new window */
    }
    if (k & (K_RIGHT | K_LEFT | K_DELETE | K_UP | K_DOWN))
        edit_sync();
}

static void edit_char(uint8_t c)
{
    uint8_t n = strlen(ec.name);
    if (c == 13) {
        edit_end(1);
        return;
    }
    if (n < LFN_SHOW && (c == ' ' || isalnum(c))) {
        ec.name[n] = c;
        ec.name[n + 1] = 0;
        edit_sync();
    }
}

/* EXTEND: toggle the selected game as a favourite. It moves to (or from) the pinned block at the top;
 * the selection goes with it. Saved at once, since a favourite should not depend on launching. */
static void toggle_favourite(void)
{
    uint16_t e = selected_entry();
    struct rec *r;
    uint8_t fav;
    if (e == NONE16)
        return;
    r = rec_for(ent_ptr(base_cur, e)->key);
    r->fav ^= 1;
    fav = r->fav;
    ent_ptr(base_cur, e)->fav = fav;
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
        if (imp_idle)
            return;
        e = imp_pick((scroll_px / CELL_H) * GRID_COLS);
        if (e == NONE16) {
            imp_idle = 1;
            return;
        }
        if (!imp_start(e))
            return;
    } else
        imp_step();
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
    uint8_t c;
    esx_f_getcwd(home);
    far_init();
    /* Shelf polls; with the ROM's interrupt running, a key press makes it scan the keyboard and
     * write to system variables as if BASIC were running (and in JNext ends up at the BASIC
     * prompt). Interrupts go back on before anything is launched. */
    intrinsic_di();
    video_init(); /* also puts the CPU at 28 MHz: loading and sorting a big library is work */
    keys_take_over();
    scan_begin();
    draw_all();   /* an empty shell while the cache loads... */
    rt_start();  /* from here the keys, the scroll and the selection frame run from the interrupt */
    idx_load();   /* ...then the last known list, drawn at once... */
    state_load();
    cus_load();
    art_open();
    attach_all();
    rebuild_view(NONE16, 1);
    draw_all();   /* ...while the real directory is read behind it */
    for (;;) {
        if (scanning) {
            scan_step();
            if (!scanning) {
                finish_scan();
                draw_all();
            }
        }
        pressed = take_keys(); /* keys that went down since last time */
        if (edit_on) { /* the edit screen has the keys */
            edit_keys(pressed);
            pressed = 0;
        } else if ((pressed & K_EDIT) && view_count)
            edit_begin();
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
            refresh_view(1);
        }
        if (pressed & K_EXTEND)
            toggle_favourite();
        if (pressed & K_INV_VIDEO) { /* reverse it */
            sort_rev ^= 1;
            refresh_view(1);
        }
        if (pressed & K_DELETE && flen) {
            filter[--flen] = 0;
            refresh_view(0);
        }
        if (pressed & K_BREAK) {
            if (flen) { /* clear the filter... */
                flen = 0;
                filter[0] = 0;
                refresh_view(0);
            } else if (!scanning) { /* ...or, with none, rescan the folders */
                scan_begin();
                draw_bars();
            }
        }
        if ((pressed & K_FIRE) && view_count)
            launch_selected();
        pump_rows();
        art_pump();
        imp_work();
        while ((c = take_char()) != 0) { /* typing: letters and digits build the filter, ENTER launches */
            if (edit_on)
                edit_char(c);
            else if (c == 13 && view_count)
                launch_selected();
            else if (c > ' ' && c < 127 && flen < FILTER_MAX) {
                filter[flen++] = c;
                filter[flen] = 0;
                refresh_view(0);
            } else if (c == ' ' && flen && filter[flen - 1] != ' ' && flen < FILTER_MAX) {
                filter[flen++] = ' ';
                filter[flen] = 0;
                draw_bars();
            }
        }
    }
}
