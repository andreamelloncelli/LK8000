/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): the on/off state, the menu command, the take-off
// switch-off and the long press on a bottom-bar box.

#include "externs.h"
#include "MapWindow.h"
#include "InfoBoxLayout.h"
#include "Sound/Sound.h"
#include "Hooks.h"
#include "EditMode.h"
#include <atomic>

static_assert(UiEdit::Stripe::TRM == BM_TRM);
static_assert(UiEdit::Stripe::CRU_FIXED == BM_CRU);
static_assert(UiEdit::Stripe::SYS == BM_SYS);
static_assert(UiEdit::Stripe::CUS2 == BM_CUS2);
static_assert(UiEdit::Stripe::CUS3 == BM_CUS3);
static_assert(UiEdit::Stripe::CUS == BM_CUS);
static_assert(UiEdit::Stripe::LAST == BM_LAST);

namespace UiEdit {

namespace {

// Written on the main thread, read also by the draw thread.
std::atomic<bool> edit_mode_on{false};

bool IsFlying() {
  return CALCULATED_INFO.Flying;
}

void SwitchOff() {
  if (edit_mode_on.exchange(false)) {
    DoStatusMessage(_T("Edit mode off"));
    MapWindow::RefreshMap();
  }
}

Fly CurrentFly() {
  switch (MapWindow::mode.Fly()) {
    case MapWindow::Mode::MODE_FLY_CIRCLING:
      return Fly::Circling;
    case MapWindow::Mode::MODE_FLY_CRUISE:
      return Fly::Cruise;
    case MapWindow::Mode::MODE_FLY_FINAL_GLIDE:
      return Fly::FinalGlide;
    default:
      return Fly::Other;
  }
}

}  // namespace

bool IsActive() {
  return edit_mode_on && !IsFlying();
}

bool OnService(const TCHAR* misc) {
  if (!misc) {
    return false;
  }
  if (_tcscmp(misc, _T("TAKEOFF")) == 0) {
    SwitchOff();
    return false;  // normal take-off handling goes on
  }
  if (_tcscmp(misc, _T("UIEDIT")) != 0) {
    return false;
  }
  if (edit_mode_on) {
    SwitchOff();
  } else if (IsFlying()) {
    DoStatusMessage(_T("Edit mode: not in flight"));
  } else {
    edit_mode_on = true;
    DoStatusMessage(_T("Edit mode on"));
    MapWindow::RefreshMap();
  }
  return true;
}

bool OnLongPress(const POINT& pos, int interval_ms) {
  if (!edit_mode_on) {
    return false;
  }
  if (IsFlying()) {
    SwitchOff();  // the take-off event was missed: never act in flight
    return false;
  }
  if (interval_ms < CustomKeyTime || MapWindow::mode.AnyPan() || ButtonLabel::IsVisible()) {
    return false;
  }
  const int box = MapWindow::BottomBarBoxAt(pos);
  const Target target = TargetForBottomBox(BottomMode, box, CurrentFly());
  if (target.dialog == Dialog::None) {
    return false;
  }
  PlayResource(TEXT("IDR_WAV_CLICK"));  // the press acts on release: confirm it
  Open(target);
  MapWindow::RefreshMap();
  return true;
}

}  // namespace UiEdit
