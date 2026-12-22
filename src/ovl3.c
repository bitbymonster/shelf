/* The network overlay: zxnet (lib/zxnet) and the "get art" pass, in bank 41's lower half (page PG_NET in main.c), assembled for
 * $E000 (Makefile: CRT_ORG_BANK_41_L) and mapped over the far window while it runs. Same rule as ovl.c: nothing here may
 * touch the far window. The pass needs more pages at once than that allows, so it maps them itself, over the ROM:
 *     $0000-$1FFF (MMU0)  the list of games it wants a picture for (page 79), 8 bytes each, from $0020
 *     $2000-$3FFF (MMU1)  the receive buffer (page 55: 5K from $2000, then zxnet's text buffers from $3400), or an entry page
 *                         while a title is read
 * and puts the ROM back (0xFF) before every esxDOS call, which needs it. The frame interrupt carries on meanwhile (its vector
 * table, code and stack are above $4000). The Makefile moves this file's bss and data into the page (sdcc has no pragma for
 * them); the page is RAM the NEX loader filled with zeros round the code, so variables start as zero.
 *
 * The server (docs/art-fetch.md): art.idx, "SAI1", u32 count, count x (u32 key, u32 offset) sorted by key; art.pak, 72x36 8-bit
 * pictures (2592 bytes, rows bottom up, the Next palette: a BMP's pixel data) at those offsets. The key is a hash of the title
 * (tkey; tools/mkpack.py makes the same). A copy of art.idx is kept in shelf.d/shelf.net while the server's file is unchanged. A picture found goes straight into the atlas (shelf.d/shelf.art) by art_put in
 * main.c, turned top down: no .bmp is kept. */
#pragma codeseg BANK_41_L
#pragma constseg BANK_41_L
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <intrinsic.h>
#include <string.h>
#include <z80.h>
#include "video.h"
#include "shelf.h"

#define ZXNET_FRAMES 0 /* (only used for statistics) */
#define ZXNET_NO_DOWNLOAD
#define ZXNET_BUFS 0x3400 /* in the receive buffer's page, above the buffer: hdr, line, req, why */
#include "../lib/zxnet/zxnet.c"

#include "net.h" /* NET_HOST, NET_PORT, NET_DIR (the Makefile writes it) */
#define PIC 2592u
#define PG_BUF 55
#define ROM 0xff
#define CHUNK 480 /* index entries a request asks for: 3840 bytes, and the buffer ($2000-$33FF) holds 5120 less ZXNET_HEADROOM */
#define NONE 0xffffu

static uint16_t nw;
static uint8_t opened; /* zxnet_open has been called this pass */
static uint8_t synced; /* the copy of the index has been checked against the server this session */

static void say(const char *s) /* the footer */
{
    tm_target(1);
    tm_clear_rect(0, 3, 80, 1);
    tm_text(0, 3, s, T_HILITE, 80);
    tm_target(0);
}

static void wait_frames(uint8_t n)
{
    while (n--)
        video_wait_frame();
}

/* `n` words, e.g. "Getting art 3/40: Title": a text then numbers */
static void progress(const char *what, uint16_t a, uint16_t b, const char *title)
{
    static char s[80];
    char *p = put_s(s, what);
    p = put_s(put_u(p, a), "/");
    p = put_s(put_u(p, b), ": ");
    p = put_s(p, title);
    p = put_s(p, "   BREAK stops");
    *p = 0;
    say(s);
}

/* one ranged GET into the buffer, tried up to three times */
static uint16_t get(const char *file, uint32_t from, uint16_t len, uint32_t *total, uint8_t **body)
{
    uint8_t k;
    uint16_t got;
    for (k = 0; k < 3; k++) {
        ZXN_WRITE_MMU1(PG_BUF);
        got = zxnet_fetch(NET_HOST, NET_PORT, file, from, len, (uint8_t *)0x2000, 5120, total, body);
        if (got)
            return got;
        zxnet_recover();
    }
    return 0;
}

#define NET_FILE "shelf.d/shelf.net" /* a copy of art.idx: a header (struct nhead), then the index's entries */
#define NPIECE 128 /* the bytes of it read or written at a time (nbuf is above $4000: the ROM is paged in for esxDOS) */
struct nhead {
    char magic[4]; /* "SNT1" */
    uint16_t count; /* entries in the index */
    uint32_t check; /* of the server's file when the copy was made */
};
static uint8_t nbuf[NPIECE];
static struct nhead nh, want;

