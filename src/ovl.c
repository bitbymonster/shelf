/* The edit dialog's drawing and key handling. This file is assembled for $E000 and kept in bank 41 (the page
 * PG_OVL in main.c), which main.c maps over the far window before it calls in here. So nothing here may touch
 * the window (no ent_ptr, cus_find, view_at...): it only draws, and edits the working copy `ec`. */
#pragma codeseg BANK_41_H
#pragma constseg BANK_41_H
#include <ctype.h>
#include <z80.h>
#include <arch/zxn.h>
#include <string.h>
#include "video.h"
#include <arch/zxn/esxdos.h>
#include "far.h"
#include "shelf.h"
#include "version.h"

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

#define DLG_W 224
#define DLG_H 176
#define DLG_COL (DLG_X / 4)
#define DLG_TOP(y) ((uint8_t)(DLGY + (y)))

/* Layer 2 is a ring of 256 lines that the dialog's top is somewhere in: draw in two parts when it wraps. */
static void dbox(uint16_t x, uint8_t y, uint16_t w, uint8_t h, uint8_t col)
{
    uint8_t ry = DLGY + y, h1 = h;
    if ((uint16_t)ry + h > 256)
        h1 = -ry;
    l2_rect(x, ry, w, h1, col);
    if (h1 != h)
        l2_rect(x, 0, w, h - h1, col);
}

static void dtext(uint8_t col, uint8_t row, const char *s, uint8_t grp)
{
    tm_text(col, (dlg_y / 8 + row - 2) & 31, s, grp, 56); /* two rows up: with the 2 lines tm_dy and the boxes 14 up, it lines up */
}

/* The text of a field, padded with spaces to w cells: it draws over what was there, so nothing is cleared first. */
static void dpad(uint8_t col, uint8_t row, const char *s, uint8_t grp, uint8_t w)
{
    char t[40];
    uint8_t i = 0;
    while (s[i] && i < w)
        t[i] = s[i], i++;
    while (i < w)
        t[i++] = ' ';
    t[i] = 0;
    dtext(col, row, t, grp);
}

/* Draws the box once (full) and then only the fields in dlg_dirty: typing in the name touches the name's box
 * and nothing else. */
