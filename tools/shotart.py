#!/usr/bin/env python3
"""Make title artwork for Shelf by running each game in JNext and taking screenshots.

    shotart.py GAMES_DIR [options]

For every .nex under GAMES_DIR that has no picture yet, runs it headless in JNext (with the game's own
folder as the SD card, so it can load its data), takes screenshots at a few moments, keeps the most colourful one,
cuts away the border and writes `Game Name.bmp` (8 bits a pixel, in the
Next's default palette, so Shelf has the least to do) beside
the game. Shelf imports that file the next time it scans (README: Thumbnails).

    --frames 600,1500,3000   when to take screenshots (video frames; headless JNext runs faster than real time)
    --keys enter@400         key presses to get past a title screen: KEY@FRAME[,KEY@FRAME...] (JNext key names:
                             enter, space, a, ext:down ...); each is held for 6 frames
    --small                  make Shelf's own size instead: a 2:1 band scaled to 72x36 (3 KB, nothing left to choose)
    --band top|middle|bottom   with --small, which band of the screen (default top: titles are usually there)
    --offset N               with --small: start the band N pixels down instead (in 256x192 screen pixels)

Without --small the whole screen is kept (256x192, or 320x256), so that Shelf's EDIT dialog can still slide its crop
window over it (and whatever zoom comes later); Shelf takes the top band until then.
    --art                    write to an `art` folder in the game's folder instead of beside the game
    --out DIR                write every picture into the one folder DIR (copy it to the card as `art`, beside shelf.nex);
                             two games with the same file name share one picture, so the second is skipped
    --force                  make pictures even for games that already have one
    --sheet FILE.png         also write a contact sheet of the pictures made (for a quick look, or for a video)
    --only NAME              only games whose file name contains NAME
    -j N                     run N games at once (default 2)
    --jnext PATH             JNext (default /Applications/jnext.app/Contents/MacOS/jnext)
    --keep-shots DIR         keep every screenshot (DIR/<game>_<frame>.png) to choose from by hand

Needs Python 3 and Pillow (pip install pillow). A game that needs a different moment or keys for its title screen
can be run again alone: shotart.py DIR --only Name --frames 2500 --keys enter@300 --force
"""
import argparse, os, shutil, subprocess, sys, tempfile, threading
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

W, H = 640, 512  # JNext's screenshot: the 320x256 area, doubled
JNEXT = '/Applications/jnext.app/Contents/MacOS/jnext'


def find_games(root, only):
    for d, dirs, files in os.walk(root):
        dirs[:] = sorted(x for x in dirs if x.lower() != 'art' and not x.startswith('.'))
        for f in sorted(files):
            if f.lower().endswith('.nex') and f.lower() != 'shelf.nex' and (not only or only.lower() in f.lower()):
                yield d, f


def has_picture(d, f, root, out):
    stem = f[:-4].lower()
    for folder in (d, os.path.join(d, 'art'), os.path.join(root, 'art'), out):
        if not folder:
            continue
        try:
            if any(n.lower() == stem + '.bmp' for n in os.listdir(folder)):
                return True
        except OSError:
            pass
    return False


def script(frames, keys):
    ev = {}
    for f in frames:
        ev.setdefault(f, []).append('screenshot "{shots}/%d.png"' % f)
    for k in keys:
        key, at = k.rsplit('@', 1)
        ev.setdefault(int(at), []).append('press "%s"' % key)
        ev.setdefault(int(at) + 6, []).append('release "%s"' % key)
    ev.setdefault(max(frames) + 60, []).append('exit 0')  # not in the same frame as a screenshot
    return ''.join('on frame when FRAME == %d do\n%s\nend\n' % (f, '\n'.join('    ' + a for a in ev[f])) for f in sorted(ev))


def run_game(a, d, f, work):
    frames = [int(x) for x in a.frames.split(',')]
    keys = [k for k in a.keys.split(',') if k]
    shots = os.path.join(work, 'shots')
    os.makedirs(shots)
    js = os.path.join(work, 's.jds')
    with open(js, 'w') as fh:
        fh.write(script(frames, keys).replace('{shots}', shots))
    cmd = [a.jnext, '--headless', '--load', os.path.join(d, f), '--esxdos-stub', '--esxdos-stub-root', d, '--script', js]
    try:
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=a.timeout)
    except subprocess.TimeoutExpired:
        pass
    return [os.path.join(shots, '%d.png' % x) for x in frames if os.path.exists(os.path.join(shots, '%d.png' % x))]


