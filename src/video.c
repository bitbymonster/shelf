#include <arch/zxn.h>
#include <string.h>
#include <z80.h>
#include "video.h"
#include "far.h"

#define NR_CPU_SPEED 0x07
#define NR_L2_BANK 0x12
#define NR_LAYERS 0x15
#define NR_L2_XSCROLL 0x16
#define NR_L2_YSCROLL 0x17
#define NR_CLIP_L2 0x18
#define NR_CLIP_SPR 0x19
#define NR_CLIP_TM 0x1b
#define NR_CLIP_CTRL 0x1c
#define NR_TM_YSCROLL 0x31
#define NR_SPR_SLOT 0x34
#define NR_SPR_A0 0x35
#define NR_SPR_A1 0x36
#define NR_SPR_A2 0x37
#define NR_SPR_A3 0x38
#define NR_SPR_A4 0x39
#define NR_LINE_MSB 0x1e
#define NR_LINE_LSB 0x1f
#define NR_COPPER_DATA 0x60
#define NR_COPPER_ADDR 0x61
#define NR_COPPER_CTRL 0x62
#define NR_L2_TRANSP 0x14
#define NR_FALLBACK 0x4a
#define NR_LINE_OFFSET 0x64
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
#define ZXN_READ_REG_VAR(r) (z80_outp(0x243b, (r)), z80_inp(0x253b))

/* Layer 2 starts at 16K bank 9 = 8K pages 18.. . In 320x256 mode it is stored by column:
 * pixel (x,y) is at byte x*256+y, so a column is a contiguous 256-byte run and 32 columns fill an
 * 8K page. It is reached by paging into MMU slot 0 ($0000-$1FFF); 0xFF puts the ROM back. */
#define L2_BANK16 9
#define L2_PAGE0 (L2_BANK16 * 2)

/* Tilemap: map of 80x32 cells of (tile, attribute) at $6000 (5 KB), 96 4bpp tiles at $7400 (3 KB). Both
 * sit in bank 5 above the ULA screen and the system variables, which stay untouched. */
#define TM_MAP_ADDR 0x6000
#define TM_DEFS_ADDR 0x7400
#define TM_HDR_ADDR 0x5800 /* a second, 4-row map for the header and footer, in the ULA attribute area */

static uint8_t saved[16]; /* (restore's registers, in its order) */

static void pal_set(uint8_t first, const uint8_t *rgb, uint8_t n)
{
    ZXN_WRITE_REG(NR_PAL_INDEX, first);
    while (n--)
        ZXN_WRITE_REG(NR_PAL_VALUE8, *rgb++);
}

/* The tile patterns (4bpp, from the font) come ready made in bank 40 (src/tiles.asm, made by tools/mktiles.py). */
#define PG_TILES 80
static void build_tiles(void)
{
    far_map(PG_TILES);
    memcpy((void *)TM_DEFS_ADDR, FAR_WIN, 96 * 32);
}


/* ---- Copper: header and footer stay put while the rest scrolls ----
 * Layer 2 and the tilemap each have a Y offset register (NR $17, NR $31) and both wrap at 256 lines.
 * The content is drawn in a 256-line ring and scrolled by changing those offsets. The Copper rewrites
 * registers at fixed screen lines, every frame, so the lines in between see different values:
 *    line 0   tilemap = the small header map, offset 0   header text, map rows 0-2   (lines 0-23)
 *    line 24  tilemap = the content map; both offsets = scroll                       (the content)
 *    line 216 tilemap = the header map, offset 72        footer text, map row 3      (lines 24-31)
 * (A second map is needed because the content map's rows are all scrolled through the content area.)
 * The coloured bars behind the header and footer text are sprites, which do not scroll at all; the
 * order USL puts the tilemap's text in front of them, and both in front of Layer 2.
 * NR $64 = 32 makes "line 0" the first row of the 320x256 area whatever the video timing is.
 * The 224 lines of the interface sit in the middle of the 256, SCR_TOP lines down, so a screen that crops
 * the top and bottom edges takes only blank margin (black sprites; the tilemap is clipped to the interface). */
