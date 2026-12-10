; The importer's inner loop (src/ovl2.c imp_step): add the pixels of a chunk of one source row to the output columns' sums.
; Each pixel adds (colour >> 2) to three 16-bit sums, in the order of a BMP's bytes: blue, green, red. The sums for an output
; column are 6 bytes; imp_cx says how many source pixels go to each output column. State, in main.c: imp_a_ap (the sums of the
; current column), imp_a_cx (the next imp_cx entry), imp_a_gl (pixels still to come for this column). Kept in the overlay's bank,
; so it must not touch the far window. It does not use IX or IY; the alternate registers are not used either.
SECTION BANK_40_H

PUBLIC _imp_acc
EXTERN _imp_a_src
EXTERN _imp_a_n
EXTERN _imp_a_bpp
EXTERN _imp_a_ap
EXTERN _imp_a_cx
EXTERN _imp_a_gl

defc PAL = 0x5300 ; the palette, as planes of 256: red, green, blue

_imp_acc:
    ld a,(_imp_a_n)
    or a
    ret z
    ld b,a
    ld a,(_imp_a_gl)
    ld c,a
    ld de,(_imp_a_src)
    ld a,(_imp_a_bpp)
    cp 1
    jp z,acc8
    cp 4
    jp z,acc32

acc24:
    ld a,c
    or a
    call z,adv
    dec c
    ld hl,(_imp_a_ap)
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,ca1
    inc (hl)
ca1:
    inc hl
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,ca2
    inc (hl)
ca2:
    inc hl
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,ca3
    inc (hl)
ca3:
    inc hl
    djnz acc24
    jp done

acc32:
    ld a,c
    or a
    call z,adv
    dec c
    ld hl,(_imp_a_ap)
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,cb1
    inc (hl)
cb1:
    inc hl
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,cb2
    inc (hl)
cb2:
    inc hl
    ld a,(de)
    inc de
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,cb3
    inc (hl)
cb3:
    inc hl
    inc de
    djnz acc32
    jp done

acc8:
    ld a,c
    or a
    call z,adv
    dec c
    ld a,(de)
    inc de
    push de
    ld e,a
    ld hl,(_imp_a_ap)
    ld d,(PAL / 256) + 2
    ld a,(de)
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,p1
    inc (hl)
p1:
    inc hl
    ld d,(PAL / 256) + 1
    ld a,(de)
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,p2
    inc (hl)
p2:
    inc hl
    ld d,(PAL / 256)
    ld a,(de)
    srl a
    srl a
    add a,(hl)
    ld (hl),a
    inc hl
    jr nc,p3
    inc (hl)
p3:
    inc hl
    pop de
    djnz acc8

done:
    ld a,c
    ld (_imp_a_gl),a
    ret

; the next output column that has source pixels: C is its count. DE is kept.
adv:
    push de
adv1:
    ld hl,(_imp_a_cx)
    ld c,(hl)
    inc hl
    ld (_imp_a_cx),hl
    ld hl,(_imp_a_ap)
    ld de,6
    add hl,de
    ld (_imp_a_ap),hl
    ld a,c
    or a
    jr z,adv1
    pop de
    ret

; void ov_tr(uint8_t *d) __z88dk_fastcall: the picture in ART_THUMB ($4000: 36 rows of 72 bytes) to d, by column (72 of 36),
; which is how Layer 2 holds it.
PUBLIC _ov_tr
_ov_tr:
    ex de,hl
    ld hl,$4000
    ld c,72
tr_col:
    push hl
    ld b,36
tr_row:
    ld a,(hl)
    ld (de),a
    inc de
    ld a,72
    add hl,a
    djnz tr_row
    pop hl
    inc hl
    dec c
    jr nz,tr_col
    ret

; void ov_cols(uint8_t *src, uint16_t x, uint16_t y) __z88dk_callee: 72 columns of 36 bytes from src onto Layer 2, the first at
; (x, y). Layer 2 is paged in at MMU0 a column at a time (32 columns to a page, from page 18: video.h) and the ROM put back.
PUBLIC _ov_cols
_ov_cols:
    pop hl          ; the return address
    pop de          ; src
    pop bc          ; x
    ex (sp),hl      ; L = y
    ld h,72         ; columns to go
