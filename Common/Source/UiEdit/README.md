# UiEdit: edit mode for the map screen

Status: v1 on branch ui (2026-12-29, tried on a phone the same day). This
revision (v1.1) adds the changes asked after that test: edit mode also in
flight, fixed targets for the bottom bar, and the values over the map.
Branch: ui. Test app: LK8000-ui (package org.lk8000.ui), built by
.github/workflows/android-ui-apk.yml and published to the pre-release ui-test.

## Goal

Make configuration easy. Changing one value on the map screen today means
opening the menu, finding the setup page and the field, changing it and
closing everything to see the result.

Edit mode is a shortcut, not a new editor. It is switched on and off from the
menu. While it is on:

- the bottom bar is magenta, so the mode is always visible;
- taps, swipes, page changes and the menu touch zone work exactly as before;
- a long press on an item opens the existing LK8000 setup page of that item,
  already positioned on its field, with the value list open;
- closing the page shows the result in place.

## Targets (what a long press opens)

Each target is fixed: the same place always opens the same thing, whatever
was opened before.

| Long press on | Opens | Positioned on |
|---|---|---|
| Bottom-bar box of a configurable stripe (TRM, CRU, FIN, AUX), box 1-8 | Configuration, its InfoBox page (Thermal 14, Cruise 13, Final Glide 15, Auxiliary 16) | prpInfoBox{Page}{box-1}, value list open |
| AUX box 9-10 | InfoBox page of the current flight mode, as GetInfoboxType | field 0 or 1, value list open |
| TRM/CRU/FIN box 9-10 | same page as boxes 1-8 | no field (these boxes have no setting) |
| Bottom-bar box of a fixed stripe (NAV, ALT, STA, TSK, ATN, SYS) | nothing: a short message, "Fixed values: hold the stripe name to set the bar" | - |
| Stripe name and map scale, above the bar on the right ("NAV1", "TERRAIN? CRU7", the scale) | Bottom bar dialog | prpConfBB{current stripe}, focus only (on/off) |
| A value over the map (overlay) | Map overlays dialog | its field: prpRightTop, prpRightMid, prpRightBottom, prpLeftTop, prpLeftMid, prpLeftBottom, prpLeftDown with the value list open; prpTopLeft, prpTopMid, prpTopRight are OFF/ON enums whose click opens the help, so they get the focus only (prpTopMid is hidden in that dialog, so nothing is focused) |

Overlay mapping, by the section of DrawLook8000 that draws the text:
target name and start gate text = TopLeft; target distance = TopRight;
bearing difference = TopMid; MacCready (or its custom value) = RightTop;
efficiency / arrival (glider and paraglider variants) = RightMid and
RightBottom; left column = LeftTop, LeftMid, LeftBottom; wind = LeftDown;
clock under the compass = TopRight. Texts drawn in other places (gate
messages on the right, landscape extras) belong to no zone.

## Module layout

Everything lives in Common/Source/UiEdit/, one job per file:

| File | Job |
|---|---|
| Hooks.h | The only header included by LK8000's own files: the functions the hooks call. |
| Targets.h/.cpp | Pure mapping, no UI: bottom-bar box, stripe name or overlay zone to a Target {dialog or hint, form, config frame, control, open list}. Unit-tested. |
| Zones.h/.cpp | Registry of what was drawn where: the draw thread records the rectangle of each text drawn while a zone is current; a touch reads the last complete frame. Hit-test unit-tested. |
| EditMode.h/.cpp | The on/off state, the menu command, the long press. |
| Opener.cpp | Opens the dialog of a target (SystemConfiguration(0), dlgBottomBarShowModal, dlgOverlaysShowModal) with a pending start frame and a pending focus/list. |
| Look.cpp | The bottom-bar background while the mode is on. |
| README.md | This specification. |

## Zone registry (Zones.cpp)

- Two sets of rectangles: "building" (filled by the frame being drawn, only
  by the drawing thread) and "published" (the last complete frame). The
  mutex guards only the publishing copy and Hit.
- One FrameScope in RenderMapWindow, after the fast-zoom early return:
  its constructor clears building, its destructor publishes it, so every
  return path publishes exactly what that frame drew, and a touch after a
  stripe change, a rotation or a closed dialog sees the new frame as soon as
  it is drawn. A page that draws no overlays (nearest pages) publishes none.
- The current zone is thread_local: only the drawing thread, inside the
  marked sections, records anything; with edit mode off nothing is recorded.
- RecordText(x, y, cx, cy, clip) extends the current zone's rectangle with
  the visible part of the text: a text drawn with a ClipRect (the target name
  at the top left) is cut to it, so it does not spill over TopMid/TopRight.
- Hit(point) returns the zone whose rectangle, grown by NIBLSCALE(4) for a
  finger, contains the point; the stripe-name zone wins over overlays, then
  the smallest rectangle.

## Hook points in existing files

Each is one line that does nothing when edit mode is off or no zone is
current; behaviour without edit mode is unchanged.

1. Draw/MapWndProc.cpp, MapWindow::_OnLButtonUp, after the menu-icon block:
   `if (gestDist < GestureSize && UiEdit::OnLongPress(Pos, dwInterval)) return;`
   (unchanged). The menu icon keeps its short tap and its long-press key.
2. Draw/BottomBar/BottomBar.h/.cpp: `bottom_bar::box_at()` (unchanged).
3. Draw/LKDrawBottomBar.cpp + MapWindow.h: `MapWindow::BottomBarBoxAt()`
   (unchanged; -1 when !DrawBottom).
