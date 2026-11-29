/* zxnet: HTTP downloads on the ZX Spectrum Next through its ESP-01 module.  See zxnet.h.
 * Copyright (c) 2026 the Candy Crisis port's authors.  MIT licence (lib/zxnet/LICENSE). */
#include <arch/zxn.h>
#include <stdint.h>
#include <string.h>
#include <z80.h>

#include "zxnet.h"

#define UART_TX 0x133b /* write: a byte; read: status (bit 0: a byte waits, 1: transmit full, 2: receive overflow, 3: 3/4 full) */
#define UART_RX 0x143b /* read: a byte; write: the prescaler's bits */
#define UART_SEL 0x153b

/* The clock for the statistics (a counter of frames); the program may define its own.  Nothing
 * else needs interrupts: the timeouts are counted in polls. */
#ifndef ZXNET_FRAMES
#define ZXNET_FRAMES (*(volatile uint16_t *)23672) /* (the ROM's interrupt counts: 50 or 60 a second) */
#endif
#define FRAMES ZXNET_FRAMES

/* ---- small helpers: sprintf, strstr and strtoul would be linked into main memory, which a banked
 * program may not have room for ---- */

static char *put_s(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_u(char *p, uint32_t v)
{
    char d[10];
    uint8_t n = 0;
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *p++ = d[--n];
    return p;
}

static const char *find(const char *s, const char *what)
{
    uint8_t n = (uint8_t)strlen(what);
    for (; *s; s++)
        if (*s == *what && !memcmp(s, what, n))
            return s;
    return NULL;
}


zxnet_stats_t zxnet_stats;

static uint16_t rx_c;
static uint16_t rx_ovp;
static uint8_t rx_ovn;
static uint8_t rx_c2, rx_outer, rx_ov; /* (rx_stream: its wait's counters, and the FIFO's overflow status, seen) */
#ifdef ZXNET_BUFS /* the caller puts the four text buffers at this address (1200 bytes), not in the program */
#define hdr ((char *)(ZXNET_BUFS))
#define line ((char *)(ZXNET_BUFS + 800))
#define req ((char *)(ZXNET_BUFS + 900))
#define why ((char *)(ZXNET_BUFS + 1100))
#define BUF_SIZE(b) sizeof_##b
#define sizeof_hdr 800
#define sizeof_line 100
#else
static char hdr[800]; /* (GitHub Pages sends about 550 bytes of header; a server's may be more) */
static char line[100];
static char req[200];
static char why[100];
#define BUF_SIZE(b) sizeof(b)
#endif
static const char *s_why = "";

/* ---- the module ---- */

/* The module's answer to dst, as fast as it sends it, up to max bytes, until "CLOSED" (its
 * end) has come, or nothing has for about rx_outer * 0.2 seconds.  Nothing is parsed in the loop:
 * the FIFO has 512 bytes and no flow control, and at 1-2Mbaud a byte comes every 140-280 cycles
 * (a C loop took far longer: it overflowed).  It is asm, ~125 cycles a byte, with interrupts off
 * (a routine of milliseconds would overflow it as well).  How many bytes came.  rx_ov is set if
 * the FIFO overflowed (its status bit clears on read: every poll looks). */
static uint16_t rx_stream(uint8_t *dst, uint16_t max) __naked
{
    (void)dst;
    (void)max;
    __asm
        pop af              ; (the return)
        pop hl              ; dst
        pop de              ; max
        push de
        push hl
        push af
        ld a, i
        push af             ; (P/V: whether interrupts were on)
        di
        push de             ; (max, for the count)
        ld a, d
        or e
        jp z, rc_done
    rc_poll:
        ld bc, 0x133b
        in a, (c)
        bit 2, a
        jr z, rc_n1
        ld (_rx_ov), a
        call rc_note
    rc_n1:
        rrca
        jr c, rc_hit
        ld a, 0xff
        ld (_rx_c), a       ; (waiting: 0.2 seconds a round, in polls, as the frames do not count with interrupts off)
        ld (_rx_c + 1), a
        ld a, (_rx_outer)
        ld (_rx_c2), a
    rc_wait:
        ld bc, 0x133b
        in a, (c)
        bit 2, a
        jr z, rc_n2
        ld (_rx_ov), a
        call rc_note
    rc_n2:
        rrca
        jr c, rc_hit
        push hl
        ld hl, (_rx_c)
        dec hl
        ld (_rx_c), hl
        ld a, h
        or l
        pop hl
        jr nz, rc_wait
        ld a, (_rx_c2)
        dec a
        ld (_rx_c2), a
        jp z, rc_done
        ld a, 0xff
        ld (_rx_c), a
        ld (_rx_c + 1), a
        jr rc_wait
    rc_hit:
        inc b               ; (0x143b)
        in a, (c)
        ld (hl), a
        inc hl
        dec de
        cp 0x44             ; "D": the end of CLOSED?
        jr z, rc_maybe
    rc_more:
        ld a, d
        or e
        jr nz, rc_poll
        jp rc_done
    rc_maybe:
        push hl
        dec hl
        dec hl
        ld a, (hl)
        cp 0x45             ; E
        jr nz, rc_no
        dec hl
        ld a, (hl)
        cp 0x53             ; S
        jr nz, rc_no
        dec hl
        ld a, (hl)
        cp 0x4f             ; O
        jr nz, rc_no
        dec hl
        ld a, (hl)
        cp 0x4c             ; L
        jr nz, rc_no
        dec hl
        ld a, (hl)
        cp 0x43             ; C
        jr nz, rc_no
        pop hl
        jp rc_done
    rc_no:
        pop hl
        jr rc_more
    rc_done:
        pop bc              ; max
        pop af              ; whether interrupts were on
        jp po, rc_off
        ei
    rc_off:
        ld h, b
        ld l, c
        or a
        sbc hl, de          ; max less what is left
        ret
    rc_note:                ; (the first overflow seen: where in the buffer; and how many polls saw one)
        push af
        ld a, (_rx_ovn)
        or a
        jr nz, rc_note2
        ld (_rx_ovp), hl
    rc_note2:
        inc a
        jr z, rc_note3
        ld (_rx_ovn), a
    rc_note3:
        pop af
        ret
    __endasm;
}

/* A byte from the module, or -1 after about `frames` frames of nothing.  Counted in polls, not
 * frames: while an answer comes the interrupts are off (see fetch), and then the frames do not
 * tick.  (A poll is ~100-150 cycles; RX_POLLS of them are a generous frame.) */
#define RX_POLLS 3000UL
static int rx_byte(uint16_t frames)
{
    uint32_t t = (uint32_t)frames * RX_POLLS;
    while (!(z80_inp(UART_TX) & 1))
        if (!--t)
            return -1;
    return z80_inp(UART_RX);
}

static void tx_byte(uint8_t b)
{
    while (z80_inp(UART_TX) & 2) /* (the transmit FIFO full) */
        ;
    z80_outp(UART_TX, b);
}

static void tx_str(const char *s)
{
    while (*s)
        tx_byte((uint8_t)*s++);
}

/* Whatever has already come, without waiting for more. */
static void drain_rx(void)
{
    while (z80_inp(UART_TX) & 1)
        (void)z80_inp(UART_RX);
}

/* a delay of about a millisecond at 28MHz (longer at the lower speeds: harmless) */
static void pause_ms(void)
{
    volatile uint16_t i;
    for (i = 0; i < 700; i++)
        ;
}

/* a long send in pieces, a pause between them: the module's UART (a 128-byte FIFO) can lose bytes
 * of a burst at 1-2Mbaud, and then waits for the rest of what CIPSEND promised */
static void tx_paced(const char *s)
{
    uint8_t n = 0;
    while (*s) {
        tx_byte((uint8_t)*s++);
        if (++n == 24 && *s) { /* (not after the last piece: the answer comes at once, and the FIFO holds 512 bytes) */
            n = 0;
            pause_ms();
        }
    }
}

static void flush_rx(void)
{
    while (rx_byte(2) >= 0)
        ;
}

/* Wait for one of the strings (a, then b, then c; NULL for none) in the bytes the module sends,
 * for frames since the last byte: 1, 2, 3 for which, 0 if none came.  What came is left in line. */
static uint8_t wait_for(const char *a, const char *b, const char *c, uint16_t frames)
{
    uint8_t n = 0;
    int ch;
    while ((ch = rx_byte(frames)) >= 0) {
        if (n == BUF_SIZE(line) - 1) {
            memmove(line, line + 1, n - 1);
            n--;
        }
        line[n++] = (char)ch;
        line[n] = 0;
        if (a && find(line, a))
            return 1;
        if (b && find(line, b))
            return 2;
        if (c && find(line, c))
            return 3;
    }
    return 0;
}

/* a command, and its "OK" (1), an "ERROR" or "FAIL" (2), or nothing (0) */
static uint8_t at(const char *cmd, uint16_t frames)
{
    drain_rx();
    tx_str(cmd);
    tx_str("\r\n");
    uint8_t r = wait_for("OK\r\n", "ERROR", "FAIL", frames);
    return r == 1 ? 1 : r ? 2 : 0;
}

/* ---- a ranged GET ---- */

/* a number after a header's name (after the next skip character if there is one: "bytes a-b/total"
 * with '/'), 0 if it is not there */
static uint32_t header_num(const char *name, char skip)
{
    const char *p = find(hdr, name);
    uint32_t v = 0;
    if (!p)
        return 0;
    p += strlen(name);
    if (skip) {
        p = strchr(p, skip);
        if (!p)
            return 0;
        p++;
    }
    while (*p >= '0' && *p <= '9')
        v = v * 10 + (uint8_t)(*p++ - '0');
    return v;
}

const char *zxnet_why(void)
{
    return s_why;
}

/* h mixed with the value of the header line `name` ("ETag: "), if the last answer had it */
static uint32_t hash_line(const char *name, uint32_t h)
{
    const char *p = find(hdr, name);
    if (p)
        for (p += strlen(name); *p && *p != '\r'; p++)
            h = ((h << 5) + h) ^ (uint8_t)*p;
    return h;
}

/* A number that changes when the file does: a hash of the last answer's ETag and Last-Modified lines (5381 if it had neither). */
uint32_t zxnet_validator(void)
{
    return hash_line("ETag: ", hash_line("Last-Modified: ", 5381));
}

/* The module's whole answer (the "+IPD,n:" markers and all) is taken into buf by rx_stream, with
 * nothing else running; the markers are taken out and the header read after. */
const char *zxnet_host_header;

uint16_t zxnet_fetch(const char *host, uint16_t port, const char *path, uint32_t from, uint16_t len, uint8_t *buf,
                     uint16_t bufsize, uint32_t *total, uint8_t **body)
{
    uint16_t got, raw = 0, hl = 0, i, p, q, n, f0;
    uint32_t content = 0, tot;
    uint8_t st1;

    if (len > bufsize - ZXNET_HEADROOM) {
        s_why = "the buffer is too small for the chunk";
        return 0;
    }
    {
        char *p = put_s(line, "AT+CIPSTART=\"TCP\",\"");
        p = put_s(p, host);
        p = put_s(p, "\",");
        *put_u(p, port) = 0;
    }
    f0 = FRAMES;
    if (at(line, 500) != 1) {
        s_why = "connect";
        return 0;
    }
    {
        char *p = put_s(req, "GET ");
        p = put_s(p, path);
        p = put_s(p, " HTTP/1.1\r\nHost: ");
        p = put_s(p, zxnet_host_header ? zxnet_host_header : host);
        p = put_s(p, "\r\nRange: bytes=");
        p = put_u(p, from);
        *p++ = '-';
        p = put_u(p, from + len - 1);
        *put_s(p, "\r\nConnection: close\r\n\r\n") = 0;
    }
    *put_u(put_s(line, "AT+CIPSEND="), (uint16_t)strlen(req)) = 0;
    zxnet_stats.connect += (uint16_t)(FRAMES - f0);
    f0 = FRAMES;
    drain_rx();
    tx_str(line);
    tx_str("\r\n");
    if (wait_for(">", "ERROR", NULL, 200) != 1) {
        s_why = "send";
        return 0;
    }
    rx_ov = 0;
    rx_ovn = 0;
    (void)z80_inp(UART_TX); /* (clears the overflow flag) */
    tx_paced(req);
    st1 = z80_inp(UART_TX); /* (the FIFO as the request goes out; the read clears the overflow flag, so it is added to rx_ov) */
    rx_ov |= st1 & 4;
    zxnet_stats.request += (uint16_t)(FRAMES - f0);
    rx_outer = 10; /* (a slow server: up to ~2 seconds before the answer starts) */
    got = rx_stream(buf, bufsize);
    if ((rx_ov | z80_inp(UART_TX)) & 4) {
        char *p = put_s(why, "FIFO overflow: got ");
        p = put_u(p, got);
        p = put_s(p, ", first at ");
        p = put_u(p, rx_ovp - (uint16_t)buf);
        p = put_s(p, ", seen ");
        p = put_u(p, rx_ovn);
        p = put_s(p, got >= 6 && !memcmp(buf + got - 6, "CLOSED", 6) ? ", ends CLOSED" : ", ends other");
        *p = 0;
        s_why = why;
        return 0;
    }
    /* the markers out: "+IPD,n:" and n bytes, again and again */
    for (p = 0; p + 5 <= got;) {
        if (memcmp(buf + p, "+IPD,", 5)) {
            p++;
            continue;
        }
        for (q = p + 5, n = 0; q < got && buf[q] != ':'; q++)
            n = n * 10 + (buf[q] - '0');
        if (q >= got)
            break;
        q++;
        if (n > got - q)
            n = got - q; /* (cut short: the lengths will not add up) */
        memmove(buf + raw, buf + q, n);
        raw += n;
        p = q + n;
    }
    /* the header, now that nothing is coming */
    for (i = 0; i + 3 < raw && i < BUF_SIZE(hdr) - 4; i++)
        if (!memcmp(buf + i, "\r\n\r\n", 4)) {
            hl = i + 4;
            break;
        }
    if (!hl) {
        s_why = got ? "no header" : "no answer";
        return 0;
    }
    memcpy(hdr, buf, hl > BUF_SIZE(hdr) - 1 ? BUF_SIZE(hdr) - 1 : hl);
    hdr[hl > BUF_SIZE(hdr) - 1 ? BUF_SIZE(hdr) - 1 : hl] = 0;
    if (memcmp(hdr, "HTTP/1.1 206", 12) && memcmp(hdr, "HTTP/1.0 206", 12)) {
        s_why = "not a 206 (a server without ranges?)";
        return 0;
    }
    content = header_num("Content-Length: ", 0);
    tot = header_num("Content-Range: bytes ", '/');
    if (!tot) {
        s_why = "no total in Content-Range";
        return 0;
    }
    if (content > len || raw != hl + content) {
        char *p = put_s(why, "short: raw ");
        p = put_u(p, raw);
        p = put_s(p, " hdr ");
        p = put_u(p, hl);
        p = put_s(p, " content ");
        p = put_u(p, content);
        p = put_s(p, " got ");
        p = put_u(p, got);
        p = put_s(p, got >= 6 && !memcmp(buf + got - 6, "CLOSED", 6) ? " CLOSED" : " timeout");
        *p = 0;
        s_why = why;
        return 0;
    }
    if (total) {
        if (*total && *total != tot) { /* (a digit lost on the serial line, or another file) */
            char *p = put_s(why, "total ");
            p = put_u(p, *total);
            p = put_s(p, " not ");
            *put_u(p, tot) = 0;
            s_why = why;
            return 0;
        }
        *total = tot;
    }
    /* the connection closes (the module says CLOSED, in what was read); if it did not, close it */
    if (got < 8 || memcmp(buf + got - 6, "CLOSED", 6))
        at("AT+CIPCLOSE", 100);
    *body = buf + hl;
    return (uint16_t)content;
}

/* ---- the speed ---- */

/* The UART's prescaler is Fsys / baud (Fsys from the video timing, NR 0x11; 17 bits, 0x153b and
 * 0x143b).  Not readable, so the prescaler is set from the baud wanted. */
static const uint32_t fsys[8] = {28000000UL, 28571429UL, 29464286UL, 30000000UL,
                                 31000000UL, 32000000UL, 33000000UL, 27000000UL};
static uint32_t s_baud = 115200UL;

static void set_baud(uint32_t baud)
{
    uint32_t p = (fsys[ZXN_READ_REG(0x11) & 7] + baud / 2) / baud;
    z80_outp(UART_SEL, 0x10 | (uint8_t)((p >> 14) & 7)); /* (the ESP's, the high bits) */
    z80_outp(UART_RX, (uint8_t)(p & 0x7f));
    z80_outp(UART_RX, (uint8_t)(0x80 | ((p >> 7) & 0x7f)));
    s_baud = baud;
}

/* answers at this baud? */
static uint8_t answers(uint32_t baud)
{
    uint8_t t;
    set_baud(baud);
    for (t = 0; t < 3; t++)
        if (at("AT", 25) == 1)
            return 1;
    return 0;
}

static uint8_t i_have_address;
static uint32_t s_asked; /* (zxnet_open's baud, one more to look for when the module is lost) */

/* The module's back at 115200, as NextZXOS expects it (it may be at any rate we set: look). */
static void restore_baud(void)
{
    static const uint32_t rates[] = {115200UL, 2000000UL, 1152000UL, 921600UL, 576000UL, 460800UL};
    uint8_t i;
    if (s_baud == 115200UL)
        return;
    for (i = 0; i < 7; i++) {
        uint32_t r = i < 6 ? rates[i] : s_asked;
        if (r && answers(r)) {
            if (r != 115200UL) {
                tx_str("AT+UART_CUR=115200,8,1,0,0\r\n");
                wait_for("OK\r\n", NULL, NULL, 50);
            }
            set_baud(115200UL);
            return;
        }
    }
    set_baud(115200UL);
}

/* the fastest of these that the module takes (or only `want`, if not 0); 115200 if none */
static void speed_up(uint32_t want)
{
    static const uint32_t rates[] = {1152000UL, 576000UL};
    uint8_t i, n = want ? 1 : 2;
    for (i = 0; i < n; i++) {
        uint32_t r = want ? want : rates[i];
        *put_s(put_u(put_s(line, "AT+UART_CUR="), r), ",8,1,0,0") = 0;
        if (at(line, 50) != 1)
            continue;
        if (answers(r))
            return;
        if (!answers(115200UL)) /* (the module is lost at the new rate? look for it) */
            return;
    }
}

uint32_t zxnet_baud(void)
{
    return s_baud;
}

uint8_t zxnet_open(uint32_t baud)
{
    uint8_t tries;

    s_asked = baud;
    z80_outp(UART_SEL, 0); /* the module's UART */
    flush_rx();
    for (tries = 0; tries < 5 && at("AT", 50) != 1; tries++)
        ;
    s_baud = 115200UL; /* (as NextZXOS leaves it) */
    if (tries == 5 && !answers(115200UL))
        return ZXNET_NO_MODULE;
    at("ATE0", 50);
    at("AT+CIPMUX=0", 50);
    at("AT+CIPCLOSE", 50); /* (one left open by an earlier run) */
    flush_rx();
    tx_str("AT+CIFSR\r\n");
    wait_for("OK\r\n", "ERROR", NULL, 100);
    i_have_address = find(line, "STAIP") != NULL;
    speed_up(baud);
    return i_have_address ? ZXNET_OK : ZXNET_NO_ADDRESS;
}

void zxnet_close(void)
{
    restore_baud();
}

/* ---- a whole file ---- */

/* After a chunk failed the module may still be sending, or hold the connection open (it allows one:
 * the next AT+CIPSTART would be refused, "connect"): let it finish, close it, and check it answers. */
static void recover(void)
{
    uint8_t i;
    for (i = 0; i < 30; i++) /* (about 0.6 seconds of whatever is still coming, thrown away) */
        flush_rx();
    (void)at("AT+CIPCLOSE", 100);
    flush_rx();
    (void)at("AT", 100);
}

void zxnet_recover(void)
{
    recover();
}

#ifndef ZXNET_NO_DOWNLOAD /* (Shelf asks for its own pieces and has no use for the whole-file loop) */
uint8_t zxnet_download(zxnet_job *job)
{
    uint16_t chunk = job->bufsize - ZXNET_HEADROOM, n, w;
    uint8_t retry = 0;
    uint8_t *body;
    static char note[120];

    zxnet_stats.connect = zxnet_stats.request = zxnet_stats.card = 0;
    for (;;) { /* (not do-while: a retry's continue would test start < total, with total still 0 before the first chunk) */
        n = zxnet_fetch(job->host, job->port, job->path, job->start, chunk, job->buf, job->bufsize, &job->total,
                        &body);
        if (!n) {
            if (++retry > 5)
                return ZXNET_FAILED;
            if (job->note) {
                *put_s(put_s(put_u(put_s(note, "retry "), retry), ": "), s_why) = 0;
                job->note(note);
            }
            recover();
            if (retry == 4 && s_baud != 115200UL) {
                if (job->note)
                    job->note("back to 115200");
                restore_baud();
            }
            continue;
        }
        retry = 0;
        w = FRAMES;
        if (!job->write(body, n)) {
            s_why = "the write to the SD card";
            return ZXNET_FAILED;
        }
        zxnet_stats.card += (uint16_t)(FRAMES - w);
        job->start += n;
        if (job->progress && job->progress(job->start, job->total))
            return ZXNET_ABORTED;
        if (job->start >= job->total)
            return ZXNET_OK;
    }
}
#endif