static void rom(void) /* esxDOS needs the ROM at $0000-$3FFF */
{
    ZXN_WRITE_MMU0(ROM);
    ZXN_WRITE_MMU1(ROM);
}

/* The copy of the server's index in shelf.d is kept until the server's file changes: asking for its first 8 bytes tells its size
 * and ETag/Last-Modified (a check number is made of them); if that matches the copy's, the copy is used, otherwise the whole index
 * is read into a new copy. The header is written last, so that a copy cut short is never believed. Returns the number of
 * entries, 0 if there is no usable index. The ROM is left paged in. */
static uint16_t sync_index(void)
{
    uint32_t total = 0, pos = 8;
    uint16_t got, i, n, m, left;
    uint8_t *body, h, ok = 0;
    if (synced && edit_on) /* one game, from the dialog: only CAPS LOCK in the list asks again */
        return want.count;
    synced = 0;
    if (get(NET_DIR "art.idx", 0, 8, &total, &body) != 8 || memcmp(body, "SAI1", 4))
        return 0;
    memcpy(want.magic, "SNT1", 4);
    memcpy(&want.count, body + 4, 2);
    want.check = zxnet_validator() ^ total;
    rom();
    h = esx_f_open(NET_FILE, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (h != 0xff) {
        ok = esx_f_read(h, &nh, sizeof nh) == sizeof nh && !memcmp(&nh, &want, sizeof nh);
        esx_f_close(h);
    }
    if (ok) {
        synced = 1;
        return want.count;
    }
    say("Reading the server's list...");
    h = esx_f_open(NET_FILE, ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    if (h == 0xff)
        return 0;
    memset(&nh, 0, sizeof nh);
    ok = esx_f_write(h, &nh, sizeof nh) == sizeof nh;
    for (left = want.count; ok && left; left -= n, pos += (uint16_t)(n * 8)) {
        n = left > CHUNK ? CHUNK : left;
        got = get(NET_DIR "art.idx", pos, n * 8, &total, &body);
        ok = got == n * 8;
        for (i = 0; i < got && ok; i += m) {
            m = got - i > NPIECE ? NPIECE : got - i;
            memcpy(nbuf, body + i, m);
            rom();
            ok = esx_f_write(h, nbuf, m) == m;
            ZXN_WRITE_MMU1(PG_BUF);
        }
    }
    rom();
    if (ok) {
        esx_f_seek(h, 0, ESX_SEEK_SET);
        ok = esx_f_write(h, &want, sizeof want) == sizeof want;
    }
    esx_f_close(h);
    if (!ok) {
        esx_f_unlink(NET_FILE);
        return 0;
    }
    synced = 1;
    return want.count;
}

/* Read the index (the copy) in pieces, in step with the sorted list; sets the pictures' numbers. 0 if it could not be read. */
static uint8_t look_up(void)
{
    uint32_t k, off;
    uint16_t got, wi = 0, left = sync_index();
    uint8_t h;
    const uint8_t *q;
    if (!left)
        return 0;
    rom();
    h = esx_f_open(NET_FILE, ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (h == 0xff)
        return 0;
    esx_f_seek(h, sizeof nh, ESX_SEEK_SET);
    while (wi < nw && left) {
        rom();
        got = esx_f_read(h, nbuf, NPIECE);
        if (!got)
            break;
        ZXN_WRITE_MMU0(PG_LIST);
        for (q = nbuf; got >= 8 && wi < nw; got -= 8, q += 8, left--) {
            memcpy(&k, q, 4);
            memcpy(&off, q + 4, 4);
            while (wi < nw && LIST[wi].key < k)
                wi++;
            for (; wi < nw && LIST[wi].key == k; wi++)
                LIST[wi].pic = (uint16_t)(off / PIC);
        }
    }
    rom();
    esx_f_close(h);
    ZXN_WRITE_MMU0(PG_LIST);
    return 1;
}

/* start WiFi: what went wrong, or 0 */
static const char *wifi(void)
{
    uint8_t r;
    say("Starting WiFi...");
    ZXN_WRITE_MMU1(PG_BUF); /* (zxnet's text buffers are in this page) */
    r = zxnet_open(0);
    opened = 1;
    if (r != ZXNET_OK)
        return r == ZXNET_NO_MODULE ? "No WiFi module answers" : "WiFi has no network (join one with .WIFI)";
    say("Asking the server...");
    return 0;
}

/* The pass, for the `listed` games ov_collect (ovl2.c) put in the list at MMU0. Returns how many pictures were saved. */
uint16_t ov_net(uint8_t base, uint16_t listed, const char *home)
{
    static char title[LFN_SHOW + 1];
    uint16_t i, j, ent, found = 0, saved = 0, tries = 0, games;
    uint32_t total;
    uint8_t *body, r, cached, quiet;
    const char *msg = 0;

    opened = 0;

    esx_f_chdir(home);
    nw = listed;
    ZXN_WRITE_MMU0(PG_LIST);
    quiet = *(uint8_t *)2; /* (ov_collect's) */
    if (!nw) {
        ZXN_WRITE_MMU0(ROM);
        ZXN_WRITE_MMU1(ROM);
        if (!quiet) {
            say("Every game has a picture");
            wait_frames(100);
        }
        return 0;
    }
    games = *(uint16_t *)0; /* (the games, not their stems too: ov_collect) */
    cached = synced && edit_on; /* look in the copy first: WiFi only if the picture is there */
    if (!cached)
        msg = wifi();
    if (!msg && !look_up())
        msg = "The server's list could not be read";
    if (cached && !msg && (LIST[0].pic != NONE || LIST[nw - 1].pic != NONE)) { /* (the list is at MMU0 after look_up; the game and its stem are all there is) */
        msg = wifi();
        ZXN_WRITE_MMU0(PG_LIST);
    }
    if (!msg) {
        for (i = 0; i < nw; i++) {
            if (LIST[i].pic != NONE && (LIST[i].ent & 0x8000u)) /* a stem is used only when the game's own title is not on the server */
                for (j = 0; j < nw; j++)
                    if (LIST[j].ent == (LIST[i].ent & 0x7fffu) && LIST[j].pic != NONE) {
                        LIST[i].pic = NONE;
                        break;
                    }
            found += LIST[i].pic != NONE;
        }
        for (i = 0; i < nw && !msg; i++) {
            if (LIST[i].pic == NONE)
                continue;
            tries++;
            ZXN_WRITE_MMU1(base + ((LIST[i].ent & 0x7fffu) >> 7));
            strcpy(title, ((const struct ent_head *)(0x2000 + ((LIST[i].ent & 127) << 6)))->title);
            progress("Getting art ", tries, found, title);
            total = 0; /* (zxnet checks a nonzero one against what the server says) */
            if (!get(NET_DIR "art.pak", (uint32_t)LIST[i].pic * PIC, PIC, &total, &body) || total < (uint32_t)(LIST[i].pic + 1) * PIC) {
                msg = zxnet_why();
                break;
            }
            for (r = 0; r < 36; r++) /* the pack's rows are bottom up; the atlas's are top down */
                memcpy(ART_THUMB + r * 72, body + (35 - r) * 72, 72);
            ent = LIST[i].ent; /* (the list is at MMU0: read it before the ROM goes back) */
            r = (ent & 0x8000u) != 0;
            ent &= 0x7fffu;
            ZXN_WRITE_MMU0(ROM);
            ZXN_WRITE_MMU1(ROM);
            saved += art_put(ent, r);
            ZXN_WRITE_MMU0(PG_LIST);
            if (take_keys() & K_BREAK)
                msg = "Stopped";
        }
    }
    if (opened) {
        ZXN_WRITE_MMU1(PG_BUF);
        zxnet_close();
    }
    ZXN_WRITE_MMU0(ROM);
    ZXN_WRITE_MMU1(ROM);
    {
        static char s[64];
        char *p = put_u(s, saved);
        p = put_s(p, " pictures saved, ");
        p = put_u(p, games - found);
        p = put_s(p, " not on the server");
        if (msg) {
            p = put_s(p, ". ");
            p = put_s(p, msg);
        }
        *p = 0;
        if (!quiet || !msg) {
            say(s);
            wait_frames(150);
        }
    }
    return saved;
}