void dlg_draw(uint8_t full)
{
    uint8_t i, f = edit_field, d = dlg_dirty, ry = DLGY + 44, h1 = -ry;
    if (full) {
        l2_box(DLG_X, DLG_TOP(-1), DLG_W, DLG_H + 1, 0xff, C_BG);
        dbox(DLG_X + 1, 0, DLG_W - 2, 10, 0x92); /* the title bar, a line taller at the top so the text clears the outline */
        dbox(PV_X - 1, PV_Y - 1, PV_W + 2, PV_H + 2, 0x92); /* the whole picture: the importer draws it (imp_band_done) */
        for (i = 0; i < 22; i++)
            tm_clear_rect(DLG_COL, (dlg_y / 8 + i - 2) & 31, DLG_W / 4, 1);
        dtext(DLG_COL + 2, 0, "EDIT", T_HILITE);
        dtext(DLG_COL + 12, 0, etitle, T_WHITE);
        d = 127;
    }
    if (d & 1) { /* name: a box, the text, and the insertion point */
        dtext(DLG_COL + 2, 3, "Name", f == 0 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(22), 126, 11, f == 0 ? 0xff : 0x92, 0);
        dpad(DLG_COL + 12, 3, ec.name, T_WHITE, 31);
        if (f == 0)
            dbox(DLG_X + 48 + edit_pos * 4, 23, 1, 9, 0xfc);
    }
    if (d & 2) { /* picture: the tile's panel with the picture on it (the whole picture is the importer's) */
        dtext(DLG_COL + 2, 6, "Picture", f == 1 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(41), 78, 42, f == 1 ? 0xff : 0x92, panel_col[ec.colour][0]);
        if (edit_art) { /* 36 rows from dialog line 44: in two parts if the ring wraps there */
            if (h1 >= ART_H || !ry)
                l2_blit_rows(DLG_X + 48, ry, ART_W, ART_H, ART_THUMB);
            else {
                l2_blit_rows(DLG_X + 48, ry, ART_W, h1, ART_THUMB);
                l2_blit_rows(DLG_X + 48, 0, ART_W, ART_H - h1, ART_THUMB + h1 * ART_W);
            }
        }
    }
    if (d & 4) { /* source: automatic, the loading screen, or a file (LEFT/RIGHT) */
        dtext(DLG_COL + 2, 12, "Source", f == 2 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(94), 126, 11, f == 2 ? 0xff : 0x92, 0);
        dpad(DLG_COL + 12, 12, PIC_FILE(ec.pic[0]) ? "File" : ec.pic[0] == PIC_NET ? "Internet lookup" : ec.pic[0] ? "Loading screen" : "Automatic", T_WHITE, 31);
    }
    if (d & 128) /* the preview of the whole picture goes (a new source: it is drawn again, or there is none) */
        dbox(PV_X - 1, PV_Y - 1, PV_W + 2, PV_H + 2, 0x92);
    if (d & 64) { /* which file, when the source is one */
        dtext(DLG_COL + 2, 14, PIC_FILE(ec.pic[0]) ? "File" : "    ", f == 5 ? T_HILITE : T_DIM);
        if (PIC_FILE(ec.pic[0])) {
            l2_box(DLG_X + 45, DLG_TOP(110), 126, 11, f == 5 ? 0xff : 0x92, 0);
            dpad(DLG_COL + 12, 14, ec.pic[0] > 3 ? ec.label : pic_none ? "(no .bmp found)" : "(LEFT/RIGHT to choose)", ec.pic[0] > 3 ? T_WHITE : T_DIM, 31);
        } else {
            l2_box(DLG_X + 45, DLG_TOP(110), 126, 11, C_BG, C_BG);
            dpad(DLG_COL + 12, 14, "", T_DIM, 31);
        }
    }
    if (d & 8) { /* colour: the eight panels, the chosen one outlined */
        dtext(DLG_COL + 2, 16, "Colour", f == 3 ? T_HILITE : T_DIM);
        for (i = 0; i < 8; i++) {
            dbox(DLG_X + 45 + i * 20, 125, 18, 12, i == ec.colour ? (f == 3 ? 0xff : 0xfc) : C_BG);
            dbox(DLG_X + 47 + i * 20, 127, 14, 8, panel_col[i][0]);
        }
    }
    if (d & 16) { /* group: one of the groups, none, or a new name typed */
        dtext(DLG_COL + 2, 18, "Tag", f == 4 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(142), 126, 11, f == 4 ? 0xff : 0x92, 0);
        if (gtyping) {
            dpad(DLG_COL + 12, 18, gnew, T_WHITE, 31);
            if (f == 4)
                dbox(DLG_X + 48 + strlen(gnew) * 4, 143, 1, 9, 0xfc);
        } else
            dpad(DLG_COL + 12, 18, ec.group ? gnames + (ec.group - 1) * GNAME : "(none)", ec.group ? T_WHITE : T_DIM, 31);
    }
    if (d & 32) /* the hint line: what the keys do here */
        dpad(DLG_COL + 2, 20, f == 1 ? "LEFT/RIGHT CAPS+UP/DOWN move  K/J zoom" : f == 2 ? "LEFT/RIGHT choose where the picture is from" : f == 5 ? "LEFT/RIGHT choose a .bmp file" : "UP/DOWN field   ENTER keep   BREAK undo", T_BAR, 39);
    dlg_dirty = 0;
}

/* A game's key: a hash of "folder/FILE.NEX" (djb2, case-folded, never 0). `dir` is "" for the top folder. */
uint32_t ov_entry_key(const char *dir, const char *file)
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

char *ov_put_num(char *p, uint16_t n)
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

char *ov_put_date(char *p, uint16_t d) /* "24 Nov 2026" */
{
    static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    p = ov_put_num(p, d & 31);
    *p++ = ' ';
    memcpy(p, mon + (((d >> 5) & 15) - 1) * 3, 3);
    p += 3;
    *p++ = ' ';
    return ov_put_num(p, 1980 + (d >> 9));
}


