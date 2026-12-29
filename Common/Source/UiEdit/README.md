# UiEdit: edit mode for the map screen

Status: v1 implemented on branch ui (2026-12-29), after Fable's plan review.
Branch: ui. Test app: LK8000-ui (package org.lk8000.ui), built by
.github/workflows/android-ui-apk.yml and published to the pre-release ui-test.

## Goal

Make configuration on the ground easy. Today, changing one bottom-bar value
means opening the menu, finding the right setup page and the right field,
changing it, and closing everything to see the result.

Edit mode is a shortcut, not a new editor. It is switched on from the menu,
on the ground only. While it is on:

- the bottom bar changes colour, so the mode is always visible;
- taps, swipes, page changes and the menu touch zone work exactly as before;
- a long press on a bottom-bar box no longer runs the custom key: it opens
  the existing LK8000 setup page of that box, already on that page, with the
  value list of that box's field open (or the field focused, where there is
  no list);
- closing the page shows the result in place.

Edit mode is switched off from the same menu button, and by itself at take-off.

## Module layout

Everything lives in Common/Source/UiEdit/, one job per file:

| File | Job |
|---|---|
| Hooks.h | The only header included by LK8000's own files: the functions called by the hooks below. |
| EditMode.h/.cpp | The on/off state (atomic), ground check, the menu command, status messages. | Also the long press. |
| Targets.h/.cpp | Pure mapping, no UI: from "what was touched" (bottom-bar stripe and box, flight mode) to a Target {dialog, config frame, control name, open list}. Unit-tested with doctest. |
| Opener.h/.cpp | Opens the dialog of a Target (SystemConfiguration(0) for setup pages, dlgBottomBarShowModal for stripes), with a pending start frame and a pending focus/list for the named control. |
| Look.h/.cpp | Draws the bottom-bar background in edit mode (colour, e-ink variant). |
| README.md | This specification. |

Targets.cpp does not include any window or dialog header, so it builds in the
unit tests alone. The other files are thin.

## Hook points in existing files

Each is one or two lines that call into UiEdit and do nothing when edit mode
is off, so behaviour without edit mode is unchanged.

1. Draw/MapWndProc.cpp, MapWindow::_OnLButtonUp: right after the menu-icon
   block (so the menu zone, the only way out of edit mode, keeps its short
   tap and its long-press custom key CKI_BOTTOMICON):
   `if (gestDist < GestureSize && UiEdit::OnLongPress(Pos, dwInterval)) return;`
   gestDist, not gestDir, because gestDir is not computed for bar touches on
   pages without the map. It acts only when edit mode is on and not flying,
   dwInterval >= CustomKeyTime, no pan, the bottom bar is drawn and the point
   is on one of its boxes. Short taps and swipes never reach it.
2. Draw/BottomBar/BottomBar.h/.cpp: new public method
   `int bottom_bar::box_at(const RasterPoint& pt) const` (box index as used by
   draw_box, -1 outside), with the same geometry as draw_box.
3. Draw/LKDrawBottomBar.cpp (+ one declaration in MapWindow.h): new
   `int MapWindow::BottomBarBoxAt(const POINT& pt)`: -1 when !DrawBottom
   (the bar pointer may be stale) or there is no bar; otherwise it takes
   bottom_bar_mutex and calls box_at.
4. Draw/BottomBar/BottomBar.cpp, bottom_bar::fill_background: first line
   `if (UiEdit::FillBottomBar(Surface, _rect, _text_color)) return;`
   The single colour hook. It only reads the state (on and not flying): it
   never switches anything off and never shows messages, because it runs in
   the draw thread under bottom_bar_mutex.
5. Dialogs/dlgConfiguration.cpp, dlgConfigurationShowModal: one line after
   the wConfig[] lookup, before `NextPage(pForm.get(), 0)`:
   `UiEdit::TakeConfigStartPage(configMode, wConfig, std::size(wConfig), config_page[configMode]);`
   If a start frame is pending (by name, e.g. frmInfoBoxCruise), it finds that
   frame in wConfig[] and sets the page index; otherwise it changes nothing.
6. WindowControls.cpp, WndForm::ShowModal: one line after `Redraw()`
   (after oldFocus is captured, so the old focus is still restored on close):
   `UiEdit::ApplyPendingFocus(*this);`
   If the form's name (GetWndName: frmConfiguration, frmSetBottomBar) matches
   the pending target, it focuses the named control and, for InfoBox value
   fields, opens their value list by calling the field's
   OnLButtonDown({0, 0}) (dlgComboPicker). On/off fields (prpConfBB*) get the
   focus only. The pending target is then cleared. Any other dialog (a
   message box that appears first) is untouched.
7. InputEvents.cpp, InputEvents::eventService: first line
   `if (UiEdit::OnService(misc)) return;`
   "UIEDIT" toggles the mode (handled, returns). "TAKEOFF" (the glide
   computer event, run on the main thread from ProcessTimer) switches the mode
   off with a message and lets the normal take-off handling go on.
