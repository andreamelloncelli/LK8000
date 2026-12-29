# Finds LK8000's own words on a screenshot with tesseract, so tests can press buttons by their caption.
# LK8000 draws its window itself (OpenGL), so there is no view tree: the visible text is the only stable selector.

import difflib
import os
import re
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage


# one thread per tesseract: several run in parallel, and OpenMP inside each only oversubscribes the CPU
os.environ.setdefault("OMP_THREAD_LIMIT", "1")


@dataclass
class Word:
    text: str
    left: int
    top: int
    width: int
    height: int
    conf: float

    @property
    def center(self):
        return (self.left + self.width // 2, self.top + self.height // 2)


@dataclass
class Box:
    """A filled rectangle (a button, a field, a bar box) with the text read inside it."""
    left: int
    top: int
    width: int
    height: int
    text: str
    colour: tuple

    @property
    def center(self):
        return (self.left + self.width // 2, self.top + self.height // 2)


def _tesseract_tsv(image: Image.Image, psm: int):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "in.png"
        image.save(path)
        out = subprocess.run(["tesseract", str(path), "-", "--psm", str(psm), "-l", "eng", "tsv"],
                             capture_output=True, text=True, timeout=180).stdout
    words = []
    for line in out.splitlines()[1:]:
        cols = line.split("\t")
        if len(cols) < 12 or not cols[11].strip():
            continue
        conf = float(cols[10])
        if conf < 30:
            continue
        words.append(Word(cols[11].strip(), int(cols[6]), int(cols[7]), int(cols[8]), int(cols[9]), conf))
    return words


def _tesseract_line(image: Image.Image) -> str:
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "in.png"
        image.save(path)
        out = subprocess.run(["tesseract", str(path), "-", "--psm", "6", "-l", "eng"],
                             capture_output=True, text=True, timeout=120).stdout
    return " ".join(out.split())


SCALE = 2  # screenshots are read at half size: LK8000's text is large, and OCR is four times faster


def _small(image: Image.Image) -> Image.Image:
    # nearest neighbour keeps flat colours exact, so boxes are found as at full size
    return image.resize((image.width // SCALE, image.height // SCALE), Image.NEAREST) if SCALE > 1 else image


def _up(item):
    item.left, item.top, item.width, item.height = (v * SCALE for v in (item.left, item.top, item.width, item.height))
    return item


def boxes(image: Image.Image):
    """Boxes of the full-size screenshot (read at reduced size), with screen coordinates."""
    return [_up(b) for b in _boxes(_small(image), image)]


def _boxes(image: Image.Image, full: Image.Image, min_w=30, min_h=20, max_frac=0.6):
    """Uniformly filled rectangles: LK8000 buttons and fields are flat colour areas with a caption inside.

    A pixel belongs to a box when it has the same colour as its right and lower neighbours; connected areas
    whose bounding box is mostly that colour are kept, and their inside is read as one line of text."""
    rgb = np.asarray(image.convert("RGB")).astype(np.int16)
    h, w, _ = rgb.shape
    flat = np.zeros((h, w), dtype=bool)
    same_right = np.all(np.abs(rgb[:, 1:] - rgb[:, :-1]) <= 4, axis=2)
    same_down = np.all(np.abs(rgb[1:, :] - rgb[:-1, :]) <= 4, axis=2)
    flat[:-1, :-1] = same_right[:-1, :] & same_down[:, :-1]
    # one label per quantised colour, so neighbouring boxes of different colour stay apart
    quant = (rgb[:, :, 0] // 16) * 256 + (rgb[:, :, 1] // 16) * 16 + (rgb[:, :, 2] // 16)
    found = []
    for colour in np.unique(quant[flat]):
        mask = flat & (quant == colour)
        if mask.sum() < min_w * min_h // 2:
            continue
        labels, n = ndimage.label(mask)
        for i, sl in enumerate(ndimage.find_objects(labels), start=1):
            ys, xs = sl
            bw, bh = xs.stop - xs.start, ys.stop - ys.start
            if bw < min_w or bh < min_h or bw > w * max_frac and bh > h * max_frac:
                continue
            fill = (labels[sl] == i).mean()
            if fill < 0.3:
                continue
            mean = tuple(int(v) for v in rgb[ys.start + bh // 2, xs.start + 2])
            found.append(Box(xs.start, ys.start, bw, bh, "", mean))
    # one tesseract per box, in parallel: a screen holds 5 to 30 boxes
    readable = [b for b in found if b.width * b.height < w * h * 0.25]
    with ThreadPoolExecutor(max_workers=3) as pool:
        # found on the small image, read on the full one: sharper letters
        k = full.width // image.width
        texts = pool.map(lambda b: _tesseract_line(full.crop((b.left * k, b.top * k, (b.left + b.width) * k,
                                                              (b.top + b.height) * k))), readable)
        for b, t in zip(readable, texts):
            b.text = t
    return found


def words(image: Image.Image):
    """Words found by tesseract on the whole screenshot (sparse text mode), with screen coordinates."""
    return [_up(w) for w in _tesseract_tsv(_small(image), 11)]


def _norm(text: str) -> str:
    return re.sub(r"[^a-z0-9]", "", text.lower())


def find(image: Image.Image, caption: str, exact=False):
    """The text caption on the screen (letters and digits only, case ignored, one or two misread letters
    tolerated for long captions); None if absent.

    First the words of the whole screen (one OCR pass), joined along a line or down a two-line button;
    then, if not found, the text inside each flat box (buttons on grey, which page analysis can miss)."""
    want = _norm(caption)

    def ok(text):
        got = _norm(text)
        if got == want:
            return True
        if exact or not want or not got:
            return False
        if want in got and len(got) <= len(want) + 6:
            return True
        # OCR slips one or two letters ("fliqhte"); long captions only, so "Back" never matches "Rack"
        ratio = difflib.SequenceMatcher(None, got, want).ratio()
        return (len(want) >= 8 and ratio >= 0.8) or (len(want) >= 6 and ratio >= 0.85)

    ws = words(image)
    for i, word in enumerate(ws):
        if ok(word.text):
            return word
        # along the line
        text, last = word.text, word
        for nxt in ws[i + 1:i + 6]:
            if abs(nxt.top - word.top) > word.height // 2 or nxt.left < last.left:
                break
            text += " " + nxt.text
            last = nxt
            if ok(text):
                return Word(text, word.left, word.top, last.left + last.width - word.left,
                            max(word.height, last.height), word.conf)
        # down: the second line of a button caption ("LK8000" over "Setup")
        for below in ws:
            if below is word or not (0 < below.top - word.top < 2.2 * word.height):
                continue
            if below.left > word.left + word.width or below.left + below.width < word.left:
                continue
            if ok(word.text + " " + below.text):
                left, right = min(word.left, below.left), max(word.left + word.width, below.left + below.width)
                return Word(word.text + " " + below.text, left, word.top, right - left,
                            below.top + below.height - word.top, word.conf)
    for b in sorted(boxes(image), key=lambda b: b.width * b.height):
        if ok(b.text):
            return b
    return None


def all_text(image: Image.Image) -> str:
    """Everything readable, for logs and for 'is this text on screen' checks."""
    parts = [b.text for b in boxes(image) if b.text]
    parts += [w.text for w in words(image)]
    return " ".join(parts)


def buttons_right_of(image: Image.Image, caption: str):
    """Picture buttons (no text) on the same line as caption and to its right, left to right, nested ones dropped.

    Used for the add / edit / delete icons next to a list title, found from the title, not from coordinates."""
    anchor = find(image, caption)
    if anchor is None:
        return []
    ay = anchor.top + anchor.height // 2
    right = anchor.left + anchor.width
    found = [b for b in boxes(image) if b.left >= right and b.top <= ay <= b.top + b.height
             and b.width >= 40 and b.height >= 40 and b.width < image.width // 3]
    outer = [b for b in found if not any(o is not b and o.left <= b.left and o.top <= b.top and
                                         o.left + o.width >= b.left + b.width and o.top + o.height >= b.top + b.height
                                         for o in found)]
    return sorted(outer, key=lambda b: b.left)
