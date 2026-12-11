/* Experiment for Shelf's thumbnails: where does the time go when pictures are read from shelf.d/shelf.art? Reads the
 * real file (read only) in several patterns and shows the time each took, per picture. Put the NEX beside SHELF.NEX
 * (it opens shelf.d/shelf.art from the current folder) and run it from the browser. The results are on the screen
 * and in shelf.d/bench.txt. Times are counted in frames; the RTC's seconds over the whole run are shown too, as a
 * check that the frame counter kept going while the card was read. Build: tools/cardbench/build.sh OUT.nex */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <intrinsic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FRAMES (*(volatile uint16_t *)23672)
#define PIC 2592u
#define DATA_OFF (8UL + 1024UL * 32 + 1024UL * 4)
#define K 60 /* pictures per test (fewer if the file has under 5*K) */

static uint8_t buf[3 * PIC];
static uint8_t fh = 0xff, hz, lf = 0xff;
static uint16_t n, k, stride, order[K];
static char line[96];

static uint32_t secs(void) /* the clock's seconds in the day (it counts in 2s) */
{
    struct dos_tm t;
    esx_m_getdate(&t);
    return (uint32_t)(t.time >> 11) * 3600UL + ((t.time >> 5) & 63) * 60UL + (t.time & 31) * 2UL;
}

static void out(void)
{
    printf("%s", line);
    if (lf != 0xff)
        esx_f_write(lf, line, strlen(line));
}

static void fail(const char *what)
{
    sprintf(line, "\nFAILED: %s\n", what);
    out();
    for (;;)
        intrinsic_halt();
}

static void seekto(uint32_t off)
{
    esx_f_seek(fh, off, ESX_SEEK_SET);
}
static void readn(uint16_t len)
{
    if (esx_f_read(fh, buf, len) != len)
        fail("short read");
}

/* how a test went: frames in all, per picture in tenths of a ms */
static void report(const char *name, uint16_t fr, uint16_t pics)
{
    uint32_t t = (uint32_t)fr * 10000UL / hz / pics;
    (void)pics;
    sprintf(line, "%-16s%4ufr%4lu.%lums\n", name, fr, (unsigned long)(t / 10), (unsigned long)(t % 10));
    out();
}

#define REC(i) (DATA_OFF + (uint32_t)(i) * PIC)

int main(void)
{
    uint8_t hd[8];
    uint16_t i, f0, j;
    uint32_t s0, f00, x;

    intrinsic_ei();
    ZXN_NEXTREG(0x07, 3); /* 28MHz, as Shelf runs */
    hz = (ZXN_READ_REG(0x05) & 4) ? 60 : 50;
    fh = esx_f_open("shelf.d/shelf.art", ESX_MODE_R | ESX_MODE_OPEN_EXIST);
    if (fh == 0xff)
        fail("no shelf.d/shelf.art here");
    if (esx_f_read(fh, hd, 8) != 8 || memcmp(hd, "SAR4", 4))
        fail("not an atlas");
    n = hd[4] | (hd[5] << 8);
    k = n / 5 < K ? n / 5 : K;
    if (k < 6)
        fail("too few pictures (need 30)");
    stride = n / k; /* at least 5: each test below reads its own pictures, so none is helped by an earlier one */
    lf = esx_f_open("shelf.d/bench.txt", ESX_MODE_W | ESX_MODE_OPEN_CREAT_TRUNC);
    sprintf(line, "card bench, built %s\n%u pics, %u a test, %u apart\nframes in all, ms each (%uHz)\n", __DATE__, n, k, stride, hz);
    out();
    s0 = secs();
    f00 = FRAMES;

    /* one at a time, each the next in the file: what Shelf does when the pictures on screen are neighbours */
    f0 = FRAMES;
    for (i = 0; i < k; i++) {
        seekto(REC(i));
        readn(PIC);
    }
    report("next, seek+read", FRAMES - f0, k);

    /* the same with no seeks: the card's plain speed */
    seekto(REC(k));
    f0 = FRAMES;
    for (i = 0; i < k; i++)
        readn(PIC);
    report("next, read only", FRAMES - f0, k);

    /* spread through the file, forward */
    f0 = FRAMES;
    for (i = 0; i < k; i++) {
        seekto(REC(i * stride + 1));
        readn(PIC);
    }
    report("far, forward", FRAMES - f0, k);

    /* spread, backward */
    f0 = FRAMES;
    for (i = k; i--;) {
        seekto(REC(i * stride + 2));
        readn(PIC);
    }
    report("far, backward", FRAMES - f0, k);

    /* spread, shuffled: as Shelf after a filter or sort */
    for (i = 0; i < k; i++)
        order[i] = i;
    x = 12345;
    for (i = k - 1; i; i--) {
        x = x * 1103515245UL + 12345;
        j = (uint16_t)(x >> 16) % (i + 1);
        f0 = order[i];
        order[i] = order[j];
        order[j] = f0;
    }
    f0 = FRAMES;
    for (i = 0; i < k; i++) {
        seekto(REC(order[i] * stride + 3));
        readn(PIC);
    }
    report("far, shuffled", FRAMES - f0, k);

    /* shuffled, the seeks alone (if seeking only notes the place, the work shows up in the next read) */
    f0 = FRAMES;
    for (i = 0; i < k; i++)
        seekto(REC(order[k - 1 - i] * stride + 4));
    report("far, seeks only", FRAMES - f0, k);

    /* spread forward, three neighbours in one read */
    f0 = FRAMES;
    for (i = 0; i < k; i += 3) {
        seekto(REC(i * stride + 4));
        readn(3 * PIC);
    }
    report("far, 3 per read", FRAMES - f0, k);

    /* spread forward, 2560 bytes from a 512-byte boundary (5 whole sectors) instead of 2592 from anywhere */
    f0 = FRAMES;
    for (i = 0; i < k; i++) {
        seekto(REC(i * stride) & ~511UL);
        readn(2560);
    }
    report("far, aligned", FRAMES - f0, k);

    sprintf(line, "all %lu fr = %lu s; clock %lu s\n", (unsigned long)(uint16_t)(FRAMES - f00),
            (unsigned long)(uint16_t)(FRAMES - f00) / hz, (unsigned long)(secs() - s0));
    out();
    esx_f_close(fh);
    if (lf != 0xff)
        esx_f_close(lf);
    printf("done: also in shelf.d/bench.txt\n");
    for (;;)
        intrinsic_halt();
}
