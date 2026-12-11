/* The importer's parts that read and scale a picture: a second overlay, in bank 40 (page PG_OVL2 in main.c), mapped
 * over the far window while they run. The same rule as ovl.c: nothing here may touch the window. */
#pragma codeseg BANK_40_H
#pragma constseg BANK_40_H
#include <arch/zxn.h>
#include <ctype.h>
#include <string.h>
#include "video.h"
#include <arch/zxn/esxdos.h>
#include "far.h"
#include "shelf.h"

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
    IMP_PAL[i] = x3(b0 >> 5);
    IMP_PAL[256 + i] = x3((b0 >> 2) & 7);
    IMP_PAL[512 + i] = x3(((b0 & 3) << 1) | (b1 & 1));
}

/* The Next's default palette: entry n is the colour RRRGGGBB = n. */
static void pal_default(void)
{
    uint16_t k = 0;
    do
        pal_nex(k, k, k & 3 ? 1 : 0);
    while (++k < 256);
}

/* 256 palette entries of two bytes each (RRRGGGBB, then blue's low bit) from `at` in the file. */
static uint8_t pal_file(uint32_t at)
{
    uint8_t *b = imp_buf, i;
    uint16_t k, m;
    esx_f_seek(imp_fh, at, ESX_SEEK_SET);
    for (k = 0; k < 256; k += 120) {
        m = 256 - k > 120 ? 120 : 256 - k;
        if (esx_f_read(imp_fh, b, m * 2) != m * 2)
            return 0;
        for (i = 0; i < m; i++)
            pal_nex(k + i, b[i * 2], b[i * 2 + 1]);
    }
    return 1;
}

/* The NEX's loading screen: sets up the picture's size and place, and the palette. */
uint8_t imp_open_nex(uint32_t *off)
{
    uint8_t *b = imp_buf, f, i, v, pal;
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
            IMP_PAL[i] = i & 2 ? v : 0;
            IMP_PAL[256 + i] = i & 4 ? v : 0;
            IMP_PAL[512 + i] = i & 1 ? v : 0;
        }
    } else if (pal) {
        if (!pal_file(512))
            return 0;
    } else /* no palette in the file: the default one */
        pal_default();
    return 1;
}

/* A .sl2, the Layer 2 screenshot of the NMI menu: 8 bits a pixel, 256x192 a row at a time or 320x256 a column at a time. By its size:
 * 49152 or 81920 bytes is just the pixels (the default palette); a +3DOS header (128 bytes, "PLUS3DOS") may come first and 512 bytes
 * of palette (as in a NEX) last. */
uint8_t imp_open_sl2(uint32_t *offp)
{
    struct esx_stat st;
    uint32_t off = 0, px;
    imp_ula = 0;
    if (esx_f_fstat(imp_fh, &st) || esx_f_read(imp_fh, imp_buf, 8) != 8)
        return 0;
    if (!memcmp(imp_buf, "PLUS3DOS", 8))
        off = 128;
    imp_bpp = 8;
    imp_topdown = 1;
    if (st.size >= off + 81920UL) { /* 320x256 (the NMI menu saves the mode that was on screen): a column at a time */
        imp_w = 320;
        imp_h = 256;
        imp_cols = 1;
        px = 81920UL;
    } else if (st.size >= off + 49152UL) {
        imp_w = 256;
        imp_h = 192;
        imp_stride = 256;
        px = 49152UL;
    } else
        return 0;
    if (st.size >= off + px + 512 ? !pal_file(off + px) : (pal_default(), 0))
        return 0;
    *offp = off;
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
                IMP_PAL[i + k] = b[k * 4 + 2];
                IMP_PAL[256 + i + k] = b[k * 4 + 1];
                IMP_PAL[512 + i + k] = b[k * 4];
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
        r = (IMP_ACC[(tx) * 3 + 2] / n) * 4 + 2; /* back to 8 bits (the accumulators are in the order of a BMP's bytes: blue, green, red) */
        g = (IMP_ACC[(tx) * 3 + 1] / n) * 4 + 2;
        b = (IMP_ACC[(tx) * 3 + 0] / n) * 4 + 2;
        bay = bayer[brow & 3][tx & 3] * 2 + 1;
        r = (r * 224 + bay * 255) / 8160;
        g = (g * 224 + bay * 255) / 8160;
        b = (b * 96 + bay * 255) / 8160;
        v = ((r > 7 ? 7 : r) << 5) | ((g > 7 ? 7 : g) << 2) | (b > 3 ? 3 : b);
        imp_out[tx] = v;
    }
    if (imp_pv) /* the dialog's preview: straight to the screen, one row */
        l2_blit_rows(PV_X, DLGY + PV_Y + brow, imp_ow, 1, imp_out);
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

