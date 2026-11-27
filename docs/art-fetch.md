# Fetching art over the network: plan and experiments

Built on what the Candy Crisis port learned (`candycrisis/notes/design.md`, "Demo, and the download"): plain HTTP only (GitHub
Pages on a custom domain answers http:// and Range requests with 206 if "Enforce HTTPS" is off); the ESP's UART has a 512-byte
FIFO and no flow control, so while the module is sending nothing slow may run (interrupts off, receive in assembly, write to
the card only afterwards); 1152000 baud works on the user's Next, 2000000 hung, NextZXOS's 115200 is the safe default.
The library is `lib/zxnet` (copied from there).

## Consequences for Shelf
- A download blocks the program (frame interrupt included) while a chunk arrives. So: small chunks, fetched when the user is
  idle, or a foreground "Get art" mode with a progress line the user starts (and can stop between chunks). Never during
  a scroll.
- Per-request overhead (connect, request) is much bigger than the 2592 bytes of a picture, so fetch runs of pictures.

## Static files on the server
- `art.idx`: "SAI1", u32 count, count x (u32 key, u32 offset), sorted by key; `art.pak`: the pictures, 2592 bytes (72x36 RRRGGGBB)
  each. `tools/mkpack.py` makes them (test pictures for now). The key is a hash of the title (to be decided: the title as the
  atlas has it, or a hash of the NEX header and size, which survives renaming; both can be in the index).
- Shelf would cache the index (`shelf.net`?) and fetch missing pictures by offset. A version file says when to refresh.
- Pictures that most people have can go in the zip as a `shelf.art` beside `shelf.nex` (it is read on demand, so it costs nothing at launch).

## Experiment 1: `tools/arttest` (this commit)
`tools/arttest/build.sh OUT.nex HOST PORT [N]` builds a NEX that, through the ESP, fetches the index and then N pictures one request
each, then in runs of six, checking every picture's content and reporting counts and time (the RTC's seconds and the frame
counter, which stops while the module sends: time it by stopwatch too). On the Mac, `python3 tools/mkpack.py build/pack 1000` and
`python3 tools/static_server.py build/pack 8080` serve the files (the Next's WiFi must reach the Mac's address; JNext, with
`--esp --esp-allow IP`, reaches it too). Checked in JNext only: 24 + 24 pictures, all ok.
Questions for the real Next: seconds per single-picture request; seconds per run of six; does 1152000 baud hold for these
small chunks; what the screen does during a chunk; does the same work against bitby.monster over the real internet
(upload art.idx and art.pak there and build with that host, port 80).

## Result 1 (real Next, the Mac on the LAN, 2026-11-25)
24 single-picture requests: 4 s (170 ms each; the wire for 2592 bytes is ~25 ms at 1152000 baud, so ~140 ms is overhead). The
same 24 pictures as 4 runs of six: under 2 s (the clock ticks in 2 s). So the fast baud held, and a 1000-game library is ~3 minutes
a picture at a time, in short bursts: no need to lay the pack out in runs, or for keep-alive. To find out: the same against
bitby.monster over the internet (`arttest_web.nex`: 48 pictures, /shelf-test/art.idx and art.pak; `mkpack.py build/pack100 100`).

## Result 2 (real Next, bitby.monster over the internet, 2026-11-26) and what the Candy Crisis notes add
48 single requests: 41 ok, 7 "connect" failures (they came in runs: 11-12, 15-16, 20, 27, 46), 28 s, 1303 frames; 8 runs of six (48
pictures): 36 ok, 2 requests failed, 8 s. Baud 1152000. The first test program did not recover after a failure.
From `candycrisis/notes/progress.md` (2026-11-22/23), which explain it and matter for Shelf:
- **A failed fetch leaves the module's one connection open, so every next one says "connect".** The library's `recover()` (wait out
  what is still coming, AT+CIPCLOSE, check AT) is what `zxnet_download` does; `zxnet_fetch` alone does not. `arttest` now calls
  `zxnet_recover()` after a failure (public since this commit) and retries up to three times, and counts the failures.
- Hardware, the 4 MB file at 1152000: connecting 27 s, requesting 26 s, the card 64 s, receiving 54 s for ~256 chunks: about
  100 ms to connect, 100 ms to request, per request, on a LAN. That is the 170 ms measured here. Writing to the card while the
  module sends loses bytes (`.HTTP` does this and corrupts), so write only after CLOSED.
