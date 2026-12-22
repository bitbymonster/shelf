/* Page 80 (bank 40's lower half, after the tile patterns, which are copied out at start-up): which picture art_pump
 * (main.c) is to read next, file names as titles (camel), and another version's picture (ov_borrow). Assembled for the window ($E000, the Makefile's CRT_ORG_BANK_40_L), so it reaches the view
 * and the entries through MMU1 instead, as the cache code does, and calls nothing. */
#pragma codeseg BANK_40_L
#pragma constseg BANK_40_L
#include <arch/zxn.h>
#include <stdint.h>
#include "far.h"
#include "shelf.h"
#include "stem.h"
#include <arch/zxn/esxdos.h>
#include <string.h>

/* main.c's, kept in step with it */
extern uint16_t view_count;
extern uint8_t base_cur;
extern uint16_t cur_count;
extern uint8_t art_fh;
#define scroll_px (*(volatile uint16_t *)0x52e8)
#define drawn ((volatile uint16_t *)0x52de)
#define art_done ((uint8_t *)0x4df0)
#define GRID_COLS 4
#define VIEW_H 192
#define NONE16 0xffffu
#define E_ART 37   /* struct entry's art and spare */
#define E_SPARE 62
#define T ((uint16_t *)0x2000)
#define UP(c) ((c) >= 'A' && (c) <= 'Z')
#define LOW(c) ((c) >= 'a' && (c) <= 'z')

/* A title from a file name (main.c says how) */
void camel(char *d, const char *s, uint8_t n)
{
    uint8_t i, o = 0, sp = 0, us = 0, up, c, cc = 0;
    for (i = 0; i < n; i++) {
        sp |= s[i] == ' ';
        us |= s[i] == '_';
    }
    us &= !sp; /* snake_case: each underscore is a space, and each word starts with a capital */
    up = us;
    for (i = 1; i < n && !sp && !cc; i++)
        cc = UP(s[i]) && (LOW(s[i - 1]) || (UP(s[i - 1]) && LOW(s[i + 1]))); /* CamelCase words: a hyphen is then the title's "-" */
    for (i = 0; i < n && o < LFN_SHOW; i++) {
        c = s[i];
        if (us && c == '_') {
            if (o && d[o - 1] != ' ')
                d[o++] = ' ';
            up = 1;
            continue;
        }
        if (cc && c == '-' && o && o + 3 <= LFN_SHOW) { /* "NextBall-StormCell" is "Next Ball - Storm Cell" (a hyphen in "Spider-Man" is left) */
            if (d[o - 1] != ' ')
                d[o++] = ' ';
            d[o++] = '-';
            if (i + 1 < n && o < LFN_SHOW)
                d[o++] = ' ';
            continue;
        }
        if (!sp && i && UP(c) && (LOW(s[i - 1]) || (UP(s[i - 1]) && LOW(s[i + 1]))))
            d[o++] = ' ';
        if (up && LOW(c))
            c -= 32;
        up = 0;
        if (o < LFN_SHOW)
            d[o++] = c;
    }
    if (us && o && d[o - 1] == ' ')
        o--;
    d[o] = 0;
}

/* The view's place of the first tile in a drawn screen row whose picture is not on screen yet, marked as on screen now;
 * or, `ahead`, of the first in the rows round the screen whose picture is not in the cache (and only with a cache big
 * enough for them all: shelf.h, AHEAD_PAGES). NONE16: there is none. */
uint16_t ov_pick(uint8_t ahead) __z88dk_fastcall
{
    uint16_t i, r, e, a, top = scroll_px / CELL_H, end;
    uint8_t *p;
    end = ((scroll_px + VIEW_H - 1) / CELL_H + 1 + (ahead ? AHEAD : 0)) * GRID_COLS;
    if (end > view_count)
        end = view_count;
    i = (ahead && top >= AHEAD ? top - AHEAD : top) * GRID_COLS;
    if (ahead) {
        ZXN_WRITE_MMU1(PG_CACHE_T);
        if (*(uint8_t *)(0x2000 + CT_NPG) < AHEAD_PAGES)
            i = end;
    }
    for (; i < end; i++) {
        r = i / GRID_COLS;
        if (!ahead && drawn[r & 3] != r)
            continue;
        ZXN_WRITE_MMU1(PG_IDX);
        e = T[i]; /* the view is at the start of its page */
        ZXN_WRITE_MMU1(base_cur + (e >> 7));
        p = (uint8_t *)T + ((e & 127) << 6);
        a = *(uint16_t *)(p + E_ART);
        if (a == NONE16 || (*(uint16_t *)(p + E_SPARE) & SP_NOPIC))
            continue;
        if (ahead) {
            ZXN_WRITE_MMU1(PG_CACHE_T);
            if ((T[CT_REC / 2 + a] >> 8) != 0xff) /* cached */
                continue;
        } else {
            if (art_done[e >> 3] & (1 << (e & 7)))
                continue;
            art_done[e >> 3] |= 1 << (e & 7);
        }
        ZXN_WRITE_MMU1(ROM);
        return i;
    }
    ZXN_WRITE_MMU1(ROM);
    return NONE16;
}