/* A picture stored in columns (a 320x256 .sl2): a group of output columns per call (as many as fit the accumulators: 2 of 36 rows, 1 of 48).
 * Each output column takes the source columns imp_cx[tx] says, which follow each other in the file; all rows of the window are
 * added up at once. Returns 1 when the picture is complete. */
static uint8_t imp_step_cols(void)
{
    uint8_t g = 72 / imp_oh, gi, ty, tx, nc, row[2], v;
    uint16_t c, y, ye = imp_y0 + imp_ch, carry, n, r, gr, b, bay, a;
    uint16_t *acc;
    memset(IMP_ACC, 0, g * imp_oh * 6);
    for (gi = 0; gi < g && imp_r + gi < imp_ow; gi++) {
        tx = imp_r + gi;
        for (c = 0; c < imp_cx[tx]; c++) {
            if (esx_f_read(imp_fh, imp_buf, 256) != 256) {
                imp_fail();
                return 0;
            }
            carry = 0;
            ty = 0;
            for (y = imp_y0; y < ye; y++) {
                v = imp_buf[(uint8_t)y];
                acc = IMP_ACC + (gi * imp_oh + ty) * 3;
                acc[2] += IMP_PAL[v] >> 2;
                acc[1] += IMP_PAL[256 + v] >> 2;
                acc[0] += IMP_PAL[512 + v] >> 2;
                carry += imp_oh;
                if (carry >= imp_ch) {
                    carry -= imp_ch;
                    ty++;
                }
            }
        }
    }
    nc = imp_r + g > imp_ow ? imp_ow - imp_r : g;
    for (ty = 0; ty < imp_oh; ty++) { /* a row of the group at a time: on the screen, or in the atlas */
        for (gi = 0; gi < nc; gi++) {
            tx = imp_r + gi;
            a = ((ty + 1) * imp_ch + imp_oh - 1) / imp_oh - (ty * imp_ch + imp_oh - 1) / imp_oh; /* source rows in this output row */
            n = (uint16_t)imp_cx[tx] * a;
            if (!n)
                n = 1;
            acc = IMP_ACC + (gi * imp_oh + ty) * 3;
            r = (acc[2] / n) * 4 + 2;
            gr = (acc[1] / n) * 4 + 2;
            b = (acc[0] / n) * 4 + 2;
            bay = bayer[ty & 3][tx & 3] * 2 + 1;
            r = (r * 224 + bay * 255) / 8160;
            gr = (gr * 224 + bay * 255) / 8160;
            b = (b * 96 + bay * 255) / 8160;
            v = ((r > 7 ? 7 : r) << 5) | ((gr > 7 ? 7 : gr) << 2) | (b > 3 ? 3 : b);
            row[gi] = v;
        }
        if (imp_pv)
            l2_blit_cols(PV_X + imp_r, DLGY + PV_Y + ty, nc, 1, row);
        else {
            esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)imp_rec * ART_BYTES + (uint32_t)ty * imp_ow + imp_r, ESX_SEEK_SET);
            esx_f_write(art_fh, row, nc);
        }
    }
    imp_r += g;
    return imp_r >= imp_re;
}

/* A few source rows. Returns after reading at most IMP_ROWS_PER_STEP rows; 1 when the picture is complete (the caller finishes it:
 * that touches the window). Only rows that are used are read: a band of the output (a row of it) gets about four source rows when the
 * picture is much bigger, and the others are skipped with a seek; and only the window's columns of a row are read. The adding up
 * of the pixels is ovl2.asm. */