/* ---- groups ---- */
void grp_label(char *out)
{
    strcpy(out, "tag: ");
    strcat(out, grp_f == GRP_NONE ? "none" : grp_f ? gnames + (grp_f - 1) * GNAME : "all");
}

/* GRAPH: the next group that has games in it, then all of them */
void grp_next(void)
{
    uint8_t g = grp_f, any = 0, s;
    for (s = 0; s < GROUPS; s++)
        any |= gcount[s] != 0;
    if (g == GRP_NONE) {
        grp_f = 0;
        return;
    }
    do
        g++;
    while (g <= GROUPS && !gcount[g - 1]);
    grp_f = g <= GROUPS ? g : any && gcount[GROUPS] ? GRP_NONE : 0; /* "none" only when some are in groups and some are not */
}

/* The dialog was kept: the game moves from one group's count to another's. */
void grp_account(uint8_t keep)
{
    uint8_t s;
    if (!keep || edit_old.group == ec.group)
        return;
    s = edit_old.group ? edit_old.group - 1 : GROUPS;
    if (gcount[s])
        gcount[s]--;
    gcount[ec.group ? ec.group - 1 : GROUPS]++;
}

/* A group a new name could go in: one never used, or one nobody is in now. 0 if there is none. */
static uint8_t grp_free(void)
{
    uint8_t s;
    for (s = 1; s <= GROUPS; s++)
        if (!gcount[s - 1])
            return s;
    return 0;
}

/* LEFT/RIGHT in the group field: none, the groups with games in them, then a new one to type. */
static void grp_step(int8_t dir)
{
    int8_t p = gtyping ? GROUPS + 1 : ec.group;
    do {
        p += dir;
        if (p < 0)
            p = GROUPS + 1;
        else if (p > GROUPS + 1)
            p = 0;
    } while (p && (p > GROUPS ? !grp_free() : !gcount[p - 1]));
    gtyping = p > GROUPS;
    gnew[0] = 0;
    ec.group = gtyping ? 0 : p;
    dlg_dirty |= 16;
}

/* A new group's name that was typed is kept: with the group of that name if there is one, else in a free place. */
static void grp_commit(void)
{
    uint8_t s, n;
    if (!gtyping)
        return;
    gtyping = 0;
    n = strlen(gnew);
    while (n && gnew[n - 1] == ' ')
        gnew[--n] = 0;
    if (!n)
        return;
    for (s = 1; s <= GROUPS; s++)
        if (gnames[(s - 1) * GNAME] && !strcasecmp(gnames + (s - 1) * GNAME, gnew)) {
            ec.group = s;
            return;
        }
    s = grp_free();
    if (s) {
        strcpy(gnames + (s - 1) * GNAME, gnew);
        ec.group = s;
    }
}

/* The window of the picture (imp_w x imp_h) that becomes the thumbnail, from its place (xi across, yi down: 0-16) and zoom z
 * (0-6): o[0..3] = x, width, y, height in picture pixels. It is 2:1 like the thumbnail and, at zoom 0, as big as that can be. */
void win_calc(uint8_t xi, uint8_t yi, uint8_t z, uint16_t *o)
{
    uint16_t mw = imp_w < 2 * imp_h ? imp_w : 2 * imp_h;
    o[1] = (mw * (8 - z)) >> 3;
    o[3] = o[1] >> 1 ? o[1] >> 1 : 1;
    o[0] = ((imp_w - o[1]) * xi) >> 4;
    o[2] = ((imp_h - o[3]) * yi) >> 4;
}

/* v of a whole of w, as a share of n: (v * n) / w without overflowing 16 bits (w up to 2048, n up to 64) */
static uint8_t share(uint16_t v, uint16_t w, uint8_t n)
{
    while (w > 1023) {
        w >>= 1;
        v >>= 1;
    }
    return (uint8_t)((v * n) / w);
}

