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

    def __init__(self):
        self.steps = []

    def key(self, name, times=1):
        for _ in range(times):
            self.steps.append(("key", name))
        return self

    def shot(self, name):
        self.steps.append(("shot", name))
        return self

    def run(self):
        tmp = tempfile.mkdtemp(prefix="shelf-test-")
        try:
            root = os.path.join(tmp, "sd")
            os.makedirs(root)
            for g in GAMES:
                with open(os.path.join(root, g + ".nex"), "wb") as f:
                    f.write(tiny_nex())
            lines, frame = [], BOOT
            for kind, arg in self.steps:
                if kind == "key":
                    lines += ["on frame when FRAME == %d do\n    press \"%s\"\nend" % (frame, arg),
                              "on frame when FRAME == %d do\n    release \"%s\"\nend" % (frame + 6, arg)]
                    frame += GAP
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


if __name__ == "__main__":
    unittest.main()