8. Data, not code: Common/Data/Language/DEFAULT_MENU.TXT (linked from
   Common/Distribution/LK8000/_System/), menu
   Config2, location 10 (today an empty button): `event=Service UIEDIT`,
   `event=Mode default`, label "Edit\nmode". On Android the file ships in the
   assets (build.gradle, task syncAsset).
9. Build lists: CMakeLists.txt and Makefile get the new .cpp files.

No change to profiles, to saved settings or to the custom-key code.

## What was checked in the source

- Bottom bar (Draw/BottomBar/BottomBar.cpp): 10 stripes (BottomMode,
  BM_TRM..BM_CUS). Up to 10 boxes, 1 row in landscape, 2 rows in portrait;
  box_num = row * col_count + col. Only four stripes are configurable:
  TRM (GetInfoboxIndex(i, CIRCLING)), CRU = BM_CUS2 (CRUISE), FIN = BM_CUS3
  (FINAL_GLIDE), AUX = BM_CUS (GetInfoboxType(i)). The other six (NAV, ALT,
  STA, TSK, ATN, SYS) are fixed lists in the code.
- InfoType[] packs four values per position: circling (bits 0-7), cruise
  (8-15), final glide (16-23), auxiliary (24-31). Positions 1-8 are
  configurable. They are edited in the system configuration dialog, pages
  13 Cruise, 14 Thermal, 15 Final glide, 16 Auxiliary, controls
  prpInfoBoxCruise0..7, prpInfoBoxCircling0..7, prpInfoBoxFinalGlide0..7,
  prpInfoBoxAux0..7 (same names in the _L and _P layouts).
- Which stripes are enabled: dlgBottomBar, controls prpConfBB0..9 indexed by
  BM_*, plus prpConfBB0Auto.
- The configuration dialog keeps the last page per mode in the static
  config_page[] and shows it through NextPage(pForm, 0): a start page is just
  that index, set before NextPage. WndForm::ShowModal keeps an already focused
  child and only calls FocusNext when none is focused, so focusing a control
  before ShowModal works.
- Other on-map items with a setup page: map overlays (dlgOverlays,
  prpTopLeft, prpTopMid, prpTopRight, prpRightTop/Mid/Bottom,
  prpLeftTop/Mid/Bottom/Down), custom keys (dlgCustomKeys:
  prpCustomKeyModeLeftUpCorner, ...RightUpCorner, ...Left, ...Center,
  ...Right, ...AircraftIcon), multimaps (dlgMultimaps), info pages.
  Overlay positions are computed in static locals inside DrawLook8000 and
  differ by aircraft type, so a touch cannot be matched to an overlay without
  more hooks in the drawing code.
- Touch dispatch: MapWindow::_OnLButtonUp. Menu zone: the aircraft icon at
  the bottom right, above the bar near the battery (P_MenuIcon_DrawBottom):
  short tap = ShowMenu, long press (CustomKeyTime to 1.5 s) = custom key
  CKI_BOTTOMICON. Bottom bar: ProcessVirtualKey; left, centre and right
  thirds; a long press (>= CustomKeyTime, default 700 ms) runs the custom keys
  CKI_BOTTOMLEFT/CENTER/RIGHT (default profile: centre = toggle map, left and
  right off); a short tap changes stripe (sides) or page (centre). So the long
  press on the bar is already used, and in edit mode it is taken over.
  Top corners: a short tap runs CKI_TOPLEFT/TOPRIGHT on shared multimaps.
- Flying: CALCULATED_INFO.Flying (NMEA/Derived.h). Settings already use it
  (LockSettingsInFlight in SystemConfiguration).

## Supported in v1

| Long press on | Opens | Positioned on |
|---|---|---|
| Bottom bar, stripe TRM, box 1-8 | Configuration, page 14 InfoBox Thermal | prpInfoBoxCircling{box-1}, list open |
| Bottom bar, stripe CRU, box 1-8 | Configuration, page 13 InfoBox Cruise | prpInfoBoxCruise{box-1}, list open |
| Bottom bar, stripe FIN, box 1-8 | Configuration, page 15 InfoBox Final Glide | prpInfoBoxFinalGlide{box-1}, list open |
| Bottom bar, stripe AUX, box 1-8 | Configuration, page 16 InfoBox Auxiliary | prpInfoBoxAux{box-1}, list open |
| Bottom bar, stripe AUX, box 9-10 | page of the current flight mode, as GetInfoboxType does | field 0 or 1 of that page, list open |
| Bottom bar, TRM/CRU/FIN box 9-10 | same page as boxes 1-8 | no focus (these boxes have no setting) |
| Bottom bar, fixed stripe (NAV, ALT, STA, TSK, ATN, SYS) | Bottom bar dialog | prpConfBB{stripe}, its on/off switch, focus only |

## Not supported in v1, and why

- The menu icon zone (bottom right, it also covers the right end of the
  bar): it keeps its short tap (menu) and its long-press custom key, because
  the menu is the only way out of edit mode. Holding it longer than 1.5 s
  falls through to edit mode as on any other box.
- Top corners and their custom keys: v2, with the overlays (decided
  2026-12-29).

