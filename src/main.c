/* Shelf - handover prototype, round 2.
 *
 * Scans the current directory and its subdirectories for .nex files, shows their long names
 * (as the Browser does), moves the selection with the cursor keys and, on ENTER, hands over with
 * M_EXECCMD (".run FILE"). See docs/RESEARCH.md.
 *
 * Keys: the Next's sixteen "extended" keys (cursors, TRUE VIDEO, INV VIDEO, GRAPH, EDIT...)
 * are read straight from NextReg 0xB0/0xB1, with NR 0x68 bit 4 set so that they no longer
 * also press the classic Spectrum key combinations (CAPS SHIFT+5 and so on). Letters are then
 * free for typing a filter. The NR 0x68 setting is put back before launching anything.
 */
#include <arch/zxn.h>
#include <arch/zxn/esxdos.h>
#include <input.h>
#include <intrinsic.h>
#include <stdio.h>
#include <string.h>

#define MAX_ENTRIES 64
#define MAX_DIRS 24
#define MAX_DEPTH 4
#define SHORT_PATH_MAX 48 /* a directory's path made of 8.3 names, "A/B~1/C" */
#define LFN_SHOW 30       /* columns of the long name the 32-column screen has room for */
#define ROWS 20           /* list rows on screen */

/* ---- extended keys (NextReg 0xB0/0xB1, active high) ---- */
#define NR_EXT_KEYS_0 0xb0
#define NR_EXT_KEYS_1 0xb1
#define NR_ULA_CONTROL 0x68
#define NR68_CANCEL_EXTENDED 0x10

#define K_UP 0x0008u       /* B0 bit 3 */
#define K_DOWN 0x0004u     /* B0 bit 2 */
#define K_LEFT 0x0002u     /* B0 bit 1 */
#define K_RIGHT 0x0001u    /* B0 bit 0 */
#define K_DELETE 0x8000u   /* B1 bit 7 */
#define K_EDIT 0x4000u     /* B1 bit 6 */
#define K_BREAK 0x2000u    /* B1 bit 5 */
#define K_INV_VIDEO 0x1000u /* B1 bit 4 */
#define K_TRUE_VIDEO 0x0800u /* B1 bit 3 */
#define K_GRAPH 0x0400u    /* B1 bit 2 */
#define K_CAPS_LOCK 0x0200u /* B1 bit 1 */
#define K_EXTEND 0x0100u   /* B1 bit 0 */

static uint8_t saved_nr68;

static uint16_t ext_keys(void)
{
    return ((uint16_t)ZXN_READ_REG(NR_EXT_KEYS_1) << 8) | ZXN_READ_REG(NR_EXT_KEYS_0);
}

static void keys_take_over(void)
{
    saved_nr68 = ZXN_READ_REG(NR_ULA_CONTROL);
    ZXN_WRITE_REG(NR_ULA_CONTROL, saved_nr68 | NR68_CANCEL_EXTENDED);
}

static void keys_give_back(void)
{
    ZXN_WRITE_REG(NR_ULA_CONTROL, saved_nr68);
}

/* ---- the library ---- */
struct entry {
    char title[LFN_SHOW + 1];       /* long name, for display (".nex" removed) */
    char file[13];                  /* 8.3 name, what is launched */
    uint8_t dir;                    /* index into dirs[] */
};
static struct entry entries[MAX_ENTRIES];
static uint8_t count;

static char dirs[MAX_DIRS][SHORT_PATH_MAX]; /* the short path of each directory to scan; [0] is "." */
static uint8_t dir_depth[MAX_DIRS];
static uint8_t dir_count;

/* One F_READDIR entry in "LFN and short" mode: attr, long name, short name, then time, date, size. */
static uint8_t ebuf[1 + 261 + 13 + 8 + 4];
#define OPENDIR_LFN_AND_SHORT 0x18

static uint8_t ends_with_nex(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == 'n' && (s[n - 2] | 0x20) == 'e' &&
           (s[n - 1] | 0x20) == 'x';
}

static uint8_t is_shelf(const char *short_name)
{
    return !strcasecmp(short_name, "shelf.nex");
}

