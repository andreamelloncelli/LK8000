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
| A value over the map (overlay) | Map overlays dialog | its field (prpRightTop, prpRightMid, prpRightBottom, prpLeftTop, prpLeftMid, prpLeftBottom, prpLeftDown: value list open; prpTopLeft, prpTopMid, prpTopRight are on/off switches: focus only, and prpTopMid is hidden in that dialog, so nothing is focused) |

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

- Two sets of rectangles: "building" (filled by the frame being drawn) and
  "published" (the last complete frame), behind one mutex.
- BeginFrame(), called once per frame just before the map is drawn, moves
  building to published and clears building. So a touch always sees a whole
  frame, and a page that draws no overlays (nearest pages) publishes none.
- The current zone is thread_local: only the draw thread, inside the marked
  sections, records anything. Every other LKWriteText call costs one test.
- RecordText(x, y, cx, cy) extends the current zone's rectangle.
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
9. New, Draw/RenderMapWindow.cpp, RenderMapWindow: before
   `RenderMapWindowBg(Surface, rc)`: `UiEdit::BeginFrame();`
10. New, Draw/LKWriteText.cpp, LKWriteText: after the alignment switch,
    `UiEdit::RecordText(x, y, tsize.cx, tsize.cy);`
11. New, Draw/DrawMapScale.cpp, DrawMapScale: before the two scale/stripe
    texts, `UiEdit::ZoneScope stripe_zone(UiEdit::Zone::StripeName);`
12. New, Draw/LKDrawLook8000.cpp, DrawLook8000: first line
    `UiEdit::ZoneScope overlay_zone;` (restores "no zone" on every return),
    then one `UiEdit::SetZone(UiEdit::Zone::X);` at the start of each overlay
    section listed above (about 14 one-line marks) and
    `UiEdit::SetZone(UiEdit::Zone::None);` before texts that belong to none.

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
- "Settings locked in flight" (LockSettingsInFlight) is respected: in flight
  with the lock on, a long press shows the existing "Settings locked in
  flight" message and opens nothing (SystemConfiguration already does this;
  Opener does the same for the two other dialogs).
- Setup pages open through SystemConfiguration(0) as from the menu; the
  bottom bar and overlays dialogs open as their Setup buttons open them.
  Changes apply at once and are written to the profile at a clean exit.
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

## Acceptance criteria

Unit tests (doctest, at start-up):

1. Every stripe and box maps as in the table, including AUX boxes 9-10 for
   each flight mode; fixed-stripe boxes give the hint, no dialog.
2. Stripe name maps to frmSetBottomBar / prpConfBB{stripe}, focus only.
3. Every overlay zone maps to frmSetOverlays and its field; list open except
   for the three top on/off switches.
4. Zone registry: a published frame is hit, the building frame is not, the
   stripe name wins over an overlapping overlay, a point outside misses,
   BeginFrame with nothing recorded publishes nothing.

Linux build under Xvfb, real menus and clicks, portrait 480x800 and
landscape 800x480, SIM:

5. Edit mode off: long press on the bar centre still toggles the map.
6. On the ground, edit mode on: NAV stripe box gives the hint, no dialog;
   holding "NAV1" above the bar opens the Bottom bar dialog on NAV1; after
   changing stripe to CRU7 holding "CRU7" opens it on CRU7, and a CRU box
   opens its value list (repeatable, in any order).
7. Long press on the MacCready value (right) and on the target name (top
   left) open the Map overlays dialog with the right field's list open.
8. SIM flight (drag to take off): edit mode stays on, the bar stays
   magenta, criteria 6 and 7 still hold; edit mode can be switched on and
   off from the menu in flight.
9. Menu icon short tap still opens the menu; swipes change page.
10. Clean exit and restart keep the changes; edit mode starts off.
11. Start-up tests all green and the start dialog reached; ui APK built.
