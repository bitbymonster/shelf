/* Shelf video: Layer 2 (320x256, panels) under the tilemap (80x32 text), sprites on top.
 * Layer order is SUL: sprites over (ULA|tilemap) over Layer 2. The ULA output is switched off. */
#ifndef VIDEO_H
#define VIDEO_H
#include <stdint.h>

#define SCR_W 320
#define SCR_H 224 /* visible height; Layer 2 and the tilemap are 256 tall, the rest is scroll room */
#define TM_COLS 80
#define TM_ROWS 28

/* Layer order USL: the tilemap (text) is over the sprites (header/footer bars) over Layer 2 (panels) */
/* Layer 2 palette indices */
#define C_BG 0
#define C_PANEL 1
#define C_PANEL_SEL 2
#define C_BAR 3
#define C_ART0 4 /* C_ART0 .. C_ART0+7: tints for generated thumbnails */

/* Tilemap text colours (palette groups) */
#define T_WHITE 0
#define T_DIM 1
#define T_HILITE 2
#define T_BAR 3

void video_init(void);
void video_done(void); /* put back what video_init changed; call before handing over */

/* Content scroll in pixels (the Copper applies it from line 16 down). Header and footer do not move. */
void video_set_scroll(uint16_t s);
void video_wait_frame(void);

void l2_rect(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t colour);

void tm_clear(void);
/* Which tilemap the tm_ calls write to: the content map (0, 32 rows, scrolls) or the header map (1, 4 rows:
 * rows 0-1 are the header, rows 2-3 the footer). */
void tm_target(uint8_t header);
void tm_clear_rect(uint8_t col, uint8_t row, uint8_t w, uint8_t h);
void tm_text(uint8_t col, uint8_t row, const char *s, uint8_t group, uint8_t maxlen);
#endif