#define HEADER_H 24 /* three text rows */
#define FOOTER_Y 216 /* relative to the top of the interface: one text row */
#define WAIT(v) (0x8000u | (v)),  /* hpos 0 */
#define MOVE(r, x) (((r) << 8) | (x)),
static const uint16_t copper_prog[] = {
    WAIT(SCR_TOP)
    MOVE(NR_TM_MAP, TM_HDR_ADDR >> 8)
    MOVE(NR_TM_YSCROLL, (0 - SCR_TOP) & 255) /* header = tilemap lines 0.. */
    WAIT(SCR_TOP + HEADER_H)
    MOVE(NR_TM_MAP, TM_MAP_ADDR >> 8)
    MOVE(NR_L2_YSCROLL, 0)    /* word 5: patched with the scroll offset */
    MOVE(NR_TM_YSCROLL, 0)    /* word 6: patched */
    WAIT(SCR_TOP + FOOTER_Y)
    MOVE(NR_TM_MAP, TM_HDR_ADDR >> 8)
    MOVE(NR_TM_YSCROLL, (HEADER_H - SCR_TOP - FOOTER_Y) & 255) /* footer = tilemap lines 24.. (map row 3) */
    WAIT(SCR_TOP + SCR_H)     /* below the interface: set up line SCR_TOP of the next frame now, as the Copper */
    MOVE(NR_TM_YSCROLL, (0 - SCR_TOP) & 255) /* only acts at its first wait, after that line has begun */
    0x81ffu                   /* wait for line 511: never */
};
#define COPPER_PATCH_A 11 /* byte addresses of the two scroll values */
#define COPPER_PATCH_B 13

static void copper_start(void)
{
    uint8_t i;
    const uint8_t *p = (const uint8_t *)copper_prog;
    ZXN_WRITE_REG(NR_COPPER_CTRL, 0);
    ZXN_WRITE_REG(NR_COPPER_ADDR, 0);
    for (i = 0; i < sizeof copper_prog; i += 2) { /* little-endian words: high byte first */
        ZXN_WRITE_REG(NR_COPPER_DATA, p[i + 1]);
        ZXN_WRITE_REG(NR_COPPER_DATA, p[i]);
    }
    ZXN_WRITE_REG(NR_COPPER_CTRL, 0xc0); /* run from 0, restart every frame */
}

uint8_t tm_dy = 2; /* the tilemap (text) sits this many pixels lower than Layer 2 (the panels): the tiles' text is not on their top edge */

void video_set_scroll(uint16_t s)
{
    uint8_t off = (uint8_t)(s - SCR_TOP - HEADER_H);
    ZXN_WRITE_REG(NR_COPPER_ADDR, COPPER_PATCH_A);
    ZXN_WRITE_REG(NR_COPPER_DATA, off);
    ZXN_WRITE_REG(NR_COPPER_ADDR, COPPER_PATCH_B);
    ZXN_WRITE_REG(NR_COPPER_DATA, off - tm_dy);
}

static uint16_t raster_line(void)
{
    return ((uint16_t)(ZXN_READ_REG(NR_LINE_MSB) & 1) << 8) | ZXN_READ_REG(NR_LINE_LSB);
}

/* Return once per frame, in the bottom border, after the Copper has run its last wait. */
void video_wait_frame(void)
{
    while (raster_line() >= 240)
        ;
    while (raster_line() < 240)
        ;
}

/* ---- sprites ----
 * Slots 0-7: the selection frame. Slots 8-16: the header and footer bars; 17-22: the black margins above
 * and below. A higher slot is drawn in front, so the bars and margins hide the frame when the selected
 * tile has scrolled under them (the margins reach the edge of the screen, so nothing of it escapes).
 * Patterns (256 bytes, 16x16, 8 bits, sprite palette index; 0xE3 is transparent):
 *   0 solid bar colour (index 1)     1 horizontal bar: top 3 rows, index 2     2 vertical bar: left 3 columns
 *   3 solid black (index 3) */
#define PAT_SOLID 0
#define PAT_HBAR 1
#define PAT_VBAR 2
#define PAT_BLACK 3
#define PAT_LED 7 /* the red light: 2x2 pixels, sprite palette entry 255 */
#define PAT_LOGO 4 /* 4-6: the logo, three 16x16 pieces, 8 bits, palette entries 4 up (in bank 40, after the tiles) */
#define SPR_FRAME 0
#define SPR_BARS 8 /* 8-16: three bars for the header (two high) and one for the footer */
#define SPR_MARGINS 17
#define SPR_LOGO 23
#define SPR_LED 26
#define LOGO_OFF 3072 /* in the tile pages: a count, the colours (padded to 32 bytes), the patterns */
#define SPR_TRANSP 0xe3

