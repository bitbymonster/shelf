#!/usr/bin/env python3
"""Make a big fake library for testing Shelf's capacity: mkbig.py DIR [COUNT [BMP_EVERY]]
COUNT empty .nex files with varied long names spread over a few folders, plus a .bmp copy for every
BMP_EVERY-th one (default 25, 0 for none)."""
import os, random, shutil, sys

out = sys.argv[1]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 1000
every = int(sys.argv[3]) if len(sys.argv) > 3 else 25
random.seed(7)
words = "Manic Miner Jet Set Willy Head Over Heels Knight Lore Atic Atac Sabre Wulf Dizzy Treasure Island Rainbow Islands Bubble Bobble Chase HQ Target Renegade Wing Warriors Night Shade Cobra Zynaps Exolon Cybernoid Turrican Lemmings Elite Frontier Rescue Space Hexagon Galaxy Raider Pixel Quest Blaster Master Tower Castle Dragon Ninja".split()
shutil.rmtree(out, ignore_errors=True)
folders = ["", "Action", "Puzzle", "Demos/Scene", "Utilities", "Shoot em ups"]
for f in folders:
    os.makedirs(os.path.join(out, f), exist_ok=True)
bmp = None
src = "test/games/birds.bmp"
if os.path.exists(src):
    bmp = open(src, "rb").read()
seen = set()
for i in range(count):
    while True:
        name = " ".join(random.choice(words) for _ in range(random.randint(1, 4)))
        if random.random() < 0.3:
            name += " %d" % random.randint(1, 99)
        folder = random.choice(folders)
        if (folder, name.lower()) not in seen:
            seen.add((folder, name.lower()))
            break
    p = os.path.join(out, folder, name)
    open(p + ".nex", "wb").write(b"Next")
    if bmp and every and i % every == 0:
        open(p + ".bmp", "wb").write(bmp)
