#!/usr/bin/env python3
"""Screen tests for Shelf: run build/shelf.nex headless in JNext with a made-up library, press keys by script, take screenshots and
look at the pixels. `make test` runs them; `python3 test/ui_tests.py -v` too.

JNext is found at $JNEXT or /Applications/jnext.app/Contents/MacOS/jnext; the tests are skipped if it (or Pillow) is missing. The
library is four tiny NEX files made here (no pictures, so there is nothing to import and the screen is quiet), in a temporary folder.

What is looked at is deliberately coarse (the yellow of a highlighted label, whether a region changed), so a restyled screen does not
break the tests, but a highlight that stops following the keys does. The geometry (a text row is 16 screenshot pixels, the edit
dialog's labels start at y = 108 + 16 * row) is the dialog's in src/ovl.c.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NEX = os.path.join(ROOT, "build", "shelf.nex")
JNEXT = os.environ.get("JNEXT", "/Applications/jnext.app/Contents/MacOS/jnext")
GAMES = ["Alpha Centauri", "Brick Wall", "Cosmic Cavern", "Dungeon Dash"]

BOOT = 700  # frames before the first key: JNext has loaded the NEX and the list is drawn
GAP = 25  # frames after a key before the next


def tiny_nex():
    """A NEX header with no loading screen and nothing else: Shelf lists it and finds no picture."""
    return b"Next" + b"V1.2" + bytes(504) + bytes(512)


class Session:
    """A script of key presses and screenshots, run once; `shots` maps a name to its image."""

    def __init__(self, fresh=False, games=None):
        self.games = games or GAMES
        self.steps = []
        self.fresh = fresh  # a first start: nothing kept from an earlier run

    def key(self, name, times=1):
        for _ in range(times):
            self.steps.append(("key", name))
        return self

    def wait(self, frames):
        self.steps.append(("wait", frames))
        return self

    def hold(self, name, frames):
        self.steps.append(("hold", (name, frames)))
        return self

    def shot(self, name):
        self.steps.append(("shot", name))
        return self

    def run(self):
        tmp = tempfile.mkdtemp(prefix="shelf-test-")
        try:
            root = os.path.join(tmp, "sd")
            os.makedirs(os.path.join(root, "shelf.d"))
            if not self.fresh:
                with open(os.path.join(root, "shelf.d", "shelf.art"), "wb") as f:  # an empty atlas: not a first start, which fetches pictures (there is no WiFi here)
                    f.write(b"SAR4\0\0\x48\x24" + bytes(1024 * 32 + 1024 * 4))
            for g in self.games:
                with open(os.path.join(root, g + ".nex"), "wb") as f:
                    f.write(tiny_nex())
            lines, frame = [], BOOT
            for kind, arg in self.steps:
                if kind == "key":
                    lines += ["on frame when FRAME == %d do\n    press \"%s\"\nend" % (frame, arg),
                              "on frame when FRAME == %d do\n    release \"%s\"\nend" % (frame + 6, arg)]
                    frame += GAP
                elif kind == "wait":
                    frame += arg
                elif kind == "hold":
                    lines += ["on frame when FRAME == %d do\n    press \"%s\"\nend" % (frame, arg[0]),
                              "on frame when FRAME == %d do\n    release \"%s\"\nend" % (frame + arg[1], arg[0])]
                    frame += arg[1] + GAP
                else:
                    lines.append("on frame when FRAME == %d do\n    screenshot \"%s\"\nend" % (frame, os.path.join(tmp, arg + ".png")))
                    frame += 6
            lines.append("on frame when FRAME == %d do\n    exit 0\nend" % (frame + 10))
            script = os.path.join(tmp, "test.jds")
            with open(script, "w") as f:
                f.write("\n".join(lines) + "\n")
            cmd = [JNEXT, "--headless", "--load", NEX, "--esxdos-stub", "--esxdos-stub-root", root, "--esxdos-stub-writable",
                   "--script", script]
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
            if r.returncode != 0:
                raise RuntimeError("jnext exited %d:\n%s%s" % (r.returncode, r.stdout[-2000:], r.stderr[-2000:]))
            shots = {}
            for kind, arg in self.steps:
                if kind == "shot":
                    shots[arg] = Image.open(os.path.join(tmp, arg + ".png")).convert("RGB")
            return shots
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


# ---- looking at the edit dialog (src/ovl.c) ----

FIELD_ROW = {"name": 3, "picture": 6, "source": 12, "file": 14, "colour": 16, "tag": 18}
HINT_ROW = 20


def row_box(row, x0, x1):
    y = 108 + 16 * row
    return (x0, y - 7, x1, y + 8)


def yellow(img, box):
    """How many pixels in the box are the highlight's yellow (colour 0xFC)."""
    n = 0
    for y in range(box[1], box[3]):
        for x in range(box[0], box[2]):
            r, g, b = img.getpixel((x, y))
            if r > 240 and g > 240 and b < 40:
                n += 1
    return n


