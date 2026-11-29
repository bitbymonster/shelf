/* zxnet: HTTP downloads on the ZX Spectrum Next through its ESP-01 WiFi module (UART 0).
 *
 * Copyright (c) 2026 the Candy Crisis port's authors.  MIT licence (lib/zxnet/LICENSE).  Written for
 * z88dk (sdcc, `+zxn`), with no dependencies on the game that first used it: copy this folder
 * (zxnet.h, zxnet.c) into a project and compile zxnet.c with it.
 *
 * What it does, and why it is built the way it is (learned on real hardware):
 *
 *  - Plain HTTP only (the module's old AT firmware cannot do what a current server's TLS wants).
 *    The server must answer a `Range` request with 206 and a Content-Range.
 *  - The file comes a chunk at a time: one ranged GET each, the whole answer taken into the
 *    caller's RAM buffer until the module says CLOSED, and only then written to the SD card.  The
 *    UART has a 512-byte receive FIFO and no flow control: anything slow while the module is
 *    sending (a write to the card, a parse, a frame interrupt) loses bytes.  (.HTTP, the
 *    distribution's dot command, writes as it receives, and silently corrupts the file.)
 *  - The receive loop is assembly with interrupts off, and nothing is parsed until it ends.
 *  - The module and the Next's UART are switched to 1152000 baud (AT+UART_CUR and the prescaler),
 *    else 576000, and put back to 115200 by zxnet_close().  At 115200 a download is 4 times slower.
 *  - A failed chunk is retried; after four failures the link drops back to 115200.  A download
 *    can resume at any byte (the same ranged requests).
 *
 * What it needs: the CPU at 28MHz (set NR 0x07 to 3 first; the receive loop's timing assumes it);
 * the ROM's FRAMES counter (at 23672, kept by its interrupt) only for the statistics: define
 * ZXNET_FRAMES to use another clock.  The module must already have joined a WiFi network
 * (NextZXOS's .WIFI program, or its menu).  No libc formatting is used (sprintf and the like would
 * be linked into main memory, which a banked program may not have room for); the file is the
 * caller's, written through a callback.
 *
 * Typical use:
 *
 *     static uint8_t buf[16384 + ZXNET_HEADROOM];
 *     static uint8_t write_chunk(const uint8_t *data, uint16_t n) { return esx_f_write(h, data, n) == n; }
 *     if (zxnet_open(0) == ZXNET_NO_MODULE) ...
 *     zxnet_job job = { "bitby.monster", 80, "/candy.dat", buf, sizeof(buf), write_chunk, 0, 0, progress, 0 };
 *     if (zxnet_download(&job) != ZXNET_OK) ... zxnet_why() ...
 *     zxnet_close();
 */
#ifndef ZXNET_H
#define ZXNET_H

#include <stdint.h>

/* the room before a chunk in the buffer: the module's "+IPD,n:" markers, the HTTP header, and
 * the "CLOSED" that ends it (the header of a 206 is ~260 bytes; the markers 8 bytes each, a
 * packet being up to 1460 bytes: ~12 for 16K) */
#define ZXNET_HEADROOM 1024u

/* results */
#define ZXNET_OK 0
#define ZXNET_NO_MODULE 1  /* the module does not answer AT */
#define ZXNET_NO_ADDRESS 2 /* zxnet_open: it answers, but has joined no network (usable for a LAN-less test) */
#define ZXNET_FAILED 3     /* a download that did not complete: zxnet_why() says why */
#define ZXNET_ABORTED 4    /* the progress function returned nonzero */

/* Start: the module's UART is selected, the module is set up (no echo, one connection), and the
 * link's baud raised: to `baud` if that is not 0 (if the module will not take it, it stays at
 * 115200), else to the fastest of 1152000 and 576000 that the module answers at.  Returns
 * ZXNET_OK, ZXNET_NO_MODULE (nothing answers AT) or ZXNET_NO_ADDRESS (it answers, but has joined
 * no network; the link is set up all the same). */
uint8_t zxnet_open(uint32_t baud);

/* Put the module and the Next's UART back at 115200, as NextZXOS expects.  Always call it before
 * leaving (also after a failure). */
void zxnet_close(void);

/* The baud in use now (115200 if it was not raised). */
uint32_t zxnet_baud(void);

/* One ranged GET: the bytes from..from+len-1 of http://host:port/path.  buf has room for len +
 * ZXNET_HEADROOM bytes (bufsize says so).  Returns how many bytes came, 0 on a failure
 * (zxnet_why() says), with *body at them inside buf and *total (if not NULL) the whole file's size.
 * len must be at most 65535 - ZXNET_HEADROOM.  The connection is closed afterwards. */
uint16_t zxnet_fetch(const char *host, uint16_t port, const char *path, uint32_t from, uint16_t len, uint8_t *buf,
                     uint16_t bufsize, uint32_t *total, uint8_t **body);

/* The Host: header to send, if it is not `host` (connecting to an address, for a site that is told its name by the header);
 * NULL for host itself. */
extern const char *zxnet_host_header;

/* After a failed fetch: let the module finish, close its connection, check it answers (zxnet_download does this itself). */
void zxnet_recover(void);

/* A number that changes when the file does: a hash of the last fetch's ETag and Last-Modified header lines (the same 5381 if the
 * server sent neither: then mix in the total). For a cache of something fetched. */
uint32_t zxnet_validator(void);

/* why the last zxnet_fetch / zxnet_download failed (a short text, valid until the next call) */
const char *zxnet_why(void);

/* A whole download, a chunk at a time to the caller's write function. */
typedef struct {
    const char *host; /* "bitby.monster" or "192.168.1.5" */
    uint16_t port;    /* 80 */
    const char *path; /* "/candy.dat" */
    uint8_t *buf;     /* the chunk's RAM: bufsize bytes, the chunk is bufsize - ZXNET_HEADROOM */
    uint16_t bufsize;
    /* Called with each chunk to write it (to the file, positioned at `start`): nonzero if it was
     * written.  The caller owns the file and how it is written (esxDOS through the ROM, in a game
     * that pages things). */
    uint8_t (*write)(const uint8_t *data, uint16_t n);
    uint32_t start;  /* the first byte wanted (a resumed download: the size so far) */
    uint32_t total;  /* out: the whole file's size (the server's); or in, if the caller knows it */
    /* called after each chunk with the bytes done (counting from 0) and the total; return nonzero
     * to stop (ZXNET_ABORTED).  May be NULL.  Not called while the module is sending. */
    uint8_t (*progress)(uint32_t done, uint32_t total);
    /* called for each retry with a short text ("retry 2: short ..."); may be NULL */
    void (*note)(const char *text);
} zxnet_job;

/* Download from job->start to the end, a chunk at a time, handing each to `write`, retrying
 * a failed chunk up to 5 times (and falling back to 115200 baud after 4).  ZXNET_OK, ZXNET_FAILED
 * or ZXNET_ABORTED.  On return job->start is the bytes done. */
uint8_t zxnet_download(zxnet_job *job);

/* Where the time went in the last run: frames (50 or 60 a second) spent connecting, sending
 * requests, and writing to the card.  The receive is not counted (interrupts are off then). */
typedef struct {
    uint32_t connect, request, card;
} zxnet_stats_t;
extern zxnet_stats_t zxnet_stats;

#endif
