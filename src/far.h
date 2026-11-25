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
 *   44, 54  folders: 8.3 paths     set A, set B: 255 paths of 32 bytes, then the count
 *   55, 56  folders: long names     set A, set B: offsets, then a pool of long paths
 *   45      view                    the filtered, sorted list (2K)
 *   46      launch history          records of 9 bytes, then a 1024-slot hash table over them (at 5120)
 *   47-50   atlas titles            256 per page, 32 bytes each
 *   51      atlas stamps and title hashes
 *   52      atlas hash table
 *   53      sort keys (4K), order and merge scratch (2K each)
 *   57      the saved system variables (at 7680; rt_start)
 *   84-98   customisations (shelf.cus): up to 1024 records of 111 bytes, 73 to a page
 *   99      their hash table (2048 slots)
 *   58      the .bmp files the dialog offers: 100 records of 80 bytes (46 path, 28 shown name)
 *   80, 81  (bank 40) tile patterns, loaded from the NEX file, copied to bank 5 at start-up
 */
#ifndef FAR_H
#define FAR_H
#include <stdint.h>
#include <arch/zxn.h>

#define FAR_WIN ((uint8_t *)0xe000)
#define NR_MMU7 0x57

#define PG_ENT_A 28
#define PG_ENT_B 36
#define PG_DIRS 44
#define PG_DIRS_B 54
#define PG_POOL 55
#define PG_POOL_B 56
#define PG_IDX 45
#define PG_STATE 46
#define PG_ART_T 47
#define PG_ART_S 51
#define PG_ART_H 52
#define PG_KEY 53
#define PG_CUS 57
#define PG_CUSR 84 /* 84-98: the customisation records, 73 to a page */
#define PG_CUSH 99 /* their hash table */
#define PG_PICS 58

/* Always writes the register: an esxDOS call is not trusted to leave MMU7 alone, and an OUT is cheap. */
#define far_map(p) ZXN_WRITE_REG(NR_MMU7, (p))

void far_init(void); /* remember the page that was in the window */
void far_done(void); /* put it back: before handing over to another program */

#endif