static void sprite(uint8_t n, uint16_t x, uint8_t y, uint8_t a2, uint8_t pattern, uint8_t a4)
{
    ZXN_WRITE_REG(NR_SPR_SLOT, n);
    ZXN_WRITE_REG(NR_SPR_A0, (uint8_t)x);
    ZXN_WRITE_REG(NR_SPR_A1, y);
    ZXN_WRITE_REG(NR_SPR_A2, a2 | (uint8_t)(x >> 8));
    ZXN_WRITE_REG(NR_SPR_A3, 0xc0 | pattern); /* visible, attribute 4 follows */
    ZXN_WRITE_REG(NR_SPR_A4, a4);
}

static void sprite_hide(uint8_t n);
void video_led(uint8_t on)
{
    if (on)
        sprite(SPR_LED, 0, 0, 0, PAT_LED, 0);
    else
        sprite_hide(SPR_LED);
}

static void sprite_hide(uint8_t n)
{
    ZXN_WRITE_REG(NR_SPR_SLOT, n);
    ZXN_WRITE_REG(NR_SPR_A3, 0); /* not visible */
}

static void pattern_upload(uint8_t n, const uint8_t *p)
{
    uint16_t k;
    z80_outp(0x303b, n);
    for (k = 0; k < 256; k++)
        z80_outp(0x5b, p[k]);
}

/* Every sprite off: what Shelf leaves behind must not show in whatever runs next (or sits there from before). */
static void sprites_off(void)
{
    uint8_t i = 0, a;
    do {
        ZXN_WRITE_REG(NR_SPR_SLOT, i);
        for (a = NR_SPR_A0; a <= NR_SPR_A4; a++) { /* every attribute zero, not just "not visible" */
            z80_outp(0x243b, a);
            z80_outp(0x253b, 0);
        }
    } while (++i < 128);
}

static void sprites_init(void)
{
    uint8_t *pat = (uint8_t *)0x4000; /* scratch: the thumbnail buffer is not in use yet */
    uint8_t i, x, y;
    sprites_off();
    memset(pat, 1, 256);
    pattern_upload(PAT_SOLID, pat);
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++)
            pat[y * 16 + x] = y < 3 ? 2 : SPR_TRANSP;
    pattern_upload(PAT_HBAR, pat);
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++)
            pat[y * 16 + x] = x < 3 ? 2 : SPR_TRANSP;
    pattern_upload(PAT_VBAR, pat);
    memset(pat, 3, 256);
    pattern_upload(PAT_BLACK, pat);
    memset(pat, SPR_TRANSP, 256);
    pat[0] = pat[1] = pat[16] = pat[17] = 255;
    pattern_upload(PAT_LED, pat);
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x20); /* sprites, first palette */
    ZXN_WRITE_REG(NR_PAL_INDEX, 1);
    ZXN_WRITE_REG(0x41, 0x00);         /* 1: the bar colour: black */
    ZXN_WRITE_REG(0x41, 0xfc);         /* 2: the frame colour, which video_frame_colour() pulses */
    ZXN_WRITE_REG(0x41, 0x00);         /* 3: black */
    far_map(PG_TILES); /* the logo: patterns and colours come from the tile bank */
    ZXN_WRITE_REG(NR_PAL_INDEX, 255);
    ZXN_WRITE_REG(0x41, 0xe0); /* the light: red */
    ZXN_WRITE_REG(NR_PAL_INDEX, 4);
    for (i = 0; i < FAR_WIN[LOGO_OFF]; i++)
        ZXN_WRITE_REG(0x41, FAR_WIN[LOGO_OFF + 1 + i]);
    for (i = 0; i < 3; i++) {
        pattern_upload(PAT_LOGO + i, FAR_WIN + LOGO_OFF + 32 + i * 256);
        sprite(SPR_LOGO + i, i * 16, SCR_TOP, 0, PAT_LOGO + i, 0);
        sprite(SPR_BARS + i, i * 128, SCR_TOP, 0, PAT_SOLID, 0x18);                  /* header: 3 x 128 px (8x wide), 16 high... */
        sprite(SPR_BARS + 3 + i, i * 128, SCR_TOP + HEADER_H - 16, 0, PAT_SOLID, 0x18); /* ...and again to reach 24 */
        sprite(SPR_BARS + 6 + i, i * 128, SCR_TOP + FOOTER_Y, 0, PAT_SOLID, 0x18);   /* footer */
        sprite(SPR_MARGINS + i, i * 128, 0, 0, PAT_BLACK, 0x18);                     /* above the header */
        sprite(SPR_MARGINS + 3 + i, i * 128, SCR_TOP + SCR_H, 0, PAT_BLACK, 0x18);   /* below the footer */
    }
}