static void xor_rect(void)
{
    uint8_t x, y = DLGY + PV_Y + pv_ry;
    for (x = 0; x < pv_rw; x++) {
        l2_xor(PV_X + pv_rx + x, y, 1);
        l2_xor(PV_X + pv_rx + x, y + pv_rh - 1, 1);
    }
    l2_xor(PV_X + pv_rx, y + 1, pv_rh - 2);
    l2_xor(PV_X + pv_rx + pv_rw - 1, y + 1, pv_rh - 2);
}

/* The window outlined on the preview of the whole picture by inverting pixels: drawing it again erases it. */
void dlg_rect(void)
{
    uint16_t o[4];
    if (pv_rect)
        xor_rect();
    win_calc(ec.cx ? ec.cx - 1 : 8, ec.crop ? ec.crop - 1 : 0, ec.zoom, o);
    pv_rx = share(o[0], imp_w, PV_W);
    pv_rw = share(o[1], imp_w, PV_W);
    pv_ry = share(o[2], imp_h, PV_H);
    pv_rh = share(o[3], imp_h, PV_H);
    if (pv_rw < 3)
        pv_rw = 3;
    if (pv_rh < 3)
        pv_rh = 3;
    if (pv_rx + pv_rw > PV_W)
        pv_rx = PV_W - pv_rw;
    if (pv_ry + pv_rh > PV_H)
        pv_ry = PV_H - pv_rh;
    xor_rect();
    pv_rect = 1;
}

/* The window moves (CAPS SHIFT + the cursors, or LEFT/RIGHT) or changes size (K and J): d is -1 or 1. */
static void win_move(uint8_t what, int8_t d)
{
    int8_t v;
    if (what == 0) { /* across */
        v = (ec.cx ? ec.cx - 1 : 8) + d;
        if (v >= 0 && v <= 16)
            ec.cx = v + 1, edit_cropped = 1;
    } else if (what == 1) { /* down */
        v = (ec.crop ? ec.crop - 1 : 0) + d;
        if (v >= 0 && v <= 16)
            ec.crop = v + 1, edit_cropped = 1;
    } else { /* zoom: d > 0 is in, a smaller window */
        v = ec.zoom + d;
        if (v >= 0 && v <= 6)
            ec.zoom = v, edit_cropped = 1;
    }
}

/* LEFT/RIGHT on the source: automatic, loading screen, internet lookup, file (ec.pic[0] 0, 1, PIC_NET, 2: see pic_pick in main.c,
 * which chooses the file); d is 1 for the next, 3 for the one before */
static void src_step(uint8_t d)
{
    static const uint8_t pick[4] = {0, 1, PIC_NET, 2};
    uint8_t c = ec.pic[0], i = c == PIC_NET ? 2 : c == 1 ? 1 : c ? 3 : 0;
    i = (i + d) & 3;
    if (i < 3)
        ec.pic[0] = pick[i], ec.pic[1] = ec.label[0] = 0;
    else if (!PIC_FILE(c))
        ec.pic[0] = 2;
    pic_dir = 2;
}