- Map overlays (the values over the map): no hit area exists outside the
  drawing code; matching them needs several hooks in DrawLook8000. v2
  (decided 2026-12-29), by recording each overlay's rectangle while drawing.
- The values on the nearest, info and multimap pages: their content is fixed
  or set per page, not per item; a long press there keeps its normal meaning
  (Enter on lists, LONGCLICK on multimaps).
- The bare map: a long press keeps its normal meaning (waypoint or airspace
  details).
- The bottom-bar custom keys themselves (left, centre, right): in edit mode
  the long press opens the cell instead; they stay reachable from the menu
  (Config, Setup, Custom keys).
- Hardware keys (PC keyboard, Kobo buttons): unchanged.
- Translations: v1 uses English strings in the module; translation tokens
  later, after checking the message-table size (start-up crash seen on
  2026-12-25 with a token past the table).

## Behaviour

- Menu Config 2, button "Edit mode": on the ground it toggles the mode and
  shows "Edit mode on" or "Edit mode off". In flight it shows "Not in flight"
  and does nothing.
- On: the bottom bar is drawn opaque in a dark magenta with white text (the
  bar opacity setting is ignored while on). On e-ink (IsDithered) it is
  white with black text and a black top line, the inverse of normal.
- A long press is any press of at least CustomKeyTime (the pilot's own
  setting) that moved less than GestureSize. Short taps and swipes are never
  intercepted. LK8000 acts on release, so a click sound confirms that the
  long press was taken.
- Setup pages open through SystemConfiguration(0), exactly as from the menu
  (drawing suspended, settings applied on close); the bottom bar dialog
  opens as the Setup page button opens it. Changes are applied at once and,
  as for every LK8000 setting, written to the profile at a clean exit. When
  the dialog closes the map is redrawn and the new value is visible in
  place. Edit mode stays on.
- The mode is not saved: every start begins with it off.
- Take-off: the TAKEOFF event switches the mode off and shows "Edit mode
  off". Independently, the bar colour and the long press check
  CALCULATED_INFO.Flying themselves, so nothing is intercepted in flight even
  if that event is missed. A dialog already open at take-off is not closed.

## Edge cases

- In flight: never active (see above). Also in SIM mode while Flying.
- A dialog already open: touches go to the modal dialog, never to the map,
  so nothing happens. The menu buttons shown: UiEdit does nothing, the menu
  keeps the touch.
- Screen locked (LockModeStatus): _OnLButtonUp already ignores the touch.
- Pan and target pan: no bottom bar; UiEdit does nothing.
- Multimap and nearest pages: the bottom bar works the same; the page body
  keeps its behaviour.
- Rotation and resolution change: box_at reads the bar's layout under the
  same mutex used to draw it, so it always matches what is on screen; the
  dialogs have _L and _P layouts with the same control names.
- Portrait with two rows: the box index counts the second row after the
  first, exactly as draw_box does.
- A pending start page or focus that is not used (for example the dialog
  failed to load) is cleared when Opener returns, so it never leaks into a
  later dialog.
- The menu icon zone overlaps the right end of the bar: see "Not supported".
- LockSettingsInFlight: irrelevant, edit mode exists only on the ground.

## Acceptance criteria (Linux build)

Unit tests (doctest, in Targets.cpp, run at start-up like the other tests):

1. Every stripe and box 1-10 maps to the page and control in the table
   above, landscape and portrait, including the AUX boxes 9-10 for each
   flight mode.
2. Fixed stripes map to dlgBottomBar and prpConfBB{stripe}, focus only.
3. Out of the bar, -1 box, and unknown stripe map to "no target".

Through the real menus, Linux build at phone size (-x=480 -y=800) and
landscape (-x=800 -y=480) under Xvfb, with screenshots, in SIM on the ground:

4. Without edit mode: a long press on the bottom-bar centre still toggles
   the map (default custom key), and nothing else changes.
5. Menu, Config 2, Edit mode: the bar turns magenta, "Edit mode on" shown.
6. Stripe CRU, long press on box 3: the configuration dialog opens on
   "InfoBox Cruise" with the value list of field 3 open; pick a value,
   close; box 3 shows the new value.
7. Same with stripe TRM in portrait on box 7 (second row).
8. Stripe NAV: long press opens the bottom bar dialog with the NAV switch
   focused.
9. Short tap on the bar sides still changes stripe; short tap on the menu
   icon still opens the menu; swipes still change page.
10. Exit LK8000 cleanly and start it again: the value chosen in 6 is
    still there, and edit mode is off.
11. In SIM, make the glider fly: the mode switches off by itself, the bar is
    back to normal, and a long press runs the custom key again; the menu
    button says "Not in flight".
12. Full start-up tests green and the start dialog reached (rule since
    2026-12-25), then the ui APK built by the workflow.

## Decisions (2026-12-29, after Fable's plan review)

- Open the value list at once where the field has one (InfoBox fields);
  on/off fields get the focus only.
- Menu place Config 2, button 10, and the magenta bar: kept.
- Map overlays and top corners: v2.
