/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): opens the existing dialog of a target, on its page,
// with its field focused and, for value fields, its value list open.

#include "externs.h"
#include "Dialogs.h"
#include "WindowControls.h"
#include "Hooks.h"
#include "EditMode.h"
#include <optional>

void SystemConfiguration(short mode);  // Settings.cpp

namespace UiEdit {

namespace {

// Set by Open, used once by the hooks in the dialog code, cleared after.
// Main thread only.
std::optional<Target> pending;

constexpr short kSystemConfiguration = 0;  // CONFIGMODE_SYSTEM

}  // namespace

bool Open(const Target& target) {
  if (target.dialog == Dialog::None || target.dialog == Dialog::FixedStripeHint) {
    return false;
  }
  if (target.dialog == Dialog::Configuration) {
    pending = target;
    SystemConfiguration(kSystemConfiguration);  // checks the in-flight lock itself
  } else {
    if (LockSettingsInFlight && CALCULATED_INFO.Flying) {
      DoStatusMessage(TEXT("Settings locked in flight"));  // as SystemConfiguration
      return false;
    }
    pending = target;
    if (target.dialog == Dialog::Overlays) {
      dlgOverlaysShowModal();
    } else {
      dlgBottomBarShowModal();
    }
  }
  pending.reset();  // never leaks into a later dialog
  return true;
}

void TakeConfigStartPage(short config_mode, WndFrame* const frames[], size_t count, short& page) {
  if (!pending || pending->frame.empty() || config_mode != kSystemConfiguration) {
    return;
  }
  for (size_t i = 0; i < count; ++i) {
    if (frames[i] && pending->frame == frames[i]->GetWndName()) {
      page = static_cast<short>(i);
      return;
    }
  }
}

void ApplyPendingFocus(WndForm& form) {
  if (!pending || pending->form != form.GetWndName()) {
    return;
  }
  const Target target = *pending;
  pending.reset();  // consumed: a nested dialog must not take it again
  if (target.control.empty()) {
    return;
  }
  auto field = form.FindByName<WndProperty>(target.control.c_str());
  if (!field || !field->IsVisible()) {
    return;
  }
  field->SetFocus();
  if (target.open_list) {
    field->OnLButtonDown({0, 0});  // opens dlgComboPicker for value fields
  }
}

}  // namespace UiEdit