/* A key press (K_ bits) in the dialog: 0 nothing, 1 something changed, 2 keep, 3 undo. */
uint8_t dlg_key(uint16_t k)
{
    uint8_t n = strlen(ec.name), f = edit_field, o = f;
    edit_cropped = pic_dir = 0;
    if (k & (K_EDIT | K_FIRE)) {
        grp_commit();
        return 2;
    }
    if (k & K_BREAK)
        return 3;
    if (f == 1 && !(z80_inp(0xfefe) & 1)) { /* with CAPS SHIFT in the picture field the cursors move the window up and down */
        if (k & K_UP)
            win_move(1, -1);
        if (k & K_DOWN)
            win_move(1, 1);
        k &= ~(K_UP | K_DOWN);
    }
    if (k & (K_UP | K_DOWN)) { /* in the order of the screen: the file row (5) comes after the source, only when the source is a file */
        static const uint8_t ford[6] = {0, 1, 2, 5, 3, 4};
        uint8_t i = 0;
        while (ford[i] != f)
            i++;
        do
            i = (i + (k & K_UP ? 5 : 1)) % 6;
        while (ford[i] == 5 && !PIC_FILE(ec.pic[0]));
        f = ford[i];
    }
    if (f != o) { /* the focus moves: the field it leaves and the one it reaches are drawn again, and the hint. (A table, not
                   * (o == 5 ? 64 : 1 << o) | ...: sdcc 4.x loses that whole expression, and the highlight stopped following UP/DOWN.) */
        static const uint8_t dirty_of[6] = {1, 2, 4, 8, 16, 64}; /* a field's bit in dlg_dirty */
        dlg_dirty |= dirty_of[o] | dirty_of[f] | 32;
    }
    edit_field = f;
    if (k & K_DELETE) { /* the character before the insertion point */
        if (f == 0 && edit_pos) {
            edit_pos--;
            memmove(ec.name + edit_pos, ec.name + edit_pos + 1, n - edit_pos);
            dlg_dirty |= 1;
        } else if (f == 4 && gtyping && gnew[0]) {
            gnew[strlen(gnew) - 1] = 0;
            dlg_dirty |= 16;
        }
    } else if (k & K_RIGHT) {
        if (f == 0 && edit_pos < n)
            edit_pos++, dlg_dirty |= 1;
        else if (f == 1)
            win_move(0, 1);
        else if (f == 2)
            src_step(1); /* (the menu: automatic, loading screen, internet lookup, file) */
        else if (f == 5)
            pic_dir = 1;
        else if (f == 3)
            ec.colour = (ec.colour + 1) & 7, dlg_dirty |= 10;
        else if (f == 4)
            grp_step(1);
    }
    if (!(k & K_DELETE) && (k & K_LEFT)) {
        if (f == 0 && edit_pos)
            edit_pos--, dlg_dirty |= 1;
        else if (f == 1)
            win_move(0, -1);
        else if (f == 2)
            src_step(3);
        else if (f == 5)
            pic_dir = 255;
        else if (f == 3)
            ec.colour = (ec.colour - 1) & 7, dlg_dirty |= 10;
        else if (f == 4)
            grp_step(-1);
    }
    if (pic_dir)
        dlg_dirty |= 4 | 64;
    if (edit_cropped && pv_rect)
        dlg_rect();
    return pic_dir ? 4 : k != 0 || edit_cropped;
}

/* A typed character: 0 nothing, 1 the name changed, 2 keep (ENTER). */
uint8_t dlg_char(uint8_t c)
{
    uint8_t n = strlen(ec.name);
    if (c == 13) {
        grp_commit();
        return 2;
    }
    if (edit_field == 4) { /* a new group's name: only once LEFT/RIGHT have come to "new" */
        n = strlen(gnew);
        if (!gtyping) {
            if (ec.group || c < ' ' || c > 126 || !grp_free()) /* from "(none)", typing starts a new tag */
                return 0;
            gtyping = 1;
            gnew[0] = 0;
            n = 0;
        }
        if (n < GNAME - 1 && c >= ' ' && c < 127) {
            gnew[n] = c;
            gnew[n + 1] = 0;
        }
        dlg_dirty |= 16;
        return 1;
    }
    if (edit_field == 1) { /* K zooms in (a smaller window), J out */
        edit_cropped = 0;
        if (c == 'k' || c == 'K')
            win_move(2, 1);
        else if (c == 'j' || c == 'J')
            win_move(2, -1);
        if (edit_cropped && pv_rect)
            dlg_rect();
        return edit_cropped;
    }
    if (edit_field || n >= LFN_SHOW || c < ' ' || c > 126) /* typing goes to the name only when it is the field selected */
        return 0;
    dlg_dirty |= 1;
    memmove(ec.name + edit_pos + 1, ec.name + edit_pos, n - edit_pos + 1);
    ec.name[edit_pos++] = c;
    return 1;
}


