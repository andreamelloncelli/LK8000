/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): the only functions called from LK8000's own files.
// Each does nothing unless edit mode is on; see README.md for each hook.

#ifndef UIEDIT_HOOKS_H
#define UIEDIT_HOOKS_H

#include <cstddef>
#include <tchar.h>
#include "ScreenGeometry.h"
#include "Screen/Point.hpp"
#include "Zones.h"

class LKSurface;
class LKColor;
class WndForm;
class WndFrame;

namespace UiEdit {

// Edit mode is on (on the ground and in flight).
bool IsActive();

// InputEvents::eventService: "UIEDIT" toggles (returns true, handled).
bool OnService(const TCHAR* misc);

// MapWindow::_OnLButtonUp: true if the long press was taken.
bool OnLongPress(const POINT& pos, int interval_ms);

// bottom_bar::fill_background (draw thread): true if it drew the bar.
// Reads the state only.
bool FillBottomBar(LKSurface& surface, const PixelRect& rect, LKColor& text_color);

// dlgConfigurationShowModal: sets page to the pending start frame, if any.
void TakeConfigStartPage(short config_mode, WndFrame* const frames[], size_t count, short& page);

// WndForm::ShowModal: focuses the pending field of this form, if any, and
// opens its value list when asked.
void ApplyPendingFocus(WndForm& form);

// LKWriteText: records a drawn text for the current zone, if any, cut to
// its clip rectangle. Nothing is recorded while edit mode is off.
inline void RecordText(int x, int y, int cx, int cy, const RECT* clip) {
  if (CurrentZone() == Zone::None || !IsActive()) {
    return;
  }
  if (clip) {
    const ClipBox box = {clip->left, clip->top, clip->right, clip->bottom};
    Registry().Record(CurrentZone(), x, y, cx, cy, &box);
  } else {
    Registry().Record(CurrentZone(), x, y, cx, cy);
  }
}

}  // namespace UiEdit

#endif  // UIEDIT_HOOKS_H
