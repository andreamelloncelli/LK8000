# LK8000's own screens, driven from outside: buttons are found by their caption (OCR), the menu icon and
# the bottom bar by their look on the screenshot. Every wait is on a condition with a time limit.

import time

import numpy as np
from scipy import ndimage

from . import ocr, system
from .screens import SCREENS

EDIT_MODE_BAR = (120, 0, 120)   # Common/Source/UiEdit/Look.cpp: the bar colour while edit mode is on


class NotOnScreen(AssertionError):
    pass


_last_seen = {}   # caption -> (screenshot time, match): what the previous check read, so the next tap needs no new OCR
_last_tap = [0.0]


def _tap(dev, point):
    dev.tap(*point)
    _last_tap[0] = time.time()


def wait_for(dev, caption, timeout=60, label=None, gone=False):
    """Waits until caption is (or, with gone=True, is no longer) readable on the screen; returns the match."""
    end = time.time() + timeout
    while True:
        shot_at = time.time()
        image = dev.screenshot(label or ("wait " + caption))
        hit = ocr.find(image, caption)
        if (hit is None) == gone:
            if hit is not None:
                _last_seen[caption] = (shot_at, hit)
            return hit if not gone else True
        system.dismiss_not_responding(dev)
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
        # LK8000 menus close 8 s after the last touch (MENUTIMEOUTMAX): a reading taken since the last tap
        # is still true, so it is used at once instead of reading the screen again
        fresh = seen and seen[0] > _last_tap[0] and time.time() - seen[0] < 7
        hit = seen[1] if fresh and attempt == 0 else wait_for(dev, caption, timeout=timeout)
        _tap(dev, hit.center)
        if until is None:
            time.sleep(1.5)
            return
        try:
            if until_gone:
                wait_for(dev, until, timeout=5, gone=True)
            else:
                wait_for(dev, until, timeout=5)
            return
        except NotOnScreen:
            if attempt == tries - 1:
                raise


# ---- fixed positions -------------------------------------------------------------------------------------
def on_screen(dev, screen, timeout=30):
    """Waits until the named screen (lktest/screens.py) is shown, identified by its own text."""
    check = SCREENS[screen]["check"]
    if check is None:
        return wait_map(dev, timeout=timeout)
    return wait_for(dev, check, timeout=timeout, label=screen)


def _shown(dev, screen, timeout):
    try:
        on_screen(dev, screen, timeout=timeout)
        return True
    except NotOnScreen:
        return False


def press(dev, screen, button, then=None, tries=3):
    """Taps a button at its calibrated position, after checking that its screen is the one shown. With then,
    waits for that next screen and taps again (up to tries) while it has not appeared: a tap that lands while
    a dialog is still opening can be lost."""
    x, y = SCREENS[screen]["buttons"][button]
    check = SCREENS[screen]["check"]
    for attempt in range(tries):
        seen = _last_seen.get(check) if check else None
        fresh = seen and seen[0] > _last_tap[0] and time.time() - seen[0] < 7
        if fresh and attempt == 0:
            found = seen[1].center
        elif check is None:
            found = menu_icon(on_screen(dev, screen))
        else:
            found = on_screen(dev, screen).center
        dy = found[1] - SCREENS[screen]["check_at"][1]
        _tap(dev, (x, y + dy))
        if then is None:
            return
        if _shown(dev, then, timeout=6):
            return
        if not _shown(dev, screen, timeout=3):
            raise NotOnScreen(f"after {button!r} on {screen!r}: neither {then!r} nor {screen!r} is shown")
    raise NotOnScreen(f"{button!r} on {screen!r} never led to {then!r}")


# ---- start ------------------------------------------------------------------------------------------
def wait_splash(dev, timeout=240):
    """The start screen with PROFILE / EXIT / FLY / SIM (first start copies the data files first)."""
    return wait_for(dev, "SIM", timeout=timeout, label="splash")


def bottom_bar(image):
    """(top, bottom, colour) of the map's bottom bar: the flat band at the height of the menu icon, followed
    up and down the left edge while the colour stays the same (below it Android may draw its navigation
    bar). None when there is no such band (transparent bar over the terrain, or no map)."""
    icon = menu_icon(image)
    if icon is None:
        return None
    a = np.asarray(image).astype(np.int16)
    h = a.shape[0]
    x, y = 3, icon[1]
    colour = a[y, x]
    top = y
    while top > 0 and np.all(np.abs(a[top - 1, x] - colour) <= 8):
        top -= 1
    bottom = y
    while bottom < h - 1 and np.all(np.abs(a[bottom + 1, x] - colour) <= 8):
        bottom += 1
    if not (h * 0.05 < bottom - top < h * 0.35):
        return None
    return top, bottom + 1, tuple(int(v) for v in colour)


