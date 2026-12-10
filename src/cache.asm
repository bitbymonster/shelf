; The thumbnail cache's pages: borrowed from NextZXOS and given back (the rest of the cache is in src/ovl2.asm). Only needed at
; start-up and at a launch, so it lives with the network overlay in bank 41's lower half (page PG_NET in main.c, assembled for
; $E000 and mapped over the far window while it runs).
SECTION BANK_41_L

defc PG_CACHE_T = 54 ; shelf.h: the tables, reached at $2000 through MMU1
defc T_PG = $3c00    ; CT_PG: the pages
defc T_NPG = $3c80   ; CT_NPG
defc T_HAND = $3c82  ; CT_HAND
defc T_REC = $3000   ; CT_REC

; void ov_cache(uint8_t on) __z88dk_fastcall: on, borrow pages from NextZXOS (empty cache); off, give them all back. NextZXOS hands
; out its highest free page first: only pages from 96 up are kept (Shelf's own are below, far.h), each lower than the last (JNext's
; stub answers every call with the same made-up page); the first one that is not ends it, and goes back if it is below 96.
PUBLIC _ov_cache
_ov_cache:
    nextreg $51,PG_CACHE_T
    ld a,l
    or a
    jr z,cache_off
    ld hl,T_REC         ; nothing cached
    ld de,T_REC+1
    ld bc,$07ff
    ld (hl),$ff
    ldir
    ex de,hl            ; HL = T_SLOT
    ld d,h
    ld e,l
    inc de
    ld bc,$03ff
    ld (hl),0
    ldir
    ld bc,$ff00         ; B = the last page, C = how many
cache_alloc:
    ld a,c
    cp 128              ; CACHE_PAGES
    jr z,cache_set
    nextreg $51,$ff
    push bc
    ld hl,1             ; rc_bank_alloc
    call _ov_bank
    pop bc
    ld a,l
    cp b
    jr nc,cache_end     ; none left (or the same one again)
    cp 96
    jr c,cache_back
    ld b,a
    nextreg $51,PG_CACHE_T
    ld hl,T_PG
    ld a,c
    add hl,a
    ld (hl),b
    inc c
    jr cache_alloc
cache_back:
    ld h,a              ; rc_bank_free
    ld l,3
    push bc
    call _ov_bank
    pop bc
cache_end:
    nextreg $51,PG_CACHE_T
cache_set:
    ld a,c
    ld (T_NPG),a
    ld hl,0
    ld (T_HAND),hl
    nextreg $51,$ff
    ret
cache_off:
    ld c,0
cache_free:
    ld a,(T_NPG)
    cp c
    jr z,cache_done
    ld hl,T_PG
    ld a,c
    add hl,a
    ld h,(hl)           ; rc_bank_free
    ld l,3
    nextreg $51,$ff
    push bc
    call _ov_bank
    pop bc
    nextreg $51,PG_CACHE_T
    inc c
    jr cache_free
cache_done:
    ld c,0
    jr cache_set

; uint8_t ov_bank(uint16_t hl) __z88dk_fastcall: NextZXOS's IDE_BANK ($01BD) through M_P3DOS ($94), for 8K pages of ZX memory.
; L = the reason (1 allocate, 3 free), H = the page to free. Returns the page allocated, or $FF if the call failed (Fc = 0).
; The call's parameters go in the alternate registers (NEXT-API: M_P3DOS). The system variables must be in place: not while the
; frame interrupt's table covers them (main.c calls ov_cache before rt_start and after rt_stop). JNext's stub, which has no
; M_P3DOS, answers with Fc = 1 and E unchanged ($BD): ov_cache sees the same page twice and stops.
PUBLIC _ov_bank
_ov_bank:
    push ix
    push iy
    ld e,h      ; E = the page (rc_bank_free)
    ld h,0      ; H = rc_banktype_zx, L = the reason
    exx
    ld de,$01bd ; IDE_BANK
    ld c,7
    rst 8
    defb $94    ; M_P3DOS
    pop iy
    pop ix
    ld l,$ff
    ret nc
    ld l,e
    ret
