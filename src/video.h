/* Shelf video: Layer 2 (320x256, panels) under the tilemap (80x32 text), sprites on top.
 * Layer order is SUL: sprites over (ULA|tilemap) over Layer 2. The ULA output is switched off. */
#ifndef VIDEO_H
#define VIDEO_H
#include <stdint.h>

#define SCR_W 320
#define SCR_H 224 /* height of the interface; Layer 2 and the tilemap are 256 tall, the rest is scroll room */
#define SCR_TOP 16 /* blank lines above the interface (and as many below): the interface is centred in the 256 */
#define TM_COLS 80
#define TM_ROWS 28

/* Layer 2 starts at 16K bank 9 = 8K pages 18.. . In 320x256 mode it is stored by column:
 * pixel (x,y) is at byte x*256+y, so a column is a contiguous 256-byte run and 32 columns fill an
 * 8K page. It is reached by paging into MMU slot 0 ($0000-$1FFF); 0xFF puts the ROM back. */
#define L2_BANK16 9
#define L2_PAGE0 (L2_BANK16 * 2)

/* Layer order USL: the tilemap (text) is over the sprites (header/footer bars) over Layer 2 (panels) */
/* Layer 2 colours. The Layer 2 palette is the identity: index n is the colour RRRGGGBB = n, so a
 * "colour" and its palette index are the same byte, and thumbnails (also RRRGGGBB) and the interface
 * share the one 256-colour palette without reserving any entries. Black (0) is the transparent colour, over a black background, so it makes no difference. */
#define C_BG 0x25
#define C_PANEL 0x49
#define C_PANEL_SEL 0x6f

/* Tilemap text colours (palette groups) */
#define T_WHITE 0
#define T_DIM 1
#define T_HILITE 2
#define T_BAR 3
#define T_FAINT 4 /* darker than T_DIM: a hint standing where text will be typed */

void video_init(void);
void video_done(void); /* put back what video_init changed; call before handing over */

/* Content scroll in pixels (the Copper applies it from line 24 down). Header and footer do not move. */
extern uint8_t tm_dy; /* the text's drop below the panels, in pixels (the edit dialog sets it to 0) */
void video_set_scroll(uint16_t s);
void video_wait_frame(void);
void video_led(uint8_t on); /* the red light at the top left (SD card writes) */
uint8_t video_tick(void); /* true once per video frame */

/* The selection frame: a rectangle round the 80x64 cell whose top left is at (x,y) on screen, drawn
 * with sprites (it hides itself where it would be above the screen). */
void video_frame(int16_t x, int16_t y);
void video_frame_hide(void);
void video_frame_colour(uint8_t phase); /* pulses between yellow and white as phase counts up */

/* Copy w columns of h bytes (column after column, as thumbnails are stored) to Layer 2 at (x,y). */
void l2_blit_cols(uint16_t x, uint8_t y, uint8_t w, uint8_t h, const uint8_t *src);
/* The same for a picture stored row by row (w bytes per row). */
void l2_blit_rows(uint16_t x, uint8_t y, uint8_t w, uint8_t h, const uint8_t *src);
/* Invert h pixels in column x, from line y on (wrapping round the 256 lines). */
void l2_xor(uint16_t x, uint8_t y, uint8_t h);
/* A box with a one pixel edge in one pass (the ring of 256 lines wraps). */
void l2_box(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t edge, uint8_t fill);
void l2_rect(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t colour);

void tm_clear(void);
/* Which tilemap the tm_ calls write to: the content map (0, 32 rows, scrolls) or the header map (1, 4 rows:
 * rows 0-2 are the header, row 3 the footer). */
void tm_target(uint8_t header);
void tm_clear_rect(uint8_t col, uint8_t row, uint8_t w, uint8_t h);
void tm_text(uint8_t col, uint8_t row, const char *s, uint8_t group, uint8_t maxlen);
/* the sprites' layout, for video.c and ov_sprites_init (ovl2.c) */
#define HEADER_H 24 /* three text rows */
#define FOOTER_Y 216 /* relative to the top of the interface: one text row */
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
void sprite(uint8_t n, uint16_t x, uint8_t y, uint8_t a2, uint8_t pattern, uint8_t a4);
void pattern_upload(uint8_t n, const uint8_t *p);
void sprites_off(void);

#endif