uint8_t imp_step(void)
{
    uint8_t k = 0, bytespp = imp_bpp >> 3;
    uint16_t y, ty, sx, len, got, px, a, b, x1 = imp_x0 + imp_cw;
    uint32_t remaining, pixbytes;
    uint8_t *buf = bytespp > 1 ? IMP_PAL : imp_buf; /* 24 and 32 bits: no palette, so its 768 bytes take bigger reads */
    uint16_t chunk = bytespp > 1 ? 756 : IMP_CHUNK; /* (a multiple of 3 and 4 bytes, and under 256 pixels) */
    if (imp_cols)
        return imp_step_cols();
    while (k < IMP_ROWS_PER_STEP && imp_r < imp_re) {
        imp_r++;
        if (imp_rk) { /* a row nobody needs: skipped by the next seek */
            imp_rk--;
            imp_pendb += imp_stride;
            continue;
        }
        imp_rk = imp_rskip - 1;
        k++;
        y = imp_topdown ? imp_r - 1 : imp_h - imp_r;
        ty = (((y - imp_y0) >> imp_sh) * imp_oh) / (imp_ch >> imp_sh);
        if (ty >= imp_oh)
            ty = imp_oh - 1;
        if (ty != imp_band) {
            if (imp_band != 0xff)
                imp_band_done();
            imp_band = (uint8_t)ty;
        }
        imp_rows++;
        remaining = imp_stride;
        pixbytes = (uint32_t)imp_w * bytespp;
        sx = 0;
        if (!imp_ula) { /* rows skipped, the end of the last row, and the columns left of the window: one seek */
            if (imp_x0) {
                remaining -= (uint32_t)imp_x0 * bytespp;
                pixbytes -= (uint32_t)imp_x0 * bytespp;
                sx = imp_x0;
            }
            if (imp_pendb || imp_x0)
                esx_f_seek(imp_fh, imp_pendb + (uint32_t)imp_x0 * bytespp, ESX_SEEK_FWD);
            imp_pendb = 0;
        }
        imp_a_ap = (uint16_t)IMP_ACC - 6; /* (the first pixel moves it on to the first output column) */
        imp_a_cx = (uint16_t)imp_cx;
        imp_a_gl = 0;
        imp_a_bpp = bytespp;
        while (remaining && sx < x1) {
            len = imp_ula ? 256 : remaining > chunk ? chunk : (uint16_t)remaining;
            got = imp_ula ? (ula_row((uint8_t)y) ? 256 : 0) : esx_f_read(imp_fh, buf, len);
            if (got != len) {
                imp_fail();
                return 0;
            }
            remaining -= len;
            px = pixbytes ? (pixbytes > len ? len : (uint16_t)pixbytes) / bytespp : 0;
            pixbytes -= (uint32_t)px * bytespp;
            a = sx > imp_x0 ? sx : imp_x0; /* the part of this chunk that is in the window */
            b = sx + px < x1 ? sx + px : x1;
            if (b > a) {
                imp_a_src = (uint16_t)buf + (a - sx) * bytespp;
                imp_a_n = (uint8_t)(b - a);
                imp_acc();
            }
            sx += px;
        }
        if (!imp_ula)
            imp_pendb = remaining; /* the rest of the row: skipped over with the next seek */
    }
    if (imp_r >= imp_re) {
        if (imp_band != 0xff)
            imp_band_done();
        return 1;
    }
    return 0;
}

/* ---- the dialog's list of pictures (main.c's pic_pick) ----
 * The .bmp and .sl2 files nearby, as records in page PG_PICS (path, shown name), made when the file row is first used. The page
 * is mapped at MMU1 to write them, and the ROM put back before each esxDOS call (as ovl3.c does); the far window is not touched. */
#define PIC_REC 80
#define PIC_MAX 100
#define ROM 0xff
#define RECS ((uint8_t *)0x2000)

static void pic_scan(const char *dp)
{
    char *pp = pbuf;
    uint8_t h, n;
    const char *lfn, *sfn;
    uint8_t *r;
    ZXN_WRITE_MMU1(ROM);
    h = esx_f_opendir_ex(dp, OPENDIR_LFN_AND_SHORT);
    if (h == 0xff)
        return;
    while (pic_n < PIC_MAX && esx_f_readdir(h, ebuf) > 0) {
        lfn = (const char *)ebuf + 1;
        if ((ebuf[0] & ESX_DIR_A_DIR) || lfn[0] == '.' || (!ends_with(lfn, "bmp") && !ends_with(lfn, "sl2")))
            continue;
        sfn = lfn + strlen(lfn) + 1;
        pp[0] = 0;
        if (strcmp(dp, ".")) {
            strcpy(pp, dp);
            strcat(pp, "/");
        }
        strcat(pp, sfn);
        if (strlen(pp) > 45)
            continue;
        n = strlen(lfn) - 4;
        r = RECS + pic_n * PIC_REC;
        ZXN_WRITE_MMU1(PG_PICS);
        memset(r, 0, PIC_REC);
        strcpy((char *)r, pp);
        memcpy(r + 46, lfn, n > 27 ? 27 : n);
        ZXN_WRITE_MMU1(ROM);
        pic_n++;
    }
    esx_f_closedir(h);
}

static void pic_gather(void)
{
    char *dp = (char *)bounce;
    uint8_t k;
    pic_ready = 1;
    pic_n = 0;
    for (k = 0; pic_path(k, dp); k++)
        pic_scan(dp);
    pic_sel = 0;
    pic_none = !pic_n;
    ZXN_WRITE_MMU1(PG_PICS);
    for (k = 0; k < pic_n; k++)
        if (!strcmp((char *)RECS + k * PIC_REC, ec.pic))
            pic_sel = k + 1;
    ZXN_WRITE_MMU1(ROM);
}