def menu_icon(image):
    """Centre of LK8000's round menu icon ("M" in a light disc, bottom right of the map screen), found by its
    shape: a light, round blob of icon size in the bottom-right corner. Its colour changes with the mode
    (cyan, beige) and the bar may be transparent over the terrain, so neither colour nor bar is relied on."""
    a = np.asarray(image).astype(np.int16)
    h, w = a.shape[0], a.shape[1]
    y0, x0 = int(h * 0.80), int(w * 0.82)
    r = a[y0:, x0:]
    mask = (0.3 * r[:, :, 0] + 0.59 * r[:, :, 1] + 0.11 * r[:, :, 2]) > 150
    labels, _ = ndimage.label(mask)
    best = None
    for i, (ys, xs) in enumerate(ndimage.find_objects(labels), start=1):
        bh, bw = ys.stop - ys.start, xs.stop - xs.start
        side = min(w, h)  # portrait or landscape: the icon's size follows the short side
        if not (0.035 * side <= bw <= 0.13 * side and 0.035 * side <= bh <= 0.13 * side and 0.7 < bw / bh < 1.4):
            continue
        part = labels[ys, xs] == i
        if not 0.3 < part.mean() < 0.97:
            continue
        if best is None or part.sum() > best[0]:
            best = (part.sum(), (x0 + (xs.start + xs.stop) // 2, y0 + (ys.start + ys.stop) // 2))
    return best[1] if best else None


def wait_map(dev, timeout=120):
    """Waits for the map screen. The first start after an install shows "Info 1/26: Welcome to LK8000"
    once: it is closed on the way, nothing else is."""
    end = time.time() + timeout
    while time.time() < end:
        image = dev.screenshot("map")
        if menu_icon(image):
            return image
        system.dismiss_not_responding(dev)
        title = ocr.find(image, "Welcome to LK8000")
        if title:
            cx, cy = SCREENS["welcome"]["buttons"]["Close"]
            _tap(dev, (cx, cy + title.center[1] - SCREENS["welcome"]["check_at"][1]))
        time.sleep(2)
    raise NotOnScreen(f"map screen (menu icon) not shown; bar={bottom_bar(image)}; read: {ocr.all_text(image)[:300]!r}")


def _start(dev, button):
    """Start screen > FLY or SIM > map. Loading after the tap can take a while (maps, terrain, the first-start
    welcome page): the tap is repeated only while the start screen is still shown."""
    wait_splash(dev)
    for _ in range(3):
        press(dev, "splash", button)
        try:
            return wait_map(dev, timeout=90)
        except NotOnScreen:
            if not _shown(dev, "splash", timeout=3):
                raise
    return wait_map(dev, timeout=90)


def enter_sim(dev):
    """From the start screen into simulator mode, on the map."""
    return _start(dev, "SIM")


def enter_fly(dev):
    return _start(dev, "FLY")


def open_menu(dev):
    wait_map(dev, timeout=60)
    press(dev, "map", "menu", then="menu")


def _again_from_the_map(steps, dev, tries=3):
    """LK8000's menu closes 8 s after the last touch: when a slow screen reading lets it close half way, the
    whole path is taken again from the map."""
    for attempt in range(tries):
        try:
            return steps(dev)
        except NotOnScreen:
            if attempt == tries - 1:
                raise
            if menu_icon(dev.screenshot("back on map?")) is None:
                close_dialogs(dev)
            wait_map(dev, timeout=60)


def open_config2(dev):
    """Menu > Config > page 2/3 (LK8000 Setup, Edit mode, ...)."""
    return _again_from_the_map(_open_config2, dev)


def _open_config2(dev):
    open_menu(dev)
    press(dev, "menu", "Config", then="config1")
    press(dev, "config1", "Config 1/3", then="config2")


def open_soar_panel(dev):
    """Menu > Config 2/3 > LK8000 Setup > Pilot Setup > Tracking Profile > Soar Studio panel."""
    return _again_from_the_map(_open_soar_panel, dev)


def _open_soar_panel(dev):
    _open_config2(dev)
    press(dev, "config2", "LK8000 Setup", then="setup")
    press(dev, "setup", "Pilot Setup", then="pilot")
    # the profile list varies: the Soar Studio row (shown once paired) is found by its text
    row = ocr.find(dev.screenshot("pilot setup"), "Soar Studio:")
    if row is not None:
        _tap(dev, row.center)
        on_screen(dev, "soar", timeout=15)
        return
    press(dev, "pilot", "add", then="tracking")
    press(dev, "tracking", "type", then="tracking_types")
    item = wait_for(dev, "Soar Studio", timeout=15)
    _tap(dev, item.center)
    press(dev, "tracking_types", "Select", then="soar")


def close_dialogs(dev, limit=6):
    """Presses Close until no dialog with a Close button is left."""
    for _ in range(limit):
        hit = ocr.find(dev.screenshot("close"), "Close", exact=True)
        if hit is None:
            return
        _tap(dev, hit.center)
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