cols_next:
    push bc
    push hl
    ld a,c          ; the page: 18 + x / 32
    and $e0
    or b
    rlca
    rlca
    rlca
    add a,18
    nextreg $50,a
    ld a,c
    and 31
    ld h,a          ; HL = (x % 32) * 256 + y
    ex de,hl
    ld bc,36
    ldir
    ex de,hl        ; DE = the next column of src
    pop hl
    pop bc
    inc bc
    dec h
    jr nz,cols_next
    nextreg $50,$ff
    ret

; ---- the thumbnail cache's bookkeeping (shelf.h: the tables, in page PG_CACHE_T, reached at $2000 through MMU1; src/cache.asm
; borrows the pages) ----
defc PG_CACHE_T = 54
defc T_REC = $3000   ; CT_REC: atlas record -> slot ($FFFF: none)
defc T_SLOT = $3800  ; CT_SLOT: slot -> the record it was last given
defc T_PG = $3c00    ; CT_PG: the pages
defc T_NPG = $3c80   ; CT_NPG
defc T_HAND = $3c82  ; CT_HAND: the slot to fill next

; uint8_t *ov_look(uint16_t a) __z88dk_fastcall: atlas record a's copy, with its page at MMU1; 0 if it has none (MMU1 back to ROM).
PUBLIC _ov_look
_ov_look:
    nextreg $51,PG_CACHE_T
    add hl,hl
    ld a,h
    add a,T_REC/256
    ld h,a
    ld e,(hl)
    inc hl
    ld d,(hl)           ; DE = the slot
    ld a,d
    inc a
    jr nz,slot_addr
look_none:
    nextreg $51,$ff
    ld hl,0
    ret
slot_addr:              ; DE = a slot, the tables at MMU1: its page to MMU1, HL = its address
    ld a,e
    and 3
    inc a
    ld b,a
    srl d
    rr e
    srl d
    rr e
    ld hl,T_PG
    add hl,de
    ld a,(hl)
    nextreg $51,a
    ld hl,$2000-$0a20   ; + (slot % 4) * ART_BYTES
    ld de,$0a20
slot_mul:
    add hl,de
    djnz slot_mul
    ret

; uint8_t *ov_claim(uint16_t a) __z88dk_fastcall: the next slot in turn becomes record a's (whatever it held is forgotten), its page
; at MMU1; 0 if there is no cache (MMU1 back to ROM).
PUBLIC _ov_claim
_ov_claim:
    nextreg $51,PG_CACHE_T
    ld a,(T_NPG)
    or a
    jr z,look_none
    ld c,a              ; C = pages
    push hl             ; a
    ld de,(T_HAND)      ; DE = the slot
    ld h,d
    ld l,e
    inc hl
    ld a,e
    and 3
    cp 2
    jr nz,claim_hand    ; the next in this page
    inc hl              ; the next page's first, or back to the start
    ld b,h
    ld a,l
    srl b
    rra
    srl b
    rra
    cp c
    jr c,claim_hand
    ld hl,0
claim_hand:
    ld (T_HAND),hl
    ld h,d              ; the slot's record: a, and the old one (in DE for now)
    ld l,e
    add hl,hl
    ld a,h
    add a,T_SLOT/256
    ld h,a
    pop bc              ; BC = a
    push de             ; the slot
    ld e,(hl)
    ld (hl),c
    inc hl
    ld d,(hl)
    ld (hl),b
    ex de,hl            ; the old record's entry, if it still names this slot, goes
    add hl,hl
    ld a,h
    add a,T_REC/256
    ld h,a
    pop de
    ld a,(hl)
    cp e
    jr nz,claim_rec
    inc hl
    ld a,(hl)
    dec hl
    cp d
    jr nz,claim_rec
    ld (hl),$ff
    inc hl
    ld (hl),$ff
claim_rec:
    ld h,b              ; a's entry: this slot
    ld l,c
    add hl,hl
    ld a,h
    add a,T_REC/256
    ld h,a
    ld (hl),e
    inc hl
    ld (hl),d
    jr slot_addr
