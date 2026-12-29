/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): the on/off state, the menu command and the long press
// on a bottom-bar box, the stripe name or a value over the map.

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
  return edit_mode_on;
}



bool OnService(const TCHAR* misc) {
  if (!misc || _tcscmp(misc, _T("UIEDIT")) != 0) {
    return false;
  }
  // Also in flight (decided 2026-12-29): entering it takes several menu steps.
  const bool on = !edit_mode_on;
  edit_mode_on = on;
  DoStatusMessage(on ? _T("Edit mode on") : _T("Edit mode off"));
  MapWindow::RefreshMap();
  return true;
}

bool OnLongPress(const POINT& pos, int interval_ms) {
  if (!edit_mode_on) {
    return false;
  }
  if (interval_ms < CustomKeyTime || MapWindow::mode.AnyPan() || ButtonLabel::IsVisible()) {
    return false;
  }
  Target target;
  const int box = MapWindow::BottomBarBoxAt(pos);
  if (box >= 0) {
    target = TargetForBottomBox(BottomMode, box, CurrentFly());
  } else {
    const Zone zone = Registry().Hit(pos.x, pos.y, NIBLSCALE(4));
    target = (zone == Zone::StripeName) ? TargetForStripeName(BottomMode) : TargetForOverlay(zone);
  }
  if (target.dialog == Dialog::None) {
    return false;
  }
  if (target.dialog != Dialog::FixedStripeHint && SettingsLocked(LockSettingsInFlight, CALCULATED_INFO.Flying)) {
    DoStatusMessage(TEXT("Settings locked in flight"));  // same text as SystemConfiguration
    return true;
  }
  PlayResource(TEXT("IDR_WAV_CLICK"));  // the press acts on release: confirm it
  if (target.dialog == Dialog::FixedStripeHint) {
    DoStatusMessage(_T("Fixed values: hold the stripe name to set the bar"));
    return true;
  }
  Open(target);
  MapWindow::RefreshMap();
  return true;
}

}  // namespace UiEdit