/* Another version's picture for game e of the list (one with the same stem, stem.h), read into ART_THUMB: 1 if there is one. */
uint8_t ov_borrow(uint16_t e) __z88dk_fastcall
{
    char t[LFN_SHOW + 1];
    uint16_t j, a = NONE16;
    uint8_t *p;
    if (art_fh == 0xff)
        return 0;
    ZXN_WRITE_MMU1(base_cur + (e >> 7));
    strcpy(t, (char *)T + ((e & 127) << 6)); /* the title is the entry's first field */
    for (j = 0; j < cur_count && a == NONE16; j++) {
        if (!(j & 127))
            ZXN_WRITE_MMU1(base_cur + (j >> 7));
        p = (uint8_t *)T + ((j & 127) << 6);
        if (j != e && *(uint16_t *)(p + E_ART) != NONE16 && same_stem(t, (char *)p))
            a = *(uint16_t *)(p + E_ART);
    }
    ZXN_WRITE_MMU1(ROM);
    if (a == NONE16)
        return 0;
    esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)a * ART_BYTES, ESX_SEEK_SET);
    return esx_f_read(art_fh, ART_THUMB, ART_BYTES) == ART_BYTES;
}

/* ---- a game that moved ----
 * Everything kept about a game (history, customisations, its atlas picture) is under a key made from its folder and file name,
 * so a game moved to another folder would start again. When a rescan finds that a game has gone (its key is in the old list, not
 * the new) and one game of the same title has come (the new list, not the old), and no other pair is in doubt, main.c puts the
 * old game's records under the new key (move_one). This finds the pairs, between the end of the scan and the swap of the lists:
 * it reads the entry pages through MMU1 (the far window is where this code is) and keeps its sets in imp_bad (gone) and imp_redo
 * (new), which attach_all clears. (Here in page 80: it does not use the window either.) */
#define ENT(i) ((const struct ent_head *)(0x2000 + (((i) & 127) << 6)))
#define BITG(a, i) ((a)[(i) >> 3] & (1 << ((i) & 7)))
#define BITS(a, i) ((a)[(i) >> 3] |= (1 << ((i) & 7)))
#define HS ((uint16_t *)0x1000) /* the second half of the view's page (nothing uses it between scans), at MMU0: 2048 slots, entry + 1 */

static const struct ent_head *ent(uint8_t base, uint16_t i)
{
    ZXN_WRITE_MMU1(base + (uint8_t)(i >> 7));
    return ENT(i);
}

/* In `bits`, the entries of `from` whose key is not among the keys of `in` */
static void keys_not_in(uint8_t from, uint16_t nf, uint8_t in, uint16_t ni, uint8_t *bits)
{
    uint16_t i, h, v;
    uint32_t k;
    memset(HS, 0, 4096);
    for (i = 0; i < ni; i++) {
        for (h = (uint16_t)ent(in, i)->key & 2047; HS[h]; h = (h + 1) & 2047)
            ;
        HS[h] = i + 1;
    }
    for (i = 0; i < nf; i++) {
        k = ent(from, i)->key;
        for (h = (uint16_t)k & 2047; (v = HS[h]) != 0 && ent(in, v - 1)->key != k; h = (h + 1) & 2047)
            ;
        if (!v)
            BITS(bits, i);
    }
}

/* How many entries of `base` in the set `bits` have this title (hash `h`); *last is the last of them */
static uint16_t titled(uint8_t base, uint16_t n, const uint8_t *bits, uint16_t h, const char *t, uint16_t *last, uint8_t stem)
{
    uint16_t j, c = 0;
    const struct ent_head *e;
    for (j = 0; j < n; j++)
        if (BITG(bits, j) && (e = ent(base, j), stem ? same_stem(e->title, t) : e->h16 == h && !strcasecmp(e->title, t)))
            c++, *last = j;
    return c;
}

/* bc, nc: the old list (what was on screen), bn, nn: the new one. The next moved game from entry `i` of the old list on: its
 * number is returned and the new list's *pj; 0xffff when there are no more. Start with i = 0, and go on with the number + 1. */