static void add_dir(const char *parent, const char *name, uint8_t depth)
{
    char *p;
    if (dir_count >= MAX_DIRS || depth > MAX_DEPTH)
        return;
    p = dirs[dir_count];
    if (parent[0] == '.' && !parent[1])
        p[0] = 0;
    else {
        if (strlen(parent) + 1 + strlen(name) >= SHORT_PATH_MAX)
            return;
        strcpy(p, parent);
        strcat(p, "/");
    }
    if (strlen(p) + strlen(name) >= SHORT_PATH_MAX)
        return;
    strcat(p, name);
    dir_depth[dir_count++] = depth;
}

static void scan_dir(uint8_t d)
{
    uint8_t h = esx_f_opendir_ex(dirs[d], OPENDIR_LFN_AND_SHORT);
    if (h == 0xff)
        return;
    while (esx_f_readdir(h, ebuf) > 0) {
        const char *lfn = (const char *)ebuf + 1;
        const char *sfn = lfn + strlen(lfn) + 1;
        if (lfn[0] == '.') /* . and .. (and hidden dotfiles) */
            continue;
        if (ebuf[0] & ESX_DIR_A_DIR) {
            add_dir(dirs[d], sfn, dir_depth[d] + 1);
        } else if (count < MAX_ENTRIES && ends_with_nex(lfn) && !is_shelf(sfn)) {
            struct entry *e = &entries[count++];
            size_t n = strlen(lfn) - 4;
            if (n > LFN_SHOW)
                n = LFN_SHOW;
            memcpy(e->title, lfn, n);
            e->title[n] = 0;
            strcpy(e->file, sfn);
            e->dir = d;
        }
    }
    esx_f_closedir(h);
}

static void scan(void)
{
    uint8_t d;
    count = 0;
    dir_count = 0;
    strcpy(dirs[0], ".");
    dir_depth[0] = 0;
    dir_count = 1;
    for (d = 0; d < dir_count; d++) /* dir_count grows as subdirectories are found */
        scan_dir(d);
}

/* ---- screen ---- */
static void draw(uint8_t sel)
{
    uint8_t i, top = 0;
    if (sel >= ROWS)
        top = sel - ROWS + 1;
    zx_cls(PAPER_BLACK | INK_WHITE);
    printf("SHELF  %u item%s\n\n", count, count == 1 ? "" : "s");
#ifdef DEBUG_KEYS
    printf("ext=%04x inkey=%u\n", ext_keys(), in_inkey());
#endif
    for (i = top; i < count && i < top + ROWS; i++)
        printf("%c%s\n", i == sel ? '>' : ' ', entries[i].title);
    if (!count)
        printf("No .nex files found\n");
}

static void launch(uint8_t sel)
{
    static char cmd[13 + 4 + 1];
    struct entry *e = &entries[sel];
    /* A real launcher saves its state (last-launched, launch count) HERE, first. */
    keys_give_back();
    intrinsic_ei();
    if (e->dir)
        esx_f_chdir(dirs[e->dir]);
    strcpy(cmd, "run ");
    strcat(cmd, e->file);
    esx_m_execcmd(cmd); /* does not return on success */
    intrinsic_di();
    keys_take_over();
}

void main(void)
{
    uint8_t sel = 0;
    uint16_t k, last = 0xffff;
    scan();
    /* Shelf polls; with the ROM's interrupt running, a key press makes it scan the keyboard and
     * write to system variables as if BASIC were running (and in JNext ends up at the BASIC
     * prompt). Interrupts go back on before anything is launched. */
    intrinsic_di();
    keys_take_over();
    draw(sel);
    for (;;) {
        k = ext_keys();
        if (k != last) { /* act on a key going down, not on it being held */
            last = k;
            if ((k & K_UP) && sel > 0)
                draw(--sel);
            else if ((k & K_DOWN) && sel + 1 < count)
                draw(++sel);
        }
#ifdef DEBUG_KEYS
        { static uint8_t lk; uint8_t c = in_inkey(); if (c != lk) { lk = c; draw(sel); } }
#endif
        if (count && in_inkey() == 13) {
            launch(sel);
            printf("\nlaunch failed\n");
        }
    }
}