def game_area(im):
    """The screenshot at 1x, cut to the part a game drew: 256x192 normally, the whole 320x256 for a Layer 2 320 screen."""
    im = im.convert('RGB').resize((W // 2, H // 2), Image.NEAREST)
    corner = im.getpixel((0, 0))
    px = im.load()
    out = diff = 0
    for y in range(256):
        for x in range(320):
            if not (32 <= x < 288 and 32 <= y < 224):
                out += 1
                if px[x, y] != corner:
                    diff += 1
    if diff > out // 50:
        return im
    return im.crop((32, 32, 288, 224))


def score(im):
    """How much is in the picture: the number of distinct colours (coarsely), and not mostly one colour."""
    small = im.resize((im.width // 2, im.height // 2), Image.NEAREST)
    colours = small.getcolors(maxcolors=1 << 20) or []
    n = len({(r >> 5, g >> 5, b >> 5) for _, (r, g, b) in colours})
    top = max((c for c, _ in colours), default=0)
    return n * (1 - top / (small.width * small.height))


def band(im, how, offset):
    w, h = im.size
    bh = w // 2
    if how == 'full' or bh >= h:
        return im
    y = offset if offset is not None else {'top': 0, 'middle': (h - bh) // 2, 'bottom': h - bh}[how]
    y = max(0, min(h - bh, y))
    return im.crop((0, y, w, y + bh))


lock = threading.Lock()
used = set()


def make(a, root, d, f):
    with tempfile.TemporaryDirectory() as work:
        shots = run_game(a, d, f, work)
        if not shots:
            return f, None, 'no screenshot (did the game start?)'
        best, best_s = None, -1
        for p in shots:
            if a.keep_shots:
                os.makedirs(a.keep_shots, exist_ok=True)
                shutil.copy(p, os.path.join(a.keep_shots, '%s_%s' % (f[:-4], os.path.basename(p))))
            im = game_area(Image.open(p))
            s = score(im)
            if s > best_s:
                best, best_s = im, s
        if a.small:
            pic = band(best, a.band, a.offset).resize((72, 36), Image.LANCZOS)
        else:
            pic = best
        out_dir = a.out or (os.path.join(d, 'art') if a.art else d)
        os.makedirs(out_dir, exist_ok=True)
        out = os.path.join(out_dir, f[:-4] + '.bmp')
        with lock:
            if a.out and out.lower() in used:
                return f, None, 'skipped: another game of the same name already has a picture in %s' % a.out
            used.add(out.lower())
        to_next(pic, a.small).save(out)
        return f, (out, pic), None


def next_palette():
    """The Next's default palette as a Pillow palette image: entry n is the colour RRRGGGBB = n."""
    flat = []
    for n in range(256):
        flat += [(n >> 5) * 255 // 7, ((n >> 2) & 7) * 255 // 7, (n & 3) * 255 // 3]
    pal = Image.new('P', (1, 1))
    pal.putpalette(flat)
    return pal


def to_next(im, dither=False):
    """8 bits a pixel with the Next's palette: exact for what JNext shows, and the least work for Shelf to import."""
    return im.convert('RGB').quantize(palette=next_palette(), dither=Image.Dither.FLOYDSTEINBERG if dither else Image.Dither.NONE)


def sheet(pics, path):
    cw, ch = 288, 168
    cols = min(4, len(pics)) or 1
    rows = (len(pics) + cols - 1) // cols
    sh = Image.new('RGB', (cols * cw + 8, rows * ch + 8), (40, 40, 80))
    for i, (name, pic) in enumerate(pics):
        t = pic.resize((280, 280 * pic.height // pic.width), Image.NEAREST)
        sh.paste(t, (8 + (i % cols) * cw, 8 + (i // cols) * ch))
    sh.save(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('games')
    ap.add_argument('--frames', default='600,1500,3000')
    ap.add_argument('--keys', default='')
    ap.add_argument('--small', action='store_true')
    ap.add_argument('--band', default='top', choices=['top', 'middle', 'bottom'])
    ap.add_argument('--offset', type=int)
    ap.add_argument('--art', action='store_true')
    ap.add_argument('--out')
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--sheet')
    ap.add_argument('--only')
    ap.add_argument('-j', type=int, default=2)
    ap.add_argument('--jnext', default=JNEXT)
    ap.add_argument('--keep-shots')
    ap.add_argument('--timeout', type=int, default=180)
    a = ap.parse_args()
    root = os.path.abspath(a.games)
    a.out = os.path.abspath(a.out) if a.out else None
    if not os.path.exists(a.jnext):
        sys.exit('JNext not found at %s (use --jnext)' % a.jnext)
    todo = [(d, f) for d, f in find_games(root, a.only) if a.force or not has_picture(d, f, root, a.out)]
    print('%d game(s) to do' % len(todo))
    made = []
    with ThreadPoolExecutor(a.j) as ex:
        futs = [(f, ex.submit(make, a, root, d, f)) for d, f in todo]
        for i, (f, fu) in enumerate(futs, 1):
            name, res, err = fu.result()
            if err:
                print('[%d/%d] %s: %s' % (i, len(todo), name, err))
            else:
                print('[%d/%d] %s -> %s' % (i, len(todo), name, os.path.relpath(res[0], root)))
                made.append((name, res[1]))
    if a.sheet and made:
        sheet(made, a.sheet)
        print('contact sheet: %s' % a.sheet)


if __name__ == '__main__':
    main()
