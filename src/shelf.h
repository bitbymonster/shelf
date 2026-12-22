/* What Shelf's main program and its overlay (ovl.c) share. */
#ifndef SHELF_H
#define SHELF_H
#include <stdint.h>

#define CELL_W 80 /* a tile, in Layer 2 pixels */
#define CELL_H 64
#define LFN_SHOW 30 /* columns of the long name the 32-column screen has room for */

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

/* What the entry's `spare` holds (run time, from shelf.cus and the history): colour 0-7, SP_NAME (it has its own name),
 * SP_PIC (a picture chosen by hand), its group (0 = none, 1-12), the crop window, and SP_FAV. */
#define SP_NAME 0x08u
#define SP_PIC 0x10u
#define SP_GROUP(sp) (((sp) >> 5) & 15)
#define SP_NOPIC 0x200u /* "File" with no file: the plain coloured tile */
#define SP_WIN 0x4000u /* the game has a window set (crop, x or zoom): the importer looks it up */
#define SP_FAV 0x8000u
/* ec.pic[0], the picture's source: 0 automatic, 1 the loading screen, PIC_NET the internet, else a file (2: none chosen yet, else its path) */
#define PIC_NET 3
extern uint8_t edit_on; /* the edit dialog is open (main.c) */
#define PIC_FILE(c) ((c) == 2 || (c) > 3)
#define GROUPS 12   /* the groups a library can have */
#define GNAME 13    /* a group's name: 12 characters and the end */

/* A game's customisation (shelf.cus): the panel colour, the picture's window, its own name, its group. */
struct cus {
    uint32_t key;
    uint8_t colour:3; /* 0-7, an index into panel_col */
    uint8_t cx:5;     /* the window's place across the picture: 0 = the middle; 1-17 = from the left to the right */
    uint8_t crop;     /* ...and down it: 0 = the top; 1-17 = from the top to the bottom */
    char name[LFN_SHOW + 1];
    char pic[46];   /* a picture chosen by hand: its path (8.3 names), "" = find one */
    char label[28]; /* ...and its name as shown */
    uint8_t group:4; /* 0 = none, 1-GROUPS: which of the names in gnames (added last so older, shorter records still read) */
    uint8_t zoom:4;  /* the window's size: 0 = as big as a 2:1 band can be, each step 1/8 smaller (up to 6) */
};

_Static_assert(sizeof(struct cus) == 112, "struct cus is 112 bytes: ec and edit_old are placed by it");

#define gnames ((char *)0x5080)       /* GROUPS * GNAME = 156: the groups' names ("" = unused) */
#define gnew ((char *)0x4ef0)         /* 16: a group's name being typed in the dialog */
#define edit_old (*(struct cus *)0x5190) /* 112: the working copy as the dialog opened it */
#define gcount ((uint16_t *)0x4cf0)  /* how many games are in each group; the last: in none */
extern uint8_t grp_f;                /* the group shown: 0 = all, 1-GROUPS, or GRP_NONE: the games in no group */
#define GRP_NONE (GROUPS + 1)
extern uint8_t gtyping;              /* the dialog's group field is a name being typed */

#define ec (*(struct cus *)0x5120)  /* 112: the edit dialog's working copy of a customisation */
#define etitle ((char *)0x5200)     /* 32: the game's own title */
#define ART_W 72
#define ART_H 36
#define ART_THUMB ((uint8_t *)0x4000) /* 2592 bytes: the picture being shown */

#define imp_buf ((uint8_t *)0x4a20)       /* 256: importer's read buffer */
#define imp_cx ((uint8_t *)0x4b20)        /* 72: source columns that fall in each output column */
#define imp_out ((uint8_t *)0x4b68)       /* 72 */
#define bounce ((uint16_t *)0x4c70)       /* 128: scratch (the ULA screen's rows, here) */
#define IMP_PAL ((uint8_t *)0x5300)       /* importer: the palette as three planes of 256 (red, green, blue: ovl2.asm looks them up), ends at $5600 */
#define IMP_ACC ((uint16_t *)0x5620)      /* importer: 72 * 3 * 2 = 432 bytes, ends at $57D0 */
#define ART_BYTES (ART_W * ART_H)
#define ART_MAX 1024
#define ART_TITLE 32
#define ART_KEYS_OFF 8UL
#define ART_STAMPS_OFF (ART_KEYS_OFF + (uint32_t)ART_MAX * ART_TITLE)
#define ART_DATA_OFF (ART_STAMPS_OFF + (uint32_t)ART_MAX * 4)
#define IMP_ROWS_PER_STEP 4
#define IMP_CHUNK 240 /* a multiple of 1, 3 and 4 bytes per pixel */

