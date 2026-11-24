#include <arch/zxn.h>
#include <string.h>
#include "video.h"
#include "font8x8.h"

#define NR_CPU_SPEED 0x07
#define NR_L2_BANK 0x12
#define NR_LAYERS 0x15
#define NR_L2_XSCROLL 0x16
#define NR_L2_YSCROLL 0x17
#define NR_CLIP_L2 0x18
#define NR_CLIP_TM 0x1b
#define NR_CLIP_CTRL 0x1c
#define NR_TM_YSCROLL 0x31
#define NR_PAL_INDEX 0x40
#define NR_PAL_VALUE8 0x41
#define NR_PAL_CTRL 0x43
#define NR_TM_TRANSP 0x4c
#define NR_ULA_CTRL 0x68
#define NR_DISPLAY1 0x69
#define NR_TM_CTRL 0x6b
#define NR_TM_ATTR 0x6c
#define NR_TM_MAP 0x6e
#define NR_TM_DEFS 0x6f
#define NR_L2_CTRL 0x70
#define NR_L2_XSCROLL_MSB 0x71

/* Layer 2 starts at 16K bank 9 = 8K pages 18.. . In 320x256 mode it is stored by column:
 * pixel (x,y) is at byte x*256+y, so a column is a contiguous 256-byte run and 32 columns fill an
 * 8K page. It is reached by paging into MMU slot 0 ($0000-$1FFF); 0xFF puts the ROM back. */
#define L2_BANK16 9
#define L2_PAGE0 (L2_BANK16 * 2)

/* Tilemap: map of 80x32 cells of (tile, attribute) at $6000 (5 KB), 96 4bpp tiles at $7400 (3 KB). Both
 * sit in bank 5 above the ULA screen and the system variables, which stay untouched. */
#define TM_MAP_ADDR 0x6000
#define TM_DEFS_ADDR 0x7400

static uint8_t saved[16];
enum { S_SPEED, S_L2BANK, S_LAYERS, S_ULA, S_DISPLAY1, S_TMCTRL, S_L2CTRL, S_TMMAP, S_TMDEFS, S_TMATTR };

static void pal_set(uint8_t first, const uint8_t *rgb, uint8_t n)
{
    ZXN_WRITE_REG(NR_PAL_INDEX, first);
    while (n--)
        ZXN_WRITE_REG(NR_PAL_VALUE8, *rgb++);
}

/* RRRGGGBB */
static const uint8_t l2_pal[] = {
    0x25, /* C_BG */
    0x49, /* C_PANEL */
    0x6f, /* C_PANEL_SEL */
    0x0d, /* C_BAR */
    0x90, 0x34, 0x2a, 0xb4, 0x6e, 0x92, 0x1b, 0x8d, /* thumbnail tints */
};

static void build_tiles(void)
{
    uint8_t *t = (uint8_t *)TM_DEFS_ADDR;
    uint16_t i;
    uint8_t r, b;
    for (i = 0; i < 96; i++)
        for (r = 0; r < 8; r++) {
            b = font8x8[i * 8 + r];
            *t++ = ((b & 0x80) ? 0x10 : 0) | ((b & 0x40) ? 0x01 : 0);
            *t++ = ((b & 0x20) ? 0x10 : 0) | ((b & 0x10) ? 0x01 : 0);
            *t++ = ((b & 0x08) ? 0x10 : 0) | ((b & 0x04) ? 0x01 : 0);
            *t++ = ((b & 0x02) ? 0x10 : 0) | ((b & 0x01) ? 0x01 : 0);
        }
}

