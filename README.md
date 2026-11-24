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
