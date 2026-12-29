# LK8000's own screens, driven from outside: buttons are found by their caption (OCR), the menu icon and
# the bottom bar by their look on the screenshot. Every wait is on a condition with a time limit.

import time

import numpy as np
from scipy import ndimage

from . import ocr

EDIT_MODE_BAR = (120, 0, 120)   # Common/Source/UiEdit/Look.cpp: the bar colour while edit mode is on


class NotOnScreen(AssertionError):
    pass


_last_seen = {}   # caption -> (time, match): what the previous check just read, so the next tap needs no new OCR


def wait_for(dev, caption, timeout=60, label=None, gone=False):
    """Waits until caption is (or, with gone=True, is no longer) readable on the screen; returns the match."""
    end = time.time() + timeout
    while True:
        image = dev.screenshot(label or ("wait " + caption))
        hit = ocr.find(image, caption)
        if (hit is None) == gone:
            if hit is not None:
                _last_seen[caption] = (time.time(), hit)
            return hit if not gone else True
        if time.time() > end:
            raise NotOnScreen(f"{'still' if gone else 'not'} on screen after {timeout}s: {caption!r}; "
                              f"read: {ocr.all_text(image)[:400]!r}")
        time.sleep(1)


def wait_any(dev, captions, timeout=60):
    """Waits until one of the captions is readable; returns (caption, match)."""
    end = time.time() + timeout
    while True:
        image = dev.screenshot("wait any")
        for c in captions:
            hit = ocr.find(image, c)
            if hit:
                return c, hit
        if time.time() > end:
            raise NotOnScreen(f"none of {captions} after {timeout}s; read: {ocr.all_text(image)[:400]!r}")
        time.sleep(1)


def tap_text(dev, caption, until=None, timeout=30, tries=3, until_gone=False):
    """Taps the button or text caption; with until, taps again (up to tries) while the expected screen
    has not appeared, because a tap that lands while a dialog is opening can be lost."""
    for attempt in range(tries):
        seen = _last_seen.pop(caption, None)
        # LK8000 menus close after 8 s without a touch (MENUTIMEOUTMAX): reuse a fresh reading
        hit = seen[1] if seen and time.time() - seen[0] < 4 and attempt == 0 else wait_for(dev, caption, timeout=timeout)
        dev.tap(*hit.center)
        if until is None:
            time.sleep(1.5)
            return
        try:
            if until_gone:
                wait_for(dev, until, timeout=10, gone=True)
            else:
                wait_for(dev, until, timeout=10)
            return
        except NotOnScreen:
            if attempt == tries - 1:
                raise


# ---- start ------------------------------------------------------------------------------------------
def wait_splash(dev, timeout=240):
    """The start screen with PROFILE / EXIT / FLY / SIM (first start copies the data files first)."""
    return wait_for(dev, "SIM", timeout=timeout, label="splash")


def bottom_bar(image):
    """(top, bottom, colour) of the map's bottom bar: the flat band at the bottom of the screen, found by
    walking up the left edge while the colour stays the same. None when there is no such band."""
    a = np.asarray(image).astype(np.int16)
    h, w = a.shape[0], a.shape[1]
    x = 3
    colour = a[h - 3, x]
    y = h - 3
    while y > 0 and np.all(np.abs(a[y - 1, x] - colour) <= 8):
        y -= 1
    if not (h * 0.05 < h - y < h * 0.35):
        return None
    return y, h, tuple(int(v) for v in colour)


