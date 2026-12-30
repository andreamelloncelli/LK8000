# Where LK8000's buttons are, per screen, at the one resolution the suite runs at (1080x2400, 420 dpi, the
# emulator's pixel_6 profile; suite.sh sets and checks it). LK8000 lays out its screens from the resolution,
# so a button is always in the same place. Positions were read once from screenshots of a CI run (OCR of the
# captions, 2026-12-30). Before every tap the screen is identified by its own text, so a layout that moved
# fails with "not on screen" instead of a blind tap.
#
# Each screen: "check" is text that must be readable on it, "check_at" where it was at calibration; "buttons"
# maps a button name to its centre. Android shows or hides its status-bar strip at the top (128 px) from one
# run to the next, which moves the whole app up or down: each press adds the vertical offset between where the
# check text is found now and check_at (on the map, the menu icon plays that role).
# To recalibrate: run the suite with LK_SHOTS_ALWAYS=1, open the screenshots in out/shots, and read the
# centres again (lktest.ocr.find(image, caption).center gives them).

RESOLUTION = (1080, 2400)
DENSITY = 420

SCREENS = {
    "splash": {"check_at": (804, 2257), "check": "SIM", "buttons": {
        "PROFILE": (270, 2055), "EXIT": (804, 2055), "FLY": (270, 2257), "SIM": (804, 2257)}},
    "welcome": {"check_at": (549, 161), "check": "Welcome to LK8000", "buttons": {"Close": (538, 475)}},
    # the map is identified by the shape of its menu icon (lk.menu_icon), not by text; the six boxes of the
    # bottom bar in its first stripe after a start (TL.Avg, GS, Alt / Track, HdWind, E.20s)
    "map": {"check_at": (1021, 2261), "check": None, "buttons": {
        "menu": (1021, 2261),
        "box1": (159, 2090), "box2": (478, 2090), "box3": (797, 2090),
        "box4": (159, 2270), "box5": (478, 2270), "box6": (797, 2270)}},
    "menu": {"check_at": (674, 2276), "check": "Config", "buttons": {
        "Nav": (134, 2276), "Info": (404, 2276), "Config": (674, 2276), "Display": (944, 2276)}},
    "config1": {"check_at": (674, 2276), "check": "Config 1/3", "buttons": {"Config 1/3": (674, 2276)}},
    "config2": {"check_at": (945, 566), "check": "LK8000 Setup", "buttons": {
        "Edit mode": (134, 218), "LK8000 Setup": (945, 566), "Config 2/3": (674, 2276)}},
    "setup": {"check_at": (134, 2276), "check": "Pilot Setup", "buttons": {"System Setup": (944, 567), "Pilot Setup": (134, 2276)}},
    "pilot": {"check_at": (254, 167), "check": "Pilot configuration", "buttons": {
        "add": (822, 452), "edit": (921, 452), "delete": (1020, 452), "Close": (243, 1483)}},
    "tracking": {"check_at": (262, 429), "check": "Tracking type", "buttons": {"Close": (538, 301), "type": (760, 424)}},
    # the list of tracking types: its items are found by OCR (a list), the buttons are fixed
    "tracking_types": {"check_at": (179, 282), "check": "Select", "buttons": {"Select": (179, 282), "Cancel": (538, 282)}},
    "soar": {"check_at": (240, 515), "check": "Links this device", "buttons": {
        "Close": (538, 301), "Connect": (540, 1041), "Disconnect": (540, 1041),
        "Open link": (894, 1041), "Send flights": (894, 1041)}},
    # the same panel while a code waits for confirmation on the website
    "soar_code": {"check_at": (253, 1154), "check": "Confirm this code", "buttons": {"Close": (538, 301), "Open link": (894, 1041)}},
}
