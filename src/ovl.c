/* The edit dialog's drawing and key handling. This file is assembled for $E000 and kept in bank 41 (the page
 * PG_OVL in main.c), which main.c maps over the far window before it calls in here. So nothing here may touch
 * the window (no ent_ptr, cus_find, view_at...): it only draws, and edits the working copy `ec`. */
#pragma codeseg BANK_41_H
#include <ctype.h>
#include <string.h>
#include "video.h"
#include <arch/zxn/esxdos.h>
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

#define DLG_W 224
#define DLG_H 160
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
    uint8_t i, f = edit_field, d = dlg_dirty, ry = dlg_y + 44, h1 = -ry;
    if (full) {
        l2_box(DLG_X, DLG_TOP(0), DLG_W, DLG_H, 0xff, C_BG);
        dbox(DLG_X + 1, 1, DLG_W - 2, 9, 0x92);
        dbox(PV_X - 1, PV_Y - 1, PV_W + 2, PV_H + 2, 0x92); /* the whole picture: the importer draws it (imp_band_done) */
        for (i = 0; i < 20; i++)
            tm_clear_rect(DLG_COL, (dlg_y / 8 + i) & 31, DLG_W / 4, 1);
        dtext(DLG_COL + 2, 0, "EDIT", T_HILITE);
        dtext(DLG_COL + 12, 0, etitle, T_WHITE);
        dtext(DLG_COL + 2, 18, "UP/DOWN field   ENTER keep   BREAK undo", T_BAR);
        d = 31;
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
    if (d & 4) { /* file: the picture chosen by hand, or "automatic" (LEFT/RIGHT go through the .bmp files nearby) */
        dtext(DLG_COL + 2, 12, "File", f == 2 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(94), 126, 11, f == 2 ? 0xff : 0x92, 0);
        dpad(DLG_COL + 12, 12, ec.pic[0] ? ec.label : pic_none ? "(no .bmp found)" : "(automatic)", ec.pic[0] ? T_WHITE : T_DIM, 31);
    }
    if (d & 8) { /* colour: the eight panels, the chosen one outlined */
        dtext(DLG_COL + 2, 14, "Colour", f == 3 ? T_HILITE : T_DIM);
        for (i = 0; i < 8; i++) {
            dbox(DLG_X + 45 + i * 20, 109, 18, 12, i == ec.colour ? (f == 3 ? 0xff : 0xfc) : C_BG);
            dbox(DLG_X + 47 + i * 20, 111, 14, 8, panel_col[i][0]);
        }
    }
    if (d & 16) { /* group: one of the groups, none, or a new name typed */
        dtext(DLG_COL + 2, 16, "Group", f == 4 ? T_HILITE : T_DIM);
        l2_box(DLG_X + 45, DLG_TOP(126), 126, 11, f == 4 ? 0xff : 0x92, 0);
        if (gtyping) {
            dpad(DLG_COL + 12, 16, gnew, T_WHITE, 31);
            if (f == 4)
                dbox(DLG_X + 48 + strlen(gnew) * 4, 127, 1, 9, 0xfc);
        } else
            dpad(DLG_COL + 12, 16, ec.group ? gnames + (ec.group - 1) * GNAME : "(none)", ec.group ? T_WHITE : T_DIM, 31);
    }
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
    strcpy(out, "group: ");
    strcat(out, grp_f ? gnames + (grp_f - 1) * GNAME : "all");
}

/* GRAPH: the next group that has games in it, then all of them */
void grp_next(void)
{
    uint8_t g = grp_f;
    do
        g++;
    while (g <= GROUPS && !gcount[g - 1]);
    grp_f = g > GROUPS ? 0 : g;
}

