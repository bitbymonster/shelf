# Shelf

A game library front-end for the ZX Spectrum Next. It scans a directory for launchable items,
shows them as a thumbnail grid you can filter, sort and tag, and hands over to the one you
pick. It does not replace NextZXOS. It is just a NEX that runs and keeps its data alongside.

Status: version 0.3, working and used on a real Next. For people using it there is a short guide, [docs/SHELF.TXT](docs/SHELF.TXT), which
`make dist` bundles with the NEX. [docs/RESEARCH.md](docs/RESEARCH.md) is the research from the start of the project (how a NEX hands over to
another, memory layout...): useful background, but written before Shelf existed and not kept up to date. This README says what Shelf does now.

## Build and try

```
make                # build/shelf.nex
make test/games/BORDER.NEX   # a dummy game to launch
make dist           # build/shelf.zip: SHELF.NEX, SHELF.TXT (docs/SHELF.TXT, the user guide) and LICENSE, nothing else
make run            # JNext with test/games served as the SD card
make test           # screen tests (test/ui_tests.py): JNext runs the NEX headless, keys are scripted, screenshots are checked
```

Needs z88dk (`Z88DK=` path, default `~/Developer/specnext/z88dk`) and, for `make run`, JNext. The tools in `tools/` are Python 3 (some need
Pillow: `pip install pillow`). `make NET_HOST=... NET_PORT=... NET_DIR=...` builds one that fetches pictures from another server (Network art, below).

## Keys