/* The selection frame is eight stretched sprites round an 80x64 cell with its top left at (x, y) on
 * screen: two 64-wide bars (4x wide) along the top and the bottom, and two 32-tall bars (2x tall)
 * down each side, each pair overlapping in the middle. Every bar is 3 pixels thick. */
static void fbar(uint8_t n, int16_t x, int16_t y, uint8_t a2, uint8_t pattern, uint8_t a4)
{
    if (y < 0 || y > SCR_TOP + SCR_H - 1)
        sprite_hide(SPR_FRAME + n);
    else
        sprite(SPR_FRAME + n, (uint16_t)x, (uint8_t)y, a2, pattern, a4);
}

void video_frame(int16_t x, int16_t y)
{
    /* per bar: x and y from the cell's corner, attribute 2, pattern, attribute 4. Top and bottom (mirrored so the thick
     * edge is at the bottom): 4x wide, overlapping in the middle; left and right (X mirrored): 2x tall. */
    static const uint8_t fb[8][5] = {
        {0, 0, 0x00, PAT_HBAR, 0x10}, {16, 0, 0x00, PAT_HBAR, 0x10}, {0, 48, 0x04, PAT_HBAR, 0x10}, {16, 48, 0x04, PAT_HBAR, 0x10},
        {0, 0, 0x00, PAT_VBAR, 0x02}, {0, 32, 0x00, PAT_VBAR, 0x02}, {64, 0, 0x08, PAT_VBAR, 0x02}, {64, 32, 0x08, PAT_VBAR, 0x02}};
    const uint8_t *t = fb[0];
    uint8_t n;
    for (n = 0; n < 8; n++, t += 5)
        fbar(n, x + t[0], y + t[1], t[2], t[3], t[4]);
}

void video_frame_hide(void)
{
    uint8_t i;
    for (i = 0; i < 8; i++)
        sprite_hide(SPR_FRAME + i);
}

void video_frame_colour(uint8_t phase)
{
    static const uint8_t ramp[6] = {0xfc, 0xfd, 0xfe, 0xff, 0xfe, 0xfd}; /* yellow to white and back */
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x20);
    ZXN_WRITE_REG(NR_PAL_INDEX, 2);
    ZXN_WRITE_REG(0x41, ramp[phase % 6]);
}

/* True once per video frame (when the raster line has wrapped since the last call). */
uint8_t video_tick(void)
{
    static uint16_t last;
    uint16_t line = raster_line();
    uint8_t new_frame = line < last;
    last = line;
    return new_frame;
}

/* Register writes from a table of (register, value) pairs: much smaller than a call for each. */
static void regs(const uint8_t *t, uint8_t n)
{
    while (n--) {
        z80_outp(0x243b, t[0]);
        z80_outp(0x253b, t[1]);
        t += 2;
    }
}

/* What video_init puts back in video_done, with a mask for what is kept of it: Layer 2, the tilemap and the sprites
 * are left off. Read in this order; `saved` has the values. */
static const uint8_t restore[][2] = {
    {NR_LINE_OFFSET, 0xff}, {NR_TM_TRANSP, 0xff}, {NR_DISPLAY1, 0x7f}, {NR_TM_CTRL, 0x7f}, {NR_TM_MAP, 0xff}, {NR_TM_DEFS, 0xff},
    {NR_L2_CTRL, 0xff}, {NR_L2_BANK, 0xff}, {NR_LAYERS, 0xfc}, {NR_ULA_CTRL, 0xff}, {NR_CPU_SPEED, 0x03}, {NR_L2_TRANSP, 0xff}, {NR_FALLBACK, 0xff}};