void video_init(void)
{
    static const uint8_t tm_ink[4] = {0xff, 0x92, 0xfc, 0x6e}; /* T_WHITE, T_DIM, T_HILITE, T_BAR */
    uint8_t i, pal[64];

    saved[S_SPEED] = ZXN_READ_REG(NR_CPU_SPEED);
    saved[S_L2BANK] = ZXN_READ_REG(NR_L2_BANK);
    saved[S_LAYERS] = ZXN_READ_REG(NR_LAYERS);
    saved[S_ULA] = ZXN_READ_REG(NR_ULA_CTRL);
    saved[S_DISPLAY1] = ZXN_READ_REG(NR_DISPLAY1);
    saved[S_TMCTRL] = ZXN_READ_REG(NR_TM_CTRL);
    saved[S_L2CTRL] = ZXN_READ_REG(NR_L2_CTRL);
    saved[S_TMMAP] = ZXN_READ_REG(NR_TM_MAP);
    saved[S_TMDEFS] = ZXN_READ_REG(NR_TM_DEFS);
    saved[S_TMATTR] = ZXN_READ_REG(NR_TM_ATTR);

    ZXN_WRITE_REG(NR_CPU_SPEED, 3); /* 28 MHz */

    /* palettes */
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x10); /* Layer 2, first palette */
    pal_set(0, l2_pal, sizeof l2_pal);
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x30); /* tilemap, first palette */
    memset(pal, 0, sizeof pal);
    for (i = 0; i < 4; i++)
        pal[i * 16 + 1] = tm_ink[i]; /* pixel value 1 of palette group i; 0 is transparent */
    pal_set(0, pal, 64);

    /* tilemap: 80x32, attributes in the map, 4bpp tiles, transparent pixel value 0 */
    build_tiles();
    ZXN_WRITE_REG(NR_TM_MAP, TM_MAP_ADDR >> 8);
    ZXN_WRITE_REG(NR_TM_DEFS, TM_DEFS_ADDR >> 8);
    ZXN_WRITE_REG(NR_TM_TRANSP, 0);
    ZXN_WRITE_REG(NR_TM_YSCROLL, 0);
    ZXN_WRITE_REG(NR_TM_CTRL, 0xc0);
    tm_clear();

    /* Layer 2: 320x256x8, no scroll, clipped to the visible 224 lines (X is doubled for the clip) */
    ZXN_WRITE_REG(NR_L2_BANK, L2_BANK16);
    ZXN_WRITE_REG(NR_L2_CTRL, 0x10);
    ZXN_WRITE_REG(NR_L2_XSCROLL, 0);
    ZXN_WRITE_REG(NR_L2_XSCROLL_MSB, 0);
    ZXN_WRITE_REG(NR_L2_YSCROLL, 0);
    ZXN_WRITE_REG(NR_CLIP_CTRL, 0x09); /* reset the Layer 2 and tilemap clip indices */
    ZXN_WRITE_REG(NR_CLIP_L2, 0);
    ZXN_WRITE_REG(NR_CLIP_L2, 159);
    ZXN_WRITE_REG(NR_CLIP_L2, 0);
    ZXN_WRITE_REG(NR_CLIP_L2, (uint8_t)(SCR_H - 1));
    ZXN_WRITE_REG(NR_CLIP_TM, 0);
    ZXN_WRITE_REG(NR_CLIP_TM, 159);
    ZXN_WRITE_REG(NR_CLIP_TM, 0);
    ZXN_WRITE_REG(NR_CLIP_TM, (uint8_t)(SCR_H - 1));

    /* sprites over tilemap over Layer 2; ULA off */
    ZXN_WRITE_REG(NR_LAYERS, 0x08);
    ZXN_WRITE_REG(NR_ULA_CTRL, saved[S_ULA] | 0x80);
    ZXN_WRITE_REG(NR_DISPLAY1, 0x80); /* Layer 2 on */

    l2_rect(0, 0, SCR_W, 255, C_BG);
}

void video_done(void)
{
    ZXN_WRITE_MMU0(0xff);
    ZXN_WRITE_REG(NR_DISPLAY1, saved[S_DISPLAY1]);
    ZXN_WRITE_REG(NR_TM_CTRL, saved[S_TMCTRL]);
    ZXN_WRITE_REG(NR_TM_MAP, saved[S_TMMAP]);
    ZXN_WRITE_REG(NR_TM_DEFS, saved[S_TMDEFS]);
    ZXN_WRITE_REG(NR_L2_CTRL, saved[S_L2CTRL]);
    ZXN_WRITE_REG(NR_L2_BANK, saved[S_L2BANK]);
    ZXN_WRITE_REG(NR_LAYERS, saved[S_LAYERS]);
    ZXN_WRITE_REG(NR_ULA_CTRL, saved[S_ULA]);
    ZXN_WRITE_REG(NR_CPU_SPEED, saved[S_SPEED] & 3);
}

void l2_rect(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t colour)
{
    uint16_t x1 = x + w;
    uint8_t page = 0xff, p;
    for (; x < x1; x++) {
        p = L2_PAGE0 + (x >> 5);
        if (p != page) {
            ZXN_WRITE_MMU0(p);
            page = p;
        }
        memset((void *)(((x & 31) << 8) + y), colour, h);
    }
    ZXN_WRITE_MMU0(0xff);
}

void tm_clear(void)
{
    memset((void *)TM_MAP_ADDR, 0, TM_COLS * 32 * 2);
}

void tm_clear_rect(uint8_t col, uint8_t row, uint8_t w, uint8_t h)
{
    while (h--) {
        memset((void *)(TM_MAP_ADDR + (uint16_t)row * (TM_COLS * 2) + col * 2), 0, w * 2);
        row++;
    }
}

void tm_text(uint8_t col, uint8_t row, const char *s, uint8_t group, uint8_t maxlen)
{
    uint8_t *p = (uint8_t *)(TM_MAP_ADDR + (uint16_t)row * (TM_COLS * 2) + col * 2);
    uint8_t c;
    while (maxlen-- && (c = (uint8_t)*s++)) {
        if (c < 32 || c > 127)
            c = '?';
        *p++ = c - 32;
        *p++ = group << 4;
    }
}
