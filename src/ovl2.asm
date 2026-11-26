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