void ov_pic_pick(void)
{
    if (!PIC_FILE(ec.pic[0])) {
        ec.label[0] = 0;
        return;
    }
    if (!pic_ready)
        pic_gather();
    ec.pic[0] = 2;
    ec.pic[1] = ec.label[0] = 0;
    if (!pic_n)
        return;
    if (!pic_sel)
        pic_sel = pic_dir == 255 ? pic_n : 1;
    else
        pic_sel = (pic_sel - 1 + (pic_dir == 1 ? 1 : pic_dir == 2 ? 0 : pic_n - 1)) % pic_n + 1;
    ZXN_WRITE_MMU1(PG_PICS);
    memcpy(ec.pic, RECS + (pic_sel - 1) * PIC_REC, 46);
    memcpy(ec.label, RECS + (pic_sel - 1) * PIC_REC + 46, 28);
    ZXN_WRITE_MMU1(ROM);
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
    uint16_t i, art, stamp, nw = 0;
    uint8_t keep;
    const struct ent_head *e;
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
    }
    sort_list(nw);
    ZXN_WRITE_MMU0(ROM);
    ZXN_WRITE_MMU1(ROM);
    return nw;
}

/* ---- the sprites, set up once (video_init) ---- */
#define LOGO ((const uint8_t *)0x2000)
void ov_sprites_init(void)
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
    ZXN_WRITE_REG(0x43, 0x20); /* sprites, first palette */
    ZXN_WRITE_REG(0x40, 1);
    ZXN_WRITE_REG(0x41, 0x00);         /* 1: the bar colour: black */
    ZXN_WRITE_REG(0x41, 0xfc);         /* 2: the frame colour, which video_frame_colour() pulses */
    ZXN_WRITE_REG(0x41, 0x00);         /* 3: black */
    ZXN_WRITE_MMU1(80); /* the logo: patterns and colours come from the tile bank (page 80) */
    ZXN_WRITE_REG(0x40, 255);
    ZXN_WRITE_REG(0x41, 0xe0); /* the light: red */
    ZXN_WRITE_REG(0x40, 4);
    for (i = 0; i < LOGO[LOGO_OFF]; i++)
        ZXN_WRITE_REG(0x41, LOGO[LOGO_OFF + 1 + i]);
    for (i = 0; i < 3; i++) {
        pattern_upload(PAT_LOGO + i, LOGO + LOGO_OFF + 32 + i * 256);
        sprite(SPR_LOGO + i, i * 16, SCR_TOP, 0, PAT_LOGO + i, 0);
        sprite(SPR_BARS + i, i * 128, SCR_TOP, 0, PAT_SOLID, 0x18);                  /* header: 3 x 128 px (8x wide), 16 high... */
        sprite(SPR_BARS + 3 + i, i * 128, SCR_TOP + HEADER_H - 16, 0, PAT_SOLID, 0x18); /* ...and again to reach 24 */
        sprite(SPR_BARS + 6 + i, i * 128, SCR_TOP + FOOTER_Y, 0, PAT_SOLID, 0x18);   /* footer */
        sprite(SPR_MARGINS + i, i * 128, 0, 0, PAT_BLACK, 0x18);                     /* above the header */
        sprite(SPR_MARGINS + 3 + i, i * 128, SCR_TOP + SCR_H, 0, PAT_BLACK, 0x18);   /* below the footer */
    }
    ZXN_WRITE_MMU1(0xff);
}

/* ---- the thumbnail cache (tables: shelf.h; the bookkeeping is in ovl2.asm) ----
 * A picture shown once is kept in a borrowed page, turned into Layer 2's column order, so showing it again needs no card read
 * and is 72 straight copies. A 1 MB Next lends no pages, and every picture is read from the card as before. */
uint8_t *ov_look(uint16_t a) __z88dk_fastcall;  /* ovl2.asm: picture a's copy, its page at MMU1; 0 if it has none (MMU1: ROM) */
uint8_t *ov_claim(uint16_t a) __z88dk_fastcall; /* ovl2.asm: the next slot, now a's; 0 if there is no cache */
void ov_tr(uint8_t *d) __z88dk_fastcall;        /* ovl2.asm: ART_THUMB to d, by column */
void ov_cols(uint8_t *src, uint16_t x, uint16_t y) __z88dk_callee; /* ovl2.asm: that onto Layer 2 */

uint8_t ov_thumb(uint16_t a, uint16_t x, uint8_t y)
{
    uint8_t *d;
    if (!(d = ov_look(a))) {
        esx_f_seek(art_fh, ART_DATA_OFF + (uint32_t)a * ART_BYTES, ESX_SEEK_SET);
        if (esx_f_read(art_fh, ART_THUMB, ART_BYTES) != ART_BYTES)
            return 0;
        if (!(d = ov_claim(a))) {
            l2_blit_rows(x, y, ART_W, ART_H, ART_THUMB);
            return 1;
        }
        ov_tr(d);
        if (y == 0xff)
            goto done;
    } else if (y == 0xff)
        goto none;
    ov_cols(d, x, y);
done:
    ZXN_WRITE_MMU1(ROM);
    return 1;
none:
    ZXN_WRITE_MMU1(ROM);
    return 0;
}
