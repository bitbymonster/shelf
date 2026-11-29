# z88dk compiler bugs seen while building Shelf

Shelf is built with z88dk 2.4 (`zcc v23854-4d530b6eb7-20251002`, `+zxn -clib=sdcc_iy -SO3`, its `z88dk-zsdcc`). Wrong code from the
compiler has cost us time more than once. This file says what is known so that someone can fix the compiler rather than keep working
round it. A session picking this up should start with bug 1: it is understood, reproduced in five lines, and the fix is one condition.

## 1. A peephole rule at -SO3 reads a register after overwriting it (found, minimised, fix proposed)

**Symptom in Shelf:** in the edit dialog the highlight and the hint line stopped following UP/DOWN (fixed in Shelf by
`dirty_of[]` in `src/ovl.c`, commit cd4cbd7; the test that catches it is `test/ui_tests.py`).

**The C that broke** (`docs/z88dk-peephole-bug/rep.c`):

```c
uint8_t dirty;
void focus_moved(uint8_t o, uint8_t f)
{
    dirty |= (o == 5 ? 64 : 1 << o) | (f == 5 ? 64 : 1 << f) | 32;
}
```

Expected: `dirty |= bit(o) | bit(f) | 32`. At `-SO3` the whole right-hand side is lost: the code is `ld a,(_dirty) / or a,a / ld (_dirty),a`.
At `-SO2` and below it is right.

**Where it comes from.** `zcc -SO3` runs `z88dk-zsdcc ... --peep-file libsrc/_DEVELOPMENT/sdcc_peeph.3`. sdcc's own output is correct;
the damage is done by z88dk's extra rules in `sdcc_peeph.3` (about 25,000 lines more than `sdcc_peeph.2`, headed "Z88DK SPECULATIVE
SUBSTITUTIONS APPLIED TO SDCC FOR #9477"). `docs/z88dk-peephole-bug/bisect.py` bisects those rules for a given preprocessed file (`zcc
+zxn -clib=sdcc_iy -E rep.c -o rep.i`, then run it beside `rep.i` with z88dk's `bin` on PATH): of 1699 extra rules, two are needed to
show the bug, and the second one is wrong.

Raw sdcc output for the tail of the function:

```
	ld	a, l
	or	a, e
	or	a, #0x20
	ld	c, a
	ld	a, (_dirty)
	or	a, c
	ld	(#_dirty), a
```

`z88dk-430a` (`%4 a,%1 / ld a,%2 / or a,%3` → `ld a,%2 / or a,%3`, dropping an instruction whose result `ld a` overwrites) is fine
by itself and removes the `ld a, l / or a, e / or a, #0x20` part's dependence. The fault is `z88dk-606e`:

```
replace restart {
	ld	%1,%2
	ld	a, %3
	or	a,%1
} by {
	ld	a, %3
	or	a,%2
	ld	%1,%2
	; peephole z88dk-606e
} if canAssign(%2 '(hl)'), notSame(%1 'a'), operandsNotRelated(%1 %3)
```

It moves `ld %1,%2` after `ld a,%3` and reads `%2` instead of `%1`. That is only valid if `%2` is not `a`, because `ld a,%3` has
just overwritten it. Here `%1` is `c`, `%2` is `a` and `%3` is `(_dirty)`, so `ld c,a / ld a,(_dirty) / or a,c` becomes
`ld a,(_dirty) / or a,a / ld c,a`: the old A is gone.

**Proposed fix:** add `notSame(%2 'a')` to that rule's condition:

```
} if canAssign(%2 '(hl)'), notSame(%1 'a'), notSame(%2 'a'), operandsNotRelated(%1 %3)
```

I checked this on the five-line case only (with a patched copy of `sdcc_peeph.3`, `--peep-file`): the output is then
correct. The fuller check, not done, is to build Shelf with the patched file and compare the assembly with the unpatched build:
every difference should be a fixed miscompile (and the build must still fit; code size is tight).

`sdcc_peeph.3` looks generated (rules carry ids like `z88dk-606e`), so the real fix is wherever the rules are generated or verified
upstream. The z88dk in `~/Developer/specnext/z88dk-2.4` is a release tree, not a git checkout: to propose a change, clone
https://github.com/z88dk/z88dk and look for how `sdcc_peeph.3` is made.

**Why this matters beyond one line:** 1699 rules of this kind are applied to every `-SO3` build. If one has a missing condition,
others may. A way to find them: build with the real peephole file and with `sdcc_peeph.2` (or none) and compare behaviour or
assembly across Shelf's sources (`src/*.c`, `lib/zxnet/zxnet.c`); or write a small checker that, for each rule, instantiates the
pattern with every register/operand combination its conditions allow and checks that the two sequences do the same thing on the Z80
(registers, flags that are live, memory). The rule above fails exactly that kind of check at `%2 = a`.

## 2. Other things seen (not understood, not minimised)

- `docs/RESEARCH.md` §13 ("Gotcha, not understood"): driving `sprite()` from a loop over small const tables drew garbage; the same
  call with literal arguments worked. Shelf unrolled it. Worth re-testing against the peephole file: it may be the same family.
- sdcc prints `warning 110: conditional flow changed by optimizer: so said EVELYN the modified DOG` for `src/ovl.c` line 74 (in
  `dlg_draw`: the `for (i = 0; i < 22; i++) tm_clear_rect(...)` loop that clears the dialog). Not investigated; the code there works.
- `for (uint8_t i = 0; i < 256; i++)` never ends: that is the C's fault (a uint8_t is never 256), not the compiler's. Listed because
  it looks like a compiler bug at first.

## Workarounds in use

- Code that must be right is written without the pattern that broke (`dirty_of[]`), with a comment pointing here.
- `test/ui_tests.py` (`make test`) catches wrong screen behaviour; add a test for anything else that breaks this way.
- Switching Shelf to `-SO2` would avoid bug 1 entirely, at a cost in code size that the resident program (about 500 bytes free) and
  the overlays cannot easily absorb: not done.