4. Draw/BottomBar/BottomBar.cpp, fill_background: bar colour (unchanged).
5. Dialogs/dlgConfiguration.cpp: start page (unchanged).
6. WindowControls.cpp, WndForm::ShowModal: pending focus and list
   (unchanged; now also for frmSetOverlays).
7. InputEvents.cpp, eventService: "UIEDIT" toggles (TAKEOFF no longer used).
8. DEFAULT_MENU.TXT, Config 2 button 10 (unchanged).
9. New, Draw/RenderMapWindow.cpp, RenderMapWindow: after the fast-zoom
   early return, `UiEdit::FrameScope edit_zones;`
10. New, Draw/LKWriteText.cpp, LKWriteText: after the alignment switch,
    `UiEdit::RecordText(x, y, tsize.cx, tsize.cy, ClipRect);`
11. New, Draw/DrawMapScale.cpp, DrawMapScale: before the two scale/stripe
    texts, `UiEdit::ZoneScope stripe_zone(UiEdit::Zone::StripeName);`
12. New, Draw/LKDrawLook8000.cpp, DrawLook8000: first line
    `UiEdit::ZoneScope overlay_zone;` (restores "no zone" on every return),
    then one `UiEdit::SetZone(UiEdit::Zone::X);` at the start of each overlay
    section listed above (about 14 one-line marks, each on its own line) and
    `UiEdit::SetZone(UiEdit::Zone::None);` before texts that belong to none
    and right after each `_skip_*:` label, so a skipped section never lends
    its zone to the texts that follow.

No change to profiles, saved settings or the custom-key code.

## Behaviour

- Menu Config 2, "Edit mode" toggles the mode, on the ground and in flight
  (decided 2026-12-29: entering it is hard enough to avoid accidents). It
  shows "Edit mode on" / "Edit mode off". It is no longer switched off at
  take-off.
- A long press is a press of at least CustomKeyTime that moved less than
  GestureSize. A click sound confirms it was taken. Short taps and swipes
  are never intercepted. Outside edit mode nothing changes: long presses
  run the custom keys as before.
- "Settings locked in flight" (LockSettingsInFlight) is respected by one
  check in OnLongPress, before the click sound, for every target that opens
  a dialog: in flight with the lock on, it shows the existing "Settings
  locked in flight" message and opens nothing. It is checked there because
  SystemConfiguration skips its own lock in SIM, and the two other dialogs
  have none.
- Setup pages open through SystemConfiguration(0) as from the menu, which
  suspends map drawing while the page is open (also in flight: the map is
  frozen until the page is closed). The bottom bar and overlays dialogs open
  as their Setup buttons open them; dlgOverlays applies its values when it
  is closed. Changes are written to the profile at a clean exit.
- The mode is not saved: every start begins with it off.

## Edge cases

- Pages without the map (nearest, info pages): the bottom bar works; there
  is no stripe name and no overlay, so nothing else is taken.
- Multimap pages that draw overlays: the overlays work the same.
- Pan: nothing is taken (no bar, no overlays).
- A dialog or the menu buttons open: nothing is taken.
- Rotation: rectangles come from the last frame drawn, so they follow.
- The stripe name sits next to the menu icon zone: the icon keeps its own
  area (checked first).
- An overlay that draws a bitmap instead of text has only its title/unit
  texts as zone.
- A hidden overlay draws nothing and so records nothing: it cannot be
  switched back on by a long press; use the Overlays setup from the menu.

## Acceptance criteria

Unit tests (doctest, at start-up):

1. Every stripe and box maps as in the table, including AUX boxes 9-10 for
   each flight mode; fixed-stripe boxes give the hint, no dialog.
2. Stripe name maps to frmSetBottomBar / prpConfBB{stripe}, focus only.
3. Every overlay zone maps to frmSetOverlays and its field; list open except
   for the three top OFF/ON fields (focus only).
4. Zone registry: only an ended frame is hit and a frame being drawn keeps
   the last one visible; a clipped text records only its visible part; the
   stripe name wins over an overlapping overlay; a point outside misses; a
   frame with nothing recorded publishes nothing.
4b. Settings lock: locked only with the lock on and flying.

Linux build under Xvfb, real menus and clicks, portrait 480x800 and
landscape 800x480, SIM:

5. Edit mode off: long press on the bar centre still toggles the map.
6. On the ground, edit mode on: NAV stripe box gives the hint, no dialog;
   holding "NAV1" above the bar opens the Bottom bar dialog on NAV1; after
   changing stripe to CRU7 holding "CRU7" opens it on CRU7, and a CRU box
   opens its value list (repeatable, in any order).
7. Long press on the MacCready value (right) opens the Map overlays dialog
   with the Right Top list open; on the target name (top left) it opens it
   with Top Left focused and unchanged (no help window, no toggle).
8. SIM flight (drag to take off): edit mode stays on, the bar stays
   magenta, criteria 6 and 7 still hold; edit mode can be switched on and
   off from the menu in flight.
9. Menu icon short tap still opens the menu; swipes change page.
9b. With "Lock settings in flight" on, in SIM flight, a long press on a box,
    the stripe name or an overlay shows "Settings locked in flight" and
    opens nothing; a fixed-stripe box still shows its hint.
10. Clean exit and restart keep the changes; edit mode starts off.
11. Start-up tests all green and the start dialog reached; ui APK built.