- 2000000 baud hung the Next (the request lost bytes); 1152000 works, 115200 is the fallback. The request is sent in paced pieces.
- The frame counter stops while the module is sending (interrupts off), so time by hand or with the RTC (as `arttest` does).
- Library bugs fixed there (the header search was 400 bytes, GitHub's is ~550; a failed first chunk was never retried): this copy has them.
- bitby.monster answers plain http and Range with 206.
What this means for Shelf (and corrects my first idea of receiving from the frame interrupt: no, the receive is a blocking asm loop with
interrupts off):
- The fetch runs with Shelf's frame interrupt off, and needs a frame counter for its timeouts: Shelf's own interrupt must count
  it (`ZXNET_FRAMES` in the library is for this), since the ROM's is not running.
- The code goes in a bank of its own (an overlay page like ovl.c, with its buffer in bank 5), the buffer for a picture needs
  2592 + `ZXNET_HEADROOM` bytes, UART/baud put back with `zxnet_close()` before launching a game.
- Experiment 2 (`arttest_web2.nex`): the same requests with recovery and retries, by name and by IP (185.199.108.153 with the
  Host: header; DNS is a suspect for the failures), and the runs of six.

## Result 3 (real Next, experiment 2, 1m34s, 2026-11-26)
| mode | ok | requests | time | failed tries | worst request |
|---|---|---|---|---|---|
| by name, one picture a request | 48/48 | 48 | 24 s | 4 (all connect) | 162 frames |
| by IP (Host: bitby.monster) | 47/48 | 48 | 56 s | 11 (all connect) | 163 frames |
| by name, six pictures (15.5 KB) a request | 48/48 | 8 | 12 s | 2 (connect) | 159 frames |
- The server is not the slow part: curl says 11 ms to connect and 20 ms to the last byte; Pages answers a single Range with 206 and
  **ignores a multi-range request (200 with the whole file)**, so scattered pictures cannot be asked for in one request.
- A failed connect costs ~3.2 s (the worst request, ~160 frames), then recovers on the retry. About 8% of tries by name. The IP made
  it worse (19%), so DNS is not the cause; stay with the name (the IPs change anyway).
- Costs: a successful single picture ~0.23 s; with the failures 0.5 s a picture on average (1000 pictures: ~8 min). A request of six
  (15.5 KB): ~0.7 s when it succeeds, so ~0.12 s a picture; the whole 2.6 MB pack in 16 KB chunks is ~170 requests, ~2.7 min with
  failures (the Candy Crisis numbers: 4 MB in 2:51).
- So: fetch in runs (a window of six pictures) whenever two or more of the games Shelf wants are in it; singles otherwise; or the
  whole pack. A fetch blocks Shelf for 0.2-0.7 s, a failed one for 3 s: a foreground "get art" pass with progress and a cancel key, not a
  trickle while browsing.

## What is built (2026-11-27)
CAPS LOCK in Shelf (README: Network art). `src/ovl3.c` is the pass, with `lib/zxnet` in bank 41's lower half (page 82), assembled
for $E000 like the other overlays (Makefile: CRT_ORG_BANK_41_L; sdcc has no bss/data pragma, so the Makefile compiles ovl3.c to
assembly and renames those sections into the bank). It needs more memory at once than the one far window allows, so it maps its
own pages over the ROM (MMU0 = page 79, the list of wanted games; MMU1 = page 55, the receive buffer and zxnet's text buffers) and
puts the ROM back before each esxDOS call. A picture that came from the server is stored with the stamp 0xFFFF 0xFFFF
(a loading screen's is 0 0, a .bmp's is the file's own), which the importer treats as "up to date" for a game with no .bmp; the
pass asks for the games with no picture and those whose stamp is 0 0 (and no .bmp or chosen file), so the order is
.bmp > server > loading screen. The pass: collect the games with no picture (imp_bad set and no atlas record), key each
(djb2 of the lower-case letters and digits of the title; mkpack.py does the same), sort, read art.idx 480 entries at a time in
step with the sorted list (the index is not kept in memory; since then a copy is kept in shelf.d/shelf.net, below), then one ranged GET per picture found (2592 bytes at offset
`n * 2592`), turned top down and handed to `art_put` in main.c, which appends it to the atlas (shelf.d/shelf.art) with a zero stamp, as for a
game's own loading screen, so a rescan leaves it alone and a `.bmp` added later replaces it. (The first version wrote
`art/<title>.bmp` and let the importer read it back: the picture was stored twice.) Frees: moving ovl.c's and ovl2.c's
string constants into their banks (`#pragma constseg`) gave back ~500 bytes of the main program.
Checked in JNext only (`--esp`, tools/static_server.py): 4 of 5 games found, the fifth reported as not on the server, the EDIT
variant, and no module (a long "Starting WiFi..." and no art). Not tried on a real Next. Not done: runs of several pictures in one
request (a request is ~0.2 s, 3 s for a failed connect; see Result 3), filling a game whose title differs from the server's.

## The index copy (shelf.d/shelf.net)

Header: "SNT1", u16 count, u32 check; then the index's entries as the server has them. A run first asks for `art.idx` bytes 0-7 (the
count) and makes the check from the total size and a hash of the answer's `ETag` and `Last-Modified` lines. If it equals the
copy's, the pictures' places are looked up in the copy; otherwise the whole index is read (480 entries a request) into a new copy,
whose header is written last so that a copy cut short is never believed. A server that sends neither header is checked by size
alone. The code that lists the games and sorts them by key moved to ovl2.c (`ov_collect`) to make room in ovl3.
