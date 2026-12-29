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

class LKSurface;
class LKColor;
class WndForm;
class WndFrame;

namespace UiEdit {

// Edit mode is on and the aircraft is not flying.
bool IsActive();

// InputEvents::eventService: "UIEDIT" toggles (returns true, handled);
// "TAKEOFF" switches edit mode off (returns false, normal handling goes on).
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

}  // namespace UiEdit

#endif  // UIEDIT_HOOKS_H