#define DLG_X 48
#define PV_W 64 /* the dialog's preview of the whole picture: its size, and place (from the dialog's top) */
#define PV_H 48
#define PV_X (DLG_X + 135)
#define PV_Y 39

extern const uint8_t panel_col[8][2]; /* a panel's colour, and when selected */
extern uint8_t dlg_dirty; /* the fields of the dialog to draw again: 1 name, 2 picture, 4 file, 8 colour */
#define DLGY ((uint8_t)(dlg_y - 14)) /* the dialog's boxes are 14 lines above its text rows (the text sits 2 lines lower: tm_dy) */
extern uint8_t edit_field, edit_pos, edit_art, edit_cropped, dlg_y; /* the dialog's state (main.c) */

extern uint8_t pic_dir, pic_none; /* the file field: which way it was moved; no pictures found */
extern uint8_t imp_fh, art_fh;
/* The importer's state, at fixed addresses in the ULA area (main.c has no room for it; zeroed at start): 49 bytes from IMP_VARS */
#define IMP_VARS 0x52a0
#define IMP_VARS_LEN 80 /* to $52f0: the importer's, then main.c's scroll variables (find_pic_sfn is in the middle) */
#define imp_off (*(uint32_t *)0x52a0) /* a ULA screen's place in the file: its rows are read one at a time */
#define imp_stride (*(uint32_t *)0x52a4)
#define imp_pendb (*(uint32_t *)0x52a8) /* bytes to skip before the next row is read */
#define imp_rec (*(uint16_t *)0x52ac)
#define imp_w (*(uint16_t *)0x52ae)
#define imp_h (*(uint16_t *)0x52b0)
#define imp_x0 (*(uint16_t *)0x52b2)
#define imp_cw (*(uint16_t *)0x52b4)
#define imp_y0 (*(uint16_t *)0x52b6)
#define imp_ch (*(uint16_t *)0x52b8)
#define imp_r (*(uint16_t *)0x52ba)
#define imp_re (*(uint16_t *)0x52bc)
#define imp_rows (*(uint16_t *)0x52be)
#define imp_bpp (*(uint8_t *)0x52c0)
#define imp_topdown (*(uint8_t *)0x52c1)
#define imp_band (*(uint8_t *)0x52c2)
#define imp_ula (*(uint8_t *)0x52c3)
#define imp_pv (*(uint8_t *)0x52c4)
#define imp_ow (*(uint8_t *)0x52c5)
#define imp_oh (*(uint8_t *)0x52c6)
#define imp_cols (*(uint8_t *)0x52c7)
#define pv_state (*(uint8_t *)0x52c8) /* the dialog's preview of the whole picture */
#define pv_rect (*(uint8_t *)0x52c9)
#define pv_rx (*(uint8_t *)0x52ca)
#define pv_ry (*(uint8_t *)0x52cb)
#define pv_rw (*(uint8_t *)0x52cc)
#define pv_rh (*(uint8_t *)0x52cd)
#define imp_rskip (*(uint8_t *)0x52ce)
#define imp_rk (*(uint8_t *)0x52cf)
#define imp_sh (*(uint8_t *)0x52d0)
#define find_pic_sfn ((char *)0x52d1) /* 13 */
extern uint8_t imp_a_n, imp_a_bpp, imp_a_gl; /* the importer's row loop, and ovl2.asm's state */
extern uint16_t imp_a_src, imp_a_ap, imp_a_cx;
void win_calc(uint8_t xi, uint8_t yi, uint8_t z, uint16_t *o); /* ovl.c: the window (x0, width, y0, height) of the picture */
void imp_fail(void);

#endif

/* the header and footer's text (draw_bars in main.c fills this in, ov_bars in ovl.c draws it) */
struct bars {
    const char *sortname, *filter, *dir;
    uint16_t view_count, cur_count, rd, count;
    uint8_t rev, flen, busy, has; /* busy 1 scanning, 2 importing */
};
#define bars (*(struct bars *)0x4d0a) /* 18 bytes */

