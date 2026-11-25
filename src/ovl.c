/* The edit dialog's drawing and key handling. This file is assembled for $E000 and kept in bank 41 (the page
 * PG_OVL in main.c), which main.c maps over the far window before it calls in here. So nothing here may touch
 * the window (no ent_ptr, cus_find, view_at...): it only draws, and edits the working copy `ec`. */
#pragma codeseg BANK_41_H
#include <ctype.h>
#include <string.h>
#include "video.h"
#include "shelf.h"

#define UP(c) ((c) >= 'A' && (c) <= 'Z')
#define LOW(c) ((c) >= 'a' && (c) <= 'z')
void camel(char *d, const char *s, uint8_t n)
{
    uint8_t i, o = 0, sp = 0;
    for (i = 0; i < n; i++)
        sp |= s[i] == ' ';
    for (i = 0; i < n && o < LFN_SHOW; i++) {
        if (!sp && i && UP(s[i]) && (LOW(s[i - 1]) || (UP(s[i - 1]) && LOW(s[i + 1]))))
            d[o++] = ' ';
        if (o < LFN_SHOW)
            d[o++] = s[i];
    }
    d[o] = 0;
}

#define DLG_X 48
#define DLG_W 224
#define DLG_H 128
#define DLG_COL (DLG_X / 4)
#define DLG_TOP(y) ((uint8_t)(dlg_y + (y)))

/* Layer 2 is a ring of 256 lines that the dialog's top is somewhere in: draw in two parts when it wraps. */
static void dbox(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t col)
{
    uint8_t ry = dlg_y + y, h1 = h;
    if ((uint16_t)ry + h > 256)
        h1 = -ry;
    l2_rect(x, ry, w, h1, col);
    if (h1 != h)
        l2_rect(x, 0, w, h - h1, col);
}

static void dtext(uint8_t col, uint8_t row, const char *s, uint8_t grp)
{
    tm_text(col, (dlg_y / 8 + row) & 31, s, grp, 56);
}

void dlg_draw(uint8_t full)
{
    uint8_t i, f = edit_field, cr = ec.crop ? ec.crop : 9, ry = dlg_y + 44, h1 = -ry;
    if (full) { /* the box itself is drawn once; after that only what changes */
        dbox(DLG_X, 0, DLG_W, DLG_H, 0xff);
        dbox(DLG_X + 1, 1, DLG_W - 2, DLG_H - 2, C_BG);
        dbox(DLG_X + 1, 1, DLG_W - 2, 9, 0x92);
    }
    for (i = 0; i < 16; i++)
        tm_clear_rect(DLG_COL, (dlg_y / 8 + i) & 31, DLG_W / 4, 1);
    dtext(DLG_COL + 2, 0, "EDIT", T_HILITE);
    dtext(DLG_COL + 12, 0, etitle, T_WHITE);
    dtext(DLG_COL + 2, 3, "Name", f == 0 ? T_HILITE : T_DIM);
    dtext(DLG_COL + 2, 6, "Picture", f == 1 ? T_HILITE : T_DIM);
    dtext(DLG_COL + 2, 12, "Colour", f == 2 ? T_HILITE : T_DIM);
    dtext(DLG_COL + 2, 14, "UP/DOWN field   ENTER keep   BREAK undo", T_BAR);
    /* name: a box, the text, and the insertion point */
    dbox(DLG_X + 45, 22, 126, 11, f == 0 ? 0xff : 0x92);
    dbox(DLG_X + 46, 23, 124, 9, 0);
    dtext(DLG_COL + 12, 3, ec.name, T_WHITE);
    if (f == 0)
        dbox(DLG_X + 48 + edit_pos * 4, 23, 1, 9, 0xfc);
    /* picture: the tile's panel with the picture on it, and a diagram of the window on the whole picture */
    dbox(DLG_X + 45, 41, 78, 42, f == 1 ? 0xff : 0x92);
    dbox(DLG_X + 46, 42, 76, 40, panel_col[ec.colour][0]);
    if (edit_art) { /* 36 rows from dialog line 44: in two parts if the ring wraps there */
        if (h1 >= ART_H || !ry)
            l2_blit_rows(DLG_X + 48, ry, ART_W, ART_H, ART_THUMB);
        else {
            l2_blit_rows(DLG_X + 48, ry, ART_W, h1, ART_THUMB);
            l2_blit_rows(DLG_X + 48, 0, ART_W, ART_H - h1, ART_THUMB + h1 * ART_W);
        }
    }
    dbox(DLG_X + 135, 41, 36, 28, 0x92);
    dbox(DLG_X + 136, 42, 34, 26, 0x25);
    dbox(DLG_X + 137, 43 + (uint8_t)(8 * (cr - 1)) / 16, 32, 16, 0xfc);
    /* colour: the eight panels, the chosen one outlined */
    for (i = 0; i < 8; i++) {
        dbox(DLG_X + 45 + i * 20, 93, 18, 12, i == ec.colour ? (f == 2 ? 0xff : 0xfc) : C_BG);
        dbox(DLG_X + 47 + i * 20, 95, 14, 8, panel_col[i][0]);
    }
}

/* A key press (K_ bits) in the dialog: 0 nothing, 1 something changed, 2 keep, 3 undo. */
uint8_t dlg_key(uint16_t k)
{
    uint8_t cr = ec.crop ? ec.crop : 9, n = strlen(ec.name), f = edit_field;
    edit_cropped = 0;
    if (k & (K_EDIT | K_FIRE))
        return 2;
    if (k & K_BREAK)
        return 3;
    if (k & K_UP)
        f = f ? f - 1 : 2;
    if (k & K_DOWN)
        f = f == 2 ? 0 : f + 1;
    edit_field = f;
    if (k & K_RIGHT) {
        if (f == 0 && edit_pos < n)
            edit_pos++;
        else if (f == 1 && cr < 17)
            ec.crop = cr + 1, edit_cropped = 1;
        else if (f == 2)
            ec.colour = (ec.colour + 1) & 7;
    }
    if (k & K_LEFT) {
        if (f == 0 && edit_pos)
            edit_pos--;
        else if (f == 1 && cr > 1)
            ec.crop = cr - 1, edit_cropped = 1;
        else if (f == 2)
            ec.colour = (ec.colour - 1) & 7;
    }
    if (k & K_DELETE && f == 0 && edit_pos) {
        memmove(ec.name + edit_pos - 1, ec.name + edit_pos, n - edit_pos + 1);
        edit_pos--;
    }
    return k != 0;
}

/* A typed character: 0 nothing, 1 the name changed, 2 keep (ENTER). */
uint8_t dlg_char(uint8_t c)
{
    uint8_t n = strlen(ec.name);
    if (c == 13)
        return 2;
    if (n >= LFN_SHOW || (c != ' ' && !isalnum(c)))
        return 0;
    edit_field = 0;
    memmove(ec.name + edit_pos + 1, ec.name + edit_pos, n - edit_pos + 1);
    ec.name[edit_pos++] = c;
    return 1;
}