/* ---- a tile's finish: rounded corners, a bevel (light on the top and left edges, dark on the bottom and right) and, for
 * a favourite, the heart at the bottom right. Drawn after the panel; (x, y) is the cell's top left, pc the panel colour. ---- */
static uint8_t shade(uint8_t c, int8_t d) /* RRRGGGBB lighter (d > 0) or darker */
{
    int8_t r = (c >> 5) + d, g = ((c >> 2) & 7) + d, b = (c & 3) + (d > 0 ? 1 : -1);
    r = r < 0 ? 0 : r > 7 ? 7 : r;
    g = g < 0 ? 0 : g > 7 ? 7 : g;
    b = b < 0 ? 0 : b > 3 ? 3 : b;
    return (r << 5) | (g << 2) | b;
}

static const uint8_t heart_art[7] = {0x66, 0xff, 0xff, 0xff, 0x7e, 0x3c, 0x18}; /* a row a byte; the highlight is at column 1, row 1 */

void tile_deco(uint16_t x, uint8_t y, uint8_t pc, uint8_t fav)
{
    uint8_t lt = shade(pc, 2), dk = shade(pc, -2), i, j;
    uint16_t x0 = x + 2, x1 = x + CELL_W - 3; /* the panel's first and last columns, and lines (y0, y1) */
    uint8_t y0 = y + 2, y1 = y + CELL_H - 3;
    uint8_t *h = (uint8_t *)bounce; /* the heart, column by column */
    l2_rect(x0 + 2, y0, x1 - x0 - 3, 1, lt);
    l2_rect(x0, y0 + 2, 1, y1 - y0 - 3, lt);
    l2_rect(x0 + 2, y1, x1 - x0 - 3, 1, dk);
    l2_rect(x1, y0 + 2, 1, y1 - y0 - 3, dk);
    for (i = 0; i < 4; i++) { /* the corners are cut: three pixels each */
        j = i & 1 ? y1 : y0;
        l2_rect(i & 2 ? x1 - 1 : x0, j, 2, 1, C_BG);
        l2_rect(i & 2 ? x1 : x0, i & 1 ? y1 - 1 : y0 + 1, 1, 1, C_BG);
    }
    if (!fav)
        return;
    for (i = 0; i < 8; i++)
        for (j = 0; j < 7; j++)
            h[i * 7 + j] = heart_art[j] & (0x80 >> i) ? (i == 1 && j == 1 ? 0xf6 : 0xe0) : pc;
    l2_blit_cols(x + 68, y + 53, 8, 7, h);
}

/* ---- the header and footer ---- */
static uint8_t sane_date(uint16_t d, uint8_t min_y)
{
    uint8_t m = (d >> 5) & 15;
    return (d >> 9) >= min_y && (d >> 9) < 120 && m >= 1 && m <= 12 && (d & 31) >= 1;
}

void ov_bars(void)
{
    char buf[48], *p;
    uint8_t n;
    tm_target(1);
    tm_clear_rect(0, 0, TM_COLS, 4);
    strcpy(buf, "sort: ");
    strcat(buf, bars.sortname);
    if (bars.rev)
        strcat(buf, " (reversed)");
    tm_text(14, 0, buf, T_BAR, 36);
    grp_label(buf); /* the group shown (GRAPH changes it) */
    tm_text(47, 0, buf, grp_f ? T_HILITE : T_DIM, 28);
    strcpy(buf, "find: ");
    strcat(buf, bars.filter);
    strcat(buf, "_");
    tm_text(14, 1, buf, T_WHITE, 33); /* (the logo, a sprite, is at the left of the first two lines) */
    if (!bars.flen)
        tm_text(20, 1, "(type to search)", T_FAINT, 16); /* over the cursor: the first letter typed replaces it */
    p = buf;
    if (bars.flen || grp_f) {
        p = ov_put_num(p, bars.view_count);
        strcpy(p, " of ");
        p += 4;
    }
    p = ov_put_num(p, bars.cur_count);
    strcpy(p, " items");
    tm_text(47, 1, buf, T_BAR, 17);
    if (bars.busy == 1)
        tm_text(64, 1, "scanning...", T_BAR, 11);
    else if (bars.busy)
        tm_text(64, 1, "importing art...", T_BAR, 16);
    tm_text(0, 2, BUILD_LABEL, T_DIM, 12); /* which build this is, under the logo */
    tm_text(14, 2, "EXTEND heart   CAPSLOCK lookup   GRAPH tags   EDIT   TRUE/INV sort", T_DIM, 66);
    /* the footer: where the selected game is, and how often it was played */
    if (bars.has) {
        tm_text(0, 3, bars.dir[0] ? bars.dir : ".", T_BAR, 44);
        p = buf;
        if (!bars.count)
            strcpy(p, "never played");
        else {
            strcpy(p, "played ");
            p = ov_put_num(p + 7, bars.count);
            *p++ = 'x';
            if (sane_date(bars.rd, 40)) {
                strcpy(p, ", last ");
                p = ov_put_date(p + 7, bars.rd);
            }
            *p = 0;
        }
        n = strlen(buf);
        tm_text(80 - n, 3, buf, T_DIM, 34);
    } else
        tm_text(0, 3, !bars.cur_count ? (bars.busy == 1 ? "Looking..." : "No .nex files found") : "No matches", T_WHITE, 40);
    tm_target(0);
}