uint16_t ov_moved(uint8_t bc, uint16_t nc, uint8_t bn, uint16_t nn, uint16_t i, uint16_t *pj)
{
    char ta[LFN_SHOW + 1];
    uint16_t ha, hit;
    uint8_t st;
    if (!i) {
        memset(imp_bad, 0, 128);
        memset(imp_redo, 0, 128);
        ZXN_WRITE_MMU0(PG_IDX);
        keys_not_in(bc, nc, bn, nn, imp_bad);  /* gone */
        keys_not_in(bn, nn, bc, nc, imp_redo); /* new */
        ZXN_WRITE_MMU0(ROM);
    }
    for (; i < nc; i++) {
        if (!BITG(imp_bad, i))
            continue;
        strcpy(ta, ent(bc, i)->title);
        ha = ent(bc, i)->h16;
        /* one of that title has come, and only this one has gone (else: which is which?). With none of that title, the stem
         * of it (a new version of the game): move_one moves its records as for any move */
        st = !titled(bn, nn, imp_redo, ha, ta, pj, 0);
        if (titled(bn, nn, imp_redo, ha, ta, pj, st) == 1 && titled(bc, nc, imp_bad, ha, ta, &hit, st) == 1)
            break;
    }
    ZXN_WRITE_MMU1(ROM); /* (esxDOS is next) */
    return i < nc ? i : 0xffffu;
}

/* ---- the get-art pass's list (ovl3.c does the rest) ---- */

/* A title's key: djb2 of its letters and digits, lower case, so "Manic Miner", "ManicMiner" and "manic_miner" are one. */
static uint32_t tkey(const char *t)
{
    uint32_t h = 5381;
    uint8_t c;
    for (; *t; t++) {
        c = *t;
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            h = ((h << 5) + h) ^ c;
    }
    return h;
}

static void sort_list(uint16_t nw) /* by key: shell sort */
{
    uint16_t gap, i, j;
    struct want t;
    for (gap = nw / 2; gap; gap /= 2)
        for (i = gap; i < nw; i++) {
            t = LIST[i];
            for (j = i; j >= gap && LIST[j - gap].key > t.key; j -= gap)
                LIST[j] = LIST[j - gap];
            LIST[j] = t;
        }
}

/* The games that want a picture: the ones whose import found none (imp_bad), and the ones that have only their own loading screen
 * (a zero stamp in the atlas, no .bmp, no picture chosen by hand: a published ident is rarely a picture of the game), or just `only`. */
uint16_t ov_collect(uint8_t base, uint16_t count, uint16_t only)
{
    char title[LFN_SHOW + 1];
    uint16_t i, art, stamp, nw = 0, games = 0;
    uint8_t keep, quiet = only == QUIET;
    const struct ent_head *e;
    if (quiet)
        only = 0xffffu;
    ZXN_WRITE_MMU0(PG_LIST);
    for (i = 0; i < count && nw < MAXW; i++) {
        if (only != 0xffffu && i != only)
            continue;
        ZXN_WRITE_MMU1(base + (i >> 7));
        e = (const struct ent_head *)(0x2000 + ((i & 127) << 6));
        art = e->art;
        keep = only != 0xffffu || (art == 0xffffu ? (imp_bad[i >> 3] & (1 << (i & 7))) != 0 : !e->stime && !e->sdate && !(e->spare & (SP_PIC | SP_NOPIC)));
        if (!keep)
            continue;
        strcpy(title, e->title);
        if (only == 0xffffu && art != 0xffffu) {
            ZXN_WRITE_MMU1(PG_ART_S);
            stamp = ((const uint16_t *)0x2000)[art * 2] | ((const uint16_t *)0x2000)[art * 2 + 1];
            if (stamp)
                continue;
        }
        LIST[nw].key = tkey(title);
        LIST[nw].ent = i;
        LIST[nw].pic = 0xffffu;
        nw++;
        games++;
        keep = stem_len(title);
        if (keep >= 2 && keep < strlen(title) && nw < MAXW) { /* and its stem's: the server may have another version of it */
            title[keep] = 0;
            LIST[nw].key = tkey(title);
            LIST[nw].ent = i | 0x8000u;
            LIST[nw].pic = 0xffffu;
            nw++;
        }
    }
    *(uint16_t *)0 = games; /* (the list's page has room before the list) */
    *(uint8_t *)2 = quiet;
    sort_list(nw);
    ZXN_WRITE_MMU0(ROM);
    ZXN_WRITE_MMU1(ROM);
    return nw;
}
