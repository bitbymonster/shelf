# Shelf: research notes (2026-11-24)

> Written at the start of the project, before Shelf was built: background, not documentation. Some of it is out of date (it
> says nothing has run on hardware; Shelf has). The README says what Shelf does now.

Sources: the `sn-complete-26` distro (`src/asm/nexload/nexload.asm`, `docs/dotcommands/run.md`,
`docs/nextzxos/NextZXOS_and_esxDOS_APIs.pdf`, `nextzxos/autoexec.1st`), the Next wiki NEX pages,
and JNext's docs. "Verified" means seen in source or run in JNext; **nothing here has been run
on hardware yet.**

## 1. Handover: how Shelf launches things

**Launch with `M_EXECCMD` ($8F) and the string `run FILE`.** `M_EXECCMD` runs a dot command from
a program. The distro ships `.run` (`dot/RUN`, docs in `docs/dotcommands/run.md`), which
identifies and launches **bas, dot, nex, o, p, sna, snx, tap, z80**. So one call covers every
file type. `-r` keeps the current directory; `-N` picks the Nth match; the PATH comes from
`/sys/env.cfg`.

- For NEX, `.run` ends in `.nexload` (`src/asm/nexload`). nexload resets the machine state,
  streams the banks in, then jumps to the NEX entry point with `rst $20`. **There is no
  return path.** Shelf is overwritten. If the NEX header PC is 0 it returns to BASIC.
- For TAP/TZX, `.run` only *mounts* the tape; the user then types `LOAD "t:": LOAD ""`.
  That is not a one-shot launch. Plan for a small helper (an autoexec-style BASIC stub)
  when TAP support is added. NEX-only v1 is unaffected.
- `M_EXECCMD` "cannot be used from within another dot command". Shelf is a NEX, so fine.
- Calls need the ROM paged at 0x0000-0x3FFF, DivMMC automap on, and name/buffers above
  0x4000 (rockfall's `src/file.c` has the full dance when a program takes over the machine).
  A plain z88dk NEX that leaves NextZXOS's memory map alone needs none of it, as the spike shows.
- JNext's esxDOS stub implements `M_EXECCMD` only for `RUN <sibling>.nex`, so the spike works
  there and is a real check of the call, but not of `.run`'s search/mount logic.

**Consequence: no playtime.** Shelf is gone once a NEX starts, and most NEX files never exit
cleanly (the user resets). Track *last launched* and *launch count* only. Write state **before**
calling `M_EXECCMD`.

**Getting back to Shelf = reset.** After reset NextZXOS boots and runs
`c:/nextzxos/autoexec.bas` (user-customisable, see `docs/guides/NextZXOS.gde`). Putting a
`.run shelf.nex` (or `.nexload`) line there makes Shelf the first thing after every reset.
The return trip is therefore: reset, NextZXOS boot, Shelf's own startup. Only the last part is ours.

## 2. NEX format facts relevant to Shelf

(V1.2 from nexload.asm and the wiki; V1.3 is only parsed by Ped7g's nexload2, not the distro's.)

- 512-byte header. `"Next"` at 0, version string at 4, bank count at 9, **loading-screen flags
  at 10**, border at 11, SP at 12, PC at 14, bank-present bytes at 18..129 (index = bank number).
- Flag bits at byte 10: 1 = Layer2 256x192, 2 = ULA, 4 = LoRes, 8 = HiRes, 16 = HiColour,
  128 = no palette. (V1.3: 64 = "flags-2 at offset 152 selects the screen", where 1 = Layer2
  320x256x8 and 2 = 640x256x4, 3 = tilemap.)
- After the header, in this order: palette (512 bytes, 9-bit RGB as two bytes per entry; only
  present for Layer2/LoRes unless bit 128 is set. nexload.asm skips it for ULA/HiRes/HiColour),
  then screens in bit order: Layer2 49152, ULA 6912, LoRes 12288, HiRes 12288, HiColour 12288,
  then banks 5, 2, 0, 1, 3, 4, 6...111 (16 KB each).
- So **a loading screen can be read alone** with one seek and read: no need to load the NEX.
  This is the basis for automatic thumbnails. (The wiki does not document it explicitly; it
  follows from the fixed layout, and from nexload.asm.)
- V1.3 adds a CRC-32C at offset 508 and a bank-data offset at 144. Shelf's own NEX should avoid
  needing V1.3 so the stock `.nexload` can start it.

## 3. Directory scanning (startup speed and change detection)

- `F_OPENDIR` ($A3) / `F_READDIR` ($A4) return per entry: attribute byte, name (8.3 or LFN or
  both, via the access mode), **MS-DOS timestamp, datestamp, and size**. No need to open files
  to detect changes: key each cache record on path + size + date/time.
- NextZXOS v2.07+ can **sort and filter inside `F_OPENDIR`** (by LFN, short name, date, size;
  exclude dirs/files/hidden; wildcard). Handy for a first-run scan, not needed for the cache.
- `F_STAT` ($AC) gives the same fields for one file: use it to verify a file still exists just
  before launching.
- `M_GETDATE` ($8E) reads the RTC and returns carry set when there is none. Not every Next has
  an RTC module. **Do not make "last launched" depend on it:** keep a monotonically increasing
  launch counter alongside, and sort on that; show real dates only when an RTC exists.
- Directory entries come through the esxDOS API (`RST $08`), so a scan costs one call per entry.
  Reading many small files (headers, thumbnails) is far more expensive than reading one big
  file, hence the single-file index and single-file art atlas in the design.

## 4. Toolchain on this machine

- z88dk 2.4 at `~/Developer/specnext/z88dk-2.4` (`+zxn -clib=sdcc_iy`, as rockfall and
  rainbowislands use). The `esxdos.h` wrappers exist for everything above
  (`esx_m_execcmd`, `esx_f_opendir_ex`, `esx_f_readdir`, `esx_f_stat`, `esx_m_getdate`).
- JNext at `/Applications/jnext.app` is the test emulator; `--esxdos-stub --esxdos-stub-root DIR`
  serves a host folder to a directly loaded NEX. CSpect is also installed. The distro's
  NextZXOS loader source is sjasmplus; sjasmplus is not installed.

## 5. Spike result

`src/main.c` lists `*.NEX` in the current directory, selects with Q/A, and on ENTER calls
`M_EXECCMD("run FILE")`. In JNext (headless, `make run` equivalent) it listed `BORDER.NEX` and
launching it replaced Shelf with the dummy game's red screen. **Not yet checked on hardware,
and not checked against the real `.run`.**

## 6. Open questions for hardware

1. Does `M_EXECCMD` + `run x.nex` work from a NEX on a real NextZXOS (cwd handling, error codes)?
2. How long from reset to Shelf's first frame with `autoexec.bas` starting it?
3. Cost of `F_READDIR` per entry on a real SD card (decides whether a cached index is even needed
   for small libraries, though it surely is for large ones).
4. Does `.run` find files outside the cwd without PATH set up? (Shelf can always pass full paths.)

## 7. Round 2 findings (long names, subdirectories, keys)

- **Long names:** `F_OPENDIR` access mode `$18` (LFN and short) makes `F_READDIR` return
  `attr, long name\0, short name\0, time, date, size`. Shelf shows the long name (as the Browser
  does) and launches by the 8.3 name, which never needs quoting. `ESX_DIR_USE_LFN` in z88dk is
  not used; the raw mode byte is.
- **Subdirectories:** breadth-first scan of a queue of directories (short paths, depth <= 4,
  <= 24 directories, <= 64 entries for now). A directory's handle is closed before moving on,
  so few handles are open at once.
- **Launching from a subdirectory:** `F_CHDIR` to the file's directory, then `run NAME`
  (`.run` always looks in the current directory first). JNext's stub cannot show this: it
  has no short names for long host names and resolves `run` against the loaded NEX's folder,
  so launching from a subfolder fails there; the root works. **Needs hardware.**
- **shelf.nex** is left out of the list by name wherever it is found.
- **Extended keys:** NR `$B0` bits 7..0 = `;` `"` `,` `.` UP DOWN LEFT RIGHT; NR `$B1` bits 7..0 =
  DELETE EDIT BREAK INV-VIDEO TRUE-VIDEO GRAPH CAPS-LOCK EXTEND (active high; from the FPGA's
  `zxnext.vhd`). Setting NR `$68` bit 4 stops these keys also pressing classic matrix keys
  (checked in JNext: with it set, DOWN reads `ext=0004` and `in_inkey()` stays 0), so letters
  are free for filtering. Shelf restores NR `$68` before launching.
- **Interrupts:** see §17: Shelf runs its own IM2 frame interrupt (keys, scroll, selection frame) and
  puts the ROM's IM1 back before `M_EXECCMD`.
- **Testing in JNext:** `test/nav.jds` drives it with `press "ext:down"`; scripts need ~700
  frames before the NEX is up, and a screenshot in the same rule as `exit` is discarded.
  Run `make test/games/BORDER.NEX` first (it also creates the fixtures).

## 8. Cache index (round 3)

**What the cache can and can't save.** I'd hoped to skip unchanged directories by comparing their
mtimes. That doesn't work: F_STAT of a directory fails (`esx_einval`, measured on NextZXOS, see
jnext GH #301), and a parent's mtime only changes when its direct children do, so a changed
grandchild can't be detected without reading the child. Every directory has to be read on every
start, so the cache doesn't cut scan time. What it gives is an instant first screen (one 4 KB
read), with the real scan running behind it, and a file that later per-item state (favourites,
last launched) can live in.

