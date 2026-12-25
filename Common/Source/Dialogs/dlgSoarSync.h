/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio panel of the Tracking profile screen (frame frmSoarSync in
// dlgTracking.xml): connects this device to a pilot's account.

#pragma once

#ifndef UNICODE

class WndForm;
class WndButton;
class WndOwnerDrawFrame;
class LKSurface;

namespace soarsync_panel {

// After the screen is loaded: reads the server address and any stored link.
void Open(WndForm* form);
// From the screen's timer: shows the pairing's progress.
void Tick(WndForm* form);
// After the screen closes: ends an unfinished pairing and drops the token from memory.
void Close();

// Buttons and drawing of the panel.
void OnServerClicked(WndButton* button);
void OnConnectClicked(WndButton* button);
void OnOpenClicked(WndButton* button);
void OnPaintQr(WndOwnerDrawFrame* sender, LKSurface& surface);

}  // namespace soarsync_panel

#endif  // UNICODE