| key | action |
|---|---|
| cursors | move through the grid (with CAPS SHIFT, a page of rows at a time) |
| letters, digits, space | build the filter; each space-separated word must appear in the name shown on the tile (your own name, if you gave one) as a subsequence ("mnr" finds "Manic Miner") |
| DELETE | remove the last filter character |
| BREAK | clear the filter; with none, save what is remembered and leave (a soft reset of the Next). The folders are read again, in the background, every time Shelf starts |
| joystick | directions move, fire launches; the second button (Kempston fire 2, or C on a Mega Drive pad) toggles the favourite, the third (A on a Mega Drive pad) switches to the next sort order. |
| GRAPH | show the next tag: all games, each tag that has games in it, then "none" (the games with no tag, shown once any game is tagged), then all again |
| CAPS LOCK | get pictures online (below) for the games that have none, or only their loading screen (in the edit screen, use the *Internet lookup* source instead) |
| EXTEND | toggle the selected game as a favourite: favourites are pinned to the top (red heart badge), then the sort order applies |
| TRUE VIDEO | next sort order: name, recently played, most played, folder, recently added (by the file's date) |
| INV VIDEO | reverse the sort order |
| EDIT | the edit screen for the selected game (below) |
| ENTER | launch (records last-launched and launch count in `shelf.d/shelf.dat` first) |

The selected tile has a sliding, pulsing frame made of sprites. GRAPH shows the next tag; the tag shown and the sort order are remembered (in `shelf.d/shelf.dat`, when a game is launched) and come back next time. A small red light at the top left of the screen is lit while Shelf writes to the card.

**Edit dialog** (EDIT): a box in the middle of the screen with a list of things to change; UP/DOWN move through it.

- **Name** (the default): a text field with an insertion point. LEFT/RIGHT move it, typing inserts (letters, digits, space; CAPS SHIFT for
  capitals), DELETE removes the character before it.
- **Picture**: on the right the whole picture (the loading screen or the .bmp, scaled to 64x48 and drawn as it is read) with
  the window that is cut from it outlined. The window is always 2:1, like the thumbnail: LEFT/RIGHT move it across, CAPS SHIFT +
  UP/DOWN move it up and down (plain UP/DOWN still change field), K makes it smaller (zoom in, up to 6 steps) and J bigger (the
  biggest a 2:1 window can be). The thumbnail on the left is imported again and changes a moment later; the line at the bottom
  of the dialog says which keys do what. A picture of another shape is squeezed into the 4:3 box; the outline is still right.
- **Source**: where the picture comes from; LEFT/RIGHT go round a menu: *Automatic* (a `.bmp`, else the server's if there is one, else the
  loading screen: see below), *Loading screen* (the game's own, whatever else there is), *Internet lookup* and *File*. Choosing a source
  imports it at once and the preview shows it (there is none for the server's, a picture already 72x36). *Internet lookup* fetches this
  game's picture from the server there and then; the picture is kept aside (page 75, with the game's own as it was) while the dialog is
  open, so going to another source and back does not fetch it again, and *Automatic* shows it too when the game has no `.bmp`. If the server
  has nothing, the source goes back to automatic. Neither changes the atlas for good until the dialog is kept: BREAK puts the game's
  picture back (the atlas record and its stamp) as well as the other fields. A game whose source is *Internet lookup* keeps the server's
  picture (stamp 0xffff/0xffff) and is not imported again.
- **File** (only when the source is *file*; UP/DOWN reach it): LEFT/RIGHT go through the .bmp files nearby (the game's folder, its
  `art` folder, the top `art` folder, the top folder; up to 100). Useful for a screenshot that is not named like the game.
- **Colour**: LEFT/RIGHT choose the tile's panel colour (eight).
- **Tag**: LEFT/RIGHT choose none, one of the tags that have games in them, or *new*, and then typing makes a new
  tag (from *(none)* you can just start typing) (up to 12, names of 12 characters; a tag with no games disappears and its place can be used again). The header shows
  which tag GRAPH has selected.

ENTER, EDIT or joystick fire keep the changes, BREAK puts everything back. They are saved in `shelf.d/shelf.cus` (up to 1024 games); the
file name on the card is never touched, and sorting uses it; filtering uses the name shown. A picture is looked up on the server by the file's name, not the name you gave.

A file name in CamelCase is shown with spaces ("ManicMiner.nex" is "Manic Miner"), and one in snake_case with spaces and capitals ("manic_miner.nex" is "Manic Miner"); a hyphen in a CamelCase name becomes " - " ("NextBall-StormCell.nex" is "Next Ball - Storm Cell"; "Spider-Man.nex" is left alone); a picture called `ManicMiner.bmp` or `manic_miner.bmp` still matches.

Versions of a game, file names that differ only in digits at the end ("Game 1.2", "Game_v13"), share a picture: a game with none of its own (no .bmp, no loading screen) borrows another version's, kept like a loading screen's so a .bmp or the server's picture replaces it, and when a new version replaces the old one on a rescan it takes over its picture, history and tags. Sequels such as "Game 2" count as versions: give them a picture of their own.

## Licence

Shelf is under the MIT licence ([LICENSE](LICENSE)). `lib/zxnet` (the WiFi HTTP code, from the Candy Crisis port) is MIT too, with its own
`lib/zxnet/LICENSE`.

## Library size

Up to 1024 games in up to 1024 folders (four levels deep). The library lives in banked memory pages, not in the
program's 32 KB (docs/RESEARCH.md §16). `tools/mkbig.py test/big 1000` makes a fake 1000-game library to try it
with (`test/big.jds`).

## Thumbnails

Shelf keeps its own files (`shelf.idx` scan cache, `shelf.dat` history, `shelf.cus` your edits, `shelf.art` pictures, `shelf.net` a copy of the picture server's index) in a `shelf.d` folder next to `shelf.nex`; files from older versions are moved in on first run. Its pictures are in `shelf.art`: 72x36 per game, up to 1024.

A game's picture is the first of these that exists (the server's, fetched with CAPS LOCK or the *Internet lookup* source, comes between 2 and 3: a loading screen is
often a publisher's ident, so it is only used when the server has nothing):

1. **A `.bmp` beside the game.** Put `Game Name.bmp` next to `Game Name.nex` (same long name). Shelf imports
   it the first time it sees it, in the background, and again if the file changes. Any size up to 2048 pixels
   square, 8-, 24- or 32-bit uncompressed BMP; a 2:1 band from the top is cropped and scaled to 72x36. A BMP that is
   already 72x36 is quickest. The header says "importing art..." while it works.
2. **A `.bmp` in an `art` folder**: `art/Game Name.bmp` inside the game's own folder, or one `art` folder at the
   top (beside `shelf.nex`) for every game.
3. **The NEX's own loading screen** (Layer 2 256x192, ULA or LoRes), read straight from the file on the Next.
   NEX files with no such screen (or HiRes, HiColour, 320x256 screens) get none.
4. Otherwise a coloured tile.

**`.sl2` files** (what the NMI menu saves for a Layer 2 screenshot) work like `.bmp` files, with the same names and places
(beside the game, an `art` folder); where both exist for a game, the `.bmp` is used. Shelf reads a `.sl2` by its size: 49152 bytes is a 256x192 picture (a row at a time), 81920 bytes a 320x256 one (a column at a
time, as Layer 2 keeps it), both with the default palette; a 128-byte +3DOS header may come first, and 512 bytes of palette
(as in a NEX) last. (A 640x256 4-bit screenshot is also 81920 bytes: it cannot be told apart and comes out as garbage.) The "File" field of EDIT offers them too.

**Making pictures on a PC from screenshots:** `tools/shotart.py GAMES_DIR` runs each game that has no picture in
JNext (headless, quicker than real time), takes screenshots at a few moments, keeps the most colourful, cuts away the
border and writes an 8-bit `Game Name.bmp` in the Next palette beside the game (into `art/` with `--art`, or all into
one folder with `--out DIR`). It keeps the whole screen (about 50 KB), so EDIT's crop window has something to slide over;
`--small` instead makes Shelf's own 72x36 (a 2:1 band, `--band top|middle|bottom`, about 3 KB). `--keys enter@400` gets
past a title screen, `--frames` chooses the moments, `--sheet sheet.png` writes a contact sheet. Needs Pillow
(`pip install pillow`); `--help` lists everything.

## Network art

On the first start (no cache and no pictures kept yet), once the first scan and the imports are done, the same pass runs by itself, so the grid fills in without a key press; with no WiFi module, or no network, it says nothing and is not tried again (CAPS LOCK is). CAPS LOCK fetches pictures from a server for the games that have no `.bmp`: the ones that show a coloured tile, and the ones that
only have their loading screen (which the server's picture replaces; one chosen in the edit screen is left alone), or, in the edit screen, for the game being edited (the *Internet lookup* source, which does it without closing the dialog). It needs the
WiFi module joined to a network (NextZXOS's `.WIFI`). The footer shows the progress; BREAK stops after the picture it is on, and
the screen is frozen while one arrives (0.2-3 seconds each). Each picture goes straight into the cache
(`shelf.d/shelf.art`), like a game's own loading screen: no `.bmp` is kept, so nothing is stored twice. A `.bmp` you add later
replaces it as usual.

The server is plain http (`NET_HOST`, `NET_PORT`, `NET_DIR` in the Makefile: bitby.monster, 80, `/shelf-art/`: the GitHub Pages site of the public repo [bitbymonster/shelf-art](https://github.com/bitbymonster/shelf-art), whose pull requests add pictures and whose merges rebuild the files: that is the place to send pictures for games it lacks); it needs two static files
that `tools/mkpack.py OUTDIR --from PICTURES` makes from a folder of images named after the games (what `tools/shotart.py --out`
writes will do): `art.idx` (a sorted list of title keys) and `art.pak` (the pictures), and it must answer `Range` requests with
206 (GitHub Pages does). A title's key is the same whatever the spacing, case or punctuation of the name ("Manic Miner",
"ManicMiner", "manic_miner"). Versions of a game are found too: `mkpack.py` also lists each title that ends in digits ("Game 1.2") under its stem ("Game", unless a title of that name is in the pack), and when the server has nothing for a game's own title Shelf asks for its stem; a picture found that way is kept with a zero stamp, like a loading screen, so the next CAPS LOCK looks again (a version added to the server later is then found) and a `.bmp` replaces it. Sequels such as "Game 2" count as versions here too. Shelf keeps a copy of the index in `shelf.d/shelf.net` (8 bytes a title, read a piece at a time, so the list can be as long as
you like). Each run asks the server for the index's first 8 bytes only, and the reply's size, `ETag` and `Last-Modified` say whether the
file has changed: if not, the copy is used and no more of the index is fetched; if so, the copy is made again. Details and the measurements: [docs/art-fetch.md](docs/art-fetch.md).

## Releases

`tools/make_release.sh X Y` begins a release: the annotated tag `vX.Y.0` on main's last commit, and the branch `release_X_Y`
from it, checked out (nothing is pushed). Builds on that branch are labelled X.Y.Z in the header, Z the commits since the tag
(`tools/version.sh`); on other branches the label is BRANCH.COMMITS. A release's fixes are commits on its branch. Build from a
clean tree (a + after the label means uncommitted changes), then `make dist` for `build/shelf.zip`.