/* Shelf keeps its files in shelf.d beside shelf.nex. Made on first run; files from older versions (which kept
 * them beside shelf.nex) are moved in, so tags, history and pictures survive. `buf` is scratch (40 bytes). */
void ov_data_dir(const char *dir, char *buf)
{
    static const char *const nm[4] = {"idx", "dat", "cus", "art"};
    char *b = buf + 16;
    uint8_t i;
    esx_f_chdir(dir);
    esx_f_mkdir("shelf.d"); /* (fails harmlessly when it is there) */
    for (i = 0; i < 4; i++) {
        strcpy(buf, "shelf.");
        strcat(buf, nm[i]);
        strcpy(b, "shelf.d/");
        strcat(b, buf);
        esx_f_rename(buf, b); /* fails when there is no old file, or the new one exists */
    }
}

/* Does every word of the filter appear in the title, as a subsequence? */
uint8_t ov_matches(const char *filter, const char *title)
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

/* ---- a game that moved ----
 * Everything kept about a game (history, customisations, its atlas picture) is under a key made from its folder and file name,
 * so a game moved to another folder would start again. When a rescan finds that a game has gone (its key is in the old list, not
 * the new) and one game of the same title has come (the new list, not the old), and no other pair is in doubt, main.c puts the
 * old game's records under the new key (move_one). This finds the pairs, between the end of the scan and the swap of the lists:
 * it reads the entry pages through MMU1 (the far window is where this code is) and keeps its sets in imp_bad (gone) and imp_redo
 * (new), which attach_all clears. */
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
static uint16_t titled(uint8_t base, uint16_t n, const uint8_t *bits, uint16_t h, const char *t, uint16_t *last)
{
    uint16_t j, c = 0;
    const struct ent_head *e;
    for (j = 0; j < n; j++)
        if (BITG(bits, j) && (e = ent(base, j))->h16 == h && !strcasecmp(e->title, t))
            c++, *last = j;
    return c;
}

/* bc, nc: the old list (what was on screen), bn, nn: the new one. The next moved game from entry `i` of the old list on: its
 * number is returned and the new list's *pj; 0xffff when there are no more. Start with i = 0, and go on with the number + 1. */
uint16_t ov_moved(uint8_t bc, uint16_t nc, uint8_t bn, uint16_t nn, uint16_t i, uint16_t *pj)
{
    char ta[LFN_SHOW + 1];
    uint16_t ha, hit;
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
        /* one of that title has come, and only this one has gone (else: which is which?) */
        if (titled(bn, nn, imp_redo, ha, ta, pj) == 1 && titled(bc, nc, imp_bad, ha, ta, &hit) == 1)
            break;
    }
    ZXN_WRITE_MMU1(ROM); /* (esxDOS is next) */
    return i < nc ? i : 0xffffu;
}
