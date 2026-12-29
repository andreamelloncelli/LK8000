# Edit mode (branch ui, AG-23) on a touch screen: the long press reaches LK8000 through Android's touch
# path, where EdgeTouchFilter.java and the gesture insets sit close to the bottom bar. The mapping from box
# to setup page is shared code, tested on Linux.

import pytest

from lktest import lk, ocr

DIALOG_WORDS = ("Close", "InfoBox", "Bottom Bar")


@pytest.fixture
def edit_mode_on(app):
    dev = app
    dev.start()
    lk.enter_sim(dev)
    lk.open_config2(dev)
    lk.tap_text(dev, "Edit mode")
    end_image = lk.wait_map(dev, timeout=30)
    # the "Edit mode on" message takes the next touch to close itself: wait until it has gone
    lk.wait_for(dev, "Edit mode on", timeout=30, gone=True)
    bar = lk.bottom_bar(end_image)
    assert bar is not None
    return dev


def _bar_colour(dev):
    bar = lk.bottom_bar(dev.screenshot("bar colour"))
    return bar[2] if bar else None


def test_edit_mode_turns_the_bar_magenta(edit_mode_on):
    colour = _bar_colour(edit_mode_on)
    assert colour and all(abs(a - b) <= 12 for a, b in zip(colour, lk.EDIT_MODE_BAR)), colour


def test_long_press_on_a_bar_box_opens_its_setup_page(edit_mode_on):
    dev = edit_mode_on
    boxes = lk.bar_boxes(dev)
    assert boxes, "no bottom-bar labels read"
    target = boxes[0]
    dev.long_press(*target.center, ms=1500)
    caption, _ = lk.wait_any(dev, DIALOG_WORDS, timeout=20)
    lk.close_dialogs(dev)
    lk.wait_map(dev, timeout=30)
    assert _bar_colour(dev) is not None


def test_long_press_on_the_lowest_bar_row(edit_mode_on):
    """The lowest row is next to the system gesture area: the touch must still reach the box."""
    dev = edit_mode_on
    boxes = lk.bar_boxes(dev)
    lowest = max(boxes, key=lambda w: w.top)
    dev.long_press(*lowest.center, ms=1500)
    lk.wait_any(dev, DIALOG_WORDS, timeout=20)
    lk.close_dialogs(dev)