**Design (src/main.c).**
- `shelf.idx` is in the folder Shelf started from: magic "SHLF", `sizeof(struct lib)`, then the
  whole struct (dirs, depth, entries) as one block. A bad or missing file just means rescan.
- Start: load the cache and draw it, then rescan one directory per main-loop turn into `nxt`
  (keys stay live). When done, if `nxt` differs from `cur` (memcmp; both zeroed before filling)
  swap, keep the same item selected, and write the file. Unchanged means no write at all, which
  shrinks the window in which a reset can hit a FAT write.
- BREAK forces a rescan.
- Before handover the file is checked with F_STAT; if gone, rescan instead of launching.
- A failed launch could leave the cwd in a subfolder, so Shelf records its start folder with
  F_GETCWD and returns to it (also before writing the cache).
- Needs `--esxdos-stub-writable` in JNext (added to `make run`).

**Tested in JNext:** first run writes a 4064-byte cache; second run reads it in one F_READ and
draws at once; a newly added file shows up and the cache is rewritten; ENTER still launches.
**Not tested:** real SD timing, F_OPEN with the create/truncate mode on NextZXOS, the "file vanished"
path, a stale-cache launch from a subfolder.

Limits: 64 entries, 24 folders; the cache is a fixed 4 KB block, so growing those changes the format
(the size check discards the old file).

## 9. Grid UI on Layer 2 + tilemap (round 4)