static const uint8_t init_regs[] = {
    NR_CPU_SPEED, 3, /* 28 MHz */
    /* tilemap: 80x32, attributes in the map, 4bpp tiles, transparent pixel value 0 */
    NR_TM_MAP, TM_MAP_ADDR >> 8, NR_TM_DEFS, TM_DEFS_ADDR >> 8, NR_TM_TRANSP, 0, NR_TM_YSCROLL, 0, NR_TM_CTRL, 0xc0,
    /* Layer 2: 320x256x8, no scroll, the whole screen; the tilemap is clipped to the interface (X is doubled for the clip) */
    NR_L2_BANK, L2_BANK16, NR_L2_CTRL, 0x10, NR_L2_XSCROLL, 0, NR_L2_XSCROLL_MSB, 0, NR_L2_YSCROLL, 0,
    NR_CLIP_CTRL, 0x09, /* reset the Layer 2 and tilemap clip indices */
    NR_CLIP_L2, 0, NR_CLIP_L2, 159, NR_CLIP_L2, 0, NR_CLIP_L2, 255,
    NR_CLIP_TM, 0, NR_CLIP_TM, 159, NR_CLIP_TM, SCR_TOP, NR_CLIP_TM, SCR_TOP + SCR_H - 1,
    /* tilemap over sprites over Layer 2 (USL), sprites enabled and allowed over the border area */
    NR_LAYERS, 0x13, NR_LINE_OFFSET, 32};

static const uint8_t done_regs[] = {
    NR_COPPER_CTRL, 0, /* stop the Copper before anything else */
    NR_PAL_CTRL, 0,
    NR_L2_YSCROLL, 0, NR_TM_YSCROLL, 0,
    NR_CLIP_CTRL, 0x0b, /* all the clip indices back to the start... */
    NR_CLIP_L2, 0, NR_CLIP_L2, 255, NR_CLIP_L2, 0, NR_CLIP_L2, 191,
    NR_CLIP_TM, 0, NR_CLIP_TM, 159, NR_CLIP_TM, 0, NR_CLIP_TM, 255};

void video_init(void)
{
    static const uint8_t tm_ink[5] = {0xff, 0x92, 0xfc, 0x6e, 0x6d}; /* T_WHITE, T_DIM, T_HILITE, T_BAR, T_FAINT */
    uint8_t i, pal[80];

    for (i = 0; i < sizeof restore / 2; i++)
        saved[i] = ZXN_READ_REG_VAR(restore[i][0]);
    regs(init_regs, 1); /* the CPU speed first: loading and sorting a big library is work */

    /* palettes */
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x10); /* Layer 2, first palette */
    ZXN_WRITE_REG(NR_PAL_INDEX, 0); /* identity: entry n is the colour RRRGGGBB = n */
    i = 0;
    do
        ZXN_WRITE_REG(NR_PAL_VALUE8, i);
    while (++i);
    ZXN_WRITE_REG(NR_PAL_CTRL, 0x30); /* tilemap, first palette */
    memset(pal, 0, sizeof pal);
    for (i = 0; i < 5; i++)
        pal[i * 16 + 1] = tm_ink[i]; /* pixel value 1 of palette group i; 0 is transparent */
    pal_set(0, pal, 80);

    build_tiles();
    regs(init_regs + 2, sizeof init_regs / 2 - 1);
    tm_clear();
    sprites_init();
    ZXN_WRITE_REG(NR_ULA_CTRL, saved[9] | 0x80); /* ULA off */
    ZXN_WRITE_REG(NR_L2_TRANSP, 0); /* black is Layer 2's transparent colour (not magenta, 0xE3): it shows the fallback colour, also black */
    ZXN_WRITE_REG(NR_FALLBACK, 0);
    ZXN_WRITE_REG(NR_DISPLAY1, 0x80); /* Layer 2 on */

    l2_rect(0, 0, SCR_W, 255, C_BG);
    copper_start();
}

/* Nothing of Shelf's is left for whatever runs next: a program that expects memory or the hardware as it
 * was (a tilemap that is blank, no stray sprites) would show our leftovers as garbage. It is quick: about 100
 * ms at 28 MHz. The scratch area $4a20-$51ff stays, because launch() is still using it (and the stack, $5e20+). */
static void wipe(void)
{
    uint16_t i;
    memset((void *)0x4000, 0, 0xa20);  /* the thumbnail buffer */
    memset((void *)0x5200, 0, 0x900);  /* the importer's tables, the header tilemap, ULA attributes */
    memset((void *)0x6000, 0, 0x2000); /* the tilemap and its tile patterns */
    l2_rect(0, 0, SCR_W, 255, 0);      /* Layer 2 */
    l2_rect(0, 255, SCR_W, 1, 0);
    z80_outp(0x303b, 0); /* the sprite patterns we used (0-6) */
    for (i = 0; i < 7 * 256; i++)
        z80_outp(0x5b, 0);
    ZXN_WRITE_REG(NR_COPPER_ADDR, 0); /* the Copper's program */
    for (i = 0; i < 2048; i++)
        ZXN_WRITE_REG(NR_COPPER_DATA, 0);
}