def highlighted(img):
    """Which of the dialog's labels are drawn highlighted."""
    return [f for f, row in FIELD_ROW.items() if yellow(img, row_box(row, 100, 175)) > 20]


def region(img, box):
    return img.crop(box).tobytes()


def hint(img):
    return region(img, (100, 108 + 16 * HINT_ROW - 7, 560, 108 + 16 * HINT_ROW + 8))


@unittest.skipUnless(Image and os.path.exists(JNEXT) and os.path.exists(NEX), "needs Pillow, JNext and build/shelf.nex")
class EditDialog(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        s = Session().key("ext:edit").shot("open")
        for i in range(1, 6):
            s.key("ext:down").shot("down%d" % i)
        s.key("ext:up").shot("up_from_name")  # (after five downs the focus is back on Name: one up goes to the last field)
        cls.shots = s.run()

    def test_opens_with_name_highlighted(self):
        self.assertEqual(highlighted(self.shots["open"]), ["name"])

    def test_down_moves_the_highlight(self):
        # the fields in order; the file row only exists when the source is a file
        order = ["picture", "source", "colour", "tag", "name"]
        for i, want in enumerate(order, 1):
            self.assertEqual(highlighted(self.shots["down%d" % i]), [want], "after %d DOWN" % i)

    def test_up_moves_back(self):
        self.assertEqual(highlighted(self.shots["up_from_name"]), ["tag"])

    def test_hint_follows_the_field(self):
        name, picture, source = hint(self.shots["open"]), hint(self.shots["down1"]), hint(self.shots["down2"])
        self.assertNotEqual(name, picture, "the hint did not change moving to Picture")
        self.assertNotEqual(picture, source, "the hint did not change moving to Source")
        self.assertNotEqual(name, source, "the hint did not change moving to Source")
        # Colour, Tag and Name share a hint
        self.assertEqual(hint(self.shots["down3"]), name)
        self.assertEqual(hint(self.shots["down5"]), name)


@unittest.skipUnless(Image and os.path.exists(JNEXT) and os.path.exists(NEX), "needs Pillow, JNext and build/shelf.nex")
class EditDialogFileRow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        s = Session().key("ext:edit").key("ext:down", 2)  # Source
        s.key("ext:right").shot("loading_screen")  # automatic -> loading screen
        s.key("ext:left", 2).shot("file")  # back past automatic -> file: the File row appears
        s.key("ext:down").shot("file_row")
        s.key("ext:down").shot("colour_after_file")
        cls.shots = s.run()

    def test_file_row_takes_the_focus_when_the_source_is_a_file(self):
        self.assertEqual(highlighted(self.shots["loading_screen"]), ["source"])
        self.assertEqual(highlighted(self.shots["file"]), ["source"])
        self.assertEqual(highlighted(self.shots["file_row"]), ["file"])
        self.assertEqual(highlighted(self.shots["colour_after_file"]), ["colour"])


# ---- a game moved to another folder keeps its history, customisations and picture (src/ovl.c ov_moved, main.c move_one) ----

import struct


def entry_key(path):
    """main.c's entry_key: djb2 over "FOLDER/FILE.NEX", upper case."""
    h = 5381
    for c in path.upper():
        h = (h * 33 + ord(c)) & 0xFFFFFFFF
    return h or 1


def tiny_bmp(w=144, h=72):
    row = (w * 3 + 3) & ~3
    px = b"".join(b"".join(bytes(((x * 2) & 255, (y * 3) & 255, 120)) for x in range(w)).ljust(row, b"\0") for y in range(h))
    return (b"BM" + struct.pack("<IHHI", 54 + len(px), 0, 0, 54) +
            struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(px), 2835, 2835, 0, 0) + px)


