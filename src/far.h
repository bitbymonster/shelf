/* Shelf's banked data. The program (code, a little data, the stack) sits in $8000-$DFFF; the library
 * does not: it lives in 8K pages, and one of them at a time is paged into MMU slot 7 ($E000-$FFFF).
 *
 *   $0000-$3fff  ROM (esxDOS calls); MMU0 is borrowed briefly to draw into Layer 2 (video.c)
 *   $4000-$7fff  bank 5: the importer's buffers ($4000-$57ff, the ULA bitmap is unused), the header map
 *                ($5800), the frame interrupt's vector table ($5B00-$5C00, jump at $5C5C), the grid's tilemap ($6000), the tile patterns ($7400)
 *   $8000-$dfff  the program: code, data, the stack down from $dff0
 *   $e000-$ffff  the window: one of the pages below (far_map)
 *   the stack is in bank 5, below $6000 (Makefile: REGISTER_SP), above the scan buffer
 *
 * The window is a single 8K page, so a pointer into it is only good until the next far_map(): code
 * copies what it needs into main memory first (ent_get, dir_path...). esxDOS calls may read or write
 * straight into the window. Page numbers are 8K pages (NextReg $57); 28 and up are free for a NEX
 * (the same range rockfall and candycrisis use).
 *
 *   28-35   entry table, set A      128 entries of 64 bytes per page
 *   36-43   entry table, set B      the table "cur" shows is one of these, the rescan "nxt" the other
 *   84-91   folders, set A          4 pages of 8.3 paths (256 of 32 bytes), then 4 of long names (offsets, then text)
 *   92-95, 75-78  folders, set B    the same: the order is the table dpgs in main.c
 *   46      view                    the filtered, sorted list (2K), then the folders' alphabetical ranks (2K), scratch (4K)
 *   44, 45  launch history          records of 11 bytes, 512 to a page (1024 games)
 *   54      launch history hash     2048 slots (4K); the upper 4K: the thumbnail cache's tables (shelf.h, CT_)
 *   47-50   atlas titles            256 per page, 32 bytes each
 *   51      atlas stamps and title hashes
 *   52      atlas hash table
 *   53      sort keys (4K), order and merge scratch (2K each)
 *   57      the saved system variables (at 7680; rt_start)
 *   58      the .bmp files the dialog offers: 100 records of 80 bytes (46 path, 28 shown name)
 *   59-73   customisations (shelf.cus): up to 1024 records of 111 bytes, 73 to a page
 *   74      their hash table (2048 slots)
 *   56      the edit dialog's two pictures kept aside while it is open: the game's own as it was, and the server's (main.c, st_undo)
 *   55      the network pass's receive buffer (src/ovl3.c; mapped at $2000, with zxnet's text buffers above it)
 *   79      its list of games that want a picture (mapped at $0000)
 *   80      (bank 40) tile patterns, loaded from the NEX file, copied to bank 5 at start-up, then src/pick.c (assembled for
 *           $E000 by CRT_ORG_BANK_40_L); 81 the importer (src/ovl2.c)
 *   82      (bank 41) the network overlay (src/ovl3.c, zxnet: assembled for $E000 by CRT_ORG_BANK_41_L); 83 the overlay (src/ovl.c)
 *
 * Nothing is above page 95: a 1 MB Next has 768K for programs, pages 0-95 (the NEX header says so: RAM required = 0).
 * Pages from 96 up are only borrowed from NextZXOS (IDE_BANK), for the thumbnail cache (src/cache.asm), and given back before
 * a launch; a 1 MB Next has none to lend.
 */
#ifndef FAR_H
#define FAR_H
#include <stdint.h>
#include <arch/zxn.h>

#define FAR_WIN ((uint8_t *)0xe000)
#define NR_MMU7 0x57

#define PG_ENT_A 28
#define PG_ENT_B 36
#define PG_IDX 46
#define PG_STATE 44 /* 44, 45 */
#define PG_ART_T 47
#define PG_ART_S 51
#define PG_ART_H 52
#define PG_KEY 53
#define PG_STATEH 54
#define PG_CUS 57
#define PG_CUSR 59 /* 59-73: the customisation records, 73 to a page */
#define PG_CUSH 74 /* their hash table */
#define PG_PICS 58
#define PG_PICK 80 /* src/pick.c, after the tile patterns */

/* Always writes the register: an esxDOS call is not trusted to leave MMU7 alone, and an OUT is cheap. */
void far_map(uint8_t p) __z88dk_fastcall;

void far_init(void); /* remember the page that was in the window */
void far_done(void); /* put it back: before handing over to another program */

#endif