/* The dialog was kept: the game moves from one group's count to another's. */
void grp_account(uint8_t keep)
{
    if (!keep || edit_old.group == ec.group)
        return;
    if (edit_old.group && gcount[edit_old.group - 1])
        gcount[edit_old.group - 1]--;
    if (ec.group)
        gcount[ec.group - 1]++;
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

/* The window the thumbnail is cut from, outlined on the preview by inverting pixels: drawing it again erases it. */
static void xor_rect(uint8_t cr)
{
    uint8_t y = dlg_y + PV_Y + (uint8_t)((PV_H - pv_rh) * (cr - 1) / 16), x;
    for (x = 0; x < PV_W; x++) {
        l2_xor(PV_X + x, y, 1);
        l2_xor(PV_X + x, y + pv_rh - 1, 1);
    }
    l2_xor(PV_X, y + 1, pv_rh - 2);
    l2_xor(PV_X + PV_W - 1, y + 1, pv_rh - 2);
}

void dlg_rect(void)
{
    uint8_t cr = ec.crop ? ec.crop : 1;
    if (pv_rect)
        xor_rect(rect_cr);
    xor_rect(cr);
    rect_cr = cr;
    pv_rect = 1;
}

/* A key press (K_ bits) in the dialog: 0 nothing, 1 something changed, 2 keep, 3 undo. */
uint8_t dlg_key(uint16_t k)
{
    uint8_t cr = ec.crop ? ec.crop : 1, n = strlen(ec.name), f = edit_field, o = f;
    edit_cropped = pic_dir = 0;
    if (k & (K_EDIT | K_FIRE)) {
        grp_commit();
        return 2;
    }
    if (k & K_BREAK)
        return 3;
    if (k & K_UP)
        f = f ? f - 1 : 4;
    if (k & K_DOWN)
        f = f == 4 ? 0 : f + 1;
    if (f != o) /* the focus moves: the field it leaves and the one it reaches are drawn again */
        dlg_dirty |= (1 << o) | (1 << f);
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
        else if (f == 1 && cr < 17)
            ec.crop = cr + 1, edit_cropped = 1;
        else if (f == 2)
            pic_dir = 1;
        else if (f == 3)
            ec.colour = (ec.colour + 1) & 7, dlg_dirty |= 10;
        else if (f == 4)
            grp_step(1);
    }
    if (!(k & K_DELETE) && (k & K_LEFT)) {
        if (f == 0 && edit_pos)
            edit_pos--, dlg_dirty |= 1;
        else if (f == 1 && cr > 1)
            ec.crop = cr - 1, edit_cropped = 1;
        else if (f == 2)
            pic_dir = 255;
        else if (f == 3)
            ec.colour = (ec.colour - 1) & 7, dlg_dirty |= 10;
        else if (f == 4)
            grp_step(-1);
    }
    if (pic_dir)
        dlg_dirty |= 4;
    if (edit_cropped && pv_rect)
        dlg_rect();
    return pic_dir ? 4 : k != 0;
}

/* A typed character: 0 nothing, 1 the name changed, 2 keep (ENTER). */
uint8_t dlg_char(uint8_t c)
{
    uint8_t n = strlen(ec.name);
    if (c == 13) {
        grp_commit();
        return 2;
    }
    if (edit_field == 4) { /* typing in the group field makes a new group */
        if (!gtyping) {
            if (!grp_free())
                return 0;
            gtyping = 1;
            gnew[0] = 0;
            ec.group = 0;
        }
        n = strlen(gnew);
        if (n < GNAME - 1 && c >= ' ' && c < 127) {
            gnew[n] = c;
            gnew[n + 1] = 0;
        }
        dlg_dirty |= 16;
        return 1;
    }
    if (n >= LFN_SHOW || c < ' ' || c > 126)
        return 0;
    if (edit_field)
        dlg_dirty |= 1 | (1 << edit_field);
    edit_field = 0;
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

/* ---- the importer's parts that read and scale a picture (main.c has the rest) ---- */
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static uint16_t u16le(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t u32le(const uint8_t *p) { return u16le(p) | ((uint32_t)u16le(p + 2) << 16); }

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
uint8_t imp_open_nex(uint32_t *off)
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
uint8_t imp_open_bmp(uint32_t *offp)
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

/* A band of source rows is complete: turn it into one output row and write it to the atlas. */
static void imp_band_done(void)
{
    uint8_t tx, v, brow = imp_band;
    uint16_t n, r, g, b, bay;
    for (tx = 0; tx < imp_ow; tx++) {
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
    if (imp_pv) /* the dialog's preview: straight to the screen, one row */
        l2_blit_rows(PV_X, dlg_y + PV_Y + brow, imp_ow, 1, imp_out);
    else {
        esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)imp_rec * ART_BYTES + (uint32_t)brow * imp_ow, ESX_SEEK_SET);
        esx_f_write(art_fh, imp_out, imp_ow);
    }
    memset(IMP_ACC, 0, imp_ow * 6);
    imp_rows = 0;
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

/* A few source rows. Returns after reading at most IMP_ROWS_PER_STEP rows; 1 when the picture is complete (the caller finishes it:
 * that touches the window). */
uint8_t imp_step(void)
{
    uint8_t k, tx, bytespp = imp_bpp >> 3;
    uint16_t y, ty, sx, carry, len, got, px, i;
    uint32_t remaining, pixbytes;
    const uint8_t *p;
    uint8_t cr, cg, cb;
    for (k = 0; k < IMP_ROWS_PER_STEP && imp_r < imp_re; k++, imp_r++) {
        y = imp_topdown ? imp_r : imp_h - 1 - imp_r;
        ty = ((y - imp_y0) * imp_oh) / imp_ch;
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
                return 0;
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
                carry += imp_ow;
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
        return 1;
    }
    return 0;
}

