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


def dump(dev):
    """The current window's view tree as a list of node attribute dicts."""
    for _ in range(3):
        out = dev.sh("uiautomator dump /sdcard/lk-ui.xml >/dev/null 2>&1; cat /sdcard/lk-ui.xml", timeout=60)
        start = out.find("<?xml")
        if start >= 0:
            try:
                root = ET.fromstring(out[start:out.rfind(">") + 1])
                return [n.attrib for n in root.iter("node")]
            except ET.ParseError:
                pass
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


def answer_permissions(dev, allow=True, timeout=60, only=None):
    """Answers every runtime permission dialog that appears, until none shows for a few seconds.

    only: a function of the dialog's message text; when it returns False the opposite answer is given
    (to deny one permission and allow the others). Returns the list of (message, answer) given."""
    answered = []
    quiet_since = time.time()
    end = time.time() + timeout
    while time.time() < end:
        nodes = dump(dev)
        if not permission_dialog(nodes):
            if time.time() - quiet_since > 6:
                break
            time.sleep(1)
            continue
        message = " ".join(n.get("text", "") for n in nodes if n.get("resource-id", "").endswith("permission_message"))
        want = allow if only is None or only(message) else not allow
        ids = ALLOW_IDS if want else DENY_IDS
        button = next((find(nodes, rid=i) for i in ids if find(nodes, rid=i)), None)
        if button is None:
            time.sleep(1)
            continue
        dev.tap(*center(button))
        answered.append((message, "allow" if want else "deny"))
        quiet_since = time.time()
        time.sleep(1.5)
    return answered


def notification_texts(dev):
    """Texts of the notifications, read from the notification service (no shade animation needed)."""
    out = dev.sh("dumpsys notification --noredact")
    return out
