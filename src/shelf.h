/* What Shelf's main program and its overlay (ovl.c) share. */
#ifndef SHELF_H
#define SHELF_H
#include <stdint.h>

#define LFN_SHOW 30 /* columns of the long name the 32-column screen has room for */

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
#define K_FIRE 0x0010u     /* joystick fire (B0 bit 4 is the "." key, which is masked out) */

/* A game's customisation (shelf.cus): the panel colour, the picture's window, its own name. */
struct cus {
    uint32_t key;
    uint8_t colour; /* 0-7, an index into panel_col */
    uint8_t crop;   /* 0 = the middle; 1-17 = the window's place, from the top of the picture to the bottom */
    char name[LFN_SHOW + 1];
};

#define ec (*(struct cus *)0x5120)  /* 37: the edit dialog's working copy of a customisation */
#define etitle ((char *)0x5180)     /* 32: the game's own title */
#define ART_W 72
#define ART_H 36
#define ART_THUMB ((uint8_t *)0x4000) /* 2592 bytes: the picture being shown */

extern const uint8_t panel_col[8][2]; /* a panel's colour, and when selected */
extern uint8_t edit_field, edit_pos, edit_art, edit_cropped, dlg_y; /* the dialog's state (main.c) */

#endif