def run_shelf(root, frames=900):
    """Run Shelf headless on `root` as its SD card for a while, then exit."""
    tmp = tempfile.mkdtemp(prefix="shelf-run-")
    try:
        script = os.path.join(tmp, "t.jds")
        with open(script, "w") as f:
            f.write("on frame when FRAME == %d do\n    exit 0\nend\n" % frames)
        r = subprocess.run([JNEXT, "--headless", "--load", NEX, "--esxdos-stub", "--esxdos-stub-root", root,
                            "--esxdos-stub-writable", "--script", script], capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            raise RuntimeError("jnext exited %d:\n%s" % (r.returncode, r.stderr[-2000:]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def read_keys(sd):
    """(customisation keys, history keys, atlas titles) from the files in shelf.d."""
    cus = open(os.path.join(sd, "shelf.cus"), "rb").read()
    n = struct.unpack_from("<H", cus, 4)[0]
    ck = [struct.unpack_from("<I", cus, 162 + i * 112)[0] for i in range(n)]
    dat = open(os.path.join(sd, "shelf.dat"), "rb").read()
    n = struct.unpack_from("<H", dat, 6)[0]
    hk = [struct.unpack_from("<I", dat, 10 + i * 11)[0] for i in range(n)]
    art = open(os.path.join(sd, "shelf.art"), "rb").read()
    n = struct.unpack_from("<H", art, 4)[0]
    return ck, hk, [art[8 + i * 32:8 + i * 32 + 32].split(b"\0")[0] for i in range(n)]


@unittest.skipUnless(os.path.exists(JNEXT) and os.path.exists(NEX), "needs JNext and build/shelf.nex")
class MovedGame(unittest.TestCase):
    def setup_card(self, tmp, folders):
        root = os.path.join(tmp, "sd")
        for d in ["shelf.d", "One", "Two", "Three"]:
            os.makedirs(os.path.join(root, d))
        for d in folders:
            with open(os.path.join(root, d, "Zeta.nex"), "wb") as f:
                f.write(tiny_nex())
        with open(os.path.join(root, "One", "Zeta.bmp"), "wb") as f:
            f.write(tiny_bmp())
        run_shelf(root)  # the first scan: the list is cached and the picture goes in the atlas
        sd = os.path.join(root, "shelf.d")
        ka = entry_key("ONE/ZETA.NEX")
        rec = struct.pack("<IBB", ka, 3, 0) + b"Moved Zeta".ljust(31, b"\0") + bytes(46 + 28 + 1)
        with open(os.path.join(sd, "shelf.cus"), "wb") as f:
            f.write(b"SHC4" + struct.pack("<H", 1) + bytes(156) + rec)
        with open(os.path.join(sd, "shelf.dat"), "wb") as f:
            f.write(b"SHL4" + struct.pack("<HHBB", 5, 1, 0, 0) + struct.pack("<IHHBH", ka, 5, 7, 1, 0))
        return root, sd

    def test_a_moved_game_keeps_its_history_name_and_picture(self):
        tmp = tempfile.mkdtemp(prefix="shelf-moved-")
        try:
            root, sd = self.setup_card(tmp, ["One"])
            for ext in ("nex", "bmp"):
                shutil.move(os.path.join(root, "One", "Zeta." + ext), os.path.join(root, "Two", "Zeta." + ext))
            run_shelf(root)
            kb = entry_key("TWO/ZETA.NEX")
            ck, hk, art = read_keys(sd)
            self.assertEqual((ck, hk), ([kb], [kb]))
            self.assertEqual(art, [b"Zeta~%04x" % (kb & 0xFFFF)])  # renamed, not added
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_two_games_of_one_title_gone_is_not_a_guess(self):
        tmp = tempfile.mkdtemp(prefix="shelf-moved-")
        try:
            root, sd = self.setup_card(tmp, ["One", "Three"])
            os.remove(os.path.join(root, "One", "Zeta.nex"))
            os.remove(os.path.join(root, "Three", "Zeta.nex"))
            shutil.copy(os.path.join(root, "One", "Zeta.bmp"), os.path.join(root, "Two", "Zeta.bmp"))
            with open(os.path.join(root, "Two", "Zeta.nex"), "wb") as f:
                f.write(tiny_nex())
            run_shelf(root)
            ck, hk, _ = read_keys(sd)
            self.assertEqual((ck, hk), ([entry_key("ONE/ZETA.NEX")], [entry_key("ONE/ZETA.NEX")]))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


@unittest.skipUnless(os.path.exists(JNEXT) and os.path.exists(NEX), "needs JNext and build/shelf.nex")
@unittest.skipUnless(Image and os.path.exists(JNEXT) and os.path.exists(NEX), "needs Pillow, JNext and build/shelf.nex")
class FirstStart(unittest.TestCase):
    """The first start fetches the server's pictures once the scan is done. With no WiFi (as here) that must come to nothing, quietly:
    the list is there, the keys work, and no message is left in the footer."""

    @classmethod
    def setUpClass(cls):
        cls.shots = Session(fresh=True).wait(900).shot("after").key("ext:down").shot("moved").run()

    def test_it_ends_with_nothing_in_the_footer_but_the_game(self):
        self.assertEqual(yellow(self.shots["after"], (0, 458, 400, 482)), 0, "a message was left in the footer")

    def test_the_keys_work_afterwards(self):
        self.assertNotEqual(region(self.shots["after"], (0, 80, 640, 460)), region(self.shots["moved"], (0, 80, 640, 460)))


@unittest.skipUnless(Image and os.path.exists(JNEXT) and os.path.exists(NEX), "needs Pillow, JNext and build/shelf.nex")
class LongScrolls(unittest.TestCase):
    """Holding a cursor key scrolls several rows at once: the view must end where a row-by-row walk ends, not stick partway."""

    VIEW = (164, 80, 640, 460)  # without the first column: the selection frame pulses in colour, and the selection is at its top

    @classmethod
    def setUpClass(cls):
        names = ["Game %02d" % i for i in range(40)]
        cls.fast = Session(games=names).hold("ext:down", 300).wait(120).shot("bottom").hold("ext:up", 300).wait(120).shot("top").run()
        cls.slow = Session(games=names).key("ext:down", 39).wait(120).shot("bottom").run()
        cls.start = Session(games=names).wait(120).shot("top").run()

    def test_the_view_follows_a_held_key_down(self):
        self.assertEqual(region(self.fast["bottom"], self.VIEW), region(self.slow["bottom"], self.VIEW))

    def test_and_back_up(self):
        self.assertEqual(region(self.fast["top"], self.VIEW), region(self.start["top"], self.VIEW))


@unittest.skipUnless(Image and os.path.exists(JNEXT) and os.path.exists(NEX), "needs Pillow, JNext and build/shelf.nex")
class GameVersions(unittest.TestCase):
    """File names that differ only in digits at the end are versions of one game: they share a picture."""

    def card(self, tmp, names):
        root = os.path.join(tmp, "sd")
        os.makedirs(os.path.join(root, "shelf.d"))
        for n in names:
            with open(os.path.join(root, n + ".nex"), "wb") as f:
                f.write(tiny_nex())
        with open(os.path.join(root, "Zeta_1.bmp"), "wb") as f:
            f.write(tiny_bmp())
        return root

    def pictures(self, root):
        art = open(os.path.join(root, "shelf.d", "shelf.art"), "rb").read()
        n = struct.unpack_from("<H", art, 4)[0]
        off = 8 + 1024 * 32 + 1024 * 4
        return {art[8 + i * 32:8 + i * 32 + 32].split(b"\0")[0][:-5]: art[off + i * 2592:off + (i + 1) * 2592] for i in range(n)}

    def test_a_game_without_a_picture_borrows_another_versions(self):
        tmp = tempfile.mkdtemp(prefix="shelf-ver-")
        try:
            root = self.card(tmp, ["Zeta_1", "Zeta_2", "Other"])
            run_shelf(root)
            pics = self.pictures(root)
            self.assertEqual(sorted(pics), [b"Zeta 1", b"Zeta 2"])  # (Other has no relative: nothing)
            self.assertEqual(pics[b"Zeta 1"], pics[b"Zeta 2"])
            self.assertNotEqual(pics[b"Zeta 1"], bytes(2592))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_a_new_version_that_replaced_the_old_one_takes_its_picture(self):
        tmp = tempfile.mkdtemp(prefix="shelf-ver-")
        try:
            root = self.card(tmp, ["Zeta_1"])
            run_shelf(root)
            before = self.pictures(root)
            os.remove(os.path.join(root, "Zeta_1.nex"))
            with open(os.path.join(root, "Zeta_2.nex"), "wb") as f:
                f.write(tiny_nex())
            run_shelf(root)
            self.assertEqual(self.pictures(root), {b"Zeta 2": before[b"Zeta 1"]})  # renamed, not added
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