def menu_icon(image):
    """Centre of LK8000's round menu icon: the largest blob in the right end of the bottom bar, lower half
    (the battery symbol sits in the upper half). None when there is no bar or no blob."""
    bar = bottom_bar(image)
    if bar is None:
        return None
    top, bottom, colour = bar
    a = np.asarray(image).astype(np.int16)
    w = a.shape[1]
    y0 = top + (bottom - top) // 2
    x0 = int(w * 0.84)
    region = a[y0:bottom, x0:]
    mask = np.abs(region - np.array(colour)).sum(axis=2) > 90
    labels, n = ndimage.label(mask)
    if n == 0:
        return None
    sizes = ndimage.sum(mask, labels, range(1, n + 1))
    i = int(np.argmax(sizes))
    ys, xs = ndimage.find_objects(labels)[i]
    bw, bh = xs.stop - xs.start, ys.stop - ys.start
    if sizes[i] < 300 or not (0.6 < bw / max(bh, 1) < 1.6):
        return None
    return (x0 + (xs.start + xs.stop) // 2, y0 + (ys.start + ys.stop) // 2)


def wait_map(dev, timeout=120):
    """Waits for the map screen. The first start after an install shows "Info 1/26: Welcome to LK8000"
    once: it is closed on the way, nothing else is."""
    end = time.time() + timeout
    while time.time() < end:
        image = dev.screenshot("map")
        if menu_icon(image):
            return image
        if ocr.find(image, "Welcome to LK8000"):
            close = ocr.find(image, "Close", exact=True)
            if close:
                dev.tap(*close.center)
        time.sleep(2)
    raise NotOnScreen(f"map screen (menu icon) not shown; bar={bottom_bar(image)}; read: {ocr.all_text(image)[:300]!r}")


def enter_sim(dev):
    """From the start screen into simulator mode, on the map."""
    wait_splash(dev)
    for _ in range(3):
        tap_text(dev, "SIM")
        try:
            return wait_map(dev, timeout=60)
        except NotOnScreen:
            if ocr.find(dev.screenshot("still splash"), "SIM") is None:
                raise
    return wait_map(dev, timeout=60)


def open_menu(dev):
    for _ in range(3):
        icon = menu_icon(dev.screenshot("before menu"))
        if icon is None:
            raise NotOnScreen("menu icon not found")
        dev.tap(*icon)
        try:
            wait_for(dev, "Config", timeout=10)
            return
        except NotOnScreen:
            pass
    raise NotOnScreen("menu did not open")


def open_config2(dev):
    """Menu > Config > page 2/3 (LK8000 Setup, Edit mode, ...)."""
    open_menu(dev)
    tap_text(dev, "Config", until="Config 1/3")
    tap_text(dev, "Config 1/3", until="LK8000 Setup")


def open_soar_panel(dev):
    """Menu > Config 2/3 > LK8000 Setup > Pilot Setup > Tracking Profile > Soar Studio panel."""
    open_config2(dev)
    tap_text(dev, "LK8000 Setup", until="Pilot Setup")
    tap_text(dev, "Pilot Setup", until="Tracking Profile")
    image = dev.screenshot("pilot setup")
    row = ocr.find(image, "Soar Studio:")
    if row is not None:
        dev.tap(*row.center)
        wait_for(dev, "Server", timeout=15)
        return
    add = ocr.buttons_right_of(image, "Tracking Profile")
    if not add:
        raise NotOnScreen("add button beside 'Tracking Profile' not found")
    for _ in range(3):
        dev.tap(*add[0].center)
        try:
            wait_for(dev, "Tracking type", timeout=10)
            break
        except NotOnScreen:
            pass
    tap_text(dev, "none", until="Select")
    tap_text(dev, "Soar Studio", until=None)
    tap_text(dev, "Select", until="Connect")


def close_dialogs(dev, limit=6):
    """Presses Close until no dialog with a Close button is left."""
    for _ in range(limit):
        hit = ocr.find(dev.screenshot("close"), "Close")
        if hit is None:
            return
        dev.tap(*hit.center)
        time.sleep(2)


# ---- bottom bar --------------------------------------------------------------------------------------
def bar_boxes(dev, image=None):
    """Labels of the bottom-bar boxes (words read inside the bar), left to right, top row first."""
    image = image or dev.screenshot("bar")
    bar = bottom_bar(image)
    if bar is None:
        return []
    top, bottom, _ = bar
    words = [w for w in ocr.words(image) if w.top >= top and w.top + w.height <= bottom and w.text.isascii()]
    return sorted(words, key=lambda w: (w.top // 40, w.left))
