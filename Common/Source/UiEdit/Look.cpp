/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): the bottom-bar background while the mode is on,
// magenta with white text, or the inverse of normal on e-ink screens.

#include "externs.h"
#include "Screen/LKSurface.h"
#include "LKObjects.h"
#include "Asset.hpp"
#include "Hooks.h"

namespace UiEdit {

bool FillBottomBar(LKSurface& surface, const PixelRect& rect, LKColor& text_color) {
  if (!IsActive()) {
    return false;
  }
  if (IsDithered()) {
    surface.FillRect(&rect, LKBrush_White);
    surface.DrawLine(PEN_SOLID, ScreenThinSize, rect.GetTopLeft(), rect.GetTopRight(), RGB_BLACK, rect);
    text_color = RGB_BLACK;
  } else {
    const LKBrush edit_brush(LKColor(120, 0, 120));
    surface.FillRect(&rect, edit_brush);
    text_color = RGB_WHITE;
  }
  return true;
}

}  // namespace UiEdit