void video_done(void)
{
    uint8_t i;
    regs(done_regs, 1);
    ZXN_WRITE_MMU0(0xff);
    sprites_off(); /* nothing of Shelf stays on screen: no sprites, no Layer 2, no tilemap */
    wipe();
    regs(done_regs + 2, sizeof done_regs / 2 - 1);
    for (i = 0; i < sizeof restore / 2; i++) {
        z80_outp(0x243b, restore[i][0]);
        z80_outp(0x253b, saved[i] & restore[i][1]);
    }
}

/* Invert h pixels of column x from line y (the line number wraps round the 256). */
void l2_xor(uint16_t x, uint8_t y, uint8_t h)
{
    uint8_t n = y;
    ZXN_WRITE_MMU0(L2_PAGE0 + (x >> 5));
    while (h--) {
        *(uint8_t *)(((x & 31) << 8) + n) ^= 0xff;
        n++;
    }
    ZXN_WRITE_MMU0(0xff);
}

/* h bytes of a column from line y, wrapping round the 256 lines */
static void col_fill(uint8_t *col, uint8_t y, uint8_t h, uint8_t c)
{
    uint16_t n1 = 256 - y;
    if (h <= n1)
        memset(col + y, c, h);
    else {
        memset(col + y, c, n1);
        memset(col, c, h - n1);
    }
}

void l2_box(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t edge, uint8_t fill)
{
    uint16_t x1 = x + w, xi;
    uint8_t page = 0xff, p, *col, last = y + h - 1;
    for (xi = x; xi < x1; xi++) {
        p = L2_PAGE0 + (xi >> 5);
        if (p != page) {
            ZXN_WRITE_MMU0(p);
            page = p;
        }
        col = (uint8_t *)((xi & 31) << 8);
        if (xi == x || xi == x1 - 1)
            col_fill(col, y, h, edge);
        else { /* top edge, inside, bottom edge: three writes a column instead of two whole boxes */
            col[y] = edge;
            col_fill(col, y + 1, h - 2, fill);
            col[last] = edge;
        }
    }
    ZXN_WRITE_MMU0(0xff);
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

static uint16_t tm_base = TM_MAP_ADDR;

void tm_target(uint8_t header)
{
    tm_base = header ? TM_HDR_ADDR : TM_MAP_ADDR;
}

void l2_blit_cols(uint16_t x, uint8_t y, uint8_t w, uint8_t h, const uint8_t *src)
{
    uint16_t x1 = x + w;
    uint8_t page = 0xff, p;
    for (; x < x1; x++) {
        p = L2_PAGE0 + (x >> 5);
        if (p != page) {
            ZXN_WRITE_MMU0(p);
            page = p;
        }
        memcpy((void *)(((x & 31) << 8) + y), src, h);
        src += h;
    }
    ZXN_WRITE_MMU0(0xff);
}

void l2_blit_rows(uint16_t x, uint8_t y, uint8_t w, uint8_t h, const uint8_t *src)
{
    uint16_t x1 = x + w;
    uint8_t page = 0xff, p, r;
    const uint8_t *s = src;
    uint8_t *d;
    for (; x < x1; x++, s = ++src) {
        p = L2_PAGE0 + (x >> 5);
        if (p != page) {
            ZXN_WRITE_MMU0(p);
            page = p;
        }
        d = (uint8_t *)(((x & 31) << 8) + y);
        for (r = 0; r < h; r++) {
            *d++ = *s;
            s += w;
        }
    }
    ZXN_WRITE_MMU0(0xff);
}

void tm_clear(void)
{
    memset((void *)TM_MAP_ADDR, 0, TM_COLS * 32 * 2);
    memset((void *)TM_HDR_ADDR, 0, TM_COLS * 4 * 2);
}

void tm_clear_rect(uint8_t col, uint8_t row, uint8_t w, uint8_t h)
{
    while (h--) {
        memset((void *)(tm_base + (uint16_t)row * (TM_COLS * 2) + col * 2), 0, w * 2);
        row++;
    }
}

void tm_text(uint8_t col, uint8_t row, const char *s, uint8_t group, uint8_t maxlen)
{
    uint8_t *p = (uint8_t *)(tm_base + (uint16_t)row * (TM_COLS * 2) + col * 2);
    uint8_t c;
    while (maxlen-- && (c = (uint8_t)*s++)) {
        if (c < 32 || c > 127)
            c = '?';
        *p++ = c - 32;
        *p++ = group << 4;
    }
}
