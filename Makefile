# Shelf build. Needs z88dk (the build in ~/Developer/specnext/z88dk).
Z88DK ?= $(HOME)/Developer/specnext/z88dk
export ZCCCFG := $(Z88DK)/lib/config
export PATH := $(Z88DK)/bin:$(PATH)

CFLAGS = +zxn -vn -clib=sdcc_iy -startup=31 -SO3 -Cs"--opt-code-size --max-allocs-per-node 200000" -subtype=nex
# The program lives in $8000-$DFFF; $E000-$FFFF is the paging window (src/far.h). The stack is below $6000 in
# bank 5 ($5E20-$5FFF, 480 bytes: the program keeps all of $8000-$DFFF), above the scan buffer.
SHELF_FLAGS = $(CFLAGS) -pragma-define:CRT_ORG_CODE=0x8000 -pragma-define:REGISTER_SP=0x6000 -pragma-define:CLIB_MALLOC_HEAP_SIZE=0 -pragma-define:CLIB_STDIO_HEAP_SIZE=0 -pragma-define:CRT_ORG_BANK_41_L=0xE000 -pragma-define:CRT_ORG_BANK_40_L=0xE000
.DEFAULT_GOAL := build/shelf.nex
.DELETE_ON_ERROR:
# Where Shelf looks for pictures (tools/mkpack.py makes art.idx and art.pak for NET_DIR on NET_HOST; plain http). To try one on
# the LAN: make NET_HOST=192.168.1.5 NET_PORT=8080 NET_DIR=/
NET_HOST ?= bitby.monster
NET_PORT ?= 80
NET_DIR ?= /shelf-art/

# The build label shown in the header (tools/version.sh): BRANCH.COMMITS, with a + if there are uncommitted changes.
build/version.h: FORCE | build
	tools/version.sh $@
FORCE:

build/shelf.nex: build/version.h src/video.c src/video.h src/font8x8.h src/far.c src/far.h src/ovl.c src/ovl2.c src/ovl2.asm build/ovl3.asm src/shelf.h src/isr.asm src/tiles.asm src/pick.c src/cache.asm src/main.c | build
	$(Z88DK)/bin/zcc $(SHELF_FLAGS) -Ibuild -m src/main.c src/video.c src/far.c src/ovl.c src/ovl2.c src/ovl2.asm build/ovl3.asm src/cache.asm src/isr.asm src/tiles.asm src/pick.c -o build/shelf -create-app
	@# the program's variables must end below the paging window ($$E000): the linker does not say when they do not
	@end=$$(awk '/^__BSS_END_tail /{gsub(/[$$]/,"",$$3); print $$3}' build/shelf.map); [ $$((16#$$end)) -le $$((16#E000)) ] || { echo "Error: the main program ends at $$end, past E000 (the paging window)"; exit 1; }

# ovl3.c (the network code) lives in bank 41's lower half, variables included: sdcc cannot be told that, so its assembly
# is compiled first and the bss and data sections renamed.
build/net.h: FORCE | build
	@printf '#define NET_HOST "%s"\n#define NET_PORT %s\n#define NET_DIR "%s"\n' '$(NET_HOST)' '$(NET_PORT)' '$(NET_DIR)' > $@.tmp; cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

build/ovl3.asm: build/net.h src/ovl3.c src/shelf.h src/video.h lib/zxnet/zxnet.c lib/zxnet/zxnet.h | build
	$(Z88DK)/bin/zcc +zxn -vn -clib=sdcc_iy -SO3 -Cs"--opt-code-size --max-allocs-per-node 200000" -Isrc -Ibuild -S src/ovl3.c -o $@.tmp
	sed -e 's/SECTION bss_compiler/SECTION BANK_41_L/' -e 's/SECTION data_compiler/SECTION BANK_41_L/' $@.tmp > $@
	rm -f $@.tmp

build:
	mkdir -p build

# Run the spike in JNext with a host folder served as the SD card (test/games has dummy .nex files).
run: build/shelf.nex
	/Applications/jnext.app/Contents/MacOS/jnext --load build/shelf.nex --esxdos-stub --esxdos-stub-root test/games --esxdos-stub-writable

# build/shelf.zip: what to give people: the NEX, the guide (docs/SHELF.TXT) and the licence, nothing else (-X: no file attributes; no macOS
# metadata: the files are zipped from a clean folder, and COPYFILE_DISABLE stops resource forks).
dist: build/shelf.zip
build/shelf.zip: build/shelf.nex docs/SHELF.TXT LICENSE
	rm -rf build/dist && mkdir -p build/dist
	cp build/shelf.nex build/dist/SHELF.NEX
	cp docs/SHELF.TXT build/dist/SHELF.TXT
	cp LICENSE build/dist/LICENSE
	rm -f $@ && cd build/dist && COPYFILE_DISABLE=1 zip -X -q ../shelf.zip SHELF.NEX SHELF.TXT LICENSE
	@unzip -l $@

# Screen tests: JNext runs build/shelf.nex headless, keys are pressed by script and the screenshots' pixels are checked (test/ui_tests.py).
test: build/shelf.nex
	python3 test/ui_tests.py -v

clean:
	rm -rf build

# Dummy game for testing the launch path.
test/games/BORDER.NEX: test/border.c | build
	$(Z88DK)/bin/zcc $(CFLAGS) $< -o build/border -create-app
	mkdir -p test/games && cp build/border.nex $@
	mkdir -p "test/games/Sub Folder/Deeper" && cp build/border.nex "test/games/Sub Folder/A Very Long Game Title.nex" && cp build/border.nex "test/games/Sub Folder/Deeper/Second Game.nex"
	cp build/shelf.nex test/games/shelf.nex 2>/dev/null || true
