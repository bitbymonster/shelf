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
 * (tkey; tools/mkpack.py makes the same). A picture found goes straight into the atlas (shelf.d/shelf.art) by art_put in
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
#define PG_LIST 79
#define PG_BUF 55
#define PG_ART_S 51 /* the atlas's stamps (far.h) */
#define ROM 0xff
#define LIST ((struct want *)0x0020)
#define MAXW 1020
#define CHUNK 480 /* index entries a request asks for: 3840 bytes, and the buffer ($2000-$33FF) holds 5120 less ZXNET_HEADROOM */
#define NONE 0xffffu

struct want {
    uint32_t key; /* tkey of the title */
    uint16_t ent; /* the entry */
    uint16_t pic; /* its picture's number in art.pak, NONE if the server has none */
};
struct ent_head { /* an entry's fields as far as the pass reads them (struct entry in main.c) */
    char title[LFN_SHOW + 1];
    uint16_t dir, last, count, art, rank;
    char file[9];
    uint16_t stime, sdate;
    uint32_t key;
    uint16_t h16, fdate, spare;
};

static uint16_t nw;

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

/* The games that want a picture: the ones whose import found none (imp_bad), and the ones that have only their own loading screen
 * (a zero stamp in the atlas, no .bmp, no picture chosen by hand: a published ident is rarely a picture of the game), or just `only`. */
static void collect(uint8_t base, uint16_t count, uint16_t only)
{
    static char title[LFN_SHOW + 1];
    uint16_t i, art, stamp;
    uint8_t keep;
    const struct ent_head *e;
    ZXN_WRITE_MMU0(PG_LIST);
    nw = 0;
    for (i = 0; i < count && nw < MAXW; i++) {
        if (only != NONE && i != only)
            continue;
        ZXN_WRITE_MMU1(base + (i >> 7));
        e = (const struct ent_head *)(0x2000 + ((i & 127) << 6));
        art = e->art;
        keep = only != NONE || (art == NONE ? (imp_bad[i >> 3] & (1 << (i & 7))) != 0 : !e->stime && !e->sdate && !(e->spare & SP_PIC));
        if (!keep)
            continue;
        strcpy(title, e->title);
        if (only == NONE && art != NONE) {
            ZXN_WRITE_MMU1(PG_ART_S);
            stamp = ((const uint16_t *)0x2000)[art * 2] | ((const uint16_t *)0x2000)[art * 2 + 1];
            if (stamp)
                continue;
        }
        LIST[nw].key = tkey(title);
        LIST[nw].ent = i;
        LIST[nw].pic = NONE;
        nw++;
    }
}

static void sort_list(void) /* by key: shell sort */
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

/* Read the index in chunks, in step with the sorted list; sets the pictures' numbers. 0 if it could not be read. */
static uint8_t look_up(void)
{
    uint32_t total = 0, count = 0, done = 0, k, off;
    uint16_t got, n, i, wi = 0;
    uint8_t *body;
    const uint8_t *q;
    while (wi < nw) {
        got = done ? get(NET_DIR "art.idx", 8 + done * 8, CHUNK * 8, &total, &body)
                   : get(NET_DIR "art.idx", 0, 8 + CHUNK * 8, &total, &body);
        q = body;
        if (!done) {
            if (got < 8 || memcmp(q, "SAI1", 4))
                return 0;
            memcpy(&count, q + 4, 4);
            q += 8;
            got -= 8;
        }
        if (!got)
            return 0;
        n = got / 8;
        for (i = 0; i < n && wi < nw; i++, q += 8) {
            memcpy(&k, q, 4);
            memcpy(&off, q + 4, 4);
            while (wi < nw && LIST[wi].key < k)
                wi++;
            for (; wi < nw && LIST[wi].key == k; wi++)
                LIST[wi].pic = (uint16_t)(off / PIC);
        }
        done += n;
        if (done >= count)
            break;
    }
    return 1;
}

/* The pass: all the games with no picture (only == NONE16), or one. Returns how many pictures were saved. */
uint16_t ov_net(uint8_t base, uint16_t count, uint16_t only, const char *home)
{
    static char title[LFN_SHOW + 1];
    uint16_t i, ent, found = 0, saved = 0, tries = 0;
    uint32_t total;
    uint8_t *body, r;
    const char *msg = 0;

    esx_f_chdir(home);
    collect(base, count, only);
    if (!nw) {
        ZXN_WRITE_MMU0(ROM);
        ZXN_WRITE_MMU1(ROM);
        say("Every game has a picture");
        wait_frames(100);
        return 0;
    }
    say("Starting WiFi...");
    ZXN_WRITE_MMU1(PG_BUF); /* (zxnet's text buffers are in this page) */
    r = zxnet_open(0);
    if (r != ZXNET_OK) {
        msg = r == ZXNET_NO_MODULE ? "No WiFi module answers" : "WiFi has no network (join one with .WIFI)";
    } else {
        sort_list();
        say("Asking the server...");
        if (!look_up())
            msg = "The server's list could not be read";
    }
    if (!msg) {
        for (i = 0; i < nw; i++)
            found += LIST[i].pic != NONE;
        for (i = 0; i < nw && !msg; i++) {
            if (LIST[i].pic == NONE)
                continue;
            tries++;
            ZXN_WRITE_MMU1(base + (LIST[i].ent >> 7));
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
            ZXN_WRITE_MMU0(ROM);
            ZXN_WRITE_MMU1(ROM);
            saved += art_put(ent);
            ZXN_WRITE_MMU0(PG_LIST);
            if (take_keys() & K_BREAK)
                msg = "Stopped";
        }
    }
    ZXN_WRITE_MMU1(PG_BUF);
    zxnet_close();
    ZXN_WRITE_MMU0(ROM);
    ZXN_WRITE_MMU1(ROM);
    {
        static char s[64];
        char *p = put_u(s, saved);
        p = put_s(p, " pictures saved, ");
        p = put_u(p, nw - found);
        p = put_s(p, " not on the server");
        if (msg) {
            p = put_s(p, ". ");
            p = put_s(p, msg);
        }
        *p = 0;
        say(s);
    }
    wait_frames(150);
    return saved;
}
