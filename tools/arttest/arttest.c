/* Experiment for Shelf's art download: how long do small ranged GETs take through the ESP-01, one picture at a time and in
 * runs of several, against the static files made by tools/mkpack.py (art.idx, art.pak)? Uses lib/zxnet (from the Candy
 * Crisis port). Output is on the screen; time it by stopwatch too: on hardware the frame counter stops while the
 * module sends. Build: tools/arttest/build.sh OUT.nex HOST PORT [N]. */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <intrinsic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <z80.h>

#include "at_config.h" /* AT_HOST, AT_PORT, AT_DIR, AT_N (build.sh writes it) */
#include "zxnet.h"

#define FRAMES (*(volatile uint16_t *)23672)
#define PIC 2592u

static uint8_t buf[16384 + ZXNET_HEADROOM];
static uint32_t keys[AT_N], offs[AT_N];

static uint32_t secs(void) /* the clock's seconds in the day (it counts in 2s) */
{
    struct dos_tm t;
    esx_m_getdate(&t);
    return (uint32_t)(t.time >> 11) * 3600UL + ((t.time >> 5) & 63) * 60UL + (t.time & 31) * 2UL;
}

static void fail(const char *what)
{
    zxnet_close();
    printf("\nFAILED: %s\n", what);
    for (;;)
        intrinsic_halt();
}

static void run(uint8_t batch)
{
    uint16_t i, j, got, ok = 0, bad = 0, reqs = 0;
    uint32_t t0 = secs(), f0 = FRAMES, total = 0;
    uint8_t *body;
    for (i = 0; i < AT_N; i += batch) {
        uint16_t n = AT_N - i < batch ? AT_N - i : batch;
        got = zxnet_fetch(AT_HOST, AT_PORT, AT_DIR "art.pak", offs[i], n * PIC, buf, sizeof buf, &total, &body);
        reqs++;
        if (got != n * PIC) {
            bad += n;
            printf("  at %u: %s\n", i, zxnet_why());
            continue;
        }
        for (j = 0; j < n; j++) {
            uint8_t *p = body + j * PIC;
            if (memcmp(p, &keys[i + j], 4) || p[10] != (uint8_t)(i + j))
                bad++;
            else
                ok++;
        }
        z80_outp(0xfe, (uint8_t)reqs & 7);
    }
    printf("batch %u: %u ok, %u bad, %u requests, %lu s (clock), %lu frames\n", batch, ok, bad, reqs,
           (unsigned long)(secs() - t0), (unsigned long)(FRAMES - f0));
}

int main(void)
{
    uint32_t total = 0;
    uint8_t *body;
    uint16_t got, i;
    uint8_t r;

    intrinsic_ei();
    ZXN_NEXTREG(0x07, 3); /* 28MHz */
    printf("art test %s %s: %s:%d%s\n", __DATE__, __TIME__, AT_HOST, AT_PORT, AT_DIR);
    r = zxnet_open(0);
    if (r == ZXNET_NO_MODULE)
        fail("the module does not answer AT");
    printf("module: %s, baud %lu\n", r == ZXNET_OK ? "has an address" : "no address", (unsigned long)zxnet_baud());
    got = zxnet_fetch(AT_HOST, AT_PORT, AT_DIR "art.idx", 0, 8 + 8 * AT_N, buf, sizeof buf, &total, &body);
    if (got < 8 + 8 * AT_N || memcmp(body, "SAI1", 4))
        fail(got ? "bad index" : zxnet_why());
    printf("index: %lu bytes in the file, using %u\n", (unsigned long)total, AT_N);
    for (i = 0; i < AT_N; i++) {
        memcpy(&keys[i], body + 8 + i * 8, 4);
        memcpy(&offs[i], body + 12 + i * 8, 4);
    }
    run(1);
    run(6);
    zxnet_close();
    printf("done\n");
    for (;;)
        intrinsic_halt();
}
