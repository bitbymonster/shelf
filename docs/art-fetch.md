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
