/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode), pure part: which setup page and field belong to a
// bottom-bar box, the stripe name or a value over the map. Unit-tested alone.

#ifndef UIEDIT_TARGETS_H
#define UIEDIT_TARGETS_H

#include <tchar.h>
#include "Util/tstring.hpp"
#include "Zones.h"

namespace UiEdit {

// Bottom-bar stripes, same numbers as BM_* in Defines.h (checked in EditMode.cpp).
namespace Stripe {
constexpr int TRM = 0;
constexpr int CRU_FIXED = 1;  // BM_CRU, shown as NAV
constexpr int SYS = 6;
constexpr int CUS2 = 7;  // cruise values, shown as CRU
constexpr int CUS3 = 8;  // final glide values, shown as FIN
constexpr int CUS = 9;   // auxiliary values, shown as AUX
constexpr int LAST = 9;
}  // namespace Stripe

// Flight mode as GetInfoboxType sees it (MapWindow::mode.Fly()).
enum class Fly { Circling, Cruise, FinalGlide, Other };

// FixedStripeHint: no dialog, only a message pointing to the stripe name.
enum class Dialog { None, Configuration, BottomBar, Overlays, FixedStripeHint };

struct Target {
  Dialog dialog = Dialog::None;
  tstring form;     // WndForm name, to match in WndForm::ShowModal
  tstring frame;    // configuration page frame, empty for other dialogs
  tstring control;  // field to focus, empty for none
  bool open_list = false;  // open the field's value list at once
};

// stripe: BottomMode; box: 0-based box index as drawn (row * cols + col).
Target TargetForBottomBox(int stripe, int box, Fly fly);

// The stripe name / map scale above the bar: the bottom bar dialog.
Target TargetForStripeName(int stripe);

// A value over the map; Zone::StripeName is handled by TargetForStripeName.
Target TargetForOverlay(Zone zone);

}  // namespace UiEdit

#endif  // UIEDIT_TARGETS_H
