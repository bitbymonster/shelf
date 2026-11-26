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

/* up to three tries, the module put straight after a failure; counts what failed and the worst time a request took */
static uint16_t fails, connect_fails, worst;
static uint16_t fetch_retry(const char *host, uint32_t from, uint16_t len, uint32_t *total, uint8_t **body)
{
    uint8_t k;
    uint16_t got, f0;
    for (k = 0; k < 3; k++) {
        f0 = FRAMES;
        got = zxnet_fetch(host, AT_PORT, AT_DIR "art.pak", from, len, buf, sizeof buf, total, body);
        if ((uint16_t)(FRAMES - f0) > worst)
            worst = FRAMES - f0;
        if (got == len)
            return got;
        fails++;
        if (!strcmp(zxnet_why(), "connect"))
            connect_fails++;
        zxnet_recover();
    }
    return 0;
}

static void run(uint8_t batch, const char *host, const char *label)
{
    uint16_t i, j, got, ok = 0, bad = 0, reqs = 0;
    uint32_t t0 = secs(), f0 = FRAMES, total = 0;
    uint8_t *body;
    fails = connect_fails = worst = 0;
    zxnet_host_header = host == AT_HOST ? 0 : AT_HOST;
    for (i = 0; i < AT_N; i += batch) {
        uint16_t n = AT_N - i < batch ? AT_N - i : batch;
        got = fetch_retry(host, offs[i], n * PIC, &total, &body);
        reqs++;
        if (got != n * PIC) {
            bad += n;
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
    printf("%s x%u: %u ok %u bad, %u reqs, %lu s, %lu fr; %u failed tries (%u connect), worst %u fr\n", label, batch, ok, bad, reqs,
           (unsigned long)(secs() - t0), (unsigned long)(FRAMES - f0), fails, connect_fails, worst);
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
    run(1, AT_HOST, "name");
#ifdef AT_IP
    run(1, AT_IP, "ip");
#endif
    run(6, AT_HOST, "name");
    zxnet_close();
    printf("done\n");
    for (;;)
        intrinsic_halt();
}