#define imp_redo ((uint8_t *)0x5220)       /* 128: bit set: import this picture again (its crop or file changed) */
#define imp_bad ((uint8_t *)0x4e70)        /* 128: bit set: a picture that could not be imported; not tried again this run */
extern volatile uint8_t led_hold;   /* the red light stays on while this counts down (frames) */
uint16_t take_keys(void);           /* the keys that went down since the last call */
#define OPENDIR_LFN_AND_SHORT 0x18
#define pbuf ((char *)0x4f40)              /* 48: a path (still_there, imp_start, the dialog's list of pictures) */
#define ebuf ((uint8_t *)0x5d00)         /* a directory entry (esx_f_readdir) */
extern uint8_t pic_ready, pic_n, pic_sel; /* the dialog's list of pictures (ovl2.c) */
uint8_t pic_path(uint8_t k, char *dp);
uint8_t ends_with(const char *s, const char *ext);
void ov_pic_pick(void); /* ovl2.c: step the dialog's picture */
uint16_t ov_moved(uint8_t bc, uint16_t nc, uint8_t bn, uint16_t nn, uint16_t i, uint16_t *pj); /* ovl.c: the next game that moved folder (see move_one in main.c) */
uint8_t art_put(uint16_t e, uint8_t stem); /* store ART_THUMB as game e's picture in the atlas; stem: the server's picture for another version of it (a zero stamp, so a later lookup may find a better one) */
uint16_t ov_net(uint8_t base, uint16_t listed, const char *home); /* ovl3.c: the get-art pass, for the games ov_collect listed; quiet (ov_collect's byte at $0002, set by its `only` = QUIET: the first start's): no message when there is nothing to do or it failed */
void ov_imp_setup(void); /* ovl2.c: the importer's rows, columns and accumulators, for the window imp_start has set */
uint16_t ov_collect(uint8_t base, uint16_t count, uint16_t only); /* pick.c: list the games that want a picture (at MMU0); how many */

/* The thumbnail cache (ovl2.c): 8K pages borrowed from NextZXOS, three pictures each, already in Layer 2's column order. A slot
 * is a page's number in the list times 4, plus 0-2. Its tables are in the upper half of page PG_CACHE_T (the launch history's
 * hash table has the lower), reached at $2000 (MMU1) from the overlay. */
#define PG_CACHE_T 54
#define CT_REC 0x1000  /* ART_MAX words: atlas record -> its slot, NONE16 = not cached */
#define CT_SLOT 0x1800 /* 512 words: slot -> the atlas record it was last given (0 at first) */
#define CT_PG 0x1c00   /* CACHE_PAGES bytes: the pages */
#define CT_NPG 0x1c80  /* how many */
#define CT_HAND 0x1c82 /* the slot to fill next (word) */
#define CACHE_PAGES 128
#define AHEAD 2        /* pick.c: rows above and below the screen read into the cache while nothing else is wanted... */
#define AHEAD_PAGES 12 /* ...only with this many pages (36 pictures) for them: the 7 rows of 4 then all fit */
void ov_cache(uint8_t on) __z88dk_fastcall; /* cache.asm: borrow the pages (on), or give them back; only while the system variables are in place */
uint8_t ov_borrow(uint16_t e) __z88dk_fastcall; /* pick.c: another version's picture for game e into ART_THUMB, 1 if there is one */
uint16_t ov_pick(uint8_t ahead) __z88dk_fastcall; /* pick.c: the next picture art_pump wants (page PG_PICK) */
uint8_t ov_thumb(uint16_t a, uint16_t x, uint8_t y); /* ovl2.c: atlas picture a onto Layer 2 at (x, y); 0 if it could not be read. y = 0xff: only into the cache, 1 if it was read */

/* the list the get-art pass works from: page 79 mapped at $0000, 8 bytes each from $0020 (the number of games, as opposed to the
 * entries, which include stems, is at $0000) */
#define PG_LIST 79
#define PG_ART_S 51 /* the atlas's stamps (far.h) */
#define ROM 0xff
#define LIST ((struct want *)0x0020)
#define MAXW 1020
#define QUIET 0xfffeu /* ov_collect's `only` (net_get's too): every game, and the pass says nothing when there is nothing to do or it fails */
struct want {
    uint32_t key; /* tkey of the title */
    uint16_t ent; /* the entry; bit 15: this is the key of its stem (another version of the game), tried when the title's own is not on the server */
    uint16_t pic; /* its picture's number in art.pak, NONE if the server has none */
};
struct ent_head { /* an entry's fields as far as the pass reads them (struct entry in main.c) */
    char title[LFN_SHOW + 1];
    uint16_t dir, last, count, art, rank;
    char file[9];
    uint16_t stime, sdate;
    uint32_t key;
    uint16_t h16, fdate, spare;
};


void imp_acc(void); /* ovl2.asm: add imp_a_n pixels (imp_a_bpp bytes each, from imp_a_src) to the accumulators */
