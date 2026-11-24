# Shelf

A game library front-end for the ZX Spectrum Next. It scans a directory for launchable items,
shows them as a thumbnail grid you can filter, sort and group, and hands over to the one you
pick. It does not replace NextZXOS. It is just a NEX that runs and keeps its data alongside.

Status: research and a handover spike. See [docs/RESEARCH.md](docs/RESEARCH.md).

## Build and try

```
make                # build/shelf.nex
make test/games/BORDER.NEX   # a dummy game to launch
make run            # JNext with test/games served as the SD card
```

Needs z88dk (`Z88DK=` path, default `~/Developer/specnext/z88dk-2.4`) and, for `make run`, JNext.

## Keys

| key | action |
|---|---|
| cursors | move through the grid |
| letters, digits, space | build the filter; each space-separated word must appear in the title as a subsequence ("mnr" finds "Manic Miner") |
| DELETE | remove the last filter character |
| BREAK | clear the filter, or with none rescan the folders |
| EXTEND | toggle the selected game as a favourite: favourites are pinned to the top (star badge), then the sort order applies |
| TRUE VIDEO | next sort order: name, recent, most played, folder |
| INV VIDEO | reverse the sort order |
| ENTER | launch (records last-launched and launch count in `shelf.dat` first) |

The selected tile has a sliding, pulsing frame made of sprites. GRAPH is still free (grouping, favourites). EDIT is kept for customising an entry: panel colour, a full display name when the file name is abbreviated.

## Thumbnails

`tools/mkart.py GAMES_DIR` reads each .nex's loading screen (Layer 2, ULA or LoRes) and writes `shelf.art`
next to `shelf.nex`: a 72x36 picture per game, cropped from the middle of the screen and dithered to the
Next's 256 colours. Shelf shows it in the tile; games with no picture get a coloured tile. `make art`
does it for the test games.