**Layers.** Priority `SUL` (NR $15 = %010 in bits 4:2): sprites over tilemap over Layer 2. ULA output
is off (NR $68 bit 7). Layer 2 is 320x256x8 (NR $70 = $10) from 16K bank 9 (NR $12) and is clipped
to 224 lines. In that mode memory is by column: pixel (x,y) is byte x*256+y, so a panel is one
`memset` per column; reached by paging into MMU0 (NR $50); $FF puts the ROM back. (The frame interrupt, §17, runs from $8000+ and never touches MMU0, so drawing needs no `di`.)
The tilemap is 80x32 (NR $6B = $C0), 2 bytes/cell, 4bpp tiles built at start from the z88dk system
font (pixel 1 = ink, 0 = transparent, palette group chosen by the attribute's high nibble for colour).
Map at $6000, tile definitions at $7400 (both bank 5, clear of the ULA screen and system variables
so M_EXECCMD still finds BASIC intact). An 80-column cell is 4 pixels of the 320-wide screen:
17 characters fit a 76-pixel tile and the ZX-style font stays legible.

**Layout.** 4x3 tiles of 80x64 between a 16-line header and a 16-line footer (224 total). The panel is
a Layer 2 rectangle; the thumbnail area is a tint from a hash of the name for now.

**Tested in JNext:** screenshots of the grid, 2-D cursor movement, whole-row scroll at 15 items, and
ENTER hands over (and the layers are put back: the launched program owns the screen).

**Scrolling plan (not done).** Layer 2 (NR $17, wraps at 256 in this mode), the tilemap (NR $31,
wraps at 32 rows) and sprites can all be scrolled a pixel at a time, and because both wrap, the
buffer can be a ring: only the row coming into view needs drawing, not just 32 spare lines.
The catch is that the header and footer scroll with everything else. Either they are drawn on
the ring too (wrong), or the Copper rewrites NR $17/$31 at the line where the header ends, which
is the obvious tool: a handful of copper words, with the scroll value patched each frame.

**Sprites for thumbnails (not done).** 128 sprites, 16 KB of pattern memory. A 64x48 thumbnail is 12
sprites of 16x16; at 4bpp that is 12 patterns (1.5 KB), so about 10 thumbnails on screen at once,
which is fewer than the 12 tiles in view. The upside is a 16-colour palette per sprite (palette offset),
which suits per-game art. Drawing thumbnails straight into Layer 2 has no count limit but shares one
256-colour palette. Decide when there are images to look at.

## 10. Copper: fixed header and footer, smooth scroll (round 5)

Proved in JNext: the header and footer stay put while 8 px/frame scrolling moves the grid.

**Design (src/video.c).** Content is a 256-line ring in Layer 2 and the tilemap; grid row r lives at ring
lines (r % 4) * 64, so four rows fill it and a row is drawn before it scrolls into view and not
touched while visible (src/main.c `ensure_rows`). A scroll is just two Y offsets (NR $17, NR $31).
Every frame the Copper runs this list (restart at (0,0), NR $62 = $C0):

| line | writes |
|---|---|
| 0 | NR $6E = header map, NR $31 = 0 |
| 16 | NR $6E = content map, NR $17 = NR $31 = scroll - 16 (patched each frame) |
| 208 | NR $6E = header map, NR $31 = 64 |

- **Why a second tilemap.** My first try put the header text in spare rows of the content map. It
  showed up again at the top of the content, because every ring row scrolls through the view. The
  header/footer text therefore has its own 4-row map at $5800 (inside the ULA attribute area, which is
  unused with the ULA off), switched in by NR $6E.
- **Bars are sprites.** Three 16x16 solid sprites at 8x width cover 320 px, for the header and again for
  the footer. Layer order USL (NR $15) puts the tilemap text over the sprite bars over Layer 2.
  Sprite (x,y) = Layer 2 (x,y) with "sprites over border" (NR $15 bit 1); clip NR $19 = 0,159,0,223.
- **NR $64 = 32** makes vertical line 0 the first row of the 320x256 area, so the Copper's WAIT values
  are screen lines whatever the video timing (50/60 Hz). Takes up to a frame to apply.
- **Frame sync.** Patch the two scroll values after the Copper's last wait: poll NR $1E/$1F until the
  line is past 240, then write NR $61/$60.
- Copper instruction words: WAIT = 1 | hpos[6] | vpos[9]; MOVE = 0 | reg[7] | value[8]; fed as bytes
  high first through NR $60.
- Layer 2/tilemap/sprites are put back (Copper off first) before launching: confirmed, the launched
  test program owns the whole screen.

**Not verified on hardware:** that NR $6E is honoured mid-frame (JNext does), and whether the change at
hpos 0 of a line lands before that line's first fetch (JNext shows no glitch). If hardware shows a
one-line tear at lines 16 or 208, move the WAITs to the end of the line before (vpos-1, high hpos).

**Blitter.** The newest core has one; no documentation here yet. Drawing panels is not slow so far
(a row is ~600 small memsets at 28 MHz); revisit when real thumbnails (68x34 blits per tile) are drawn.
Sprite selection frame: later, sprites are free except for the six bar sprites.

## 11. Filtering, sorting, launch history (round 6)

- **View layer:** `view[]` is a list of indices into the scanned entries; filter and sort only rebuild it,
  and the grid draws `view[]`. The selected game is kept across a refilter, resort or rescan.
- **Filter:** typed characters come from `in_inkey()` (letters are free because the cursors and DELETE
  are read from NR $B0/$B1 with NR $68 bit 4 set). Each space-separated word must be a case-insensitive
  subsequence of the title. No ranking yet; the order is the sort order.
- **Sorts:** name, recent (newest first), most played, folder; INV VIDEO reverses. Ties go by name.
- **History:** `shelf.dat` (4.3 KB: sequence number, sort order, 64 records of "folder/FILE.NEX",
  last, count), written just before handover. "Last launched" is a running sequence number, so no RTC
  is needed. Full table drops the longest-ago record.
- Tested in JNext: filter "gm 5" shows one game; TRUE VIDEO cycles the sort; BREAK clears; INV VIDEO
  reverses; launching BORDER writes shelf.dat and a later run sorts it first under "recent".
- Not done: grouping, favourites (GRAPH, EDIT), result ranking, edge-triggered key repeat (a held
  letter types once), and the 64-entry limit.

## 12. Thumbnails in Layer 2 (round 7)

**Decision: pictures go in Layer 2, not sprites** (no 128-sprite limit; sprites stay free for the
selection frame and effects).

- **Shared palette.** The Layer 2 palette is now the identity (entry n = colour RRRGGGBB = n), so a
  thumbnail pixel and a UI colour are the same kind of byte and nothing is reserved. 0xE3 is Layer 2's
  transparent colour, so `mkart.py` turns it into 0xE7.
- **Size and aspect.** 72x36 (2:1). The tool crops the band from the top (titles sit there) of the loading screen, 256x128
  from 256x192, so the scale is the same both ways (3.56x) with no squashing. 2592 bytes per game,
  stored by column to match Layer 2's 320x256 memory layout: a picture is one read and 72 copies of 36 bytes.
- **Atlas, built on the PC for now.** `tools/mkart.py` walks a folder, reads NEX loading screens
  (Layer 2 with or without the NEX palette, ULA with attributes, LoRes), box-filters and Bayer-dithers
  to RRRGGGBB. Key = file name without ".nex", 30 characters, so it does not need 8.3 short names
  (which the PC cannot compute reliably). Format is in the tool's docstring.
- **Loading.** Shelf reads the title table once (96 records max), links it to the scanned games by title,
  and reads a picture only when its tile is in view: one per main-loop turn (`art_pump`) so scrolling
  stays smooth. Selection changes repaint only the panel margins and the text, never the picture.
  Refiltering redraws the rows, so the visible pictures are read again; a small RAM cache would fix that.
- **Memory** was the surprise: the program had 2 KB of its 32 KB left. The 4 KB cache-file copy is gone
  (the file is read and written straight into `cur`), and the picture buffer and the title table live
  at $4000-$5620, the ULA bitmap, which is free while the ULA is off.
- Tested in JNext with real NEX files (truncated copies): pictures appear, survive selection moves,
  scrolling and filtering. Games with no loading screen (WingWarriors, ...) keep their tint.
- Not done: building the atlas on the Next from the files themselves (reading 128 rows of a Layer 2
  screen per game is the cost), other screen types (HiRes, HiColour, 320x256, V1.3 files), a RAM cache,
  and EDIT for per-entry customisation (panel colour, display name) - left free on purpose.

## 13. Selection frame on sprites (round 8)

- **Eight sprites, slots 0-7**, round the selected 80x64 cell: two 4x-wide bars along the top, two
  along the bottom (Y-mirrored), two 2x-tall bars down each side (X-mirrored on the right). Two small
  patterns do it all: pattern 1 is 16x16 with its top 3 rows set, pattern 2 its left 3 columns, the
  rest the transparent index 0xE3. Stretching them keeps the bars 3 pixels thick.
- **In front of / behind what.** Slots 8-13 are the header and footer bars, and a higher slot is in
  front, so a tile that is scrolling under a bar gets covered by the bar, frame and all. The tilemap
  (USL) is in front of the sprites, so the frame never touches the text. Above the screen (y < 0) a
  sprite cannot be placed, so the frame bars are hidden there.
- **Position is in grid coordinates**, not screen: the screen line is `16 + gridY - scroll`, so the frame
  moves with the grid during a scroll with no lag. Changing the selection eases the frame there
  (a third of the remaining distance per frame, at least a pixel) - a slide for free.
- **Pulse:** sprite palette entry 2 steps yellow-white-yellow every 4 frames. Frame timing for the
  non-scrolling case comes from `video_tick()`, which notices the raster line wrapping.
- **Gotcha, not understood:** driving `sprite()` from a loop over small const tables
  (x/y offsets, pattern, attribute bytes per bar) drew garbage in z88dk sdcc (bars with the wrong
  pattern and scale), although the same call with literal arguments worked. Unrolled to eight
  explicit calls. If sprite code misbehaves again, suspect that first.
- Another one: `for (uint8_t i = 0; i < 256; i++)` never ends. Pattern upload uses a 16-bit counter.
- The panel highlight (blue margins and text strip) stays; the frame sits on the 2 px gutter.

## 14. Favourites (round 9)

- **EXTEND** (NR $B1 bit 0) toggles the selected game as a favourite. It was defined but unused.
- Stored as a `fav` byte in the game's record in `shelf.dat`, written at once (not just at launch).
  The record layout grew by a byte, so an old `shelf.dat` is discarded on first run.
- The comparison puts favourites first, whatever the sort mode or reversal, then applies the sort within
  each block. Filtering still works: favourites that match stay pinned.
- A full state table never evicts a favourite while a non-favourite is available.
- Marked with a red heart badge (small dark square and a two-tile tilemap heart, `tm_heart`) in the picture's top right, drawn after
  the picture, and "* favourite" in the footer.
- Tested in JNext: toggle on two games, both pinned in name order; sort change keeps them pinned;
  toggling off returns a game to the normal order with the selection kept.

## 15. Importing .bmp sidecars on the Next (round 10)

**Decision:** pictures are imported from `Name.bmp` beside `Name.nex` into Shelf's own atlas, once. The
atlas format became "SAR2": fixed-size title and stamp tables (64 each) in front of 64 pictures stored
row by row, so Shelf and `mkart.py` share it and an import only appends a picture and then updates the
tables (the count last, so a reset mid-import loses one picture).

- **Finding sidecars.** The folder scan already reads every entry; a `.bmp` is matched to a game by long
  name, in either order (a small list holds pictures seen before their game). Each game stores the
  sidecar's time and date; the atlas stores the stamp it was imported from, so a changed `.bmp` is
  imported again. The sidecar's 8.3 name is looked up (one readdir) only when an import starts; a long
  name's short form can't be computed.
- **The importer** (`imp_start`/`imp_step`) reads 8-, 24-, 32-bit uncompressed BMPs of any size up to
  2048 square, top-down or bottom-up, in 240-byte chunks, 4 rows per step. Box filter into 72 columns of
  6-bit sums, one output row at a time, then the same Bayer dithering as the tool. Each finished row is
  written straight to the atlas: no picture-sized buffer. Visible tiles are imported first.
- **Bug found:** F_SEEK past the end of a file fails, and bottom-up BMPs deliver rows last-first. The
  first version "worked" but wrote the rows in the wrong order. A new picture's room is now written
  first (zeros, at the end of the file) and filled in place.
- **JNext:** 983 KB 24-bit (640x512), 8-bit, top-down and 72x36 files all import correctly (a red/blue
  test image has red on top for both row orders); a junk `.bmp` fails once and is not retried; a second run
  does no work and leaves the atlas byte-identical; changing a `.bmp` re-imports it.
- **Memory is the real constraint.** The program, its data and stack share the 32 KB at $8000-$FFFF, and
  this round used all but about 1.9 KB of it (BSS ends at $F84C). To fit: entries lost the sidecar name,
  folders dropped to 16 x 31 characters, launch records became 9-byte hashes, and the importer's palette
  and sums live in the spare ULA bitmap area ($4000-$57FF, now full). **A library of more than 64
  games needs a different memory plan** (a banked page for the entry tables, no second copy for
  the rescan, or both); that is the next structural job, ahead of more features.
- Not tried: hardware timing (a 983 KB BMP took about 25 s in JNext, mostly the emulated pixel loop), the
  esxDOS seek/write behaviour at the end of a file, BMP variants (RLE, 4-bit, bitfield 32-bit), an `art/` folder.

## 16. Memory plan: a banked library (round 11)

**Decision:** the program (code, a little data, the stack) stays in $8000-$DFFF and the whole library
moves into 8K pages, one of which at a time is paged into MMU slot 7 ($E000-$FFFF), the "window"
(`src/far.h`, `src/far.c`). Capacity went from 64 games and 16 folders to **1024 games and 64 folders**
(`MAX_ENTRIES`, `MAX_DIRS`), at 1000 entries about 64 KB of pages and under 2.4 KB of program data.

What candycrisis taught (`next_mem.h`) and what Shelf took from it:
- Fixed 8K page numbers from 28 up are free for a NEX (candycrisis uses 28-206, rockfall the same).
  Banks 5, 2, 0 stay as loaded; the Layer 2 pages are 18-27 as before. Pages are plentiful (the whole
  library is about 30 of them), so nothing is squeezed.
- candycrisis moves *code* into banks and calls it through stubs (`far_call.asm`). Shelf only banks *data*:
  its code is 18 KB, it fits, and a data window needs no stubs. Dropping z88dk's stdio terminal drivers
  (`-startup=31`, as candycrisis) saved 3.4 KB of code, and `REGISTER_SP=0xdff0` puts the stack below the window.
- esxDOS reads and writes go straight into the window (the divMMC sees the CPU's current mapping).
  **A transfer must not end at $10000:** a read of 8192 bytes into $E000 hung JNext; every transfer is
  now at most 4096 bytes (`ent_io`, the atlas title reads).
- `far_map()` always writes NextReg $57; it does not cache, since an esxDOS call is not trusted to
  leave MMU7 alone and an OUT costs nothing. Before a handover `far_done()` puts the original page back.

The page map (kept in `far.h`):
`28-35` entries A, `36-43` entries B, `44` folders (two sets), `45` the view, `53` sort keys + order + merge scratch,
`46` launch records, `47-50` atlas titles, `51` atlas stamps + title hashes, `52` atlas hash table.

Consequences, all in `main.c`:
- **One 64-byte record per game** holds everything about it: title, folder, favourite, launch history,
  atlas record, 8.3 name, sidecar stamp, key, title hash. The first 39 bytes (`struct skey`) are all
  sorting reads. **cur and nxt are two sets of pages**: a rescan that differs just swaps the page numbers
  (no copy), and "did it change" compares only what the scan fills in (not `fav..art`).
- **A pointer into the window is good only until the next `far_map()`.** Code copies out what it needs
  first (`ent_get`, `dir_path`). One window is enough that way; a second one (MMU1) was considered and
  rejected, because it would have to be switched back to ROM around every esxDOS call.
- **Sorting is separate from filtering.** `order[]` holds every entry sorted (a stable bottom-up merge
  sort, redone only when the sort, a favourite or the library changes); `view[]` is `order` filtered by
  the typed text, which is cheap enough for every key. Sorting 1000 entries takes about 1.2 s at 28 MHz
  (JNext, in frames); typing a filter is instant.
- **Sidecars** are paired after a folder is read, by a second read of that folder and a 16-bit title hash
  (the first design, a list of pictures seen before their game, did not scale). The atlas title table is
  searched through a hash table in its own page, so attaching 1000 games to the atlas is not 1M strcasecmps.
- The atlas is now **SAR3**: 1024 records (36 KB of tables in front of the pictures; `mkart.py` writes it
  too). The cache is `SHX3` (header, folders, then only `count` entries); the history is `SHL3` (it still
  reads `SHL2`, so existing favourites survive).
- **The program runs at 28 MHz from the start** (`video_init()` first): at 3.5 MHz the start-up sort of a big
  library took ten seconds.
- Importing no longer polls forever: `imp_idle` is set when nothing is left to import, and cleared when the
  library changes.

JNext, with `tools/mkbig.py test/big 1000` (1000 empty .nex over 6 folders): scan, sort, cache and
filter work; the earlier tests (nav, filter-sort, favourites, history, import, scroll, thumbnails
with an `mkart.py` atlas) all still pass.

**Known costs, in the order they will hurt:**
1. ~~Scanning a folder was one blocking step.~~ Done: the scan keeps its directory handle open and reads
   12 entries per main-loop pass (`scan_step`), then the same for the .bmp pairing pass.
2. ~~Sorting was ~1.6 s per change at 1000 games.~~ Done: each entry has an alphabetical `rank` (saved in
   the cache, recomputed only when the library changes: `rank_all`, one title sort, ~1.5 s), and every other
   sort compares two 16-bit keys (favourite + mode value, then rank) held with the order and scratch in one
   page (53), with no paging in the merge loop: under 35 frames (<0.7 s) in JNext. The cache is now `SHX4`.
3. ~~`attach_all` was O(games x launch records).~~ Done: the history records have a hash table (1024 slots, in
   the same page after the records), so each lookup is one probe. The scan's directory buffer moved to $5D00
   (ULA area) to pay for the code, leaving ~590 bytes of stack above the BSS (deepest use measured: ~150).


### To do (from the user)
- **Use the blitter for Layer 2 drawing** (panels, thumbnails). It needs neither source nor destination
  paged into the Z80's memory, so drawing would not touch MMU0 and could be started from the interrupt.
  The newest core has it; it is undocumented, so only when the Z80 drawing is a problem.
- **Never delay the scroll for the card.** A tile whose picture has not been read yet is drawn as a
  placeholder (the tint it already has) and filled in when the read finishes. The scroll already works
  this way for pictures; the row-draw itself (panels and text) must stay fast and card-free.
- **Realtime in the interrupt, background in the main loop.** Done: see §17.

## 17. Realtime split: a frame interrupt, and the main loop as background

**Interrupt (once per frame, `rt_tick` in main.c, entered through `src/isr.asm`).**
- Keys: reads the extended keys (edge-detected, OR-ed into `keys_new`) and the keyboard matrix
  (`scan_key`, first letter/digit/space/ENTER held, pushed into an 8-entry queue). A key pressed while
  the main loop is busy (sorting, scanning, reading the card) is no longer lost. `in_inkey()` from the
  library crashes in an interrupt under JNext, hence the own scan; the keys held when it starts (the
  ENTER that launched Shelf) are not presses.
- Scroll: steps `scroll_px` towards `scroll_to` by 8 a frame and patches the Copper, but only as far as
  the rows already drawn (`drawn[]`); otherwise it waits at that row boundary.
- Selection frame: eased towards the selected cell, sprites moved only when something changed, colour
  pulse.
- It touches only NextRegs, the Copper and sprites; no esxDOS, no Layer 2, no MMU0 (so the main loop's
  Layer 2 drawing needs no `di`), no banked window. It saves and restores the NextReg select register
  (port $243B), since the main loop may be between selecting a register and writing it.

**Main loop** (background): scanning, sorting, the card, importing, thumbnails and drawing rows.
`pump_rows()` draws the rows for the current and next scroll position, into a free ring slot only (a slot
whose row is still on screen is left alone; a row being drawn is marked `NONE16` first so the interrupt
cannot scroll to it half-drawn). Shared state is published with a short `di`/`ei` (`publish()`,
`take_keys()`); `scroll_px`, `drawn[]`, the frame targets are `volatile`.

**IM2 set-up.** Classic IM2: I = $5B, a 257-byte table of $5C at $5B00-$5C00, `jp isr_entry` at $5C5C
(ULA bitmap area, unused: ULA output is off; $5B00-$5CFF is not used by the header map, which ends at
$5A80, or by the importer). (The Next's hardware IM2 mode, NR $C0 bit 0, would need only a 32-byte table; the first attempt at it failed, but for a reason that turned out to be elsewhere (`in_inkey`), and it was not retried: classic IM2 needs nothing from the core.) `isr_stop` puts IM1 and the old I back
before a handover.

**Verified in JNext:** typing, navigation, scrolling and the frame with 15 and with 1000 games (the
frame and scroll keep moving while a sort runs); the stack stays within about 150 bytes of its top.
**Not verified on hardware:** esxDOS calls with a user IM2 interrupt running, scroll at a row boundary when
a row takes more than a frame to draw.

## 18. After the first hardware run (round 12)

Fixes from running on a real Next:

- **Centred interface.** The 224 lines of the interface sit in the middle of the 256 (`SCR_TOP` = 16 lines
  above and below), so a screen that crops the edges loses only margin. The Copper's waits and the scroll
  offset are relative to `SCR_TOP`; the margins are black sprites (slots 14-19) and the tilemap is clipped
  to the interface (NR $1B), which also stops it drawing in the margin at all.
- **Top-left corruption at start-up (probable cause).** At line 0, before the Copper's first wait, the tilemap
  still had the footer's offset from the previous frame, so its first pixels came from tilemap row 8 of the
  header map: bytes of the scan buffer at $5D00, which changes during a scan. The tilemap clip removes it.
  Not seen in JNext, so unconfirmed on hardware.
- **The frame under the footer.** The sprite clip (NR $19) is ignored with sprites over the border unless
  NR $15 bit 5 is set (sprites.vhd), so it never worked. The bars now reach the screen edge (header margin,
  header, footer, footer margin), which hides the frame wherever it strays.
- **Handing over.** `video_done` hides all 128 sprites, turns Layer 2, the tilemap and sprites off and puts
  the clips back; `video_init` also hides every sprite first.
- **Folder paths** are shown with long names ("Games/Ultima V"), kept per folder in a pool of long paths
  built during the scan (parent's long path + "/" + the folder's long name, 60 characters at most).
- **Folders:** up to 255 (the entry's folder index is a byte), no longer 64. Each set is two pages: 255 paths of
  32 bytes and the long-name pool; cache format SHX5 (the old cache is rebuilt on first run).
- **Joystick:** Kempston/MD port $1F is read in the frame interrupt next to the extended keys; its directions
  are the arrow keys (bits 0-3), fire (bit 4) launches the selected game. Held directions repeat. Other buttons (bits 5-7
  and port $37) are unused so far.
- **Memory:** the importer's buffers, the entry scratch copies, the folder ranks and the two bit sets moved
  into the unused ULA bitmap ($4a20-$4edf). BSS now ends at about $DBF8 (about 1 KB of stack).

**Verified in JNext:** the centred layout, long paths and 151 folders (a GetIt-like tree), the cache round trip,
15 games with sub-folders and pictures. **Not verified:** joystick (no way to press it in the script), the
start-up corruption fix, any of it on hardware.

## 19. Pictures from art/ folders and from NEX loading screens (round 13)

Order of sources for a game: a `.bmp` beside it, a `.bmp` in an `art` folder, the NEX's own loading screen.

- **Art folders are paired during the scan.** A folder called ART is not scanned for games: it is read in
  the pairing phase only, and its `.bmp` files are matched by long name (as for beside-the-game ones) to the
  games of its parent folder; the top-level art folder is scanned last, once all games are known, and pairs
  with every game. A match sets the entry's time/date stamp as usual, plus `ART_FLAG` (bit 15 of the date,
  which no real date reaches) so the importer knows to look in the art folders (`find_pic`: the game's own, then the top one).
- **NEX screens** are used when the scan found no stamp. The header (`"Next"`, flags at 10) gives the screen: Layer 2
  256x192 8-bit rows, or ULA (6912 bytes: bitmap rows interleaved, so two small seeks and reads per row, expanded to
  16 Spectrum colours), or LoRes 128x96. A palette (512 bytes, two per entry) comes first for Layer 2 / LoRes unless
  bit 7 says there is none, in which case the default palette is used. Then it is the same crop, box filter and
  dither as a BMP, so thumbnails match `mkart.py` closely (mean channel difference 2-6 of 255 in JNext).
  The importer now tries every game without a picture, one at a time, visible ones first; games whose NEX has no
  screen are retried at each start (one open and a 16-byte read).
- **Memory:** this added about 1.7 KB of code, so the build now uses `--opt-code-size --max-allocs-per-node 30000`
  (compiling takes about 30 s) and more scratch buffers moved into the ULA bitmap ($4f00-$507f). BSS ends at $DCC3.
- **Crop window (planned, for the EDIT screen).** The importer takes the middle 2:1 band (`imp_y0` for
  the first row). A per-game override of the window (start row, maybe zoom) would be stored with the entry's
  customisations and applied here; a picture of the wrong aspect would then be fixable by hand.

**Verified in JNext:** art folders (top and per folder), NEX screens (Layer 2 and ULA examples) compared with
`mkart.py`. **Not verified:** hardware, LoRes screens (no test NEX), NEX files with the default palette.

## 20. Metadata in the footer (round 14)

The footer's second line shows, for the selected game: `played 12x, last 24 Nov 2026` (or `never played`) and
`file 3 Jan 2024`, beside the title and the long folder path (cut at 40 columns).

- **Last played** is a FAT date saved in the launch history (record grew from 9 to 11 bytes; file `SHL4`, older
  files still load). It comes from `esx_m_getdate` at launch and is stored (and shown) only if it looks set:
  year 2020 or later, month 1-12, day 1+. A Next without a battery reads an unset clock; those launches still
  count, and still sort by the running launch number, but get no date.
- **"Added" is not recorded.** What is shown as `file` is the NEX file's own date from the directory entry (kept in
  the entry, cache `SHX6`), shown if it is 2017 or later. A true "first seen" date would need a set clock and a
  record for every game, not just launched ones; not done.
- To make room the entry keeps the 8.3 name without ".nex" (9 bytes instead of 13), which freed the field for the date.
- The build needs `--max-allocs-per-node 200000` to fit (about 105 s to compile); BSS ends at $DD79 (about 630 bytes of stack).
- **Sort orders** are now name, last played (by the running launch number, so it works without a clock),
  most played, folder, and recently added (by the NEX file's date; implausible dates count as oldest). The new one is last
  in the list so saved sort settings keep their meaning. BSS now ends at $DE2D (about 450 bytes of stack).

## 21. Leaving Shelf (round 15)

- **A NEX cannot return to its caller.** nexload (nexload.asm) pushes no return address: it sets SP to the NEX's
  header SP and enters with `rst $20` (HL = PC); only a header PC of 0 makes it return, and then without running
  anything. Its own return path uses an `oldStack` that nothing else can reach. No documented call exists to leave a
  running NEX for the Browser; `M_EXECCMD` runs dot commands, `M_AUTOLOAD` loads a BASIC file.
- **What Shelf does: BREAK (with no filter) saves, closes its files, puts the hardware back and soft-resets**
  (NextReg $02 bit 0), as candycrisis does ("a soft reset: the Next's menu"). Not a power-on reset. In JNext the
  soft reset goes to NextZXOS's start-up; **unverified on hardware** is whether the autoexec.bas runs again after a
  soft reset (if it does, Shelf started from the autoexec comes straight back, so the exit would need a flag, e.g.
  a `shelf.exit` file the autoexec checks).
- Rescan moved to CAPS LOCK. BREAK clears a filter first, so a second BREAK leaves.
- Stack check in JNext (a write watch below $DF3F while importing, scanning and scrolling a 150-folder library): the stack never
  got more than 177 bytes deep; BSS ends at $DE86, so about 360 bytes are free.

## 22. The edit screen (round 16)

- **Per-game customisation** (`shelf.cus`, page 57, 128 records of 37 bytes, keyed like the history): panel colour
  (8 pairs of normal/selected), crop (where the 2:1 window sits in the picture: 0 = middle, 1-17 from the top
  to the bottom, `imp_y0 = (h - ch) * (crop - 1) / 16`) and a display name. `attach_all` copies colour, "has a name"
  and crop into the entry's `spare` field, so drawing needs no lookup except for the name (`show_name`).
- **Edit mode** keeps a working copy (`ec`) and writes it into the store on every change (`edit_sync`), so
  the tile and the footer show it at once; BREAK restores the snapshot, ENTER/EDIT/fire writes `shelf.cus`. A crop
  change sets a bit in `imp_redo`; `imp_pick` returns those entries first and the importer cuts the picture
  again from the same source (`.bmp`, art folder or NEX). Names use the keyboard-matrix characters only (letters, digits, space).
- **A bug worth remembering:** `view_at()` moves the window (it reads the view page), so a pointer into the window
  from `cus_find()` was written through after it: it wrote into the view page and shuffled the grid. Compute the
  index first, then look up and use the pointer at once.
- **Memory.** The edit screen cost about 1.7 KB, so: the tile patterns are generated at build time into bank 40
  (`tools/mktiles.py` -> `src/tiles.asm`; the NEX loader fills the bank and `video_init` copies 3 KB to bank 5), no
  font and no tile builder in the program; video setup is table-driven (`regs()`); old history formats are
  no longer read; and **the stack moved to bank 5 below $6000** (480 bytes, $5E20-$5FFF), so the program owns all of
  $8000-$DFFF. BSS ends at $DE82. A JNext write watch on $5E21-$5F3F (stack deeper than 192 bytes) did not fire
  while scanning, importing and editing; the stack must not grow into the scan buffer at $5D00-$5E1F.
- Not done: renaming does not change the sort or the filter (they use the file's title); no way to pick a custom
  picture file; no per-game reset key other than BREAK while editing.

## 23. The header logo (round 17)

`src/shelf.png` (48x16, opaque) is shown at the left of the header as three 16x16 8-bit sprites (slots 20-22, in front of the
bars; the text is a tilemap, so it must keep clear: the header text starts at column 14). `tools/mktiles.py` turns the PNG into data after the tile
patterns in bank 40 (a colour count and colours for sprite palette entries 4 up, then the three patterns), and
`sprites_init` uploads them from the window. Changing the logo: replace the PNG (48x16, up to 28 colours) and run the tool. BSS ends at $DEF3.

## 24. Leaving nothing behind at launch (round 18)

Hardware report: Candy Crisis launched from Shelf showed tile and sprite fragments all over its menu: it uses
the tilemap and sprites without clearing what it does not set, and Shelf's text map (in bank 5 at $6000) and sprite
state were still there. A launched program cannot be relied on to initialise everything, so `video_done` now
(about 100 ms at 28 MHz, mostly Layer 2): zeroes every attribute of all 128 sprites (not just "invisible") and the
7 sprite patterns used, the whole tilemap area ($6000-$7FFF) and its header map, the thumbnail buffer and the importer's tables,
all of Layer 2, and the Copper program (2 KB); turns off Layer 2, the tilemap and sprites; restores palette control and the
tilemap's transparent index (NR $4C) next to the registers it already restored. The scratch area $4a20-$51ff is left (launch() still
reads the folder, command and entry copies from it, and a failed launch needs `home`), and so is the stack at $5e20+.
- The IM2 vector table overwrote the system variables at $5b00-$5c5f (BANKM at $5b5c and the rest: nexload's return
  path and the dot commands read them); `rt_start`/`rt_stop` now save and restore that block (page 57, offset 6144).
- Not restored: the Layer 2 and tilemap palettes (a program sets its own). BSS ends at $DFDC: 36 bytes of room left.


## 25. The edit dialog, and code that lives in a bank

**CamelCase.** `camel()` (ovl.c) turns a file's stem into a title: a space goes before a capital that follows a lower case
letter, or that ends a run of capitals ("HTMLPage" -> "HTML Page"). A name with a space in it is left alone. Titles are what
pictures are matched by (the atlas, the .bmp pairing, `find_sidecar`), so the stem of every .bmp goes through the same function; a
library scanned before this keeps old titles until a rescan changes the entries, and its pictures are imported once more.

**The dialog.** A box 224x128 centred on the screen (`DLG_*`), drawn into the grid's own Layer 2 ring and tilemap, so no extra video
memory. The ring is 256 lines and the grid scrolls by whole rows, so the box's top is `(scroll_px + 32) & 255`; every rectangle
and the picture are drawn in two parts when that wraps (`dbox`, and the split blit in `dlg_draw`). The grid's rows are not touched
while it is open (the selection frame is hidden, art_pump does not run, EDIT is refused while a scan runs or the grid scrolls);
closing calls `draw_all`. The box is painted once (`full`), then only the fields change. The picture is read from `shelf.art`
into the thumbnail buffer and shown in the box; it is read again when an import for that game finishes.

**Code in a bank.** The program had 36 bytes left under $E000, so the dialog's drawing and key handling (and `camel`) are in
`src/ovl.c`, which starts with `#pragma codeseg BANK_41_H`: z88dk assembles that section for $E000 and the NEX loader puts it in
page 83 (bank 41's upper half). Resident code calls in with `far_map(PG_OVL); fn();`, so the code appears in the paging window.
That is all the mechanism there is. Rules: overlay code must not touch the window (no `ent_ptr`, `view_at`, `cus_find`: they would
unmap the code that is running), must not call anything that does, and is only entered from the main loop (the interrupt never uses
the window). It shares definitions with main.c through `src/shelf.h`. (`#pragma codeseg` in the middle of main.c does not work
reliably: the section ended up on the wrong functions. Use a file of its own.) Bank 41 has 6.5K free for more of this.
The cost of a call is one NextReg write.

**The preview of the whole picture.** The importer takes a `pv` flag: `imp_start(e, 1)` reads the entire source (not the band),
scales it to 64x48 (`imp_ow`, `imp_oh`) and `imp_band_done` writes each finished row straight into the dialog's place on Layer 2
(`PV_X`, `PV_Y`; one row per call, so the ring wrap needs no care) instead of to `shelf.art`. It runs first in `imp_work` once the
dialog is open (`pv_state` 0 none, 1 running, 2 done, 3 failed); a failing preview does not mark the thumbnail bad, a changed crop does
not abort it, and closing the dialog aborts it, since it draws on the screen. When it is done the window is outlined with
`l2_xor` (inverts pixels, so drawing it again erases it: no copy of the picture is kept; the outline's height is
`pv_rh` = the band's share of the picture, its place follows the crop value like the importer's `imp_y0`).
To make room the parts of the importer that only read and scale (`imp_open_nex`, `imp_open_bmp`, `ula_row`, `imp_band_done`,
`imp_step`) moved to ovl.c; `imp_step` returns 1 when the picture is complete and `imp_work` calls `imp_finish` (it uses the
window). Bank 41 has 3K left, the program 2.8K.

**Choosing a picture file.** A fourth field, "File". `struct cus` gained `pic` (the path, 8.3 names, 46 bytes) and `label`
(the long name shown, 28): 111 bytes a record, so `shelf.cus` was `SHC2` and held 64 games (now `SHC3`: up to 1024, pages 84-98, hash table in 99) (the saved system variables moved to
offset 7680 of the page). The entry's `spare` has bit 0x20 when there is a chosen file (`cus_flags` builds it for attach_all and the
dialog), and `imp_start` uses that path instead of `find_pic`/the NEX (the preview too). The list is made when the field is first
used (`pic_gather`: four folders at most, records of 80 bytes in page 58, which the overlay cannot read: the window is its
own, so LEFT/RIGHT make `dlg_key` return 4 and `pic_pick` copies the record into `ec`). A change marks the picture for import
again and restarts the preview. The box is 144 high now; its top is `scroll_px + 24`.

macOS leaves `._name` files on a card; the scan already skipped names that start with a dot (both for games and as game folders),
so they never showed as games. (The picture pairing pass did not skip them, but a `._` name cannot equal a title.)

### 26. Polish: heart, build label, partial redraws, limits
- **Heart.** Tile 127 and the backquote tile hold the two halves of an 8x7 heart (made by `tools/mktiles.py`); `tm_heart`
  draws them in palette group `T_RED`, and `tm_text` shows `` ` `` as `'` and never draws 127.
- **Build label** `BRANCH.COMMITS[+]` from `tools/version.sh` into `build/version.h`, shown in the header; + = uncommitted changes.
- **Crop default** is now the top of the picture (`imp_y0` = 0 when the crop is 0). Thumbnails already in `shelf.art` keep
  their old (middle) crop until the file is deleted or the game is re-cropped.
- **Dialog drawing.** `dlg_dirty` says which of the four fields to draw; typing redraws the name field only. `l2_box` draws an
  edged box in one pass (Layer 2 is stored in columns, so a box costs one operation per column: two boxes over each other
  cost two). The footer is redrawn only when the name changes.
- **Customisations** hold 1024 games: records in pages 84-98 (73 a page), a 2048-slot hash in page 99; `shelf.cus` is `SHC3`.
- **Limits, now (all 1024 or more unless noted):** games 1024; folders 1024 (the entry's folder index is 16 bits, `fav` moved to
  bit 15 of `spare`, `SP_FAV`); history 1024 records (two pages, a hash page; the least recently launched non-favourite goes when
  full); customisations 1024; atlas pictures 1024. Fixed and smaller: folder depth 4 and 31 characters of 8.3 path
  (`SHORT_PATH_MAX`), names 30, filter 24, 100 `.bmp` files offered in the dialog, long folder names 32K in all.
- **Memory:** nothing is above page 95, so it runs on a 1 MB Next (the NEX header's RAM requirement is 768K, which is 0).
  Pages used: entries 16, folders 16, view 1, history 3, atlas 6, sort keys 1, system variables 1, picture list 1,
  customisations 16, tiles 2, overlay 2 = 65 pages (520 KB) plus the program's banks (48 KB).
- The folder sort's ranks come from a merge sort of the paths (`rank_dirs`): comparing every pair of 1024 folders would be a million
  string compares. `far_map` is a five-byte call to a routine in `isr.asm` (`nextreg`), which saved about 270 bytes of program.
- The program now ends at $DF5E: 160 bytes are left below the window.

### 27. Tile finish, black bars, sound
- Tile titles: 18 columns a line (the panel is 20, one of padding), the second line in the same colour as the first.
- The tile's corners (three pixels cut each) and bevel (light top and left, dark bottom and right: `shade`, +-2 on red and green,
  +-1 on blue) and the favourite's heart (7x8 pixels at the bottom right, drawn in Layer 2 under the text) are `tile_deco` in the
  overlay, called at the end of `draw_tile`. The header and footer bars are black (sprite palette entry 1).
- Sound: AY channel A, tone only, one (period, volume) step a frame from `rt_tick` (`snd_data`); cursor moves, typing and the
  launch (which waits for it to end) each have a short quiet effect. Silenced and the mixer restored in `rt_stop`.
  Not checked by ear: JNext's sound was not listened to.
- The program ends at about $DFA5: under 100 bytes left below the window.

### 28. Punctuation, heart, stale pictures
- Typing: SYMBOL SHIFT plus a key gives the punctuation printed on the Spectrum keys (`keys[1]` in `scan_key`; Y and U give [ ], as on
  the +); a PS/2 keyboard's shifted keys arrive that way. CAPS SHIFT plus a digit is the editing keys, so it cannot. The name
  accepts any printable character.
- The heart is two pixels higher (y + 53), clear of the bottom bevel.
- A short read of a picture (the atlas file does not hold all of it) no longer shows what the picture buffer held last (which was
  the picture the dialog had read): the tile is left as it was and the picture is imported again. Same in the dialog.
- The program ends at $DFE1: 31 bytes left. The next feature has to move code into the overlay or save space first.
- **Enduro Rush Demo's art (found on the user's card).** `shelf.art` listed 9 pictures but held pixels for 8: the 9th title and the
  count are in the part of the file that already existed, but the picture is appended at the end, and that new length is only
  on the card when the file is flushed (closed or `esx_f_sync`) - Shelf never closed it before launching, so a reset or pulled
  card lost the newest pictures but kept their titles. Reading the missing picture returned nothing, and the tile showed the
  buffer's last contents. Now `imp_finish` flushes (`esx_f_sync`), `art_open` drops titles whose pictures are not in the file
  (by the file's length), and a short read never draws.
- The program's uninitialised variables (210 bytes) moved to $4CF0 in bank 5 (`CRT_ORG_BSS` in the Makefile; the folders' rank
  array that was there moved to a page long ago): the program ends at $DF90, 112 bytes below the window.

### 29. Groups
- One group per game (0 = none, 1-12), chosen in the dialog's fifth field (Group) and shown one at a time with GRAPH. The group is in
  the entry's `spare` (colour 0-2, SP_NAME 3, SP_PIC 4, group 5-8, crop 9-13, SP_FAV 15), the customisation record (`group`, last, so
  the older 111-byte records still read) and the names are in `gnames` ($5080, 12 x 13 bytes), saved in `shelf.cus` (`SHC4`:
  count, names, records; `SHC2`/`SHC3` still load).
- `gcount[]` (members of each) is made in `attach_all` and kept by `grp_account` when a dialog is kept; a group nobody is in is
  skipped by GRAPH and the dialog, and its slot is free for a new name. A new name is only made when the dialog is kept.
- The group logic (cycling, the dialog's field, making a name) is in the overlay and touches only main memory. `entry_key`,
  `put_num` and `put_date` moved to the overlay too, for the room (resident program now ends at $DF0C).
- The header lost its hint line ("TRUE/INV: sort  EXTEND: fav") for the group and the build label.

## 30. Variables in bank 5 break launching (hardware only)

Moving the BSS to $4CF0 (CRT_ORG_BSS) made the NEX carry bank 5 (66048 -> 82432 bytes). On a real Next every
launch then ended in a reset to the ROM menus after the screen cleared; JNext never showed it. Bisected with
builds b1-b4: everything up to the commit before the move launches. Fix: BSS stays after the code; room made by
moving the header/footer text (`ov_bars`) into the overlay and the importer (`src/ovl2.c`) into a second overlay,
page 81 (bank 40's upper half, `BANK_40_H`). Keep the NEX at two data banks (40, 41) and never include bank 5.
A stale `build/shelf_BSS.bin` makes appmake report "CODE overlaps BSS": delete it when changing the BSS origin.

## 31. Importing big pictures: where the time went

Measured in JNext (emulated 28 MHz): the importer took about 70 microseconds per source pixel (~2000 T-states), the same for 8-bit and
24-bit files, so it was the C inner loop (sdcc, three 16-bit sums through multiplied indexes per pixel), not the reads. A 1280x720 BMP took
about 60 s, and the dialog's preview (the whole picture) as long again. Now: the adding-up is `src/ovl2.asm` (about 150-250 T-states a
pixel; the palette is three planes of 256 so a lookup is `ld h,plane; ld l,index`), only about four source rows per output row are read
when the picture is much bigger (the rest skipped by a seek, `imp_rskip`), only the window's columns of a row are read, and 24/32-bit
files are read 756 bytes at a time into the palette's space. 1280x720: about 2 s for the thumbnail. Row skipping also fixes a 16-bit
overflow in the sums for pictures over ~1000 rows. Not measured on hardware: there the SD reads (F_READ calls) will matter more.
