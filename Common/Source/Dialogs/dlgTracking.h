/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   dlgTracking.h
 * Author: Bruno de Lacheisserie
 *
 */
#pragma once
#include "Compiler.h"
#include "WindowControls.h"
#include "Tracking/Tracking.h"

class dlgTracking final {
 public:
  dlgTracking() = delete;
  explicit dlgTracking(tracking::Profile& profile);

  dlgTracking(const dlgTracking&) = delete;
  dlgTracking& operator=(const dlgTracking&) = delete;

  int DoModal();

  // Opens with Soar Studio chosen, for its row in the Tracking profile list.
  void SelectSoarStudio() { _soar_studio = true; }

 private:
  void OnTrackingType(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnServer(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnStartConfig(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnInterval(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnPort(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnUser(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnPassword(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnRadar(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnDeviceID(DataField* Sender, DataField::DataAccessKind_t Mode);
  void OnCopyDeviceID(WndButton* Sender);

  void ShowFrame(WndForm* pForm, const TCHAR* WndName, std::initializer_list<tracking::platform> platform);

  void UpdateTypeUI(WndForm* pForm);

  tracking::Profile& _profile;
  // Soar Studio is listed with the platforms but is not a tracking profile:
  // choosing it shows its panel (dlgSoarSync.h), and no profile is added.
  bool _soar_studio = false;
};
