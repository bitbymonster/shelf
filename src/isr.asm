; Shelf's frame interrupt, in classic IM2: with I = $5B the CPU reads a vector from $5B00-$5C00 and jumps
; to the address stored there. All 257 bytes are $5C, so every vector leads to $5C5C, where isr_start
; puts a "jp isr_entry". That is in the ULA's bitmap, which Shelf's display never shows (ULA output off).

SECTION code_user

PUBLIC _isr_start
PUBLIC _isr_stop
PUBLIC _far_map
EXTERN _rt_tick

defc VEC_TABLE = 0x5b00
defc VEC_JUMP = 0x5c5c

_isr_start:
    di
    ld a,i
    ld (saved_i),a
    ld hl,VEC_TABLE
    ld de,VEC_TABLE+1
    ld bc,256
    ld (hl),0x5c
    ldir
    ld a,0xc3
    ld (VEC_JUMP),a
    ld hl,isr_entry
    ld (VEC_JUMP+1),hl
    ld a,0x5b
    ld i,a
    im 2
    ei
    ret

_isr_stop:
    di
    im 1
    ld a,(saved_i)
    ld i,a
    ret

isr_entry:
    push af
    push bc
    push de
    push hl
    push ix
    push iy
    exx
    ex af,af'
    push af
    push bc
    push de
    push hl
    call _rt_tick
    pop hl
    pop de
    pop bc
    pop af
    ex af,af'
    exx
    pop iy
    pop ix
    pop hl
    pop de
    pop bc
    pop af
    ei
    reti

saved_i: defb 0

; void far_map(uint8_t page) __z88dk_fastcall: page into the window (MMU7). A call is five bytes where a call of
; ZXN_WRITE_REG is nine or ten, and there are a hundred of them.
_far_map:
    ld a,l
    nextreg 0x57,a
    ret
