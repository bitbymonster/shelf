/* Page 80 (bank 40's lower half, after the tile patterns, which are copied out at start-up): which picture art_pump
 * (main.c) is to read next, and file names as titles (camel). Assembled for the window ($E000, the Makefile's CRT_ORG_BANK_40_L), so it reaches the view
 * and the entries through MMU1 instead, as the cache code does, and calls nothing. */
#pragma codeseg BANK_40_L
#pragma constseg BANK_40_L
#include <arch/zxn.h>
#include <stdint.h>
#include "far.h"
#include "shelf.h"

/* main.c's, kept in step with it */
extern uint16_t view_count;
extern uint8_t base_cur;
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
    uint8_t i, o = 0, sp = 0, us = 0, up, c;
    for (i = 0; i < n; i++) {
        sp |= s[i] == ' ';
        us |= s[i] == '_';
    }
    us &= !sp; /* snake_case: each underscore is a space, and each word starts with a capital */
    up = us;
    for (i = 0; i < n && o < LFN_SHOW; i++) {
        c = s[i];
        if (us && c == '_') {
            if (o && d[o - 1] != ' ')
                d[o++] = ' ';
            up = 1;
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
