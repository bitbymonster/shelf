/* Shelf - handover spike.
 *
 * Lists the .nex files in the current directory, lets you pick one with Q/A and ENTER, then
 * hands over with M_EXECCMD (".run FILE"), which is how Shelf will launch everything.
 * Purpose: prove the launch path in JNext and on hardware before any UI exists.
 * See docs/RESEARCH.md.
 */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <input.h>
#include <stdio.h>
#include <string.h>

#define MAX_ENTRIES 24
#define NAME_LEN 13 /* 8.3 + NUL */

static char names[MAX_ENTRIES][NAME_LEN];
static uint8_t count;
/* Buffers for esxDOS calls must live above 0x4000: z88dk's default NEX layout does. */
static struct esx_dirent dirent;
static char cmd[NAME_LEN + 8];

static void scan(void)
{
    uint8_t h = esx_f_opendir(".");
    count = 0;
    if (h == 0xff)
        return;
    while (count < MAX_ENTRIES && esx_f_readdir(h, &dirent) > 0) {
        size_t n = strlen((char *)dirent.name);
        if (dirent.attr & ESX_DIR_A_DIR)
            continue;
        if (n < 5 || n >= NAME_LEN)
            continue;
        if (strcmp((char *)dirent.name + n - 4, ".NEX") && strcmp((char *)dirent.name + n - 4, ".nex"))
            continue;
        strcpy(names[count++], (char *)dirent.name);
    }
    esx_f_closedir(h);
}

static void draw(uint8_t sel)
{
    uint8_t i;
    zx_cls(PAPER_BLACK | INK_WHITE);
    printf("SHELF spike (Q/A move, ENTER go)\n\n");
    for (i = 0; i < count; i++)
        printf("%c %s\n", i == sel ? '>' : ' ', names[i]);
    if (!count)
        printf("No .nex files here\n");
}

void main(void)
{
    uint8_t sel = 0, key;
    scan();
    draw(sel);
    for (;;) {
        key = in_inkey();
        if (!key) continue;
        if (key == 'q' && sel > 0) draw(--sel);
        else if (key == 'a' && sel + 1 < count) draw(++sel);
        else if (key == 13 && count) break;
        in_wait_nokey();
    }
    /* A real launcher saves its state (last-launched time) HERE, before handing over. */
    strcpy(cmd, "run ");
    strcat(cmd, names[sel]);
    esx_m_execcmd(cmd); /* does not return on success */
    printf("\nlaunch failed\n");
    for (;;) ;
}
