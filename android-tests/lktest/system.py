# Android's own screens (permission dialogs, notification shade, browser, launcher) through UI Automator:
# `uiautomator dump` gives the view tree with resource ids, texts and bounds. LK8000's screen is not in it.

import re
import time
import xml.etree.ElementTree as ET

ALLOW_IDS = (
    "permission_allow_foreground_only_button",   # location "While using the app" (API 30+)
    "permission_allow_button",                   # "Allow" (all levels)
)
DENY_IDS = (
    "permission_deny_and_dont_ask_again_button",
    "permission_deny_button",
)
PERMISSION_PACKAGES = ("com.android.packageinstaller", "com.android.permissioncontroller",
                       "com.google.android.permissioncontroller")


LAST_DUMP_ERROR = ""


def dump(dev):
    """The current window's view tree as a list of node attribute dicts ([] when UI Automator cannot read it,
    for example while the screen never goes idle; the reason is kept in LAST_DUMP_ERROR)."""
    global LAST_DUMP_ERROR
    for _ in range(3):
        out = dev.sh("rm -f /sdcard/lk-ui.xml; uiautomator dump /sdcard/lk-ui.xml 2>&1; cat /sdcard/lk-ui.xml", timeout=90)
        start = out.find("<?xml")
        if start >= 0:
            try:
                root = ET.fromstring(out[start:out.rfind(">") + 1])
                return [n.attrib for n in root.iter("node")]
            except ET.ParseError as e:
                LAST_DUMP_ERROR = f"parse: {e}"
        else:
            LAST_DUMP_ERROR = out.strip()[-300:]
        time.sleep(1)
    return []


def center(node):
    x1, y1, x2, y2 = map(int, re.findall(r"\d+", node["bounds"]))
    return (x1 + x2) // 2, (y1 + y2) // 2


def find(nodes, rid=None, text=None):
    for n in nodes:
        if rid and n.get("resource-id", "").endswith(":id/" + rid):
            return n
        if text and n.get("text", "").strip().lower() == text.lower():
            return n
    return None


def permission_dialog(nodes):
    return any(n.get("package") in PERMISSION_PACKAGES for n in nodes)


ALLOW_WORDS = ("While using the app", "Allow")
DENY_WORDS = ("Don't allow", "Deny")


def _ocr_button(dev, words):
    """Fallback when UI Automator cannot read the screen: the dialog button by its text."""
    from . import ocr
    image = dev.screenshot("permission dialog")
    for w in words:
        hit = ocr.find(image, w, exact=True)
        if hit:
            return hit.center
    return None


def answer_permissions(dev, allow=True, timeout=90, only=None, first_within=60):
    """Answers every runtime permission dialog that appears, until none shows for 8 s after the last one.

    Waits up to first_within seconds for the first dialog. only: a function of the dialog's message text;
    when it returns False the opposite answer is given. Returns the list of (message, answer, how)."""
    answered = []
    start = time.time()
    last = None
    while time.time() - start < timeout:
        if last is None and time.time() - start > first_within:
            break
        if last is not None and time.time() - last > 8:
            break
        nodes = dump(dev)
        wait = find(nodes, rid="aerr_wait")
        if wait is not None:   # another app's "not responding" dialog over the permission dialog
            dev.tap(*center(wait))
            time.sleep(1)
            continue
        if nodes and permission_dialog(nodes):
            message = " ".join(n.get("text", "") for n in nodes
                               if n.get("resource-id", "").endswith(("permission_message", "permission_title")))
            want = allow if only is None or only(message) else not allow
            ids = ALLOW_IDS if want else DENY_IDS
            button = next((find(nodes, rid=i) for i in ids if find(nodes, rid=i)), None)
            if button is not None:
                dev.tap(*center(button))
                answered.append((message, "allow" if want else "deny", "uiautomator"))
                last = time.time()
                time.sleep(1.5)
                continue
        elif not nodes:
            # UI Automator could not read the screen: read the dialog's own words instead
            from . import ocr
            image = dev.screenshot("permission dialog?")
            text = ocr.all_text(image)
            if "Allow" in text and ("LK8000" in text or "allow" in text.lower()):
                want = allow if only is None or only(text) else not allow
                point = _ocr_button(dev, ALLOW_WORDS if want else DENY_WORDS)
                if point:
                    dev.tap(*point)
                    answered.append((text[:120], "allow" if want else "deny", "ocr: " + LAST_DUMP_ERROR[:80]))
                    last = time.time()
                    time.sleep(1.5)
                    continue
        time.sleep(1)
    return answered


def notification_texts(dev):
    """Texts of the notifications, read from the notification service (no shade animation needed)."""
    out = dev.sh("dumpsys notification --noredact")
    return out


def dismiss_not_responding(dev):
    """Answers "Wait" on Android's "... isn't responding" dialog of another app (the launcher, on a slow
    emulator), which would cover LK8000. Cheap when there is none: one dumpsys. Returns the app named."""
    out = dev.sh("dumpsys window | grep -m1 -i 'not responding'")
    if not out.strip():
        return None
    button = find(dump(dev), rid="aerr_wait")
    if button is not None:
        dev.tap(*center(button))
    return out.strip()
