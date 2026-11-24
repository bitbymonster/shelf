# Shelf build. Needs z88dk (2.4 as used by rockfall).
Z88DK ?= $(HOME)/Developer/specnext/z88dk-2.4
export ZCCCFG := $(Z88DK)/lib/config
export PATH := $(Z88DK)/bin:$(PATH)

CFLAGS = +zxn -vn -clib=sdcc_iy -startup=1 -SO3 --max-allocs-per-node200000 -subtype=nex

build/shelf.nex: src/video.c src/video.h src/font8x8.h src/main.c | build
	$(Z88DK)/bin/zcc $(CFLAGS) src/main.c src/video.c -o build/shelf -create-app

build:
	mkdir -p build

# Run the spike in JNext with a host folder served as the SD card (test/games has dummy .nex files).
run: build/shelf.nex
	/Applications/jnext.app/Contents/MacOS/jnext --load build/shelf.nex --esxdos-stub --esxdos-stub-root test/games --esxdos-stub-writable

clean:
	rm -rf build

# Dummy game for testing the launch path.
test/games/BORDER.NEX: test/border.c | build
	$(Z88DK)/bin/zcc $(CFLAGS) $< -o build/border -create-app
	mkdir -p test/games && cp build/border.nex $@
	mkdir -p "test/games/Sub Folder/Deeper" && cp build/border.nex "test/games/Sub Folder/A Very Long Game Title.nex" && cp build/border.nex "test/games/Sub Folder/Deeper/Second Game.nex"
	cp build/shelf.nex test/games/shelf.nex 2>/dev/null || true

# thumbnails for the test games (see tools/mkart.py)
art:
	python3 tools/mkart.py test/games -o test/games/shelf.art
